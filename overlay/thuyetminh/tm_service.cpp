/* Thuyet Minh engine: HTTP API (port 8390) + region watch loop.
 *
 * Watch loop, per enabled region, ~15 times a second:
 *   1. read only the frame rows the regions cover (tm_cap_grab_rows)
 *   2. take a coarse sample of the region (every 4th pixel)
 *   3. the region is "settled" once the sample stopped changing for
 *      stable_ms; a settled region whose picture differs from the one last
 *      OCR'd is OCR'd again
 *   4. the text is spoken when it is not (nearly) the text spoken last
 *
 * See API.md for the HTTP contract.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "tm_service.h"

#include "tm_capture.h"
#include "tm_ocr.h"
#include "tm_translate.h"
#include "tm_tts.h"

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

#include <errno.h>
#include <ps5/klog.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "third_party/stb_image_write.h"

extern "C" {
typedef struct {
  uint32_t app_id;
  uint64_t unknown1;
  char title_id[14];
  char padding[0x60];
} tm_app_info_t;
int sceKernelGetAppInfo(pid_t pid, tm_app_info_t* info);
}

namespace {

constexpr int kMaxRegions = 8;
constexpr int kLogMax = 30;
const char* const kModelsOcr = TM_ROOT "/models/ocr";
const char* const kModelsTts = TM_ROOT "/models/tts";

/* ------------------------------------------------------------- utilities */

double now_ms() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

bool file_exists(const char* p) {
  struct stat st;
  return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

std::string json_esc(const std::string& s) {
  std::string o;
  o.reserve(s.size() + 8);
  for (unsigned char c : s) {
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (c < 0x20) {
          char b[8];
          snprintf(b, sizeof b, "\\u%04x", c);
          o += b;
        } else {
          o += (char)c;
        }
    }
  }
  return o;
}

/* --- tiny tolerant JSON readers (bodies come from our own web page) --- */

const char* json_find(const char* s, const char* key) {
  std::string pat = std::string("\"") + key + "\"";
  const char* p = s;
  while ((p = strstr(p, pat.c_str())) != nullptr) {
    const char* q = p + pat.size();
    while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
    if (*q == ':') {
      q++;
      while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
      return q;
    }
    p = q;
  }
  return nullptr;
}

bool json_num(const char* s, const char* key, double* out) {
  const char* v = json_find(s, key);
  if (!v) return false;
  if (*v == '"') v++;
  char* end = nullptr;
  double d = strtod(v, &end);
  if (end == v) return false;
  *out = d;
  return true;
}

bool json_bool(const char* s, const char* key, bool* out) {
  const char* v = json_find(s, key);
  if (!v) return false;
  if (!strncmp(v, "true", 4) || *v == '1') { *out = true; return true; }
  if (!strncmp(v, "false", 5) || *v == '0') { *out = false; return true; }
  return false;
}

void put_utf8(std::string& o, unsigned cp) {
  if (cp < 0x80) o += (char)cp;
  else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
  else { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
}

bool json_str(const char* s, const char* key, std::string* out) {
  const char* v = json_find(s, key);
  if (!v || *v != '"') return false;
  v++;
  std::string o;
  while (*v && *v != '"') {
    if (*v == '\\' && v[1]) {
      v++;
      switch (*v) {
        case 'n': o += '\n'; break;
        case 't': o += '\t'; break;
        case 'r': break;
        case 'u': {
          unsigned cp = 0;
          for (int i = 1; i <= 4 && v[i]; i++) {
            char c = v[i];
            cp = cp * 16 + (unsigned)(c >= 'a' ? c - 'a' + 10 : c >= 'A' ? c - 'A' + 10 : c - '0');
          }
          put_utf8(o, cp);
          v += 4;
          break;
        }
        default: o += *v;
      }
      v++;
    } else {
      o += *v++;
    }
  }
  *out = o;
  return true;
}

/* Split the objects of a JSON array that starts at `p` ('['). */
std::vector<std::string> json_objects(const char* p) {
  std::vector<std::string> out;
  if (!p || *p != '[') return out;
  int depth = 0;
  bool in_str = false;
  const char* start = nullptr;
  for (const char* q = p + 1; *q; q++) {
    char c = *q;
    if (in_str) {
      if (c == '\\' && q[1]) q++;
      else if (c == '"') in_str = false;
      continue;
    }
    if (c == '"') in_str = true;
    else if (c == '{') { if (depth++ == 0) start = q; }
    else if (c == '}') { if (--depth == 0 && start) out.emplace_back(start, (size_t)(q - start + 1)); }
    else if (c == ']' && depth == 0) break;
  }
  return out;
}

/* ================= PSTranslate 1:1 Text Hygiene, Dedup, Stability & Rolling Memory ================= */

static unsigned next_cp(const std::string& s, size_t& i) {
  unsigned char c = (unsigned char)s[i];
  int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
  unsigned cp = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
  for (int k = 1; k < n && i + k < s.size(); k++)
    cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
  i += (size_t)n;
  return cp;
}

static bool is_letter_cp(unsigned cp) {
  return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
         (cp >= 0xC0 && cp <= 0x1EFF && cp != 0xD7 && cp != 0xF7);
}

static bool is_lower_cp(unsigned cp) {
  if (cp >= 'a' && cp <= 'z') return true;
  if (cp >= 0xE0 && cp <= 0xFE && cp != 0xF7) return true;
  if (cp == 0x103 || cp == 0x111 || cp == 0x129 || cp == 0x169 || cp == 0x1A1 || cp == 0x1B0) return true;
  if (cp >= 0x1EA1 && cp <= 0x1EF9 && (cp & 1) == 1) return true;
  return false;
}

/* Fold Vietnamese accented letters to ASCII base letters (TextKit.Fold + OcrFuzzyDeduplicator). */
static unsigned vi_base_cp(unsigned cp) {
  if (cp >= 'A' && cp <= 'Z') return cp + 32;
  switch (cp) {
    case 0xC0: case 0xC1: case 0xC2: case 0xC3: case 0xE0: case 0xE1: case 0xE2: case 0xE3:
    case 0x102: case 0x103:
      return 'a';
    case 0xC8: case 0xC9: case 0xCA: case 0xE8: case 0xE9: case 0xEA:
      return 'e';
    case 0xCC: case 0xCD: case 0xEC: case 0xED: case 0x128: case 0x129:
      return 'i';
    case 0xD2: case 0xD3: case 0xD4: case 0xD5: case 0xF2: case 0xF3: case 0xF4: case 0xF5:
    case 0x1A0: case 0x1A1:
      return 'o';
    case 0xD9: case 0xDA: case 0xF9: case 0xFA: case 0x168: case 0x169: case 0x1AF: case 0x1B0:
      return 'u';
    case 0xDD: case 0xFD:
      return 'y';
    case 0x110: case 0x111:
      return 'd';
    default: break;
  }
  if (cp >= 0x1EA0 && cp <= 0x1EB7) return 'a';
  if (cp >= 0x1EB8 && cp <= 0x1EC7) return 'e';
  if (cp >= 0x1EC8 && cp <= 0x1ECB) return 'i';
  if (cp >= 0x1ECC && cp <= 0x1EE3) return 'o';
  if (cp >= 0x1EE4 && cp <= 0x1EF1) return 'u';
  if (cp >= 0x1EF2 && cp <= 0x1EF9) return 'y';
  return cp;
}

static std::string collapse_spaces(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  bool sp = true;
  for (char c : s) {
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      if (!sp) { out += ' '; sp = true; }
    } else {
      out += c;
      sp = false;
    }
  }
  if (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

/* LineHygiene.IsStray / LooksHalfDrawn / WithoutStray / LooksLikeSign */
static bool is_stray_cp(unsigned cp) {
  if (cp < 0x80) {
    const char* stray = "<>{}|\\^~`=_#@*";
    return strchr(stray, (int)cp) != nullptr;
  }
  if (cp == 0x2022 || cp == 0xB7 || cp == 0x25E6 || cp == 0x25AA || cp == 0x25A0 ||
      cp == 0x25A1 || cp == 0x25CF || cp == 0x25CB || cp == 0x25C6 || cp == 0x25C7 ||
      cp == 0xA4 || cp == 0xA6 || cp == 0xA7 || cp == 0xA8 || cp == 0xAC || cp == 0xA9 ||
      cp == 0xAE || cp == 0xB0 || cp == 0xB1 || cp == 0xB6 || cp == 0xD7 || cp == 0xF7) {
    return true;
  }
  return false;
}

static bool looks_half_drawn(const std::string& text) {
  int stray = 0, words = 0;
  bool in_w = false;
  for (size_t i = 0; i < text.size();) {
    unsigned cp = next_cp(text, i);
    if (is_stray_cp(cp)) stray++;
    if (is_letter_cp(cp)) { if (!in_w) { in_w = true; words++; } }
    else if (cp == ' ' || cp == '\n' || cp == '\t') in_w = false;
  }
  if (stray >= 2) return true;
  if (stray >= 1 && words <= 4) return true;
  return false;
}

static std::string without_stray(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size();) {
    size_t s0 = i;
    unsigned cp = next_cp(text, i);
    if (!is_stray_cp(cp)) out.append(text, s0, i - s0);
  }
  return collapse_spaces(out);
}

/* LineHygiene.LooksLikeSign: ALL-CAPS 1-3 word HUD labels like "NGỒI", "MỞ", "CHỌN". */
static bool looks_like_sign(const std::string& text) {
  if (text.empty() || text.find('!') != std::string::npos || text.find('?') != std::string::npos)
    return false;
  int letters = 0, lowers = 0, words = 0;
  bool in_w = false;
  for (size_t i = 0; i < text.size();) {
    unsigned cp = next_cp(text, i);
    if (is_letter_cp(cp)) {
      letters++;
      if (is_lower_cp(cp)) lowers++;
      if (!in_w) { in_w = true; words++; }
    } else if (cp == ' ' || cp == '\n' || cp == '\t') {
      in_w = false;
    }
  }
  if (letters == 0 || (double)lowers > (double)letters * 0.2) return false;
  return words > 0 && words <= 3;
}

static bool ends_sentence(const std::string& s) {
  size_t end = s.size();
  while (end > 0 && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\n' ||
                     s[end - 1] == '"' || s[end - 1] == '\'' || s[end - 1] == ')' || s[end - 1] == ']'))
    end--;
  if (end == 0) return false;
  char last = s[end - 1];
  if (last == '.' || last == '!' || last == '?') return true;
  /* UTF-8 ellipsis '…' (E2 80 A6) or right quotes '”' (E2 80 9D) */
  if (end >= 3 && (unsigned char)s[end - 3] == 0xE2 && (unsigned char)s[end - 2] == 0x80 &&
      ((unsigned char)s[end - 1] == 0xA6 || (unsigned char)s[end - 1] == 0x9D))
    return true;
  return false;
}

static int count_letter_words(const std::string& s) {
  int words = 0;
  bool in_w = false, has_l = false;
  for (size_t i = 0; i < s.size();) {
    unsigned cp = next_cp(s, i);
    if (cp == ' ' || cp == '\t' || cp == '\n') {
      if (in_w && has_l) words++;
      in_w = false; has_l = false;
    } else {
      in_w = true;
      if (is_letter_cp(cp)) has_l = true;
    }
  }
  if (in_w && has_l) words++;
  return words;
}

/* Normalized comparison key: lowercase folded alphanumeric (matches OcrFuzzyDeduplicator.Normalize). */
static std::string fuzzy_norm(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    unsigned cp = vi_base_cp(next_cp(s, i));
    if (cp == '!' || cp == '1' || cp == 'i' || cp == 'l' || cp == '|') { out += 'i'; continue; }
    if (cp == '0' || cp == 'o') { out += 'o'; continue; }
    if (cp == 'u' || cp == 'v') { out += 'u'; continue; }
    if ((cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9')) out += (char)cp;
  }
  return out;
}

static std::string key_alnum(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    unsigned cp = vi_base_cp(next_cp(s, i));
    if ((cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9')) out += (char)cp;
  }
  return out;
}

static int levenshtein_ascii(const std::string& a, const std::string& b) {
  if (a.size() > 500 || b.size() > 500) return a == b ? 0 : (int)std::max(a.size(), b.size());
  std::vector<int> prev(b.size() + 1), cur(b.size() + 1);
  for (size_t j = 0; j <= b.size(); j++) prev[j] = (int)j;
  for (size_t i = 1; i <= a.size(); i++) {
    cur[0] = (int)i;
    for (size_t j = 1; j <= b.size(); j++) {
      int sub = prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1);
      cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, sub});
    }
    std::swap(prev, cur);
  }
  return prev[b.size()];
}

static double text_similarity(const std::string& a, const std::string& b) {
  std::string ka = key_alnum(a), kb = key_alnum(b);
  if (ka.empty() && kb.empty()) return 1.0;
  if (ka.empty() || kb.empty()) return 0.0;
  int d = levenshtein_ascii(ka, kb);
  return 1.0 - (double)d / (double)std::max(ka.size(), kb.size());
}

static bool is_fuzzy_match(const std::string& t1, const std::string& t2) {
  std::string a = fuzzy_norm(t1), b = fuzzy_norm(t2);
  if (a == b) return true;
  size_t mx = std::max(a.size(), b.size());
  if (mx == 0) return true;
  int d = levenshtein_ascii(a, b);
  if (mx > 35) return d <= 3;
  if (mx > 15) return d <= 2;
  if (mx > 6)  return d <= 1;
  return d == 0;
}

static double word_overlap(const std::string& a, const std::string& b) {
  auto split_set = [](const std::string& s) {
    std::set<std::string> st;
    std::string w;
    for (size_t i = 0; i < s.size();) {
      unsigned cp = vi_base_cp(next_cp(s, i));
      if ((cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9')) {
        w += (char)cp;
      } else {
        if (w.size() >= 2) st.insert(w);
        w.clear();
      }
    }
    if (w.size() >= 2) st.insert(w);
    return st;
  };
  auto sa = split_set(a), sb = split_set(b);
  if (sa.size() < 4) return 0.0;
  int hit = 0;
  for (const auto& w : sa) if (sb.count(w)) hit++;
  return (double)hit / (double)sa.size();
}

static bool is_same_line(const std::string& a, const std::string& b) {
  return text_similarity(a, b) >= 0.80 || word_overlap(a, b) >= 0.80 || is_fuzzy_match(a, b);
}

/* Bigram Dice similarity (RollingSubtitleMemory.Similarity) */
static double dice_similarity(const std::string& a, const std::string& b) {
  if (a.size() < 2 || b.size() < 2) return a == b ? 1.0 : 0.0;
  std::unordered_map<uint16_t, int> cnt;
  for (size_t i = 0; i + 1 < a.size(); i++)
    cnt[(uint16_t)(((unsigned char)a[i] << 8) | (unsigned char)a[i + 1])]++;
  int hit = 0;
  for (size_t i = 0; i + 1 < b.size(); i++) {
    uint16_t bg = (uint16_t)(((unsigned char)b[i] << 8) | (unsigned char)b[i + 1]);
    auto it = cnt.find(bg);
    if (it != cnt.end() && it->second > 0) { hit++; it->second--; }
  }
  return (2.0 * hit) / (double)((a.size() - 1) + (b.size() - 1));
}

static bool grows(const std::string& before, const std::string& after) {
  if (before.size() < 2 || after.size() <= before.size()) return false;
  size_t pref = before.size() > 2 ? before.size() - 2 : 1;
  return after.compare(0, pref, before, 0, pref) == 0;
}

/* RollingSubtitleMemory (PSTranslate.Core.Text.RollingSubtitleMemory) */
struct RollingMemory {
  struct Seen { std::string key; double at; };
  std::vector<Seen> seen;

  void prune(double now) {
    seen.erase(std::remove_if(seen.begin(), seen.end(), [&](const Seen& s) {
      return (now - s.at) > (s.key.size() < 4 ? 4000.0 : 30000.0);
    }), seen.end());
  }

  void touch(const std::string& text, double now) {
    prune(now);
    if (seen.empty()) return;
    size_t pos = 0;
    while (pos <= text.size()) {
      size_t nl = text.find('\n', pos);
      std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
      std::string k = key_alnum(line);
      if (k.size() >= 2) {
        for (auto& s : seen) {
          bool match = (k.size() < 4) ? (s.key == k)
              : ((double)k.size() >= (double)s.key.size() * 0.9 &&
                 (double)s.key.size() >= (double)k.size() * 0.9 &&
                 dice_similarity(k, s.key) >= 0.75);
          if (match) { s.at = now; break; }
        }
      }
      if (nl == std::string::npos) break;
      pos = nl + 1;
    }
  }

  /* Strip already-spoken prefix/suffix words & return only brand-new dialogue. */
  std::string extract_new(const std::string& text, double now) {
    prune(now);
    std::vector<std::string> words;
    size_t p = 0;
    while (p < text.size()) {
      while (p < text.size() && (text[p] == ' ' || text[p] == '\n' || text[p] == '\t')) p++;
      if (p >= text.size()) break;
      size_t q = p;
      while (q < text.size() && text[q] != ' ' && text[q] != '\n' && text[q] != '\t') q++;
      words.push_back(text.substr(p, q - p));
      p = q;
    }
    if (words.empty()) return "";
    auto longest_seen = [&](size_t start, size_t end, bool from_start) -> size_t {
      size_t best = 0;
      size_t len = end - start;
      for (size_t i = 1; i <= len; i++) {
        std::string joined;
        size_t a = from_start ? start : (end - i);
        size_t b = from_start ? (start + i) : end;
        for (size_t k = a; k < b; k++) { if (k > a) joined += ' '; joined += words[k]; }
        std::string k = key_alnum(joined);
        if (k.size() >= 4) {
          for (auto& s : seen) {
            if (dice_similarity(k, s.key) >= 0.75) { s.at = now; best = i; break; }
          }
        }
      }
      return best;
    };
    size_t a = 0, b = words.size();
    while (a < b) {
      size_t n = longest_seen(a, b, true);
      if (n == 0) break;
      a += n;
    }
    if (a < b) {
      size_t n = longest_seen(a, b, false);
      b -= n;
    }
    if (a >= b) return "";
    std::string fresh;
    for (size_t k = a; k < b; k++) { if (k > a) fresh += ' '; fresh += words[k]; }
    std::string fk = key_alnum(fresh);
    if (fk.size() < 4) {
      for (auto& s : seen) if (s.key == fk) { s.at = now; return ""; }
    }
    /* Drop trailing tail fragment of an already-spoken line */
    for (const auto& s : seen) {
      if (s.key.size() > fk.size() && fk.size() >= 4) {
        std::string tail = s.key.substr(s.key.size() - fk.size());
        if (dice_similarity(fk, tail) >= 0.75) return "";
      }
    }
    bool trimmed = (a > 0 || b < words.size());
    if (fk.size() < (trimmed ? 8u : 2u)) return "";
    seen.push_back(Seen{fk, now});
    if (seen.size() > 16) seen.erase(seen.begin(), seen.begin() + (seen.size() - 16));
    return fresh;
  }
};

std::string clean_field(const std::string& s) {
  std::string o = s;
  for (char& c : o)
    if (c == '|' || c == '\n' || c == '\r') c = ' ';
  return o;
}

/* ------------------------------------------------------------- state */

struct Region {
  int x = 320, y = 860, w = 1280, h = 150;
  bool on = true;
  std::string name = "Phụ đề chính";
  /* runtime, not saved */
  std::string text;
  float conf = 0;
  double at = 0;
};

struct Settings {
  bool enabled = false;      /* master OCR + translation/narration toggle */
  bool debug = false;        /* show green OCR region box on TV */
  bool skip_speaker = true;  /* strip "Speaker: dialogue" prefix before speaking */
  bool tts_enabled = true;   /* read Vietnamese voiceover via HDMI audio */
  bool sub_enabled = true;   /* show translated Vietnamese subtitle on PS5 TV */
  bool sub_cover = false;    /* true = cover OCR region box; false = bottom cinema bar */
  bool sub_show_src = false; /* also show original English line above Vietnamese */
  int sub_size = 32;         /* TV subtitle font size (20..54) */
  int sub_y = 928;           /* TV subtitle Y position when !sub_cover */
  int sub_bg = 78;           /* TV subtitle dark background opacity (0..100%) */
  std::string sub_color = "#FFFFFF";
  std::string voice;
  double speed = 1.0;
  int volume = 80;
  double min_conf = 0.68;
  int stable_ms = 60;
  int hz = 30;
  TmTrConfig tr;
};

static bool detect_ps5_pro() {
  uint64_t mem = 0;
  size_t sz = sizeof(mem);
  int mib[2] = {CTL_HW, HW_PHYSMEM};
  if (sysctl(mib, 2, &mem, &sz, nullptr, 0) == 0 && mem > (16ULL << 30)) {
    return true;
  }
  return false;
}
static bool g_is_pro = false;

/* Strip leading "Speaker: text" prefix when it looks like a character name. */
std::string strip_speaker_prefix(const std::string& s) {
  size_t colon = std::string::npos;
  size_t colon_len = 1;
  size_t lim = std::min(s.size(), (size_t)44);
  for (size_t i = 0; i < lim; i++) {
    if (s[i] == ':') { colon = i; colon_len = 1; break; }
    if (i + 2 < s.size() && (unsigned char)s[i] == 0xEF &&
        (unsigned char)s[i + 1] == 0xBC && (unsigned char)s[i + 2] == 0x9A) {
      colon = i; colon_len = 3; break; /* fullwidth '：' */
    }
  }
  if (colon == std::string::npos || colon == 0) return s;
  /* Do not strip times like "12:30" */
  if (colon + colon_len < s.size() &&
      s[colon - 1] >= '0' && s[colon - 1] <= '9' &&
      s[colon + colon_len] >= '0' && s[colon + colon_len] <= '9') {
    return s;
  }
  int words = 0;
  bool in_w = false;
  for (size_t i = 0; i < colon; i++) {
    char c = s[i];
    if (c == '.' || c == '!' || c == '?' || c == ',' || c == ';') return s;
    if (c == ' ' || c == '\t') { in_w = false; }
    else if (!in_w) { in_w = true; words++; }
  }
  if (words == 0 || words > 4) return s;
  size_t rest = colon + colon_len;
  while (rest < s.size() && (s[rest] == ' ' || s[rest] == '\t')) rest++;
  if (rest >= s.size()) return s;
  return s.substr(rest);
}

struct LogEntry {
  double at;
  int region;
  std::string text;
  std::string src_text;
  std::string engine;
  float conf;
};

struct SubBox {
  int x = 0, y = 0, w = 0, h = 0;
};

struct Runtime {  /* per region, mirrors PSTranslate LivePipeline + SubtitleStabilityTracker */
  std::vector<uint8_t> last_sig;
  double last_ocr_at = 0;
  bool have_ocr = false;
  std::string last_ocr_text;
  float last_ocr_conf = 0;
  SubBox last_box;
  int half_drawn_count = 0;

  /* SubtitleStabilityTracker.RegionState */
  struct Recent { std::string text; double at; };
  std::vector<Recent> recent;
  std::string cand_key;
  std::string cand_orig;
  double cand_since = 0;
  float cand_conf = 0;
  int cand_count = 0;
  std::string last_stable_key;

  /* RollingSubtitleMemory */
  RollingMemory rolling;

  /* SpeechManager._lastSpoken (10s dedup window) */
  std::string last_spoken_norm;
  double last_spoken_at = 0;

  void refresh_recent(const std::string& text, double now) {
    for (auto& r : recent) {
      if (now - r.at <= 3000.0 && is_same_line(text, r.text)) r.at = now;
    }
  }

  bool should_speak(const std::string& text, double now) {
    recent.erase(std::remove_if(recent.begin(), recent.end(), [&](const Recent& r) {
      return now - r.at > 3000.0;
    }), recent.end());
    for (const auto& r : recent) {
      if (is_same_line(text, r.text)) return false;
    }
    recent.push_back(Recent{text, now});
    if (recent.size() > 8) recent.erase(recent.begin(), recent.begin() + (recent.size() - 8));
    return true;
  }

  bool accept_at_once(const std::string& collapsed, const std::string& orig, double now, std::string& accepted_out) {
    if (cand_conf < 0.90f || cand_key == last_stable_key) return false;
    if (count_letter_words(collapsed) < 3 || !ends_sentence(collapsed)) return false;
    if (!should_speak(collapsed, now)) return false;
    last_stable_key = cand_key;
    accepted_out = orig;
    return true;
  }

  bool fast_accept_displaced(double now, std::string& accepted_out) {
    if (cand_key.empty() || cand_key == last_stable_key) return false;
    if (cand_conf >= 0.70f && cand_key.size() >= 3) {
      std::string collapsed = collapse_spaces(cand_orig);
      if (should_speak(collapsed, now)) {
        last_stable_key = cand_key;
        accepted_out = cand_orig;
        return true;
      }
    }
    return false;
  }

  std::vector<std::string> process_observation(const std::string& orig, float conf, double now, int stable_ms) {
    std::vector<std::string> accepted;
    std::string collapsed = collapse_spaces(orig);
    std::string key = key_alnum(collapsed);
    if (key.empty()) {
      std::string disp;
      if (fast_accept_displaced(now, disp)) accepted.push_back(disp);
      cand_key.clear(); cand_orig.clear(); cand_count = 0; cand_conf = 0; last_stable_key.clear();
      return accepted;
    }
    refresh_recent(collapsed, now);
    if (cand_key.empty()) {
      cand_key = key; cand_orig = orig; cand_since = now; cand_conf = conf; cand_count = 1;
      std::string imm;
      if (accept_at_once(collapsed, orig, now, imm)) accepted.push_back(imm);
      return accepted;
    }
    if (grows(cand_key, key)) {
      cand_key = key; cand_orig = orig; cand_since = now;
      cand_conf = std::max(cand_conf, conf); cand_count = 1;
      return accepted;
    }
    if (text_similarity(key, cand_key) >= 0.85) {
      cand_count++;
      cand_conf = std::max(cand_conf, conf);
      if (count_letter_words(orig) >= count_letter_words(cand_orig)) cand_orig = orig;
      double elapsed = now - cand_since;
      double base_delay = std::max(60.0, std::min((double)stable_ms, 350.0));
      double need = (cand_conf >= 0.85f && cand_count >= 2) ? std::min(150.0, base_delay) : std::max(250.0, base_delay);
      if (elapsed >= need && key != last_stable_key) {
        if (should_speak(collapsed, now)) {
          last_stable_key = key;
          accepted.push_back(cand_orig);
        }
      }
      return accepted;
    }
    std::string disp;
    if (fast_accept_displaced(now, disp)) accepted.push_back(disp);
    cand_key = key; cand_orig = orig; cand_since = now; cand_conf = conf; cand_count = 1;
    std::string imm;
    if (accept_at_once(collapsed, orig, now, imm)) accepted.push_back(imm);
    return accepted;
  }
};

std::mutex g_mu;  /* guards everything below */
Settings g_set;
std::vector<Region> g_regions;
std::deque<LogEntry> g_log;
std::string g_title;        /* running game, "" on the home screen */
std::string g_profile = "default";
std::string g_profile_catalog_id; /* per-title bound ps5tiengviet catalog id */
bool g_editing = false;
unsigned g_regions_gen = 1;
unsigned g_qr_seq = 0;      /* bumped when phone/web asks to re-show QR on TV */
float g_det_ms = 0, g_rec_ms = 0;
volatile int g_quit = 0;
int g_server_fd = -1;

/* Active translated subtitle displayed on PS5 TV (polled via /api/tm/overlay.txt) */
struct ActiveSub {
  std::string vi;
  std::string src;
  std::string source;
  int reg_idx = 0;
  SubBox box;
  double shown_at = 0;
  double expires_at = 0;
} g_sub;

/* Async translation job queue so online AI never blocks 30 Hz OCR watch_thread */
struct PendingTrJob {
  int reg_idx = 0;
  std::string raw_acc;
  std::string fresh;
  float conf = 0.0f;
  SubBox box;
};
std::mutex g_job_mu;
std::condition_variable g_job_cv;
std::deque<PendingTrJob> g_jobs;

/* ------------------------------------------------------------- logging */

std::mutex g_log_mu;

}  // namespace

extern "C" void tm_log(const char* fmt, ...) {
  std::lock_guard<std::mutex> g(g_log_mu);
  const char* path = TM_ROOT "/engine.log";
  struct stat st;
  if (stat(path, &st) == 0 && st.st_size > 512 * 1024) rename(path, TM_ROOT "/engine.old.log");
  FILE* f = fopen(path, "a");
  if (!f) return;
  time_t t = time(nullptr);
  struct tm tmv;
  localtime_r(&t, &tmv);
  char msg[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
  fprintf(f, "[%02d:%02d:%02d] %s\n", tmv.tm_hour, tmv.tm_min, tmv.tm_sec, msg);
  fflush(f);
  fsync(fileno(f));
  fclose(f);
  klog_printf("[thuyetminh] %s\n", msg);
}

namespace {

/* ------------------------------------------------------- persistence */

std::string profile_path(const std::string& name) {
  return std::string(TM_ROOT "/profiles/") + name + ".ini";
}

void save_settings_locked() {
  mkdir(TM_ROOT, 0777);
  FILE* f = fopen(TM_ROOT "/config.ini", "w");
  if (!f) return;
  auto one_line = [](std::string s) {
    for (char& c : s) if (c == '\r' || c == '\n') c = ' ';
    return s;
  };
  fprintf(f, "# Thuyet Minh & Dich Game PS5 settings\n"
             "enabled=%d\ndebug=%d\nskip_speaker=%d\n"
             "tts_enabled=%d\nsub_enabled=%d\nsub_cover=%d\nsub_show_src=%d\n"
             "sub_size=%d\nsub_y=%d\nsub_bg=%d\nsub_color=%s\n"
             "voice=%s\nspeed=%.2f\nvolume=%d\nmin_conf=%.2f\nstable_ms=%d\nhz=%d\n"
             "tr_mode=%d\ntr_provider=%s\ntr_catalog_id=%s\n"
             "gemini_key=%s\ngemini_model=%s\n"
             "groq_key=%s\ngroq_model=%s\n"
             "custom_endpoint=%s\ncustom_key=%s\ncustom_model=%s\n"
             "extra_prompt=%s\n",
          g_set.enabled ? 1 : 0, g_set.debug ? 1 : 0, g_set.skip_speaker ? 1 : 0,
          g_set.tts_enabled ? 1 : 0, g_set.sub_enabled ? 1 : 0, g_set.sub_cover ? 1 : 0, g_set.sub_show_src ? 1 : 0,
          g_set.sub_size, g_set.sub_y, g_set.sub_bg, one_line(g_set.sub_color).c_str(),
          one_line(g_set.voice).c_str(), g_set.speed, g_set.volume, g_set.min_conf, g_set.stable_ms, g_set.hz,
          g_set.tr.mode, one_line(g_set.tr.provider).c_str(), one_line(g_set.tr.catalog_id).c_str(),
          one_line(g_set.tr.gemini_key).c_str(), one_line(g_set.tr.gemini_model).c_str(),
          one_line(g_set.tr.groq_key).c_str(), one_line(g_set.tr.groq_model).c_str(),
          one_line(g_set.tr.custom_endpoint).c_str(), one_line(g_set.tr.custom_key).c_str(),
          one_line(g_set.tr.custom_model).c_str(), one_line(g_set.tr.extra_prompt).c_str());
  fclose(f);
}

void load_settings_locked() {
  FILE* f = fopen(TM_ROOT "/config.ini", "r");
  if (!f) return;
  char line[2048];
  while (fgets(line, sizeof line, f)) {
    char* eq = strchr(line, '=');
    if (!eq || line[0] == '#') continue;
    *eq = 0;
    char* v = eq + 1;
    v[strcspn(v, "\r\n")] = 0;
    if (!strcmp(line, "enabled")) g_set.enabled = atoi(v) != 0;
    else if (!strcmp(line, "debug")) g_set.debug = atoi(v) != 0;
    else if (!strcmp(line, "skip_speaker")) g_set.skip_speaker = atoi(v) != 0;
    else if (!strcmp(line, "tts_enabled")) g_set.tts_enabled = atoi(v) != 0;
    else if (!strcmp(line, "sub_enabled")) g_set.sub_enabled = atoi(v) != 0;
    else if (!strcmp(line, "sub_cover")) g_set.sub_cover = atoi(v) != 0;
    else if (!strcmp(line, "sub_show_src")) g_set.sub_show_src = atoi(v) != 0;
    else if (!strcmp(line, "sub_size")) g_set.sub_size = std::max(18, std::min(atoi(v), 58));
    else if (!strcmp(line, "sub_y")) g_set.sub_y = std::max(100, std::min(atoi(v), 1040));
    else if (!strcmp(line, "sub_bg")) g_set.sub_bg = std::max(0, std::min(atoi(v), 100));
    else if (!strcmp(line, "sub_color") && v[0] == '#') g_set.sub_color = v;
    else if (!strcmp(line, "voice")) g_set.voice = v;
    else if (!strcmp(line, "speed")) g_set.speed = atof(v);
    else if (!strcmp(line, "volume")) g_set.volume = atoi(v);
    else if (!strcmp(line, "min_conf")) g_set.min_conf = atof(v);
    else if (!strcmp(line, "stable_ms")) g_set.stable_ms = atoi(v);
    else if (!strcmp(line, "hz")) g_set.hz = atoi(v);
    else if (!strcmp(line, "tr_mode")) g_set.tr.mode = std::max(0, std::min(atoi(v), 2));
    else if (!strcmp(line, "tr_provider") && v[0]) g_set.tr.provider = v;
    else if (!strcmp(line, "tr_catalog_id")) g_set.tr.catalog_id = v;
    else if (!strcmp(line, "gemini_key")) g_set.tr.gemini_key = v;
    else if (!strcmp(line, "gemini_model") && v[0]) g_set.tr.gemini_model = v;
    else if (!strcmp(line, "groq_key")) g_set.tr.groq_key = v;
    else if (!strcmp(line, "groq_model") && v[0]) g_set.tr.groq_model = v;
    else if (!strcmp(line, "custom_endpoint")) g_set.tr.custom_endpoint = v;
    else if (!strcmp(line, "custom_key")) g_set.tr.custom_key = v;
    else if (!strcmp(line, "custom_model") && v[0]) g_set.tr.custom_model = v;
    else if (!strcmp(line, "extra_prompt")) g_set.tr.extra_prompt = v;
  }
  fclose(f);
}

void clamp_region(Region& r) {
  r.w = std::max(24, std::min(r.w, TM_W));
  r.h = std::max(24, std::min(r.h, TM_H));
  r.x = std::max(0, std::min(r.x, TM_W - r.w));
  r.y = std::max(0, std::min(r.y, TM_H - r.h));
  if (r.name.empty()) r.name = "Vùng";
  if (r.name.size() > 60) r.name.resize(60);
}

void save_regions_locked() {
  mkdir(TM_ROOT, 0777);
  mkdir(TM_ROOT "/profiles", 0777);
  FILE* f = fopen(profile_path(g_profile).c_str(), "w");
  if (!f) return;
  fprintf(f, "# Thuyet Minh PS5 regions for %s\n", g_profile.c_str());
  if (!g_profile_catalog_id.empty())
    fprintf(f, "catalog_id=%s\n", clean_field(g_profile_catalog_id).c_str());
  for (const Region& r : g_regions)
    fprintf(f, "region=%d|%d|%d|%d|%d|%s\n", r.on ? 1 : 0, r.x, r.y, r.w, r.h,
            clean_field(r.name).c_str());
  fclose(f);
}

bool load_regions_locked(const std::string& name) {
  FILE* f = fopen(profile_path(name).c_str(), "r");
  if (!f) return false;
  std::vector<Region> out;
  std::string bound_cat;
  char line[512];
  while (fgets(line, sizeof line, f)) {
    line[strcspn(line, "\r\n")] = 0;
    if (!strncmp(line, "catalog_id=", 11)) {
      bound_cat = line + 11;
      continue;
    }
    if (strncmp(line, "region=", 7)) continue;
    Region r;
    int on = 1;
    char nm[256] = {0};
    if (sscanf(line + 7, "%d|%d|%d|%d|%d|%255[^\n]", &on, &r.x, &r.y, &r.w, &r.h, nm) >= 5) {
      r.on = on != 0;
      if (nm[0]) r.name = nm;
      clamp_region(r);
      if ((int)out.size() < kMaxRegions) out.push_back(r);
    }
  }
  fclose(f);
  if (out.empty()) return false;
  g_regions = out;
  g_profile_catalog_id = bound_cat;
  g_regions_gen++;
  return true;
}

/* Switch to the profile of `title` ("" = home screen -> default). */
void use_profile_locked(const std::string& title) {
  std::string want = title.empty() ? "default" : title;
  bool changed = (want != g_profile || g_regions.empty());
  if (changed) {
    g_profile = want;
    g_profile_catalog_id.clear();
    if (!load_regions_locked(want)) {
      /* Auto-load preset regions from ps5tiengviet catalog if TITLE_ID matches! */
      std::string matched_id = tm_tr_match_title_id(title);
      std::vector<TmPresetRegion> presets;
      if (!matched_id.empty() && tm_tr_get_preset_regions(matched_id, &presets)) {
        g_regions.clear();
        for (const auto& pr : presets) {
          Region r;
          r.name = pr.name; r.x = pr.x; r.y = pr.y; r.w = pr.w; r.h = pr.h; r.on = true;
          clamp_region(r);
          g_regions.push_back(r);
        }
        g_profile_catalog_id = matched_id;
      } else {
        if (want != "default") load_regions_locked("default");
        if (g_regions.empty()) g_regions.push_back(Region());
      }
      g_regions_gen++;
    }
    tm_log("profile %s (cat='%s'): %zu vùng", g_profile.c_str(), g_profile_catalog_id.c_str(), g_regions.size());
  }
  std::string forced = !g_set.tr.catalog_id.empty() && g_set.tr.catalog_id != "auto"
                           ? g_set.tr.catalog_id
                           : g_profile_catalog_id;
  tm_tr_set_active_game(title, forced);
}

/* ------------------------------------------------------- game detection */

std::string find_game_title() {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
  size_t size = 0;
  if (sysctl(mib, 4, nullptr, &size, nullptr, 0) != 0 || !size) return "";
  size += size / 4;
  std::vector<char> buf(size);
  if (sysctl(mib, 4, buf.data(), &size, nullptr, 0) != 0) return "";
  std::string fallback_id;
  for (char* p = buf.data(); p < buf.data() + size;) {
    struct kinfo_proc* ki = (struct kinfo_proc*)p;
    if (ki->ki_structsize <= 0) break;
    p += ki->ki_structsize;
    if (ki->ki_pid <= 1) continue;
    tm_app_info_t info;
    memset(&info, 0, sizeof info);
    if (sceKernelGetAppInfo(ki->ki_pid, &info) != 0) continue;
    char id[16] = {0};
    snprintf(id, sizeof id, "%.9s", info.title_id);
    if (!strncmp(id, "NPXS", 4) || !strncmp(id, "FAKE", 4) || strlen(id) != 9) continue;
    bool ok = true;
    for (int i = 0; i < 4; i++) ok = ok && id[i] >= 'A' && id[i] <= 'Z';
    for (int i = 4; i < 9; i++) ok = ok && id[i] >= '0' && id[i] <= '9';
    if (!ok) continue;
    if (strstr(ki->ki_comm, "eboot.bin")) return id;
    if (fallback_id.empty()) fallback_id = id;
  }
  return fallback_id;
}

/* ------------------------------------------------------- the watch loop */

/* PSTranslate LivePipeline.RegionSignature + SamePicture adapted for PS5
 * HDR/SDR sRGB luma: stride 2x2 sample; compares bright-text pixels (> 130)
 * with max(2, N/2000) tolerance -> 0 ms pre-OCR delay on subtitle change,
 * 0% wasted OCR while static over moving dark 3D backgrounds! */
void take_region_sig(const uint8_t* luma, const Region& r, std::vector<uint8_t>& out, int* range_out) {
  int sw = (r.w + 1) / 2, sh = (r.h + 1) / 2;
  out.resize((size_t)sw * sh);
  int mn = 255, mx = 0;
  for (int j = 0; j < sh; j++) {
    const uint8_t* row = luma + (size_t)(r.y + j * 2) * TM_PITCH + r.x;
    uint8_t* dst = &out[(size_t)j * sw];
    for (int i = 0; i < sw; i++) {
      uint8_t v = row[i * 2];
      dst[i] = v;
      if (v < mn) mn = v;
      if (v > mx) mx = v;
    }
  }
  *range_out = mx - mn;
}

bool same_picture(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
  if (a.size() != b.size() || a.empty()) return false;
  int diff = 0;
  int lim = std::max(4, (int)(a.size() / 1200));
  for (size_t i = 0; i < a.size(); i++) {
    if ((a[i] > 195) != (b[i] > 195) && ++diff > lim) return false;
  }
  return true;
}

void add_log_locked(int region, const std::string& text, const std::string& src_text,
                    const std::string& engine, float conf) {
  g_log.push_front(LogEntry{now_ms(), region, text, src_text, engine, conf});
  while ((int)g_log.size() > kLogMax) g_log.pop_back();
}

void set_tv_subtitle_locked(int reg_idx, const std::string& vi, const std::string& src,
                            const std::string& source, SubBox box = SubBox{}) {
  double now = now_ms();
  double hold = std::max(4500.0, std::min(12000.0, 2200.0 + (double)vi.size() * 75.0));
  g_sub.vi = vi;
  g_sub.src = src;
  g_sub.source = source;
  g_sub.reg_idx = reg_idx;
  g_sub.box = box;
  g_sub.shown_at = now;
  g_sub.expires_at = now + hold;
}

void* translate_worker_thread(void*) {
  while (!g_quit) {
    PendingTrJob job;
    {
      std::unique_lock<std::mutex> lk(g_job_mu);
      g_job_cv.wait_for(lk, std::chrono::milliseconds(400), [] { return !g_jobs.empty() || g_quit; });
      if (g_quit) break;
      if (g_jobs.empty()) continue;
      /* Keep at most 2 newest lines queued so rapid cutscene dialogue never lags behind */
      while (g_jobs.size() > 2) g_jobs.pop_front();
      job = std::move(g_jobs.front());
      g_jobs.pop_front();
    }

    Settings set;
    {
      std::lock_guard<std::mutex> g(g_mu);
      set = g_set;
    }

    TmTrResult res;
    tm_tr_translate(job.fresh, set.tr, true, &res);
    std::string final_vi = res.text.empty() ? job.fresh : res.text;
    std::string eng_tag = res.source.empty() ? "orig" : res.source;

    /* If the game screen had no speaker label (e.g. speaker names OFF in God of War),
     * strip leading "ATREUS: " from offline .vhbin Vietnamese lines so TV & TTS stay clean! */
    if (!final_vi.empty() && strip_speaker_prefix(job.raw_acc) == job.raw_acc) {
      std::string stripped_vi = strip_speaker_prefix(final_vi);
      if (!stripped_vi.empty() && stripped_vi != final_vi) final_vi = stripped_vi;
    }

    {
      std::lock_guard<std::mutex> g(g_mu);
      add_log_locked(job.reg_idx, final_vi,
                     (res.translated && job.fresh != final_vi) ? job.fresh : "",
                     eng_tag, job.conf);
      /* Only render TV subtitle overlay when text was actually translated (never duplicate already-Vietnamese game text) */
      if (set.sub_enabled && set.tr.mode != TM_TR_OFF && res.translated && !final_vi.empty()) {
        set_tv_subtitle_locked(job.reg_idx, final_vi, job.fresh, eng_tag, job.box);
      } else if (set.tr.mode == TM_TR_OFF) {
        g_sub.expires_at = 0;
      }
    }

    tm_log("dịch [%s|%.1fms] %.2f: %s => %s",
           eng_tag.c_str(), res.elapsed_ms, job.conf, job.fresh.c_str(), final_vi.c_str());

    if (set.tts_enabled && tm_tts_ready() && !final_vi.empty()) {
      std::string tts_vi = set.skip_speaker ? strip_speaker_prefix(final_vi) : final_vi;
      if (tts_vi.empty()) tts_vi = final_vi;
      tm_tts_say(tts_vi.c_str(), set.voice.c_str(), (float)set.speed, set.volume, 0);
    }
  }
  return nullptr;
}

/* OCR a gray crop and join the confident lines + return tight pixel bounding box. */
std::string ocr_text(const uint8_t* pix, int w, int h, int pitch, double min_conf, float* conf_out,
                     SubBox* box_out = nullptr) {
  static tm_ocr_line_t lines[32];
  tm_ocr_timing_t t{};
  int n = tm_ocr_run(pix, w, h, pitch, lines, 32, &t);
  std::string text;
  double cs = 0;
  int cn = 0;
  int bx0 = w, by0 = h, bx1 = 0, by1 = 0;
  for (int i = 0; i < n; i++) {
    if (lines[i].conf < min_conf || !lines[i].text[0]) continue;
    if (!text.empty()) text += ' ';
    text += lines[i].text;
    cs += lines[i].conf;
    cn++;
    bx0 = std::min(bx0, std::max(0, lines[i].x0));
    by0 = std::min(by0, std::max(0, lines[i].y0));
    bx1 = std::max(bx1, std::min(w, lines[i].x1));
    by1 = std::max(by1, std::min(h, lines[i].y1));
  }
  {
    std::lock_guard<std::mutex> g(g_mu);
    if (n >= 0) { g_det_ms = t.det_ms; g_rec_ms = t.rec_ms; }
  }
  if (conf_out) *conf_out = cn ? (float)(cs / cn) : 0.0f;
  if (box_out) {
    if (cn > 0 && bx1 > bx0 && by1 > by0) {
      *box_out = SubBox{bx0, by0, bx1 - bx0, by1 - by0};
    } else {
      *box_out = SubBox{0, 0, 0, 0};
    }
  }
  return text;
}

void* watch_thread(void*) {
  std::vector<Runtime> rt;
  std::vector<std::vector<uint8_t>> crops;
  unsigned gen = 0;
  double next_title = 0;
  while (!g_quit) {
    double t0 = now_ms();

    if (t0 >= next_title) {
      next_title = t0 + 2000;
      std::string title = find_game_title();
      std::lock_guard<std::mutex> g(g_mu);
      if (title != g_title) {
        tm_log("game: '%s' -> '%s'", g_title.c_str(), title.c_str());
        g_title = title;
        /* Auto-switch to the newly launched PS5 game's own VietHoa pack if TitleID matches! */
        if (!title.empty()) {
          std::string matched = tm_tr_match_title_id(title);
          if (!matched.empty() && g_set.tr.catalog_id != "auto" && g_set.tr.catalog_id != matched) {
            g_set.tr.catalog_id = "auto";
          }
        }
      }
      use_profile_locked(g_title);
    }

    std::vector<Region> regs;
    Settings set;
    {
      std::lock_guard<std::mutex> g(g_mu);
      regs = g_regions;
      set = g_set;
      if (gen != g_regions_gen) {
        gen = g_regions_gen;
        rt.assign(regs.size(), Runtime());
      }
    }
    bool any = false;
    int y0 = TM_H, y1 = 0;
    for (const Region& r : regs)
      if (r.on) { any = true; y0 = std::min(y0, r.y); y1 = std::max(y1, r.y + r.h); }
    if (!set.enabled || !any || !tm_ocr_ready()) {
      usleep(200000);
      continue;
    }

    /* grab + PSTranslate SamePicture check under capture lock */
    std::vector<int> todo_ocr;
    std::vector<int> todo_reuse;
    crops.resize(regs.size());
    tm_cap_lock();
    if (tm_cap_grab_rows(y0, y1) != 0) {
      tm_cap_unlock();
      usleep(500000);
      continue;
    }
    const uint8_t* luma = tm_cap_luma();
    std::vector<uint8_t> cur_sig;
    for (size_t i = 0; i < regs.size(); i++) {
      if (!regs[i].on) continue;
      Runtime& R = rt[i];
      int luma_range = 0;
      take_region_sig(luma, regs[i], cur_sig, &luma_range);
      /* While TTS is actively synthesizing on ORT, throttle OCR checks to 4 Hz
       * so TTS keeps ~95% CPU and runs 2.5x faster during live 3D gameplay! */
      bool tts_busy = tm_tts_synthesizing() != 0;
      bool throttled = tts_busy && R.have_ocr && (t0 - R.last_ocr_at) < 250.0;
      if (throttled || (R.have_ocr && (t0 - R.last_ocr_at) < 1000.0 && same_picture(R.last_sig, cur_sig))) {
        /* Exact PSTranslate cache hit: reuse cached OCR result (0 ms CPU!) so
         * SubtitleStabilityTracker still advances its stability clock. */
        todo_reuse.push_back((int)i);
      } else {
        R.last_sig = cur_sig;
        R.have_ocr = true;
        R.last_ocr_at = t0;
        if (luma_range < 24) {
          crops[i].clear();  /* completely flat region: skip OCR (0 ms!) */
        } else {
          crops[i].resize((size_t)regs[i].w * regs[i].h);
          for (int y = 0; y < regs[i].h; y++)
            memcpy(&crops[i][(size_t)y * regs[i].w],
                   luma + (size_t)(regs[i].y + y) * TM_PITCH + regs[i].x, (size_t)regs[i].w);
        }
        todo_ocr.push_back((int)i);
      }
    }
    tm_cap_unlock();

    auto feed_region = [&](int i, const std::string& raw_text, float conf, bool ran_ocr) {
      Runtime& R = rt[i];
      double now = now_ms();
      std::string text = raw_text;
      /* LineHygiene.LooksHalfDrawn (up to 5 fade frames) */
      if (!text.empty() && looks_half_drawn(text)) {
        R.half_drawn_count++;
        if (R.half_drawn_count <= 5) return;
        text = without_stray(text);
      } else {
        R.half_drawn_count = 0;
      }
      /* LineHygiene.LooksLikeSign: only skip Vietnamese ALL-CAPS 1-3 word HUD labels when translation is OFF;
       * when translation is ON, short English menu/HUD items like "NEW STORY", "CONTINUE" SHOULD be translated! */
      if (!text.empty() && set.tr.mode == TM_TR_OFF && looks_like_sign(text)) text.clear();

      std::vector<PendingTrJob> new_jobs;
      std::vector<std::string> direct_vi_tts;
      {
        std::lock_guard<std::mutex> g(g_mu);
        if (gen != g_regions_gen || i >= (int)g_regions.size()) return;
        Region& r = g_regions[i];
        if (ran_ocr) {
          r.text = raw_text;
          r.conf = conf;
          r.at = now;
        }
        /* Clear expired TV subtitle promptly once screen region has been blank for >= 1.8s */
        if (raw_text.empty() && !g_sub.vi.empty() && g_sub.reg_idx == i &&
            (now - g_sub.shown_at) >= 1800.0) {
          g_sub.expires_at = std::min(g_sub.expires_at, now + 350.0);
        }
        if (!text.empty()) R.rolling.touch(text, now);
        auto accepted = R.process_observation(text, conf, now, set.stable_ms);
        for (const std::string& acc : accepted) {
          std::string cleaned = set.skip_speaker ? strip_speaker_prefix(acc) : acc;
          std::string fresh = R.rolling.extract_new(cleaned, now);
          if (fresh.empty()) continue;
          /* Filter 1-2 char non-word noise, while allowing valid short menu words ("Continue", "Options") */
          if (count_letter_words(fresh) == 0 || (fresh.size() < 3 && !ends_sentence(fresh))) continue;
          if (set.tr.mode != TM_TR_OFF && tm_tr_is_fragment_of_recent(fresh)) continue;
          std::string norm = fuzzy_norm(fresh);
          if (!norm.empty() && !R.last_spoken_norm.empty() &&
              (now - R.last_spoken_at) < 10000.0 &&
              (norm == R.last_spoken_norm || is_fuzzy_match(fresh, R.last_spoken_norm))) {
            continue;
          }
          R.last_spoken_norm = norm;
          R.last_spoken_at = now;
          if (set.tr.mode == TM_TR_OFF) {
            /* Zero-queue 0.00ms fast-path for Vietnamese-ready games! */
            g_sub.expires_at = 0;
            add_log_locked(i, fresh, "", "vi_ready", conf);
            direct_vi_tts.push_back(fresh);
          } else {
            SubBox sb = R.last_box;
            if (sb.w <= 0 || sb.h <= 0) sb = SubBox{r.x, r.y, r.w, r.h};
            new_jobs.push_back(PendingTrJob{i, acc, fresh, conf, sb});
          }
        }
      }
      for (const std::string& vi_line : direct_vi_tts) {
        tm_log("thuyết minh [vi_ready|0.0ms] %.2f: %s", conf, vi_line.c_str());
        if (set.tts_enabled && tm_tts_ready()) {
          tm_tts_say(vi_line.c_str(), set.voice.c_str(), (float)set.speed, set.volume, 0);
        }
      }
      if (!new_jobs.empty()) {
        {
          std::lock_guard<std::mutex> lk(g_job_mu);
          for (auto& jb : new_jobs) g_jobs.push_back(std::move(jb));
        }
        g_job_cv.notify_one();
      }
    };

    for (int i : todo_ocr) {
      Runtime& R = rt[i];
      float conf = 0;
      std::string text;
      SubBox cbox;
      if (!crops[i].empty())
        text = ocr_text(crops[i].data(), regs[i].w, regs[i].h, regs[i].w, set.min_conf, &conf, &cbox);
      R.last_ocr_text = text;
      R.last_ocr_conf = conf;
      if (cbox.w > 0 && cbox.h > 0) {
        R.last_box = SubBox{regs[i].x + cbox.x, regs[i].y + cbox.y, cbox.w, cbox.h};
      }
      feed_region(i, text, conf, true);
    }
    for (int i : todo_reuse) {
      Runtime& R = rt[i];
      if (!R.cand_key.empty()) feed_region(i, R.last_ocr_text, R.last_ocr_conf, false);
    }

    int hz = std::max(2, std::min(set.hz, 30));
    double spent = now_ms() - t0, period = 1000.0 / hz;
    if (spent < period) usleep((useconds_t)((period - spent) * 1000));
  }
  return nullptr;
}

/* ------------------------------------------------------------- HTTP */

int send_all(int fd, const void* data, size_t len) {
  const char* p = (const char*)data;
  while (len) {
    ssize_t n = send(fd, p, len, 0);
    if (n <= 0) return -1;
    p += n;
    len -= (size_t)n;
  }
  return 0;
}

const char* kCors =
    "Access-Control-Allow-Origin: *\r\n"
    "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
    "Access-Control-Allow-Headers: Content-Type\r\n";

void reply(int fd, int code, const char* ctype, const std::string& body) {
  char hdr[512];
  const char* reason = code == 200 ? "OK" : code == 204 ? "No Content" : code == 404 ? "Not Found"
                       : code == 503 ? "Service Unavailable" : "Error";
  int n = snprintf(hdr, sizeof hdr,
                   "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                   "Cache-Control: no-store\r\n%sConnection: close\r\n\r\n",
                   code, reason, ctype, body.size(), kCors);
  send_all(fd, hdr, (size_t)n);
  if (!body.empty()) send_all(fd, body.data(), body.size());
}

void reply_json(int fd, const std::string& body) { reply(fd, 200, "application/json; charset=utf-8", body); }

int qparam(const std::string& q, const char* key, int def) {
  size_t kl = strlen(key);
  size_t p = 0;
  while (p < q.size()) {
    size_t e = q.find('&', p);
    if (e == std::string::npos) e = q.size();
    if (q.compare(p, kl, key) == 0 && p + kl < q.size() && q[p + kl] == '=')
      return atoi(q.c_str() + p + kl + 1);
    p = e + 1;
  }
  return def;
}

struct Crop { int x, y, w, h, s; };

Crop parse_crop(const std::string& q, int def_s) {
  Crop c{qparam(q, "x", 0), qparam(q, "y", 0), qparam(q, "w", TM_W), qparam(q, "h", TM_H),
         qparam(q, "s", def_s)};
  c.s = std::max(1, std::min(c.s, 8));
  c.x = std::max(0, std::min(c.x, TM_W - 1));
  c.y = std::max(0, std::min(c.y, TM_H - 1));
  if (c.w < 1 || c.x + c.w > TM_W) c.w = TM_W - c.x;
  if (c.h < 1 || c.y + c.h > TM_H) c.h = TM_H - c.y;
  return c;
}

/* grab + downscale a crop into `out` (ow*oh) */
int grab_crop(const Crop& c, std::vector<uint8_t>& out, int* ow, int* oh) {
  *ow = std::max(1, c.w / c.s);
  *oh = std::max(1, c.h / c.s);
  out.resize((size_t)*ow * *oh);
  tm_cap_lock();
  int rc = tm_cap_grab_rows(c.y, c.y + c.h);
  if (rc == 0) {
    const uint8_t* l = tm_cap_luma();
    for (int y = 0; y < *oh; y++) {
      const uint8_t* src = l + (size_t)(c.y + y * c.s) * TM_PITCH + c.x;
      uint8_t* dst = &out[(size_t)y * *ow];
      if (c.s == 1) memcpy(dst, src, (size_t)*ow);
      else for (int x = 0; x < *ow; x++) dst[x] = src[x * c.s];
    }
  }
  tm_cap_unlock();
  return rc;
}

void jpg_write(void* ctx, void* data, int size) {
  std::string* s = (std::string*)ctx;
  s->append((const char*)data, (size_t)size);
}

std::mutex g_jpg_mu;
std::string g_jpg_cache;
std::string g_jpg_key;
double g_jpg_at = 0;

void serve_frame(int fd, const std::string& q) {
  Crop c = parse_crop(q, 1);
  int quality = std::max(20, std::min(qparam(q, "q", 86), 95));
  int ow = std::max(1, c.w / c.s), oh = std::max(1, c.h / c.s);
  char kbuf[64];
  snprintf(kbuf, sizeof kbuf, "%d:%d:%d:%d:%d:%d", c.x, c.y, c.w, c.h, c.s, quality);
  std::string key(kbuf);
  double now = now_ms();
  double ttl = tm_tts_synthesizing() ? 450.0 : 120.0;
  {
    std::lock_guard<std::mutex> g(g_jpg_mu);
    if (!g_jpg_cache.empty() && g_jpg_key == key && (now - g_jpg_at) < ttl) {
      reply(fd, 200, "image/jpeg", g_jpg_cache);
      return;
    }
  }
  std::vector<uint8_t> rgb((size_t)ow * oh * 3);
  tm_cap_lock();
  int rc = tm_cap_grab_rgb(c.x, c.y, c.w, c.h, c.s, rgb.data());
  tm_cap_unlock();
  if (rc) {
    reply(fd, 503, "text/plain; charset=utf-8", tm_cap_status());
    return;
  }
  std::string jpg;
  stbi_write_jpg_to_func(jpg_write, &jpg, ow, oh, 3, rgb.data(), quality);
  {
    std::lock_guard<std::mutex> g(g_jpg_mu);
    g_jpg_cache = jpg;
    g_jpg_key = key;
    g_jpg_at = now_ms();
  }
  reply(fd, 200, "image/jpeg", jpg);
}

void serve_mjpeg(int fd, const std::string& q) {
  Crop c = parse_crop(q, 2);
  int fps = std::max(1, std::min(qparam(q, "fps", 12), 30));
  int quality = std::max(20, std::min(qparam(q, "q", 70), 95));
  char hdr[512];
  int n = snprintf(hdr, sizeof hdr,
                   "HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=tmframe\r\n"
                   "Cache-Control: no-store\r\n%sConnection: close\r\n\r\n", kCors);
  if (send_all(fd, hdr, (size_t)n)) return;
  std::vector<uint8_t> pix;
  std::string jpg;
  double period = 1000.0 / fps;
  while (!g_quit) {
    double t0 = now_ms();
    int ow, oh;
    if (grab_crop(c, pix, &ow, &oh)) {
      usleep(500000);
      continue;
    }
    jpg.clear();
    stbi_write_jpg_to_func(jpg_write, &jpg, ow, oh, 1, pix.data(), quality);
    n = snprintf(hdr, sizeof hdr,
                 "--tmframe\r\nContent-Type: image/jpeg\r\nContent-Length: %zu\r\n\r\n", jpg.size());
    if (send_all(fd, hdr, (size_t)n) || send_all(fd, jpg.data(), jpg.size()) ||
        send_all(fd, "\r\n", 2))
      break;
    double spent = now_ms() - t0;
    if (spent < period) usleep((useconds_t)((period - spent) * 1000));
  }
}

std::string state_json() {
  TmTrStats trs = tm_tr_stats();
  std::lock_guard<std::mutex> g(g_mu);
  char b[640];
  std::string o = "{\"ok\":true,\"version\":\"" TM_VERSION "\"";
  snprintf(b, sizeof b, ",\"hw\":\"%s\",\"vi_game_mode\":%s,\"enabled\":%s,\"debug_frames\":%s,\"editing\":%s",
           g_is_pro ? "PS5 Pro" : "PS5 Fat/Slim",
           g_set.tr.mode == TM_TR_OFF ? "true" : "false",
           g_set.enabled ? "true" : "false", g_set.debug ? "true" : "false",
           g_editing ? "true" : "false");
  o += b;
  o += ",\"title\":\"" + json_esc(g_title) + "\",\"profile\":\"" + json_esc(g_profile) + "\"";
  o += ",\"capture\":{\"ok\":" + std::string(tm_cap_ok() ? "true" : "false") +
       ",\"status\":\"" + json_esc(tm_cap_status()) + "\"}";
  snprintf(b, sizeof b, ",\"det_ms\":%.1f,\"rec_ms\":%.1f}", g_det_ms, g_rec_ms);
  o += ",\"ocr\":{\"ready\":" + std::string(tm_ocr_ready() ? "true" : "false") +
       ",\"status\":\"" + json_esc(tm_ocr_status()) + "\"" + b;
  o += ",\"tts\":{\"ready\":" + std::string(tm_tts_ready() ? "true" : "false") +
       ",\"status\":\"" + json_esc(tm_tts_status()) + "\"}";
  snprintf(b, sizeof b,
           ",\"settings\":{\"voice\":\"%s\",\"speed\":%.2f,\"volume\":%d,\"min_conf\":%.2f,"
           "\"stable_ms\":%d,\"hz\":%d,\"skip_speaker\":%s,\"tts_enabled\":%s,"
           "\"sub_enabled\":%s,\"sub_cover\":%s,\"sub_show_src\":%s,"
           "\"sub_size\":%d,\"sub_y\":%d,\"sub_bg\":%d,\"sub_color\":\"%s\"}",
           json_esc(g_set.voice).c_str(), g_set.speed, g_set.volume, g_set.min_conf,
           g_set.stable_ms, g_set.hz, g_set.skip_speaker ? "true" : "false",
           g_set.tts_enabled ? "true" : "false", g_set.sub_enabled ? "true" : "false",
           g_set.sub_cover ? "true" : "false", g_set.sub_show_src ? "true" : "false",
           g_set.sub_size, g_set.sub_y, g_set.sub_bg, json_esc(g_set.sub_color).c_str());
  o += b;
  snprintf(b, sizeof b,
           ",\"translate\":{\"http_ready\":%s,\"mode\":%d,\"provider\":\"%s\",\"catalog_id\":\"%s\","
           "\"active_id\":\"%s\",\"active_name\":\"%s\",\"active_genre\":\"%s\","
           "\"catalog_games\":%d,\"viethoa_lines\":%d,\"unique_keys\":%d,\"cache_lines\":%d,\"common_ui\":%d,"
           "\"hits_viethoa\":%d,\"hits_cache\":%d,\"hits_online\":%d,\"errors_online\":%d,"
           "\"last_pos\":%d,\"last_ms\":%.2f,\"last_engine\":\"%s\",\"last_match\":\"%s\",",
           trs.http_ready ? "true" : "false", g_set.tr.mode, json_esc(g_set.tr.provider).c_str(),
           json_esc(g_set.tr.catalog_id).c_str(), json_esc(trs.active_id).c_str(),
           json_esc(trs.active_name).c_str(), json_esc(trs.active_genre).c_str(),
           trs.catalog_games, trs.active_viethoa_lines, trs.active_unique_keys,
           trs.active_cache_lines, trs.common_ui_lines,
           trs.hits_viethoa, trs.hits_cache, trs.hits_online, trs.errors_online,
           trs.last_script_pos, trs.last_ms, json_esc(trs.last_engine).c_str(),
           json_esc(trs.last_match_kind).c_str());
  o += b;
  o += "\"last_error\":\"" + json_esc(trs.last_error) + "\","
       "\"gemini_model\":\"" + json_esc(g_set.tr.gemini_model) + "\","
       "\"has_gemini_key\":" + (!g_set.tr.gemini_key.empty() ? "true" : "false") + ","
       "\"gemini_masked\":\"" + json_esc(tm_tr_mask_key(g_set.tr.gemini_key)) + "\","
       "\"groq_model\":\"" + json_esc(g_set.tr.groq_model) + "\","
       "\"has_groq_key\":" + (!g_set.tr.groq_key.empty() ? "true" : "false") + ","
       "\"groq_masked\":\"" + json_esc(tm_tr_mask_key(g_set.tr.groq_key)) + "\","
       "\"custom_endpoint\":\"" + json_esc(g_set.tr.custom_endpoint) + "\","
       "\"custom_model\":\"" + json_esc(g_set.tr.custom_model) + "\","
       "\"has_custom_key\":" + (!g_set.tr.custom_key.empty() ? "true" : "false") + ","
       "\"custom_masked\":\"" + json_esc(tm_tr_mask_key(g_set.tr.custom_key)) + "\","
       "\"extra_prompt\":\"" + json_esc(g_set.tr.extra_prompt) + "\"}";
  o += ",\"voices\":[";
  for (int i = 0; i < tm_tts_voice_count(); i++) {
    if (i) o += ',';
    o += "{\"id\":\"" + json_esc(tm_tts_voice_id(i)) + "\",\"name\":\"" +
         json_esc(tm_tts_voice_name(i)) + "\",\"gender\":\"" +
         json_esc(tm_tts_voice_gender(i)) + "\",\"desc\":\"" +
         json_esc(tm_tts_voice_desc(i)) + "\"}";
  }
  o += "],\"regions\":[";
  double now = now_ms();
  for (size_t i = 0; i < g_regions.size(); i++) {
    const Region& r = g_regions[i];
    if (i) o += ',';
    snprintf(b, sizeof b, "{\"id\":%zu,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"on\":%s,\"conf\":%.3f,\"age_ms\":%d,",
             i, r.x, r.y, r.w, r.h, r.on ? "true" : "false", r.conf,
             r.at ? (int)(now - r.at) : -1);
    o += b;
    o += "\"name\":\"" + json_esc(r.name) + "\",\"text\":\"" + json_esc(r.text) + "\"}";
  }
  o += "],\"log\":[";
  for (size_t i = 0; i < g_log.size(); i++) {
    const LogEntry& e = g_log[i];
    if (i) o += ',';
    snprintf(b, sizeof b, "{\"ago_ms\":%d,\"region\":%d,\"conf\":%.3f,", (int)(now - e.at),
             e.region, e.conf);
    o += b;
    o += "\"engine\":\"" + json_esc(e.engine) + "\",\"src\":\"" + json_esc(e.src_text) +
         "\",\"text\":\"" + json_esc(e.text) + "\"}";
  }
  o += "]}";
  return o;
}

std::string overlay_txt() {
  std::lock_guard<std::mutex> g(g_mu);
  double now = now_ms();
  std::string o = "v1\n";
  char b[320];
  snprintf(b, sizeof b, "enabled=%d\ndebug=%d\nediting=%d\ntitle=%s\nqr_seq=%u\ntr_meta=%d|%s|%d\n",
           g_set.enabled ? 1 : 0, g_set.debug ? 1 : 0, g_editing ? 1 : 0,
           g_title.c_str(), g_qr_seq,
           g_set.tr.mode, clean_field(g_set.tr.provider).c_str(), g_set.tts_enabled ? 1 : 0);
  o += b;
  snprintf(b, sizeof b, "sub_cfg=%d|%d|%d|%d|%d|%s|%d\n",
           g_set.sub_enabled ? 1 : 0, g_set.sub_cover ? 1 : 0, g_set.sub_size,
           g_set.sub_y, g_set.sub_bg, clean_field(g_set.sub_color).c_str(),
           g_set.sub_show_src ? 1 : 0);
  o += b;
  bool sub_active = g_set.enabled && g_set.sub_enabled && !g_sub.vi.empty() && now < g_sub.expires_at;
  int rx = 268, ry = g_set.sub_y, rw = 1382, rh = 44;
  if (g_sub.box.w > 0 && g_sub.box.h > 0) {
    rx = g_sub.box.x; ry = g_sub.box.y; rw = g_sub.box.w; rh = g_sub.box.h;
  } else if (g_sub.reg_idx >= 0 && g_sub.reg_idx < (int)g_regions.size()) {
    const Region& sr = g_regions[g_sub.reg_idx];
    rx = sr.x; ry = sr.y + sr.h / 2 - 20; rw = sr.w; rh = 40;
  }
  snprintf(b, sizeof b, "sub_box=%d|%d|%d|%d\n", rx, ry, rw, rh);
  o += b;
  o += std::string("sub_text=") + (sub_active ? "1|" : "0|") +
       clean_field(g_sub.source) + "|" +
       clean_field(sub_active ? g_sub.vi : "") + "|" +
       clean_field(sub_active ? g_sub.src : "") + "\n";
  for (size_t i = 0; i < g_regions.size(); i++) {
    const Region& r = g_regions[i];
    snprintf(b, sizeof b, "region=%zu|%d|%d|%d|%d|%d|", i, r.on ? 1 : 0, r.x, r.y, r.w, r.h);
    o += b;
    o += clean_field(r.name) + "|" + clean_field(r.text) + "\n";
  }
  return o;
}

void handle(int fd) {
  std::string req;
  char buf[8192];
  size_t hdr_end = std::string::npos;
  while (hdr_end == std::string::npos && req.size() < 65536) {
    ssize_t n = recv(fd, buf, sizeof buf, 0);
    if (n <= 0) return;
    req.append(buf, (size_t)n);
    hdr_end = req.find("\r\n\r\n");
  }
  if (hdr_end == std::string::npos) return;
  size_t clen = 0;
  {
    std::string head = req.substr(0, hdr_end);
    for (char& c : head) c = (char)tolower((unsigned char)c);
    size_t p = head.find("content-length:");
    if (p != std::string::npos) clen = (size_t)atol(head.c_str() + p + 15);
  }
  clen = std::min(clen, (size_t)8 * 1024 * 1024);
  std::string body = req.substr(hdr_end + 4);
  while (body.size() < clen) {
    ssize_t n = recv(fd, buf, sizeof buf, 0);
    if (n <= 0) break;
    body.append(buf, (size_t)n);
  }

  size_t sp1 = req.find(' ');
  size_t sp2 = req.find(' ', sp1 + 1);
  if (sp1 == std::string::npos || sp2 == std::string::npos) return;
  std::string method = req.substr(0, sp1);
  std::string target = req.substr(sp1 + 1, sp2 - sp1 - 1);
  std::string path = target, query;
  size_t qm = target.find('?');
  if (qm != std::string::npos) { path = target.substr(0, qm); query = target.substr(qm + 1); }

  if (method == "OPTIONS") { reply(fd, 204, "text/plain", ""); return; }
  const char* b = body.c_str();

  if (path == "/debug/maps") {
    std::string out(256 * 1024, '\0');
    int n = tm_cap_debug_maps(&out[0], out.size());
    out.resize(n > 0 ? (size_t)n : 0);
    reply(fd, 200, "text/plain; charset=utf-8", out);
    return;
  }
  if (path == "/debug/raw") {
    /* a = hex address, n = byte count (max 16 MiB) */
    uint64_t a = 0;
    size_t n = 0;
    size_t pa = query.find("a=");
    if (pa != std::string::npos) a = strtoull(query.c_str() + pa + 2, nullptr, 16);
    size_t pn = query.find("n=");
    if (pn != std::string::npos) n = (size_t)strtoull(query.c_str() + pn + 2, nullptr, 10);
    if (!a || !n || n > (16u << 20)) { reply(fd, 400, "text/plain", "a=<hex>&n=<bytes>"); return; }
    std::string out(n, '\0');
    if (tm_cap_debug_read(a, &out[0], n)) { reply(fd, 502, "text/plain", "read failed"); return; }
    reply(fd, 200, "application/octet-stream", out);
    return;
  }
  if (path == "/stream.mjpg") { serve_mjpeg(fd, query); return; }
  if (path == "/frame.jpg") { serve_frame(fd, query); return; }
  if (path == "/api/tm/state") { reply_json(fd, state_json()); return; }
  if (path == "/api/tm/overlay.txt") { reply(fd, 200, "text/plain; charset=utf-8", overlay_txt()); return; }

  if (path == "/api/tm/profiles") {
    reply_json(fd, tm_tr_catalog_json());
    return;
  }
  if (path == "/api/tm/show_qr") {
    std::lock_guard<std::mutex> g(g_mu);
    g_qr_seq++;
    reply_json(fd, "{\"ok\":true}");
    return;
  }
  if (path == "/api/tm/apply_profile") {
    std::string id;
    bool apply_regs = true;
    json_str(b, "id", &id);
    json_bool(b, "apply_regions", &apply_regs);
    {
      std::lock_guard<std::mutex> g(g_mu);
      g_set.tr.catalog_id = (id == "auto") ? "" : id;
      g_profile_catalog_id = g_set.tr.catalog_id;
      if (apply_regs && !g_set.tr.catalog_id.empty()) {
        std::vector<TmPresetRegion> presets;
        if (tm_tr_get_preset_regions(g_set.tr.catalog_id, &presets)) {
          g_regions.clear();
          for (const auto& pr : presets) {
            Region r;
            r.name = pr.name; r.x = pr.x; r.y = pr.y; r.w = pr.w; r.h = pr.h; r.on = true;
            clamp_region(r);
            g_regions.push_back(r);
          }
          g_regions_gen++;
        }
      }
      save_settings_locked();
      save_regions_locked();
      tm_tr_set_active_game(g_title, g_set.tr.catalog_id);
    }
    TmTrStats st = tm_tr_stats();
    char jb[256];
    snprintf(jb, sizeof jb, "{\"ok\":true,\"active_id\":\"%s\",\"viethoa_lines\":%d,\"cache_lines\":%d}",
             json_esc(st.active_id).c_str(), st.active_viethoa_lines, st.active_cache_lines);
    reply_json(fd, jb);
    return;
  }
  if (path == "/api/tm/translate_test") {
    std::string text;
    bool show_tv = false, speak = false;
    json_str(b, "text", &text);
    json_bool(b, "show_tv", &show_tv);
    json_bool(b, "speak", &speak);
    Settings set;
    {
      std::lock_guard<std::mutex> g(g_mu);
      set = g_set;
    }
    TmTrResult res;
    tm_tr_translate(text, set.tr, false, &res);
    if (show_tv && !res.text.empty()) {
      std::lock_guard<std::mutex> g(g_mu);
      set_tv_subtitle_locked(0, res.text, text, res.source);
    }
    if (speak && tm_tts_ready() && !res.text.empty()) {
      tm_tts_say(res.text.c_str(), set.voice.c_str(), (float)set.speed, set.volume, 1);
    }
    char jb[256];
    snprintf(jb, sizeof jb, "{\"ok\":%s,\"translated\":%s,\"pos\":%d,\"score\":%.3f,\"ms\":%.2f,",
             res.ok ? "true" : "false", res.translated ? "true" : "false",
             res.script_pos, res.score, res.elapsed_ms);
    std::string out = std::string(jb) +
                      "\"source\":\"" + json_esc(res.source) + "\","
                      "\"match_kind\":\"" + json_esc(res.match_kind) + "\","
                      "\"matched_key\":\"" + json_esc(res.matched_key) + "\","
                      "\"text\":\"" + json_esc(res.text) + "\","
                      "\"error\":\"" + json_esc(res.error) + "\"}";
    reply_json(fd, out);
    return;
  }
  if (path == "/api/tm/compare_test") {
    std::string text;
    double after_d = -1;
    bool suite = false;
    json_str(b, "text", &text);
    json_num(b, "after_pos", &after_d);
    json_bool(b, "suite", &suite);
    reply_json(fd, tm_tr_compare_test_json(text, (int)after_d, suite));
    return;
  }
  if (path == "/api/tm/upload_viethoa") {
    std::string id;
    size_t pid = query.find("id=");
    if (pid != std::string::npos) {
      size_t e = query.find('&', pid + 3);
      id = (e == std::string::npos) ? query.substr(pid + 3) : query.substr(pid + 3, e - (pid + 3));
    }
    if (id.empty()) {
      std::lock_guard<std::mutex> g(g_mu);
      id = !g_set.tr.catalog_id.empty() ? g_set.tr.catalog_id : (!g_title.empty() ? g_title : "default");
    }
    int lines = 0;
    std::string err;
    if (tm_tr_save_custom_tsv(id, body, &lines, &err)) {
      reply_json(fd, "{\"ok\":true,\"id\":\"" + json_esc(id) + "\",\"lines\":" + std::to_string(lines) + "}");
    } else {
      reply_json(fd, "{\"ok\":false,\"msg\":\"" + json_esc(err) + "\"}");
    }
    return;
  }
  if (path == "/api/tm/config") {
    bool cat_changed = false;
    {
      std::lock_guard<std::mutex> g(g_mu);
      bool bv;
      double d;
      std::string s;
      if (json_bool(b, "enabled", &bv)) g_set.enabled = bv;
      if (json_bool(b, "debug_frames", &bv)) g_set.debug = bv;
      if (json_bool(b, "skip_speaker", &bv)) g_set.skip_speaker = bv;
      if (json_bool(b, "tts_enabled", &bv)) g_set.tts_enabled = bv;
      if (json_bool(b, "sub_enabled", &bv)) g_set.sub_enabled = bv;
      if (json_bool(b, "sub_cover", &bv)) g_set.sub_cover = bv;
      if (json_bool(b, "sub_show_src", &bv)) g_set.sub_show_src = bv;
      if (json_num(b, "sub_size", &d)) g_set.sub_size = std::max(18, std::min((int)d, 58));
      if (json_num(b, "sub_y", &d)) g_set.sub_y = std::max(100, std::min((int)d, 1040));
      if (json_num(b, "sub_bg", &d)) g_set.sub_bg = std::max(0, std::min((int)d, 100));
      if (json_str(b, "sub_color", &s) && !s.empty() && s[0] == '#') g_set.sub_color = s;
      if (json_str(b, "voice", &s)) g_set.voice = s;
      if (json_num(b, "speed", &d)) g_set.speed = std::max(0.5, std::min(d, 2.5));
      if (json_num(b, "volume", &d)) g_set.volume = std::max(0, std::min((int)d, 100));
      if (json_num(b, "min_conf", &d)) g_set.min_conf = std::max(0.3, std::min(d, 0.99));
      if (json_num(b, "stable_ms", &d)) g_set.stable_ms = std::max(0, std::min((int)d, 3000));
      if (json_num(b, "hz", &d)) g_set.hz = std::max(2, std::min((int)d, 30));

      if (json_bool(b, "vi_game_mode", &bv)) {
        if (bv) {
          g_set.tr.mode = TM_TR_OFF;
          g_set.tts_enabled = true;
          g_set.sub_enabled = false;
          g_set.enabled = true;
          g_sub.expires_at = 0;
        } else {
          g_set.tr.mode = TM_TR_HYBRID;
          g_set.sub_enabled = true;
        }
      }
      if (json_num(b, "tr_mode", &d)) {
        g_set.tr.mode = std::max(0, std::min((int)d, 2));
        if (g_set.tr.mode == TM_TR_OFF) g_sub.expires_at = 0;
      }
      if (json_str(b, "tr_provider", &s) && !s.empty()) g_set.tr.provider = s;
      if (json_str(b, "tr_catalog_id", &s)) {
        std::string want = (s == "auto") ? "" : s;
        if (want != g_set.tr.catalog_id) { g_set.tr.catalog_id = want; cat_changed = true; }
      }
      if (json_str(b, "gemini_model", &s) && !s.empty()) g_set.tr.gemini_model = s;
      if (json_str(b, "groq_model", &s) && !s.empty()) g_set.tr.groq_model = s;
      if (json_str(b, "custom_endpoint", &s)) g_set.tr.custom_endpoint = s;
      if (json_str(b, "custom_model", &s) && !s.empty()) g_set.tr.custom_model = s;
      if (json_str(b, "extra_prompt", &s)) g_set.tr.extra_prompt = s;

      /* API keys: empty omitted keeps existing key; "__CLEAR__" clears stored key */
      if (json_str(b, "gemini_key", &s)) {
        if (s == "__CLEAR__") g_set.tr.gemini_key.clear();
        else if (!s.empty()) g_set.tr.gemini_key = s;
      }
      if (json_str(b, "groq_key", &s)) {
        if (s == "__CLEAR__") g_set.tr.groq_key.clear();
        else if (!s.empty()) g_set.tr.groq_key = s;
      }
      if (json_str(b, "custom_key", &s)) {
        if (s == "__CLEAR__") g_set.tr.custom_key.clear();
        else if (!s.empty()) g_set.tr.custom_key = s;
      }
      save_settings_locked();
      if (cat_changed) tm_tr_set_active_game(g_title, g_set.tr.catalog_id);
    }
    reply_json(fd, "{\"ok\":true}");
    return;
  }
  if (path == "/api/tm/regions") {
    std::vector<Region> out;
    for (const std::string& o : json_objects(json_find(b, "regions"))) {
      Region r;
      double d;
      bool bv;
      std::string s;
      if (json_num(o.c_str(), "x", &d)) r.x = (int)d;
      if (json_num(o.c_str(), "y", &d)) r.y = (int)d;
      if (json_num(o.c_str(), "w", &d)) r.w = (int)d;
      if (json_num(o.c_str(), "h", &d)) r.h = (int)d;
      if (json_bool(o.c_str(), "on", &bv)) r.on = bv;
      if (json_str(o.c_str(), "name", &s)) r.name = s;
      clamp_region(r);
      if ((int)out.size() < kMaxRegions) out.push_back(r);
    }
    std::lock_guard<std::mutex> g(g_mu);
    g_regions = out;
    g_regions_gen++;
    save_regions_locked();
    reply_json(fd, "{\"ok\":true}");
    return;
  }
  if (path == "/api/tm/ocr") {
    if (!tm_ocr_ready()) {
      reply_json(fd, "{\"ok\":false,\"msg\":\"" + json_esc(tm_ocr_status()) + "\"}");
      return;
    }
    double d;
    Crop c{320, 860, 1280, 150, 1};
    if (json_num(b, "x", &d)) c.x = (int)d;
    if (json_num(b, "y", &d)) c.y = (int)d;
    if (json_num(b, "w", &d)) c.w = (int)d;
    if (json_num(b, "h", &d)) c.h = (int)d;
    Region rr;
    rr.x = c.x; rr.y = c.y; rr.w = c.w; rr.h = c.h;
    clamp_region(rr);
    c = Crop{rr.x, rr.y, rr.w, rr.h, 1};
    std::vector<uint8_t> pix;
    int ow, oh;
    if (grab_crop(c, pix, &ow, &oh)) {
      reply_json(fd, "{\"ok\":false,\"msg\":\"" + json_esc(tm_cap_status()) + "\"}");
      return;
    }
    tm_log("api/ocr: grab %dx%d ok, running tm_ocr_run...", ow, oh);
    static tm_ocr_line_t lines[32];
    tm_ocr_timing_t t{};
    int n = tm_ocr_run(pix.data(), ow, oh, ow, lines, 32, &t);
    tm_log("api/ocr: done n=%d det=%.1f rec=%.1f", n, t.det_ms, t.rec_ms);
    std::string o = "{\"ok\":" + std::string(n >= 0 ? "true" : "false") + ",\"lines\":[";
    std::string joined;
    char tmp[256];
    for (int i = 0; i < n; i++) {
      if (i) o += ',';
      snprintf(tmp, sizeof tmp, "{\"box\":[%d,%d,%d,%d],\"conf\":%.3f,\"text\":\"",
               lines[i].x0 + c.x, lines[i].y0 + c.y, lines[i].x1 + c.x, lines[i].y1 + c.y,
               lines[i].conf);
      o += tmp;
      o += json_esc(lines[i].text) + "\"}";
      if (!joined.empty()) joined += ' ';
      joined += lines[i].text;
    }
    snprintf(tmp, sizeof tmp, "],\"det_ms\":%.1f,\"rec_ms\":%.1f,\"text\":\"", t.det_ms, t.rec_ms);
    o += tmp;
    o += json_esc(joined) + "\"}";
    reply_json(fd, o);
    return;
  }
  if (path == "/api/tm/edit") {
    bool on = false;
    json_bool(b, "on", &on);
    std::lock_guard<std::mutex> g(g_mu);
    g_editing = on;
    reply_json(fd, "{\"ok\":true}");
    return;
  }
  if (path == "/api/tm/speak") {
    std::string text, voice;
    json_str(b, "text", &text);
    json_str(b, "voice", &voice);
    Settings s;
    {
      std::lock_guard<std::mutex> g(g_mu);
      s = g_set;
    }
    if (!tm_tts_ready()) {
      reply_json(fd, "{\"ok\":false,\"msg\":\"" + json_esc(tm_tts_status()) + "\"}");
      return;
    }
    const std::string& use_voice = voice.empty() ? s.voice : voice;
    int rc = tm_tts_say(text.c_str(), use_voice.c_str(), (float)s.speed, s.volume, 1);
    reply_json(fd, rc == 0 ? "{\"ok\":true}" : "{\"ok\":false,\"msg\":\"không đọc được\"}");
    return;
  }
  if (path == "/api/tm/stop") {
    tm_tts_stop();
    reply_json(fd, "{\"ok\":true}");
    return;
  }
  if (path == "/api/tm/bench") {
    char out[2048] = {};
    tm_tts_bench(out, sizeof out);
    reply_json(fd, out[0] ? out : "{\"ok\":false}");
    return;
  }
  if (path == "/api/tm/clearlog") {
    std::lock_guard<std::mutex> g(g_mu);
    g_log.clear();
    reply_json(fd, "{\"ok\":true}");
    return;
  }
  if (path == "/api/tm/overlay/region" || path == "/api/tm/overlay/add" ||
      path == "/api/tm/overlay/del" || path == "/api/tm/overlay/edit") {
    std::lock_guard<std::mutex> g(g_mu);
    bool ok = true;
    if (path == "/api/tm/overlay/region") {
      int id, x, y, w, h;
      if (sscanf(b, "%d|%d|%d|%d|%d", &id, &x, &y, &w, &h) == 5 && id >= 0 &&
          id < (int)g_regions.size()) {
        Region& r = g_regions[id];
        r.x = x; r.y = y; r.w = w; r.h = h;
        clamp_region(r);
        g_regions_gen++;
        save_regions_locked();
      } else ok = false;
    } else if (path == "/api/tm/overlay/add") {
      Region r;
      char nm[128] = {0};
      if ((int)g_regions.size() < kMaxRegions &&
          sscanf(b, "%d|%d|%d|%d|%127[^\n]", &r.x, &r.y, &r.w, &r.h, nm) >= 4) {
        r.name = nm[0] ? nm : ("Vùng " + std::to_string(g_regions.size() + 1));
        clamp_region(r);
        g_regions.push_back(r);
        g_regions_gen++;
        save_regions_locked();
      } else ok = false;
    } else if (path == "/api/tm/overlay/del") {
      int id = atoi(b);
      if (id >= 0 && id < (int)g_regions.size()) {
        g_regions.erase(g_regions.begin() + id);
        g_regions_gen++;
        save_regions_locked();
      } else ok = false;
    } else {
      g_editing = atoi(b) != 0;
    }
    reply(fd, 200, "text/plain", ok ? "OK\n" : "ERR\n");
    return;
  }
  if (path == "/api/tm/quit") {
    reply_json(fd, "{\"ok\":true}");
    g_quit = 1;
    if (g_server_fd >= 0) { close(g_server_fd); g_server_fd = -1; }
    close(fd);
    tm_log("engine thoát (theo yêu cầu)");
    _exit(0);
  }
  if (path == "/" || path == "/index.html") {
    reply(fd, 200, "text/html; charset=utf-8",
          "<!doctype html><meta charset=utf-8><title>Thuyet Minh engine</title>"
          "<p>Thuyết Minh engine " TM_VERSION " đang chạy. Cài đặt ở tab <b>Thuyết minh</b> "
          "của trang PSVIETHOA OSD (cổng 8386).</p><p><a href='/frame.jpg'>Ảnh hiện tại</a></p>");
    return;
  }
  reply(fd, 404, "text/plain", "not found\n");
}

void* client_thread(void* arg) {
  int fd = (int)(intptr_t)arg;
  int one = 1;
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
  handle(fd);
  close(fd);
  return nullptr;
}

void* accept_thread(void*) {
  while (!g_quit) {
    struct pollfd pfd = {g_server_fd, POLLIN, 0};
    if (poll(&pfd, 1, 500) <= 0) continue;
    int c = accept(g_server_fd, nullptr, nullptr);
    if (c < 0) {
      usleep(100000);
      continue;
    }
    pthread_t t;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 2 * 1024 * 1024);
    if (pthread_create(&t, &at, client_thread, (void*)(intptr_t)c) == 0) pthread_detach(t);
    else close(c);
    pthread_attr_destroy(&at);
  }
  close(g_server_fd);
  g_server_fd = -1;
  return nullptr;
}

void* init_thread(void*) {
  g_is_pro = detect_ps5_pro();
  /* Auto-detect unlocked logical CPUs on PS5 Fat/Slim vs PS5 Pro */
  uint64_t mask = 0;
  syscall(487 /* SYS_cpuset_getaffinity */, 3 /* CPU_LEVEL_WHICH */, 1 /* CPU_WHICH_TID */, -1, sizeof(mask), &mask);
  int avail_cpus = mask ? __builtin_popcountll(mask) : 5;
  int ort_threads = (g_is_pro && avail_cpus >= 6) ? 5 : std::max(2, std::min(4, avail_cpus - 1));
  {
    std::lock_guard<std::mutex> g(g_mu);
    int target_hz = g_is_pro ? 30 : 25;
    if (g_set.hz < 20) g_set.hz = target_hz;
  }
  tm_log("phần cứng: %s (cpuset=0x%llx, %d luồng CPU) -> %d luồng ORT",
         g_is_pro ? "PS5 Pro" : "PS5 Fat/Slim",
         (unsigned long long)mask, avail_cpus, ort_threads);
  /* OCR + TTS share 1 global thread pool (2 MB stack, allow_spinning=0) */
  if (!file_exists(TM_ROOT "/models/ocr/det.ort") || !file_exists(TM_ROOT "/models/ocr/rec.ort")) {
    tm_log("thiếu model OCR trong %s", kModelsOcr);
  } else {
    double t0 = now_ms();
    int rc = tm_ocr_init(kModelsOcr, ort_threads);
    tm_log("OCR init rc=%d %.0f ms: %s", rc, now_ms() - t0, tm_ocr_status());
  }
  /* voice: shares the global ORT thread pool */
  int rc = tm_tts_init(kModelsTts, ort_threads);
  tm_log("TTS init rc=%d: %s", rc, tm_tts_status());
  return nullptr;
}

}  // namespace

extern "C" void tm_service_ask_old_to_quit(void) {
  auto port_open = []() -> bool {
    int c = socket(AF_INET, SOCK_STREAM, 0);
    if (c < 0) return false;
    struct sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(TM_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool ok = connect(c, (struct sockaddr*)&a, sizeof a) == 0;
    close(c);
    return ok;
  };
  int c = socket(AF_INET, SOCK_STREAM, 0);
  if (c >= 0) {
    struct sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(TM_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(c, (struct sockaddr*)&a, sizeof a) == 0) {
      const char q[] = "POST /api/tm/quit HTTP/1.0\r\nContent-Length: 0\r\n\r\n";
      send(c, q, sizeof q - 1, 0);
      struct timeval tv = {1, 0};
      setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
      char tmp[128];
      recv(c, tmp, sizeof tmp, 0);
    }
    close(c);
  }
  for (int i = 0; i < 15 && port_open(); i++) usleep(100000);
  if (port_open()) {
    pid_t me = getpid();
    pid_t old_pid = 0;
    if (FILE* f = fopen(TM_ROOT "/engine.pid", "r")) {
      int p = 0;
      if (fscanf(f, "%d", &p) == 1 && p > 1 && p != me) old_pid = (pid_t)p;
      fclose(f);
    }
    if (!old_pid) {
      if (FILE* f = fopen(TM_ROOT "/engine.log", "r")) {
        std::vector<pid_t> pids;
        char line[512];
        while (fgets(line, sizeof line, f)) {
          const char* p = strstr(line, "pid ");
          if (p) {
            int v = atoi(p + 4);
            if (v > 1 && v != me) pids.push_back((pid_t)v);
          }
        }
        fclose(f);
        for (int k = (int)pids.size() - 1; k >= 0 && k >= (int)pids.size() - 6 && port_open(); k--) {
          tm_log("kill old engine pid %d", (int)pids[k]);
          kill(pids[k], SIGKILL);
          for (int i = 0; i < 10 && port_open(); i++) usleep(100000);
        }
      }
    }
    if (old_pid > 1) {
      tm_log("kill old engine pid %d", (int)old_pid);
      kill(old_pid, SIGKILL);
      for (int i = 0; i < 20 && port_open(); i++) usleep(100000);
    }
  }
}

extern "C" int tm_service_start(void) {
  mkdir(TM_ROOT, 0777);
  mkdir(TM_ROOT "/profiles", 0777);
  if (FILE* f = fopen(TM_ROOT "/engine.pid", "w")) {
    fprintf(f, "%d\n", (int)getpid());
    fclose(f);
  }
  tm_tr_init(TM_ROOT "/viethoa", TM_ROOT "/cache");
  {
    std::lock_guard<std::mutex> g(g_mu);
    load_settings_locked();
    use_profile_locked("");
  }
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return -1;
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#ifdef SO_REUSEPORT
  setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof one);
#endif
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_port = htons(TM_PORT);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (bind(fd, (struct sockaddr*)&a, sizeof a) != 0) {
    if (errno == EADDRINUSE) {
      pid_t me = getpid();
      if (FILE* f = fopen(TM_ROOT "/engine.log", "r")) {
        std::vector<pid_t> pids;
        char line[512];
        while (fgets(line, sizeof line, f)) {
          const char* p = strstr(line, "pid ");
          if (p) {
            int v = atoi(p + 4);
            if (v > 1 && v != me) pids.push_back((pid_t)v);
          }
        }
        fclose(f);
        for (int k = (int)pids.size() - 1; k >= 0 && k >= (int)pids.size() - 8; k--) {
          tm_log("bind EADDRINUSE: kill old pid %d", (int)pids[k]);
          kill(pids[k], SIGKILL);
        }
      }
      for (int i = 0; i < 20; i++) {
        usleep(150000);
        if (bind(fd, (struct sockaddr*)&a, sizeof a) == 0) goto bound;
      }
    }
    tm_log("không mở được cổng %d (errno %d)", TM_PORT, errno);
    close(fd);
    return -1;
  }
bound:
  if (listen(fd, 16) != 0) {
    tm_log("listen cổng %d lỗi (errno %d)", TM_PORT, errno);
    close(fd);
    return -1;
  }
  g_server_fd = fd;
  pthread_t t;
  pthread_attr_t at;
  pthread_attr_init(&at);
  pthread_attr_setstacksize(&at, 2 * 1024 * 1024);
  pthread_create(&t, &at, accept_thread, nullptr);
  pthread_detach(t);
  pthread_create(&t, &at, init_thread, nullptr);
  pthread_detach(t);
  pthread_create(&t, &at, watch_thread, nullptr);
  pthread_detach(t);
  pthread_create(&t, &at, translate_worker_thread, nullptr);
  pthread_detach(t);
  pthread_attr_destroy(&at);
  tm_log("engine " TM_VERSION " nghe cổng %d", TM_PORT);
  return 0;
}

extern "C" int tm_service_alive(void) { return !g_quit || g_server_fd >= 0; }
