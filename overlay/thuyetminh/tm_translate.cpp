/* PSVIETHOA Thuyet Minh PS5: Standalone Offline VietHoa (1:1 FrozenMemory Compare-Text)
 * + Native PS5 HTTPS AI/Free Translator.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "tm_translate.h"
#include "tm_service.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MBEDTLS_USER_CONFIG_FILE "ps5_mbedtls_cfg.h"
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/ssl.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string_view>
#include <unordered_map>

extern "C" int mbedtls_hardware_poll(void* data, unsigned char* output, size_t len, size_t* olen) {
  (void)data;
  size_t got = 0;
  int fd = open("/dev/urandom", O_RDONLY);
  if (fd >= 0) {
    while (got < len) {
      ssize_t r = read(fd, output + got, len - got);
      if (r <= 0) break;
      got += (size_t)r;
    }
    close(fd);
  }
  if (got < len) {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t seed = ((uint64_t)ts.tv_sec << 32) ^ (uint64_t)ts.tv_nsec ^ ((uint64_t)getpid() * 0x9E3779B97F4A7C15ULL);
    while (got < len) {
      seed += 0x9E3779B97F4A7C15ULL;
      uint64_t z = seed;
      z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
      z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
      z = z ^ (z >> 31);
      for (int b = 0; b < 8 && got < len; b++) {
        output[got++] = (unsigned char)((z >> (b * 8)) & 0xFF);
      }
    }
  }
  if (olen) *olen = len;
  return 0;
}

namespace {

constexpr int kSceHttpMethodGet  = 0;
constexpr int kSceHttpMethodPost = 1;

/* Console Translator TranslationMemory constants (1:1) */
constexpr int kMinimumFuzzyWords = 4;
constexpr double kMinimumSimilarity = 0.90;
constexpr int kConversationBehind = 3;
constexpr int kConversationAhead = 15;
constexpr double kConversationSimilarity = 0.75;
constexpr int kMaxFuzzyLen = 360;

double tr_now_ms() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

/* ================= UTF-8 & Vietnamese Detection ================= */

unsigned next_utf8(const std::string& s, size_t& i) {
  unsigned char c = (unsigned char)s[i];
  int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
  unsigned cp = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
  for (int k = 1; k < n && i + k < s.size(); k++)
    cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
  i += (size_t)n;
  return cp;
}

void append_utf8(std::string& out, unsigned cp) {
  if (cp < 0x80) {
    out += (char)cp;
  } else if (cp < 0x800) {
    out += (char)(0xC0 | (cp >> 6));
    out += (char)(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += (char)(0xE0 | (cp >> 12));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  } else {
    out += (char)(0xF0 | (cp >> 18));
    out += (char)(0x80 | ((cp >> 12) & 0x3F));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  }
}

bool is_vi_unique_cp(unsigned cp) {
  if (cp >= 0x1EA0 && cp <= 0x1EF9) return true;
  switch (cp) {
    case 0x0102: case 0x0103:
    case 0x0110: case 0x0111:
    case 0x0128: case 0x0129:
    case 0x0168: case 0x0169:
    case 0x01A0: case 0x01A1:
    case 0x01AF: case 0x01B0:
      return true;
    default:
      return false;
  }
}

bool is_latin_accented_cp(unsigned cp) {
  return (cp >= 0x00C0 && cp <= 0x00FF && cp != 0x00D7 && cp != 0x00F7);
}

unsigned fold_ascii_lower(unsigned cp) {
  if (cp >= 'A' && cp <= 'Z') return cp + 32;
  if (cp == 0x0110 || cp == 0x0111 || cp == 0x00D0 || cp == 0x00F0) return 'd'; /* Đ đ Ð ð */
  if (cp == 0x00DE || cp == 0x00FE) return 'p'; /* Old Norse Þ þ -> p */
  if (cp == 0x0102 || cp == 0x0103 || (cp >= 0x1EA0 && cp <= 0x1EB7) || (cp >= 0xC0 && cp <= 0xC5) || (cp >= 0xE0 && cp <= 0xE5)) return 'a';
  if ((cp >= 0x1EB8 && cp <= 0x1EC7) || (cp >= 0xC8 && cp <= 0xCB) || (cp >= 0xE8 && cp <= 0xEB)) return 'e';
  if (cp == 0x0128 || cp == 0x0129 || (cp >= 0x1EC8 && cp <= 0x1ECB) || (cp >= 0xCC && cp <= 0xCF) || (cp >= 0xEC && cp <= 0xEF)) return 'i';
  if (cp == 0x01A0 || cp == 0x01A1 || cp == 0x00D8 || cp == 0x00F8 || (cp >= 0x1ECC && cp <= 0x1EE3) || (cp >= 0xD2 && cp <= 0xD6) || (cp >= 0xF2 && cp <= 0xF6)) return 'o';
  if (cp == 0x0168 || cp == 0x0169 || cp == 0x01AF || cp == 0x01B0 || (cp >= 0x1EE4 && cp <= 0x1EF1) || (cp >= 0xD9 && cp <= 0xDC) || (cp >= 0xF9 && cp <= 0xFC)) return 'u';
  if ((cp >= 0x1EF2 && cp <= 0x1EF9) || cp == 0xDD || cp == 0xFD) return 'y';
  return cp;
}

std::string trim_str(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && (unsigned char)s[a] <= ' ') a++;
  while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
  return s.substr(a, b - a);
}

std::string unescape_tsv(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '\\' && i + 1 < s.size()) {
      char nx = s[++i];
      if (nx == 'n') out += '\n';
      else if (nx == 't') out += '\t';
      else out += nx;
    } else {
      out += s[i];
    }
  }
  return out;
}

std::vector<std::string> split_char(const std::string& s, char sep) {
  std::vector<std::string> out;
  size_t p = 0;
  while (p <= s.size()) {
    size_t q = s.find(sep, p);
    if (q == std::string::npos) {
      out.push_back(s.substr(p));
      break;
    }
    out.push_back(s.substr(p, q - p));
    p = q + 1;
  }
  return out;
}

std::vector<std::string_view> split_sv_spaces(std::string_view sv) {
  std::vector<std::string_view> out;
  size_t p = 0;
  while (p < sv.size()) {
    while (p < sv.size() && sv[p] == ' ') p++;
    if (p >= sv.size()) break;
    size_t q = p;
    while (q < sv.size() && sv[q] != ' ') q++;
    out.push_back(sv.substr(p, q - p));
    p = q;
  }
  return out;
}

std::string json_escape(const std::string& s) {
  std::string o;
  o.reserve(s.size() + 16);
  for (unsigned char c : s) {
    switch (c) {
      case '"':  o += "\\\""; break;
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

std::string url_encode(const std::string& s) {
  static const char kHex[] = "0123456789ABCDEF";
  std::string o;
  o.reserve(s.size() * 3);
  for (unsigned char c : s) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
        c == '-' || c == '_' || c == '.' || c == '~') {
      o += (char)c;
    } else {
      o += '%';
      o += kHex[c >> 4];
      o += kHex[c & 0x0F];
    }
  }
  return o;
}

/* ================= 1:1 TranslationMemory Compare-Text Primitives ================= */

std::string ui_label_key(const std::string& src) {
  std::string k;
  k.reserve(src.size());
  for (size_t i = 0; i < src.size();) {
    unsigned cp = fold_ascii_lower(next_utf8(src, i));
    if ((cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9')) k += (char)cp;
  }
  return k;
}

/* Exact 1:1 port of C# TranslationMemory.Key(text, keepingLabel) */
std::string tm_mem_key(const std::string& text, bool keep_label = false) {
  std::string lower;
  lower.reserve(text.size());
  for (size_t i = 0; i < text.size();) {
    unsigned raw_cp = next_utf8(text, i);
    if (raw_cp >= 0x0300 && raw_cp <= 0x036F) continue;
    if (raw_cp == 0x00C6 || raw_cp == 0x00E6) { lower += "ae"; continue; }
    if (raw_cp == 0x00DF) { lower += "ss"; continue; }
    unsigned cp = fold_ascii_lower(raw_cp);
    if (cp < 0x80) lower += (char)cp;
    else append_utf8(lower, cp);
  }
  if (!keep_label) {
    size_t colon = lower.find(':');
    if (colon != std::string::npos && colon <= 40) {
      int w = 0;
      bool in_w = false, punct = false;
      for (size_t i = 0; i < colon; i++) {
        char c = lower[i];
        if (c == '.' || c == '!' || c == '?') { punct = true; break; }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') in_w = false;
        else if (!in_w) { in_w = true; w++; }
      }
      if (!punct && w <= 3) lower = lower.substr(colon + 1);
    }
  }
  std::string folded;
  folded.reserve(lower.size());
  for (char c : lower) {
    if (c == '1' || c == '|' || c == '!') folded += 'l';
    else if (c == '0') folded += 'o';
    else if (c == '5') folded += 's';
    else folded += c;
  }
  std::string rnm;
  rnm.reserve(folded.size());
  for (size_t i = 0; i < folded.size(); i++) {
    if (folded[i] == 'r' && i + 1 < folded.size() && folded[i + 1] == 'n') {
      rnm += 'm';
      i++;
    } else {
      rnm += folded[i];
    }
  }
  std::string out;
  out.reserve(rnm.size());
  bool sp = true;
  for (unsigned char c : rnm) {
    if (c >= 'a' && c <= 'z') {
      out += (char)c;
      sp = false;
    } else if (!sp) {
      out += ' ';
      sp = true;
    }
  }
  if (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

std::vector<std::string> tm_keys_of(const std::string& line) {
  std::vector<std::string> out;
  std::string k0 = tm_mem_key(line, false);
  if (!k0.empty()) out.push_back(k0);
  std::string k1 = tm_mem_key(line, true);
  if (!k1.empty() && k1 != k0) out.push_back(k1);
  return out;
}

int count_words_sv(std::string_view k) {
  if (k.empty()) return 0;
  int w = 1;
  for (char c : k) if (c == ' ') w++;
  return w;
}

void fill_hist27(std::string_view k, uint8_t out[27]) {
  memset(out, 0, 27);
  for (unsigned char c : k) {
    int idx = (c >= 'a' && c <= 'z') ? (c - 'a') : 26;
    if (out[idx] < 255) out[idx]++;
  }
}

int edit_dist_sv(std::string_view a, std::string_view b, int max_d = 999999) {
  int na = (int)a.size(), nb = (int)b.size();
  if (std::abs(na - nb) > max_d) return max_d + 1;
  int stack_row[512];
  std::vector<int> heap_row;
  int* row = (nb + 1 <= 512) ? stack_row : (heap_row.resize(nb + 1), heap_row.data());
  for (int j = 0; j <= nb; j++) row[j] = j;
  for (int i = 0; i < na; i++) {
    int prev = row[0];
    row[0] = i + 1;
    int rmin = row[0];
    char ca = a[i];
    for (int j = 0; j < nb; j++) {
      int cur = row[j + 1];
      int v = std::min({cur + 1, row[j] + 1, prev + (ca == b[j] ? 0 : 1)});
      row[j + 1] = v;
      if (v < rmin) rmin = v;
      prev = cur;
    }
    if (rmin > max_d) return max_d + 1;
  }
  return row[nb];
}

/* Exact 1:1 port of TranslationMemory.WordsAgree ("Brian" vs "Bean" guard) */
bool tm_words_agree(std::string_view reading, std::string_view known) {
  auto a = split_sv_spaces(reading);
  auto b = split_sv_spaces(known);
  if (a.size() != b.size()) return true;
  for (size_t i = 0; i < a.size(); i++) {
    if (a[i] == b[i]) continue;
    int mx = (int)std::max(a[i].size(), b[i].size());
    if (edit_dist_sv(a[i], b[i]) >= 0.4 * mx) return false;
  }
  return true;
}

/* Exact 1:1 port of TranslationMemory.Closeness */
double tm_closeness(std::string_view k, std::string_view candidate) {
  if (candidate == k) return 2.0;
  if (k.size() >= 6 && candidate.size() >= k.size() &&
      candidate.substr(0, k.size()) == k &&
      (double)k.size() >= (k.size() >= 20 ? 0.25 : 0.40) * (double)candidate.size())
    return 1.5;
  if (k.size() >= 8 && candidate.find(k) != std::string_view::npos &&
      (double)k.size() >= 0.50 * (double)candidate.size())
    return 1.4;
  if (candidate.size() >= 8 && k.size() >= candidate.size() &&
      k.substr(0, candidate.size()) == candidate &&
      (double)candidate.size() >= 0.60 * (double)k.size())
    return 1.45;
  int mx = (int)std::max(k.size(), candidate.size());
  if (k.size() >= 8 && std::abs((int)candidate.size() - (int)k.size()) <= mx / 4) {
    double sim = 1.0 - (double)edit_dist_sv(k, candidate) / (double)mx;
    return sim >= kConversationSimilarity ? sim : 0.0;
  }
  if (k.size() >= 10 && candidate.size() > k.size() &&
      (double)k.size() >= 0.25 * (double)candidate.size()) {
    double head = 1.0 - (double)edit_dist_sv(k, candidate.substr(0, k.size())) / (double)k.size();
    double tail = 1.0 - (double)edit_dist_sv(k, candidate.substr(candidate.size() - k.size())) / (double)k.size();
    double best = std::max(head, tail);
    if (best >= kConversationSimilarity) return 1.0 + best * 0.3;
  }
  return 0.0;
}

/* Exact 1:1 port of TranslationMemory.IsFragment */
bool tm_is_fragment(const std::string& piece, const std::string& line, bool or_longer) {
  std::string whole = tm_mem_key(line);
  std::string pkey = tm_mem_key(piece);
  auto pwords_all = split_sv_spaces(pkey);
  std::vector<std::string_view> words;
  int total = 0;
  for (auto w : pwords_all) {
    if (w.size() >= 2) { words.push_back(w); total += (int)w.size(); }
  }
  if (total == 0 || pkey == whole || (!or_longer && pkey.size() >= whole.size())) return false;
  auto lwords = split_sv_spaces(whole);
  auto part = [&](std::string_view word) -> bool {
    if (word.size() < 3) return false;
    for (auto lw : lwords) {
      if (lw.size() >= word.size() &&
          (lw.substr(0, word.size()) == word || lw.substr(lw.size() - word.size()) == word))
        return true;
    }
    return false;
  };
  auto inside = [&](std::string_view word) -> bool {
    for (auto lw : lwords) if (lw == word) return true;
    if (part(word)) return true;
    return word.size() >= 4 && (part(word.substr(0, word.size() - 1)) || part(word.substr(1)));
  };
  int in_sum = 0;
  for (auto w : words) if (inside(w)) in_sum += (int)w.size();
  return (double)in_sum >= (double)total * 0.80;
}

uint64_t fnv1a_sv(std::string_view sv) {
  uint64_t h = 14695981039346656037ULL;
  for (unsigned char c : sv) {
    h ^= c;
    h *= 1099511628211ULL;
  }
  return h ? h : 1ULL;
}

/* ================= FrozenMemory: Zero-Allocation Flat Arena for 600,000+ Lines ================= */

struct MemMatch {
  int pos = -1;
  double score = 0.0;
  std::string known;
  std::string vi;
  const char* kind = "";
};

class FrozenMemory {
 public:
  void clear() {
    n_ = 0;
    unique_count_ = 0;
    key_arena_.clear();
    vi_arena_.clear();
    key_off_.clear();
    vi_off_.clear();
    next_same_.clear();
    ht_pos_.clear();
    ht_hash_.clear();
    ht_mask_ = 0;
    sorted_unique_.clear();
    for (int i = 0; i <= kMaxFuzzyLen; i++) {
      fuzzy_pos_[i].clear();
      fuzzy_hist_[i].clear();
    }
  }

  int count() const { return n_; }
  int unique_count() const { return unique_count_; }

  std::string_view key_at(int p) const {
    return std::string_view(key_arena_.data() + key_off_[p], key_off_[p + 1] - key_off_[p]);
  }
  std::string_view vi_at(int p) const {
    return std::string_view(vi_arena_.data() + vi_off_[p], vi_off_[p + 1] - vi_off_[p]);
  }

  bool load_vhbin(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char magic[8];
    uint32_t hdr[2] = {0, 0};
    if (fread(magic, 1, 8, f) != 8 || memcmp(magic, "PSVHBIN1", 8) != 0 ||
        fread(hdr, sizeof(uint32_t), 2, f) != 2) {
      fclose(f);
      return false;
    }
    uint32_t cnt = hdr[0];
    if (cnt == 0 || cnt > 2000000u) { fclose(f); return false; }

    std::vector<uint32_t> pairs((size_t)(cnt + 1) * 2);
    if (fread(pairs.data(), sizeof(uint32_t), pairs.size(), f) != pairs.size()) {
      fclose(f);
      return false;
    }
    clear();
    n_ = (int)cnt;
    key_off_.resize(cnt + 1);
    vi_off_.resize(cnt + 1);
    for (uint32_t i = 0; i <= cnt; i++) {
      key_off_[i] = pairs[i * 2];
      vi_off_[i] = pairs[i * 2 + 1];
    }
    uint32_t k_bytes = key_off_[cnt];
    uint32_t v_bytes = vi_off_[cnt];
    key_arena_.resize(k_bytes);
    vi_arena_.resize(v_bytes);
    bool ok = (k_bytes == 0 || fread(key_arena_.data(), 1, k_bytes, f) == k_bytes) &&
              (v_bytes == 0 || fread(vi_arena_.data(), 1, v_bytes, f) == v_bytes);
    fclose(f);
    if (!ok) { clear(); return false; }
    build_indices();
    return true;
  }

  bool load_tsv(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    clear();
    key_off_.push_back(0);
    vi_off_.push_back(0);
    char line[4096];
    while (fgets(line, sizeof line, f)) {
      char* tab = strchr(line, '\t');
      if (!tab) continue;
      *tab = '\0';
      char* vi = tab + 1;
      vi[strcspn(vi, "\r\n")] = '\0';
      std::string k = tm_mem_key(line, false);
      std::string v = trim_str(vi);
      if (k.empty() || v.empty()) continue;
      key_arena_.insert(key_arena_.end(), k.begin(), k.end());
      vi_arena_.insert(vi_arena_.end(), v.begin(), v.end());
      key_off_.push_back((uint32_t)key_arena_.size());
      vi_off_.push_back((uint32_t)vi_arena_.size());
      n_++;
    }
    fclose(f);
    if (n_ == 0) { clear(); return false; }
    build_indices();
    return true;
  }

  void add_dynamic(const std::string& raw_en, const std::string& raw_vi) {
    std::string k = tm_mem_key(raw_en, false);
    std::string v = trim_str(raw_vi);
    if (k.empty() || v.empty()) return;
    if (n_ == 0) {
      key_off_.assign(1, 0);
      vi_off_.assign(1, 0);
    }
    int p = n_++;
    key_arena_.insert(key_arena_.end(), k.begin(), k.end());
    vi_arena_.insert(vi_arena_.end(), v.begin(), v.end());
    key_off_.push_back((uint32_t)key_arena_.size());
    vi_off_.push_back((uint32_t)vi_arena_.size());
    build_indices();
    (void)p;
  }

  bool find(const std::string& line, int after_pos, MemMatch* out) const {
    if (n_ <= 0 || !out) return false;
    auto keys = tm_keys_of(line);
    if (keys.empty()) return false;

    /* 1. Following conversation window [after_pos - 3 .. after_pos + 15] */
    if (after_pos >= 0) {
      MemMatch fm;
      if (following(keys, after_pos, &fm)) {
        *out = std::move(fm);
        return true;
      }
    }

    /* 2. Exact key match (closest to after_pos if multiple script occurrences!) */
    for (const std::string& k : keys) {
      int pos = closest_pos(find_first(k), after_pos);
      if (pos >= 0) {
        out->pos = pos;
        out->score = 2.0;
        out->known = std::string(key_at(pos));
        out->vi = std::string(vi_at(pos));
        out->kind = "exact";
        return true;
      }
    }

    /* 3. Near (4+ words, >=90% + WordsAgree) OR Opening (3+ words, >=60% unique prefix) */
    for (const std::string& k : keys) {
      double sc = 0.0;
      int fpos = near_match(k, &sc);
      const char* kind = "near";
      if (fpos < 0) {
        fpos = opening_match(k, &sc);
        kind = "opening";
      }
      if (fpos >= 0) {
        int pos = closest_pos(fpos, after_pos);
        out->pos = pos;
        out->score = sc;
        out->known = std::string(key_at(pos));
        out->vi = std::string(vi_at(pos));
        out->kind = kind;
        return true;
      }
    }
    return false;
  }

 private:
  int n_ = 0;
  int unique_count_ = 0;
  std::vector<char> key_arena_;
  std::vector<char> vi_arena_;
  std::vector<uint32_t> key_off_;
  std::vector<uint32_t> vi_off_;
  std::vector<int32_t> next_same_;

  /* Open-addressing hash table -> first position of each unique key */
  std::vector<int32_t> ht_pos_;
  std::vector<uint64_t> ht_hash_;
  size_t ht_mask_ = 0;

  std::vector<int32_t> sorted_unique_;
  std::vector<int32_t> fuzzy_pos_[kMaxFuzzyLen + 1];
  std::vector<uint8_t> fuzzy_hist_[kMaxFuzzyLen + 1];

  void build_indices() {
    next_same_.assign(n_, -1);
    for (int i = 0; i <= kMaxFuzzyLen; i++) {
      fuzzy_pos_[i].clear();
      fuzzy_hist_[i].clear();
    }
    sorted_unique_.clear();
    unique_count_ = 0;
    if (n_ <= 0) return;

    size_t cap = 16;
    while (cap < (size_t)n_ * 2) cap <<= 1;
    ht_pos_.assign(cap, -1);
    ht_hash_.assign(cap, 0);
    ht_mask_ = cap - 1;

    std::vector<int32_t> last_pos_slot(cap, -1);
    uint8_t hist[27];

    for (int p = 0; p < n_; p++) {
      std::string_view kv = key_at(p);
      uint64_t h = fnv1a_sv(kv);
      size_t slot = (size_t)h & ht_mask_;
      while (ht_pos_[slot] >= 0) {
        if (ht_hash_[slot] == h && key_at(ht_pos_[slot]) == kv) break;
        slot = (slot + 1) & ht_mask_;
      }
      if (ht_pos_[slot] >= 0) {
        next_same_[last_pos_slot[slot]] = p;
        last_pos_slot[slot] = p;
      } else {
        ht_pos_[slot] = p;
        ht_hash_[slot] = h;
        last_pos_slot[slot] = p;
        unique_count_++;
        sorted_unique_.push_back(p);
        int L = (int)kv.size();
        if (L <= kMaxFuzzyLen && count_words_sv(kv) >= kMinimumFuzzyWords) {
          fuzzy_pos_[L].push_back(p);
          fill_hist27(kv, hist);
          fuzzy_hist_[L].insert(fuzzy_hist_[L].end(), hist, hist + 27);
        }
      }
    }

    std::sort(sorted_unique_.begin(), sorted_unique_.end(), [&](int32_t a, int32_t b) {
      return key_at(a) < key_at(b);
    });
  }

  int find_first(std::string_view kv) const {
    if (ht_pos_.empty()) return -1;
    uint64_t h = fnv1a_sv(kv);
    size_t slot = (size_t)h & ht_mask_;
    while (ht_pos_[slot] >= 0) {
      if (ht_hash_[slot] == h && key_at(ht_pos_[slot]) == kv) return ht_pos_[slot];
      slot = (slot + 1) & ht_mask_;
    }
    return -1;
  }

  int closest_pos(int first, int after_pos) const {
    if (first < 0) return -1;
    if (after_pos < 0 || next_same_[first] < 0) return first;
    int best = first;
    int best_d = std::abs(first - after_pos);
    for (int p = next_same_[first]; p >= 0; p = next_same_[p]) {
      int d = std::abs(p - after_pos);
      if (d < best_d) { best_d = d; best = p; }
    }
    return best;
  }

  bool following(const std::vector<std::string>& keys, int last, MemMatch* out) const {
    int from = std::max(0, last - kConversationBehind);
    int to = std::min(n_ - 1, last + kConversationAhead);
    int best_pos = -1;
    double best_ranked = 0.0, best_score = 0.0;

    for (const std::string& k : keys) {
      if (count_words_sv(k) < 2 && find_first(k) < 0) continue;
      for (int pos = from; pos <= to; pos++) {
        double sc = tm_closeness(k, key_at(pos));
        if (sc <= 0.0) continue;
        int dist = (pos > last) ? (pos - last - 1) : ((last - pos) + kConversationAhead);
        double ranked = sc - (double)dist * 0.001;
        if (ranked > best_ranked) {
          best_ranked = ranked;
          best_pos = pos;
          best_score = sc;
        }
      }
    }
    if (best_pos < 0) return false;
    out->pos = best_pos;
    out->score = best_score;
    out->known = std::string(key_at(best_pos));
    out->vi = std::string(vi_at(best_pos));
    out->kind = "following";
    return true;
  }

  int near_match(std::string_view k, double* score_out) const {
    if ((int)k.size() > kMaxFuzzyLen || count_words_sv(k) < kMinimumFuzzyWords) return -1;
    uint8_t kh[27];
    fill_hist27(k, kh);
    int L = (int)k.size();
    int slack = L / 10 + 1;
    int best_first = -1;
    double best_score = 0.0;

    for (int len = std::max(1, L - slack); len <= std::min(kMaxFuzzyLen, L + slack); len++) {
      const auto& plist = fuzzy_pos_[len];
      if (plist.empty()) continue;
      const uint8_t* hbase = fuzzy_hist_[len].data();
      int longest = std::max(L, len);
      int max_d = (int)std::floor((1.0 - kMinimumSimilarity) * longest + 1e-9);
      for (size_t e = 0; e < plist.size(); e++) {
        const uint8_t* ch = hbase + e * 27;
        int diff = 0;
        for (int i = 0; i < 27; i++) diff += std::abs((int)kh[i] - (int)ch[i]);
        if (1.0 - (double)((diff + 1) / 2) / (double)longest < kMinimumSimilarity) continue;
        std::string_view cand = key_at(plist[e]);
        int dist = edit_dist_sv(k, cand, max_d);
        if (dist > max_d) continue;
        double sc = 1.0 - (double)dist / (double)longest;
        if (sc >= kMinimumSimilarity && sc > best_score && tm_words_agree(k, cand)) {
          best_score = sc;
          best_first = plist[e];
        }
      }
    }
    if (best_first >= 0 && score_out) *score_out = best_score;
    return best_first;
  }

  int opening_match(std::string_view k, double* score_out) const {
    if (count_words_sv(k) < 3 || sorted_unique_.empty()) return -1;
    auto it = std::lower_bound(sorted_unique_.begin(), sorted_unique_.end(), k,
                               [&](int32_t pos, std::string_view prefix) {
                                 return key_at(pos) < prefix;
                               });
    int found = -1;
    for (; it != sorted_unique_.end(); ++it) {
      std::string_view cand = key_at(*it);
      if (cand.size() < k.size() || cand.substr(0, k.size()) != k) break;
      if ((double)k.size() < (double)cand.size() * 0.60) continue;
      if (found >= 0) return -1; /* ambiguous prefix -> wait for more letters */
      found = *it;
    }
    if (found >= 0 && score_out) *score_out = (double)k.size() / (double)key_at(found).size();
    return found;
  }
};

/* ================= Catalog Profiles & Per-Line Glossary ================= */

struct TermEntry {
  std::string kind;
  std::string gender;
  std::vector<std::string> names;
  std::vector<std::string> names_lower;
  std::string note;
};

struct GameProfile {
  std::string id;
  std::string name;
  std::string genre;
  std::string style;
  std::vector<std::string> title_ids;
  std::vector<TmPresetRegion> regions;
  std::string prompt;
  std::vector<TermEntry> terms;
};

bool contains_whole_word(const std::string& word, const std::string& text) {
  if (word.empty() || word.size() > text.size()) return false;
  size_t from = 0;
  while (from <= text.size() - word.size()) {
    size_t pos = text.find(word, from);
    if (pos == std::string::npos) return false;
    bool before = pos > 0 && std::isalpha((unsigned char)text[pos - 1]);
    size_t end = pos + word.size();
    bool after = end < text.size() && std::isalpha((unsigned char)text[end]);
    if (!before && !after) return true;
    from = pos + 1;
  }
  return false;
}

std::string build_glossary_block(const GameProfile& gp, const std::string& line,
                                 const std::deque<std::string>& ctx) {
  if (gp.terms.empty()) return "";
  std::string orig = line;
  for (const auto& c : ctx) { orig += '\n'; orig += c; }
  std::string lower = orig;
  for (char& ch : lower) if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);

  std::string block;
  int hits = 0;
  for (const TermEntry& t : gp.terms) {
    bool matched = false;
    for (size_t i = 0; i < t.names.size(); i++) {
      const std::string& nm = t.names[i];
      if (nm.empty()) continue;
      if (t.kind == "term" && nm[0] >= 'A' && nm[0] <= 'Z') {
        if (contains_whole_word(nm, orig)) { matched = true; break; }
      } else {
        if (contains_whole_word(t.names_lower[i], lower)) { matched = true; break; }
      }
    }
    if (matched) {
      if (hits == 0) block = "\nNHÂN VẬT & THUẬT NGỮ TRONG CÂU NÀY:\n";
      block += "- " + t.names[0];
      if (t.gender == "male") block += " (nam)";
      else if (t.gender == "female") block += " (nữ)";
      block += ": " + t.note + "\n";
      if (++hits >= 12) break;
    }
  }
  return block;
}

/* ================= MachineSlang Plain-English Cleanup (for Google Free) ================= */

std::string plain_english_for_mt(const std::string& src) {
  std::string s = trim_str(src);
  if (s.empty()) return s;

  int upper = 0, lower = 0, words = 0;
  bool in_w = false;
  for (unsigned char c : s) {
    if (c >= 'A' && c <= 'Z') { upper++; if (!in_w) { in_w = true; words++; } }
    else if (c >= 'a' && c <= 'z') { lower++; if (!in_w) { in_w = true; words++; } }
    else if (c == ' ' || c == '\t') in_w = false;
  }
  if (words >= 2 && upper >= 4 && lower == 0) {
    bool cap_next = true;
    for (size_t i = 0; i < s.size(); i++) {
      char c = s[i];
      if (c >= 'A' && c <= 'Z') {
        bool lone_i = (c == 'I') && (i == 0 || !std::isalpha((unsigned char)s[i - 1])) &&
                      (i + 1 == s.size() || !std::isalpha((unsigned char)s[i + 1]) || s[i + 1] == '\'');
        if (!cap_next && !lone_i) s[i] = (char)(c + 32);
        cap_next = false;
      } else if (c == '.' || c == '!' || c == '?') {
        cap_next = true;
      }
    }
  }

  static const std::pair<const char*, const char*> kRepl[] = {
    {" gonna ", " going to "}, {" wanna ", " want to "}, {" gotta ", " have to "},
    {" finna ", " going to "}, {" tryna ", " trying to "}, {" lemme ", " let me "},
    {" gimme ", " give me "},  {" outta ", " out of "},    {" lotta ", " lot of "},
    {" kinda ", " kind of "},  {" sorta ", " sort of "},   {" dunno ", " don't know "},
    {" c'mon", " come on"},    {" y'all ", " you all "},   {" ain't ", " is not "},
    {" idk ", " I don't know "}, {" rn ", " right now "},  {" b4 ", " before "},
    {" pls ", " please "},     {" plz ", " please "},      {" thx ", " thanks "},
    {" u ", " you "},          {" ur ", " your "},         {" yr ", " your "},
  };
  std::string padded = " " + s + " ";
  for (const auto& kv : kRepl) {
    std::string needle = kv.first;
    size_t p = 0;
    while (p < padded.size()) {
      size_t hit = std::string::npos;
      for (size_t i = p; i + needle.size() <= padded.size(); i++) {
        bool ok = true;
        for (size_t k = 0; k < needle.size(); k++) {
          char a = padded[i + k];
          if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
          if (a != needle[k]) { ok = false; break; }
        }
        if (ok) { hit = i; break; }
      }
      if (hit == std::string::npos) break;
      padded.replace(hit, needle.size(), kv.second);
      p = hit + strlen(kv.second);
    }
  }
  return trim_str(padded);
}

/* ================= Native PS5 HTTPS Engine (Static Mbed-TLS + AES-NI + Keep-Alive Pool) ================= */

struct HttpResponse {
  int status = 0;
  int err = 0;
  std::string body;
};

struct ParsedUrl {
  bool is_tls = true;
  std::string host;
  std::string port;
  std::string path;
  std::string origin;
};

bool parse_http_url(const std::string& url, ParsedUrl* out) {
  size_t sp = url.find("://");
  std::string rest;
  if (sp != std::string::npos) {
    std::string scheme = url.substr(0, sp);
    for (char& c : scheme) c = (char)std::tolower((unsigned char)c);
    out->is_tls = (scheme != "http");
    rest = url.substr(sp + 3);
  } else {
    out->is_tls = true;
    rest = url;
  }
  size_t sl = rest.find('/');
  std::string hostport = (sl == std::string::npos) ? rest : rest.substr(0, sl);
  out->path = (sl == std::string::npos) ? "/" : rest.substr(sl);
  if (hostport.empty()) return false;

  size_t col = hostport.rfind(':');
  if (col != std::string::npos && hostport.find(']') == std::string::npos) {
    out->host = hostport.substr(0, col);
    out->port = hostport.substr(col + 1);
  } else {
    out->host = hostport;
    out->port = out->is_tls ? "443" : "80";
  }
  if (out->host.empty()) return false;
  out->origin = std::string(out->is_tls ? "https://" : "http://") + out->host + ":" + out->port;
  return true;
}

int tls_bio_send(void* ctx, const unsigned char* buf, size_t len) {
  int fd = *(int*)ctx;
  if (fd < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
  ssize_t r = send(fd, buf, len, 0);
  if (r < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return MBEDTLS_ERR_SSL_WANT_WRITE;
    return -1;
  }
  return (int)r;
}

int tls_bio_recv(void* ctx, unsigned char* buf, size_t len) {
  int fd = *(int*)ctx;
  if (fd < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
  ssize_t r = recv(fd, buf, len, 0);
  if (r == 0) return MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
  if (r < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return MBEDTLS_ERR_SSL_WANT_READ;
    return -1;
  }
  return (int)r;
}

struct KeepAliveConn {
  int fd = -1;
  bool is_tls = true;
  bool ssl_ready = false;
  mbedtls_ssl_context ssl;

  KeepAliveConn() { mbedtls_ssl_init(&ssl); }
  ~KeepAliveConn() { close_now(); }

  void close_now() {
    if (ssl_ready) {
      mbedtls_ssl_free(&ssl);
      mbedtls_ssl_init(&ssl);
      ssl_ready = false;
    }
    if (fd >= 0) {
      close(fd);
      fd = -1;
    }
  }

  void set_timeout(uint32_t timeout_ms) {
    if (fd < 0) return;
    struct timeval tv;
    tv.tv_sec = (long)(timeout_ms / 1000u);
    tv.tv_usec = (long)((timeout_ms % 1000u) * 1000u);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  }

  bool is_usable() {
    if (fd < 0) return false;
    struct pollfd pfd = {fd, POLLIN, 0};
    int pr = poll(&pfd, 1, 0);
    if (pr > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
      /* Server sent FIN or unexpected unread bytes while idle -> recycle cleanly */
      return false;
    }
    return true;
  }

  bool write_all(const char* data, size_t len) {
    size_t off = 0;
    while (off < len) {
      int w = 0;
      if (is_tls) {
        w = mbedtls_ssl_write(&ssl, (const unsigned char*)(data + off), len - off);
        if (w == MBEDTLS_ERR_SSL_WANT_READ || w == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
      } else {
        ssize_t sw = send(fd, data + off, len - off, 0);
        if (sw < 0 && errno == EINTR) continue;
        w = (int)sw;
      }
      if (w <= 0) return false;
      off += (size_t)w;
    }
    return true;
  }

  int read_some(char* dst, size_t cap) {
    for (;;) {
      if (is_tls) {
        int r = mbedtls_ssl_read(&ssl, (unsigned char*)dst, cap);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == 0) return 0;
        return r;
      } else {
        ssize_t sr = recv(fd, dst, cap, 0);
        if (sr < 0 && errno == EINTR) continue;
        return (int)sr;
      }
    }
  }
};

std::mutex g_http_mu;
mbedtls_entropy_context g_tls_entropy;
mbedtls_ctr_drbg_context g_tls_drbg;
mbedtls_ssl_config g_tls_conf;
std::unordered_map<std::string, std::unique_ptr<KeepAliveConn>> g_keepalive_conns;
bool g_http_ready = false;

void init_ps5_https() {
  if (g_http_ready) return;
  mbedtls_entropy_init(&g_tls_entropy);
  mbedtls_ctr_drbg_init(&g_tls_drbg);
  mbedtls_ssl_config_init(&g_tls_conf);

  const char* pers = "psvh_ps5_translator_2.0";
  int rc = mbedtls_ctr_drbg_seed(&g_tls_drbg, mbedtls_entropy_func, &g_tls_entropy,
                                 (const unsigned char*)pers, strlen(pers));
  if (rc != 0) {
    tm_log("https: mbedtls_ctr_drbg_seed lỗi -0x%x", (unsigned)(-rc));
    return;
  }
  rc = mbedtls_ssl_config_defaults(&g_tls_conf, MBEDTLS_SSL_IS_CLIENT,
                                   MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
  if (rc != 0) {
    tm_log("https: mbedtls_ssl_config_defaults lỗi -0x%x", (unsigned)(-rc));
    return;
  }
  mbedtls_ssl_conf_authmode(&g_tls_conf, MBEDTLS_SSL_VERIFY_NONE);
  mbedtls_ssl_conf_rng(&g_tls_conf, mbedtls_ctr_drbg_random, &g_tls_drbg);
  g_http_ready = true;
  tm_log("https: Mbed-TLS AES-NI + Keep-Alive Pool sẵn sàng (100%% độc lập trên PS5)");
}

bool ci_contains(const std::string& hay, const char* needle) {
  std::string h = hay;
  for (char& c : h) c = (char)std::tolower((unsigned char)c);
  return h.find(needle) != std::string::npos;
}

HttpResponse ps5_https_call(int method, const std::string& url,
                            const std::vector<std::pair<std::string, std::string>>& headers,
                            const std::string& post_body, uint32_t timeout_ms = 12000) {
  HttpResponse res;
  if (!g_http_ready) { res.err = -1; return res; }

  ParsedUrl pu;
  if (!parse_http_url(url, &pu)) { res.err = -2; return res; }

  std::lock_guard<std::mutex> lock(g_http_mu);

  for (int try_conn = 0; try_conn < 2; try_conn++) {
    KeepAliveConn* conn = nullptr;
    bool reused = false;
    auto it = g_keepalive_conns.find(pu.origin);
    if (it != g_keepalive_conns.end() && it->second && it->second->is_usable()) {
      conn = it->second.get();
      conn->set_timeout(timeout_ms);
      reused = true;
    } else {
      if (it != g_keepalive_conns.end()) g_keepalive_conns.erase(it);
      if (g_keepalive_conns.size() >= 8) g_keepalive_conns.clear();

      struct addrinfo hints{}, *ai = nullptr;
      hints.ai_family = AF_INET;
      hints.ai_socktype = SOCK_STREAM;
      int gr = getaddrinfo(pu.host.c_str(), pu.port.c_str(), &hints, &ai);
      if (gr != 0 || !ai) { res.err = -0x1000 - gr; return res; }

      int s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
      if (s < 0) { freeaddrinfo(ai); res.err = -errno; return res; }
      int one = 1;
      setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
      struct timeval ctv = {6, 0};
      setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &ctv, sizeof(ctv));
      setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &ctv, sizeof(ctv));

      int cr = connect(s, ai->ai_addr, ai->ai_addrlen);
      int cerr = errno;
      freeaddrinfo(ai);
      if (cr != 0) {
        close(s);
        res.err = -0x2000 - cerr;
        return res;
      }

      auto nc = std::make_unique<KeepAliveConn>();
      nc->fd = s;
      nc->is_tls = pu.is_tls;
      nc->set_timeout(timeout_ms);

      if (pu.is_tls) {
        int sr = mbedtls_ssl_setup(&nc->ssl, &g_tls_conf);
        if (sr != 0) { nc->close_now(); res.err = sr; return res; }
        nc->ssl_ready = true;
        mbedtls_ssl_set_hostname(&nc->ssl, pu.host.c_str());
        mbedtls_ssl_set_bio(&nc->ssl, &nc->fd, tls_bio_send, tls_bio_recv, nullptr);
        while ((sr = mbedtls_ssl_handshake(&nc->ssl)) != 0) {
          if (sr != MBEDTLS_ERR_SSL_WANT_READ && sr != MBEDTLS_ERR_SSL_WANT_WRITE) {
            nc->close_now();
            res.err = sr;
            return res;
          }
        }
      }
      conn = nc.get();
      g_keepalive_conns[pu.origin] = std::move(nc);
    }

    /* Build HTTP/1.1 Keep-Alive request */
    std::string req;
    req.reserve(320 + post_body.size());
    req += (method == kSceHttpMethodPost) ? "POST " : "GET ";
    req += pu.path;
    req += " HTTP/1.1\r\nHost: ";
    req += pu.host;
    req += "\r\nUser-Agent: Mozilla/5.0 (PS5; PSVietHoa-Translator/2.0)\r\n"
           "Accept-Encoding: identity\r\n"
           "Connection: keep-alive\r\n";
    for (const auto& h : headers) {
      req += h.first;
      req += ": ";
      req += h.second;
      req += "\r\n";
    }
    if (method == kSceHttpMethodPost) {
      req += "Content-Length: " + std::to_string(post_body.size()) + "\r\n";
    }
    req += "\r\n";
    if (method == kSceHttpMethodPost && !post_body.empty()) {
      req += post_body;
    }

    if (!conn->write_all(req.data(), req.size())) {
      g_keepalive_conns.erase(pu.origin);
      if (reused && try_conn == 0) continue;
      res.err = -0x3001;
      return res;
    }

    /* Read response headers until \r\n\r\n */
    std::string raw;
    raw.reserve(8192);
    char buf[8192];
    size_t hdr_end = std::string::npos;
    bool read_err = false;
    while (raw.size() < 65536) {
      int n = conn->read_some(buf, sizeof(buf));
      if (n <= 0) { read_err = true; break; }
      raw.append(buf, (size_t)n);
      hdr_end = raw.find("\r\n\r\n");
      if (hdr_end != std::string::npos) break;
    }

    if (hdr_end == std::string::npos) {
      g_keepalive_conns.erase(pu.origin);
      if (reused && try_conn == 0 && raw.empty()) continue;
      res.err = read_err ? -0x3002 : -0x3003;
      return res;
    }

    std::string hdr_block = raw.substr(0, hdr_end);
    std::string rem = raw.substr(hdr_end + 4);

    /* Parse status line: HTTP/1.1 200 OK */
    res.status = 0;
    size_t sp1 = hdr_block.find(' ');
    if (sp1 != std::string::npos) {
      res.status = std::atoi(hdr_block.c_str() + sp1 + 1);
    }

    long long content_len = -1;
    bool is_chunked = false;
    bool conn_close = false;

    size_t ls = 0;
    while (ls < hdr_block.size()) {
      size_t le = hdr_block.find("\r\n", ls);
      std::string line = (le == std::string::npos) ? hdr_block.substr(ls) : hdr_block.substr(ls, le - ls);
      ls = (le == std::string::npos) ? hdr_block.size() : (le + 2);
      size_t col = line.find(':');
      if (col == std::string::npos) continue;
      std::string k = line.substr(0, col);
      for (char& c : k) c = (char)std::tolower((unsigned char)c);
      std::string v = trim_str(line.substr(col + 1));
      if (k == "content-length") {
        content_len = std::atoll(v.c_str());
      } else if (k == "transfer-encoding" && ci_contains(v, "chunked")) {
        is_chunked = true;
      } else if (k == "connection" && ci_contains(v, "close")) {
        conn_close = true;
      }
    }

    res.body.clear();
    if (res.status == 204 || res.status == 304 || content_len == 0) {
      /* Empty body */
    } else if (is_chunked) {
      size_t p = 0;
      auto ensure_bytes = [&](size_t need_total) -> bool {
        while (rem.size() < need_total && rem.size() < 512 * 1024) {
          int n = conn->read_some(buf, sizeof(buf));
          if (n <= 0) return false;
          rem.append(buf, (size_t)n);
        }
        return rem.size() >= need_total;
      };
      bool chunk_done = false;
      while (!chunk_done && res.body.size() < 256 * 1024) {
        size_t crlf = rem.find("\r\n", p);
        while (crlf == std::string::npos) {
          int n = conn->read_some(buf, sizeof(buf));
          if (n <= 0) { conn_close = true; break; }
          rem.append(buf, (size_t)n);
          crlf = rem.find("\r\n", p);
        }
        if (crlf == std::string::npos) break;
        std::string sz_str = rem.substr(p, crlf - p);
        size_t semi = sz_str.find(';');
        if (semi != std::string::npos) sz_str.resize(semi);
        size_t chunk_sz = (size_t)std::strtoull(sz_str.c_str(), nullptr, 16);
        p = crlf + 2;
        if (chunk_sz == 0) {
          /* Consume final \r\n (or optional trailer headers ending in \r\n\r\n) */
          if (!ensure_bytes(p + 2)) conn_close = true;
          chunk_done = true;
          break;
        }
        if (!ensure_bytes(p + chunk_sz + 2)) {
          if (rem.size() > p) res.body.append(rem.data() + p, rem.size() - p);
          conn_close = true;
          break;
        }
        res.body.append(rem.data() + p, chunk_sz);
        p += chunk_sz + 2;
      }
    } else if (content_len > 0) {
      size_t want = (size_t)std::min<long long>(content_len, 256 * 1024);
      res.body = rem;
      while (res.body.size() < want) {
        int n = conn->read_some(buf, std::min(sizeof(buf), want - res.body.size()));
        if (n <= 0) { conn_close = true; break; }
        res.body.append(buf, (size_t)n);
      }
      if (res.body.size() > want) res.body.resize(want);
    } else {
      /* Unknown length: read until peer closes */
      res.body = rem;
      conn_close = true;
      while (res.body.size() < 256 * 1024) {
        int n = conn->read_some(buf, sizeof(buf));
        if (n <= 0) break;
        res.body.append(buf, (size_t)n);
      }
    }

    if (conn_close) {
      g_keepalive_conns.erase(pu.origin);
    }
    res.err = 0;
    return res;
  }
  return res;
}

/* ================= Lightweight UTF-8 / Surrogate-Safe JSON Decoders ================= */

unsigned hex4(const char* p) {
  unsigned v = 0;
  for (int i = 0; i < 4; i++) {
    char c = p[i];
    unsigned d = (c >= '0' && c <= '9') ? (c - '0')
               : (c >= 'a' && c <= 'f') ? (c - 'a' + 10)
               : (c >= 'A' && c <= 'F') ? (c - 'A' + 10) : 0;
    v = (v << 4) | d;
  }
  return v;
}

bool parse_json_str_at(const std::string& j, size_t& pos, std::string* out) {
  while (pos < j.size() && (unsigned char)j[pos] <= ' ') pos++;
  if (pos >= j.size() || j[pos] != '"') return false;
  pos++;
  std::string s;
  while (pos < j.size()) {
    char c = j[pos++];
    if (c == '"') { *out = s; return true; }
    if (c == '\\' && pos < j.size()) {
      char e = j[pos++];
      switch (e) {
        case '"':  s += '"'; break;
        case '\\': s += '\\'; break;
        case '/':  s += '/'; break;
        case 'b':  s += '\b'; break;
        case 'f':  s += '\f'; break;
        case 'n':  s += '\n'; break;
        case 'r':  break;
        case 't':  s += '\t'; break;
        case 'u':
          if (pos + 4 <= j.size()) {
            unsigned cp = hex4(j.c_str() + pos);
            pos += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF && pos + 6 <= j.size() && j[pos] == '\\' && j[pos + 1] == 'u') {
              unsigned lo = hex4(j.c_str() + pos + 2);
              if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                pos += 6;
              }
            }
            append_utf8(s, cp);
          }
          break;
        default: s += e; break;
      }
    } else {
      s += c;
    }
  }
  return false;
}

size_t skip_json_value(const std::string& j, size_t pos) {
  while (pos < j.size() && (unsigned char)j[pos] <= ' ') pos++;
  if (pos >= j.size()) return pos;
  if (j[pos] == '"') {
    std::string dummy;
    parse_json_str_at(j, pos, &dummy);
    return pos;
  }
  if (j[pos] == '{' || j[pos] == '[') {
    char open = j[pos], close = (open == '{') ? '}' : ']';
    int depth = 0;
    while (pos < j.size()) {
      if (j[pos] == '"') {
        std::string dummy;
        parse_json_str_at(j, pos, &dummy);
        continue;
      }
      if (j[pos] == open) depth++;
      else if (j[pos] == close && --depth == 0) return pos + 1;
      pos++;
    }
    return pos;
  }
  while (pos < j.size() && j[pos] != ',' && j[pos] != ']' && j[pos] != '}' && (unsigned char)j[pos] > ' ') pos++;
  return pos;
}

bool decode_google_gtx(const std::string& body, std::string* out) {
  size_t p = 0;
  while (p < body.size() && (unsigned char)body[p] <= ' ') p++;
  if (p >= body.size() || body[p] != '[') return false;
  p++;
  while (p < body.size() && (unsigned char)body[p] <= ' ') p++;
  if (p >= body.size() || body[p] != '[') return false;
  p++;
  std::string acc;
  while (p < body.size()) {
    while (p < body.size() && ((unsigned char)body[p] <= ' ' || body[p] == ',')) p++;
    if (p >= body.size() || body[p] == ']') break;
    if (body[p] != '[') break;
    size_t seg_end = skip_json_value(body, p);
    size_t q = p + 1;
    std::string piece;
    if (parse_json_str_at(body, q, &piece)) acc += piece;
    p = seg_end;
  }
  acc = trim_str(acc);
  if (acc.empty()) return false;
  *out = acc;
  return true;
}

std::string clean_ai_output(std::string s) {
  size_t th = s.find("</think>");
  if (th != std::string::npos) s = s.substr(th + 8);
  s = trim_str(s);
  std::string one;
  one.reserve(s.size());
  bool sp = false;
  for (char c : s) {
    if (c == '\n' || c == '\r' || c == '\t') {
      if (!sp && !one.empty()) { one += ' '; sp = true; }
    } else {
      one += c;
      sp = (c == ' ');
    }
  }
  return trim_str(one);
}

bool decode_gemini(const std::string& body, std::string* out, std::string* err) {
  if (body.find("\"blockReason\"") != std::string::npos) {
    *err = "Gemini chặn nội dung (safety)";
    return false;
  }
  size_t cpos = body.find("\"candidates\"");
  if (cpos == std::string::npos) { *err = "Phản hồi Gemini thiếu candidates"; return false; }
  size_t ppos = body.find("\"parts\"", cpos);
  if (ppos == std::string::npos) { *err = "Gemini không trả về văn bản"; return false; }
  size_t arr = body.find('[', ppos);
  if (arr == std::string::npos) { *err = "Phản hồi parts không hợp lệ"; return false; }
  size_t arr_end = skip_json_value(body, arr);

  std::string acc;
  size_t p = arr + 1;
  while (p < arr_end) {
    while (p < arr_end && ((unsigned char)body[p] <= ' ' || body[p] == ',')) p++;
    if (p >= arr_end || body[p] != '{') break;
    size_t obj_end = skip_json_value(body, p);
    std::string part_obj = body.substr(p, obj_end - p);
    bool is_thought = (part_obj.find("\"thought\":true") != std::string::npos ||
                       part_obj.find("\"thought\": true") != std::string::npos);
    if (!is_thought) {
      size_t tk = part_obj.find("\"text\"");
      if (tk != std::string::npos) {
        size_t col = part_obj.find(':', tk + 6);
        if (col != std::string::npos) {
          size_t q = col + 1;
          std::string t;
          if (parse_json_str_at(part_obj, q, &t)) acc += t;
        }
      }
    }
    p = obj_end;
  }
  acc = clean_ai_output(acc);
  if (acc.empty()) { *err = "Gemini trả về bản dịch rỗng"; return false; }
  *out = acc;
  return true;
}

bool decode_openai_chat(const std::string& body, std::string* out, std::string* err) {
  size_t ch = body.find("\"choices\"");
  if (ch == std::string::npos) { *err = "Phản hồi thiếu choices"; return false; }
  size_t msg = body.find("\"message\"", ch);
  size_t search_from = (msg != std::string::npos) ? msg : ch;
  size_t ck = body.find("\"content\"", search_from);
  if (ck == std::string::npos) { *err = "Phản hồi thiếu content"; return false; }
  size_t col = body.find(':', ck + 9);
  if (col == std::string::npos) { *err = "Định dạng content lỗi"; return false; }
  size_t q = col + 1;
  std::string raw;
  if (!parse_json_str_at(body, q, &raw)) { *err = "Không đọc được chuỗi content"; return false; }
  raw = clean_ai_output(raw);
  if (raw.empty()) { *err = "API trả về bản dịch rỗng"; return false; }
  *out = raw;
  return true;
}

std::string normalize_custom_endpoint(const std::string& raw) {
  std::string u = trim_str(raw);
  if (u.empty()) return "";
  if (u.find("://") == std::string::npos) u = "https://" + u;
  while (!u.empty() && u.back() == '/') u.pop_back();
  const char* sfx = "/chat/completions";
  size_t sl = strlen(sfx);
  if (u.size() < sl || u.compare(u.size() - sl, sl, sfx) != 0) u += sfx;
  return u;
}

std::string http_err_msg(int status, int err, const char* name) {
  char b[160];
  if (status == 401 || status == 403)
    snprintf(b, sizeof b, "%s: Sai API key hoặc chưa cấp quyền (%d)", name, status);
  else if (status == 404)
    snprintf(b, sizeof b, "%s: Không tìm thấy model hoặc endpoint (404)", name);
  else if (status == 429)
    snprintf(b, sizeof b, "%s: Quá giới hạn / hết quota (429)", name);
  else if (status > 0)
    snprintf(b, sizeof b, "%s: Lỗi HTTP %d", name, status);
  else
    snprintf(b, sizeof b, "%s: Lỗi kết nối mạng PS5 (0x%x)", name, (unsigned)err);
  return b;
}

/* ================= Global Translation State ================= */

std::mutex g_tr_mu;
std::string g_vh_dir = TM_ROOT "/viethoa";
std::string g_cache_dir = TM_ROOT "/cache";

std::vector<GameProfile> g_profiles;
std::unordered_map<std::string, size_t> g_id_to_idx;
std::unordered_map<std::string, std::string> g_tid_to_id;
std::unordered_map<std::string, std::string> g_common_ui;

GameProfile g_default_profile{
  "default",
  "Mặc định (Mọi game PS5/PS4)",
  "Hành động / Cốt truyện",
  "modern",
  {},
  {TmPresetRegion{"Phụ đề chính", 268, 832, 1382, 194}},
  "Dịch OCR tiếng Anh trong game trên PS5 sang tiếng Việt tự nhiên, súc tích như phim/game Việt hóa bản quyền.\n"
  "Giữ đúng cảm xúc, sắc thái và mức độ hội thoại gốc; menu/vật phẩm dịch ngắn gọn; nhiệm vụ rõ mục tiêu; giữ nguyên tên riêng, phím bấm và con số.\n"
  "ĐẦU RA BẮT BUỘC: Chỉ xuất duy nhất bản dịch tiếng Việt của câu hiện tại, không giải thích hay thêm Markdown.",
  {}
};

std::string g_active_id = "default";
FrozenMemory g_active_viethoa;
FrozenMemory g_active_cache;
std::deque<std::string> g_recent_ctx;

struct SentLine { std::string text; double at; bool known; };
std::vector<SentLine> g_recent_sent;
int g_last_pos = -1;
double g_last_pos_at = 0;

int g_hits_viethoa = 0;
int g_hits_cache = 0;
int g_hits_online = 0;
int g_errors_online = 0;
float g_last_ms = 0.0f;
std::string g_last_engine = "viethoa";
std::string g_last_match_kind = "";
std::string g_last_error;
bool g_gemini_no_think_cfg = false;

void record_sent_locked(const std::string& text, bool known, double now) {
  g_recent_sent.erase(std::remove_if(g_recent_sent.begin(), g_recent_sent.end(), [&](const SentLine& s) {
    return (now - s.at) >= 10000.0;
  }), g_recent_sent.end());
  g_recent_sent.push_back(SentLine{text, now, known});
}

void append_cache_line_locked(const std::string& src, const std::string& vi) {
  g_active_cache.add_dynamic(src, vi);
  mkdir(TM_ROOT, 0777);
  mkdir(g_cache_dir.c_str(), 0777);
  std::string p = g_cache_dir + "/" + (g_active_id.empty() ? "default" : g_active_id) + ".tsv";
  FILE* f = fopen(p.c_str(), "a");
  if (!f) return;
  std::string s1 = src, s2 = vi;
  for (char& c : s1) if (c == '\t' || c == '\r' || c == '\n') c = ' ';
  for (char& c : s2) if (c == '\t' || c == '\r' || c == '\n') c = ' ';
  fprintf(f, "%s\t%s\n", s1.c_str(), s2.c_str());
  fclose(f);
}

void reload_active_packs_locked(const std::string& id) {
  std::string safe_id = id.empty() ? "default" : id;
  g_active_id = safe_id;
  double t0 = tr_now_ms();
  g_active_viethoa.clear();
  /* Prefer pre-indexed flat binary (.vhbin) -> fallback to .tsv */
  if (!g_active_viethoa.load_vhbin(g_vh_dir + "/" + safe_id + ".vhbin")) {
    g_active_viethoa.load_tsv(g_vh_dir + "/" + safe_id + ".tsv");
  }
  g_active_cache.clear();
  g_active_cache.load_tsv(g_cache_dir + "/" + safe_id + ".tsv");
  g_recent_ctx.clear();
  g_recent_sent.clear();
  g_last_pos = -1;
  tm_log("viethoa: nạp hồ sơ '%s' (%d câu, %d khóa riêng, cache=%d) trong %.1f ms",
         safe_id.c_str(), g_active_viethoa.count(), g_active_viethoa.unique_count(),
         g_active_cache.count(), tr_now_ms() - t0);
}

bool lookup_common_ui_locked(const std::string& src, std::string* vi_out) {
  std::string k = ui_label_key(src);
  if (k.empty()) return false;
  auto it = g_common_ui.find(k);
  if (it != g_common_ui.end()) {
    *vi_out = it->second;
    return true;
  }
  std::string t = trim_str(src);
  size_t slash = t.rfind('/');
  if (slash != std::string::npos && slash > 1 && slash + 1 < t.size()) {
    size_t r = slash + 1;
    while (r < t.size() && t[r] == ' ') r++;
    size_t rend = r;
    while (rend < t.size() && std::isdigit((unsigned char)t[rend])) rend++;
    if (rend == t.size() && rend > r) {
      size_t l = slash;
      while (l > 0 && t[l - 1] == ' ') l--;
      size_t lstart = l;
      while (lstart > 0 && std::isdigit((unsigned char)t[lstart - 1])) lstart--;
      if (lstart < l && lstart > 0) {
        std::string words_k = ui_label_key(t.substr(0, lstart));
        auto wit = g_common_ui.find(words_k);
        if (wit != g_common_ui.end()) {
          *vi_out = wit->second + " " + t.substr(lstart, l - lstart) + " / " + t.substr(r, rend - r);
          return true;
        }
      }
    }
  }
  return false;
}

const GameProfile& current_profile_locked() {
  auto it = g_id_to_idx.find(g_active_id);
  if (it != g_id_to_idx.end() && it->second < g_profiles.size())
    return g_profiles[it->second];
  return g_default_profile;
}

std::string build_user_prompt(const std::string& src, const std::deque<std::string>& ctx) {
  std::string line = src.size() > 1400 ? src.substr(0, 1400) : src;
  if (ctx.empty()) return line;
  std::string p = "Các câu trước chỉ để hiểu ngữ cảnh, không dịch lại:\n";
  for (const auto& c : ctx) {
    p += "- ";
    p += (c.size() > 260 ? c.substr(0, 260) : c);
    p += "\n";
  }
  p += "\nChỉ dịch câu hiện tại sau đây:\n" + line;
  return p;
}

bool call_google_free(const std::string& src, std::string* vi_out, std::string* err_out) {
  std::string plain = plain_english_for_mt(src);
  std::string url = "https://translate.googleapis.com/translate_a/single?client=gtx&sl=auto&tl=vi&dt=t&q=" +
                    url_encode(plain);
  HttpResponse r = ps5_https_call(kSceHttpMethodGet, url, {{"Accept", "application/json"}}, "", 7000);
  if (r.status != 200) {
    *err_out = http_err_msg(r.status, r.err, "Google Free");
    return false;
  }
  if (!decode_google_gtx(r.body, vi_out)) {
    *err_out = "Google Free: Không giải mã được JSON phản hồi";
    return false;
  }
  return true;
}

bool call_gemini(const std::string& key, const std::string& model_in,
                 const std::string& sys_prompt, const std::string& user_prompt,
                 std::string* vi_out, std::string* err_out) {
  std::string model = trim_str(model_in);
  if (model.empty() || model == "gemini-2.5-flash-lite") model = "gemini-3.5-flash-lite";

  for (int attempt = 0; attempt < 3; attempt++) {
    std::string url = "https://generativelanguage.googleapis.com/v1beta/models/" + url_encode(model) + ":generateContent";
    bool add_think = (attempt == 0 && !g_gemini_no_think_cfg &&
                      (model.rfind("gemini-3", 0) == 0 || model.rfind("gemini-2.5", 0) == 0));
    std::string gen_cfg = "{\"maxOutputTokens\":260,\"temperature\":0.2";
    if (add_think) {
      if (model.rfind("gemini-3", 0) == 0)
        gen_cfg += ",\"thinkingConfig\":{\"thinkingLevel\":\"MINIMAL\"}";
      else
        gen_cfg += ",\"thinkingConfig\":{\"thinkingBudget\":0}";
    }
    gen_cfg += "}";

    std::string body =
        "{\"systemInstruction\":{\"parts\":[{\"text\":\"" + json_escape(sys_prompt) + "\"}]},"
        "\"contents\":[{\"role\":\"user\",\"parts\":[{\"text\":\"" + json_escape(user_prompt) + "\"}]}],"
        "\"generationConfig\":" + gen_cfg + ","
        "\"safetySettings\":["
        "{\"category\":\"HARM_CATEGORY_HARASSMENT\",\"threshold\":\"BLOCK_NONE\"},"
        "{\"category\":\"HARM_CATEGORY_HATE_SPEECH\",\"threshold\":\"BLOCK_NONE\"},"
        "{\"category\":\"HARM_CATEGORY_SEXUALLY_EXPLICIT\",\"threshold\":\"BLOCK_NONE\"},"
        "{\"category\":\"HARM_CATEGORY_DANGEROUS_CONTENT\",\"threshold\":\"BLOCK_NONE\"}"
        "]}";

    HttpResponse r = ps5_https_call(kSceHttpMethodPost, url,
                                    {{"Content-Type", "application/json"},
                                     {"Accept", "application/json"},
                                     {"x-goog-api-key", trim_str(key)}},
                                    body, 9000);
    if (r.status == 400 && add_think) {
      g_gemini_no_think_cfg = true;
      continue;
    }
    /* Auto-upgrade retired model names (e.g. gemini-2.5-flash -> gemini-3.5-flash-lite) */
    if (r.status == 404 && model != "gemini-3.5-flash-lite" && model != "gemini-flash-lite-latest") {
      model = "gemini-3.5-flash-lite";
      continue;
    }
    if (r.status == 404 && model == "gemini-3.5-flash-lite") {
      model = "gemini-flash-lite-latest";
      continue;
    }
    if (r.status < 200 || r.status >= 300) {
      *err_out = http_err_msg(r.status, r.err, "Gemini");
      return false;
    }
    return decode_gemini(r.body, vi_out, err_out);
  }
  return false;
}

bool call_groq(const std::string& key, const std::string& model_in,
               const std::string& sys_prompt, const std::string& user_prompt,
               std::string* vi_out, std::string* err_out) {
  std::string model = trim_str(model_in);
  if (model.empty()) model = "llama-3.3-70b-versatile";
  bool is_qwen = model.rfind("qwen/", 0) == 0;
  std::string extra = is_qwen ? ",\"reasoning_effort\":\"none\",\"reasoning_format\":\"hidden\"" : "";
  std::string body =
      "{\"model\":\"" + json_escape(model) + "\","
      "\"messages\":[{\"role\":\"system\",\"content\":\"" + json_escape(sys_prompt) + "\"},"
      "{\"role\":\"user\",\"content\":\"" + json_escape(user_prompt) + "\"}],"
      "\"temperature\":0.2,\"max_completion_tokens\":1024" + extra + "}";

  HttpResponse r = ps5_https_call(kSceHttpMethodPost, "https://api.groq.com/openai/v1/chat/completions",
                                  {{"Content-Type", "application/json"},
                                   {"Accept", "application/json"},
                                   {"Authorization", "Bearer " + trim_str(key)}},
                                  body, 9000);
  if (r.status < 200 || r.status >= 300) {
    *err_out = http_err_msg(r.status, r.err, "Groq");
    return false;
  }
  return decode_openai_chat(r.body, vi_out, err_out);
}

bool call_custom_openai(const std::string& endpoint_in, const std::string& key, const std::string& model_in,
                        const std::string& sys_prompt, const std::string& user_prompt,
                        std::string* vi_out, std::string* err_out) {
  std::string url = normalize_custom_endpoint(endpoint_in);
  if (url.empty()) { *err_out = "Chưa nhập địa chỉ Endpoint API riêng"; return false; }
  std::string model = trim_str(model_in);
  if (model.empty()) { *err_out = "Chưa nhập tên Model cho API riêng"; return false; }

  std::string body =
      "{\"model\":\"" + json_escape(model) + "\","
      "\"messages\":[{\"role\":\"system\",\"content\":\"" + json_escape(sys_prompt) + "\"},"
      "{\"role\":\"user\",\"content\":\"" + json_escape(user_prompt) + "\"}],"
      "\"stream\":false}";

  std::vector<std::pair<std::string, std::string>> hdrs = {
    {"Content-Type", "application/json"},
    {"Accept", "application/json"},
  };
  if (!trim_str(key).empty()) hdrs.push_back({"Authorization", "Bearer " + trim_str(key)});

  HttpResponse r = ps5_https_call(kSceHttpMethodPost, url, hdrs, body, 11000);
  if (r.status < 200 || r.status >= 300) {
    *err_out = http_err_msg(r.status, r.err, "API riêng");
    return false;
  }
  return decode_openai_chat(r.body, vi_out, err_out);
}

}  // namespace

/* ================= Public API ================= */

void tm_tr_init(const char* viethoa_dir, const char* cache_dir) {
  init_ps5_https();

  std::lock_guard<std::mutex> g(g_tr_mu);
  if (viethoa_dir && viethoa_dir[0]) g_vh_dir = viethoa_dir;
  if (cache_dir && cache_dir[0]) g_cache_dir = cache_dir;

  g_profiles.clear();
  g_id_to_idx.clear();
  g_tid_to_id.clear();
  g_common_ui.clear();

  {
    std::string p = g_vh_dir + "/common_ui.tsv";
    FILE* f = fopen(p.c_str(), "r");
    if (f) {
      char line[2048];
      while (fgets(line, sizeof line, f)) {
        char* tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = '\0';
        char* vi = tab + 1;
        vi[strcspn(vi, "\r\n")] = '\0';
        std::string k = ui_label_key(line);
        if (!k.empty() && vi[0]) g_common_ui[k] = vi;
      }
      fclose(f);
    }
  }

  {
    std::string p = g_vh_dir + "/profiles.tsv";
    FILE* f = fopen(p.c_str(), "r");
    if (f) {
      std::string row;
      char chunk[4096];
      auto process_row = [&](const std::string& ln) {
        auto cols = split_char(ln, '\t');
        if (cols.size() < 7) return;
        GameProfile gp;
        gp.id = trim_str(cols[0]);
        gp.name = unescape_tsv(cols[1]);
        gp.genre = unescape_tsv(cols[2]);
        gp.style = trim_str(cols[3]);
        if (!cols[4].empty()) {
          for (const std::string& tid : split_char(cols[4], ',')) {
            std::string t = trim_str(tid);
            if (t.size() >= 9) {
              std::string t9 = t.substr(0, 9);
              gp.title_ids.push_back(t9);
              if (!g_tid_to_id.count(t9)) g_tid_to_id[t9] = gp.id;
            }
          }
        }
        if (!cols[5].empty()) {
          for (const std::string& rs : split_char(cols[5], ';')) {
            auto rc = split_char(rs, ',');
            if (rc.size() >= 5) {
              TmPresetRegion r;
              r.name = rc[0].empty() ? "Phụ đề chính" : rc[0];
              r.x = std::max(0, std::min((int)std::lround(atof(rc[1].c_str()) * 1920.0), 1896));
              r.y = std::max(0, std::min((int)std::lround(atof(rc[2].c_str()) * 1080.0), 1056));
              r.w = std::max(24, std::min((int)std::lround(atof(rc[3].c_str()) * 1920.0), 1920 - r.x));
              r.h = std::max(24, std::min((int)std::lround(atof(rc[4].c_str()) * 1080.0), 1080 - r.y));
              gp.regions.push_back(r);
            }
          }
        }
        if (gp.regions.empty()) gp.regions.push_back(TmPresetRegion{});
        gp.prompt = unescape_tsv(cols[6]);
        if (!gp.id.empty()) {
          g_id_to_idx[gp.id] = g_profiles.size();
          g_profiles.push_back(std::move(gp));
        }
      };

      while (fgets(chunk, sizeof chunk, f)) {
        row += chunk;
        if (!row.empty() && row.back() == '\n') {
          while (!row.empty() && (row.back() == '\n' || row.back() == '\r')) row.pop_back();
          if (!row.empty()) process_row(row);
          row.clear();
        }
      }
      if (!row.empty()) process_row(row);
      fclose(f);
    }
  }

  {
    std::string p = g_vh_dir + "/terms.tsv";
    FILE* f = fopen(p.c_str(), "r");
    if (f) {
      char line[4096];
      int total_terms = 0;
      while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = '\0';
        auto cols = split_char(line, '\t');
        if (cols.size() < 5) continue;
        auto it = g_id_to_idx.find(cols[0]);
        if (it == g_id_to_idx.end()) continue;
        TermEntry te;
        te.kind = cols[1];
        te.gender = cols[2];
        for (const std::string& nm : split_char(unescape_tsv(cols[3]), '|')) {
          std::string t = trim_str(nm);
          if (t.empty()) continue;
          std::string tl = t;
          for (char& ch : tl) if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
          te.names.push_back(t);
          te.names_lower.push_back(tl);
        }
        te.note = unescape_tsv(cols[4]);
        if (!te.names.empty() && !te.note.empty()) {
          g_profiles[it->second].terms.push_back(std::move(te));
          total_terms++;
        }
      }
      fclose(f);
      tm_log("viethoa: đã nạp %zu profile ps5tiengviet, %d thuật ngữ, %zu câu UI chung",
             g_profiles.size(), total_terms, g_common_ui.size());
    }
  }

  reload_active_packs_locked("default");
}

std::string tm_tr_match_title_id(const std::string& ps5_title_id) {
  if (ps5_title_id.size() < 9) return "";
  std::lock_guard<std::mutex> g(g_tr_mu);
  auto it = g_tid_to_id.find(ps5_title_id.substr(0, 9));
  return it != g_tid_to_id.end() ? it->second : "";
}

void tm_tr_set_active_game(const std::string& ps5_title_id, const std::string& forced_catalog_id) {
  std::lock_guard<std::mutex> g(g_tr_mu);
  std::string want = trim_str(forced_catalog_id);
  if (want.empty() || want == "auto") {
    if (ps5_title_id.size() >= 9) {
      auto it = g_tid_to_id.find(ps5_title_id.substr(0, 9));
      if (it != g_tid_to_id.end()) want = it->second;
    }
  }
  if (want.empty()) want = ps5_title_id.empty() ? "default" : ps5_title_id;
  if (want != g_active_id) reload_active_packs_locked(want);
}

bool tm_tr_get_preset_regions(const std::string& catalog_id, std::vector<TmPresetRegion>* out) {
  if (!out) return false;
  std::lock_guard<std::mutex> g(g_tr_mu);
  auto it = g_id_to_idx.find(catalog_id);
  if (it == g_id_to_idx.end()) return false;
  *out = g_profiles[it->second].regions;
  return !out->empty();
}

bool tm_tr_needs_translation(const std::string& text) {
  int ascii_letters = 0, vi_unique = 0, lat_acc = 0;
  for (size_t i = 0; i < text.size();) {
    unsigned cp = next_utf8(text, i);
    if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z')) ascii_letters++;
    else if (is_vi_unique_cp(cp)) vi_unique++;
    else if (is_latin_accented_cp(cp)) lat_acc++;
  }
  if (vi_unique >= 1) return false;
  if (lat_acc >= 2 && (ascii_letters + lat_acc) <= 12) return false;
  return (ascii_letters + lat_acc) >= 2;
}

bool tm_tr_is_fragment_of_recent(const std::string& piece) {
  double now = tr_now_ms();
  std::lock_guard<std::mutex> g(g_tr_mu);
  for (const SentLine& s : g_recent_sent) {
    if ((now - s.at) < 10000.0 && tm_is_fragment(piece, s.text, s.known))
      return true;
  }
  return false;
}

void tm_tr_clear_context() {
  std::lock_guard<std::mutex> g(g_tr_mu);
  g_recent_ctx.clear();
  g_recent_sent.clear();
  g_last_pos = -1;
}

void tm_tr_translate(const std::string& src, const TmTrConfig& cfg, bool push_context, TmTrResult* out) {
  if (!out) return;
  *out = TmTrResult{};
  double t0 = tr_now_ms();
  std::string clean_src = trim_str(src);
  if (clean_src.empty()) {
    out->ok = true;
    out->text = "";
    out->source = "orig";
    out->match_kind = "orig";
    return;
  }

  if (cfg.mode == TM_TR_OFF || !tm_tr_needs_translation(clean_src)) {
    out->ok = true;
    out->translated = false;
    out->text = clean_src;
    out->source = (cfg.mode == TM_TR_OFF) ? "vi_ready" : "orig";
    out->match_kind = out->source;
    out->elapsed_ms = (float)(tr_now_ms() - t0);
    return;
  }

  std::string sys_prompt;
  std::string user_prompt;

  /* 1. Tier 1 & Tier 2: 1:1 Console Translator FrozenMemory Compare-Text Lookup */
  {
    std::lock_guard<std::mutex> g(g_tr_mu);
    if (!trim_str(cfg.catalog_id).empty() && cfg.catalog_id != "auto" && cfg.catalog_id != g_active_id) {
      reload_active_packs_locked(cfg.catalog_id);
    }

    int after = (g_last_pos >= 0 && (t0 - g_last_pos_at) < 30000.0) ? g_last_pos : -1;
    std::string hit;

    if (lookup_common_ui_locked(clean_src, &hit)) {
      g_hits_viethoa++;
      g_last_engine = "viethoa";
      g_last_match_kind = "ui";
      g_last_ms = (float)(tr_now_ms() - t0);
      out->ok = true;
      out->translated = true;
      out->text = hit;
      out->source = "viethoa";
      out->match_kind = "ui";
      out->score = 2.0;
      out->elapsed_ms = g_last_ms;
      return;
    }

    MemMatch mm;
    if (g_active_viethoa.find(clean_src, after, &mm)) {
      g_hits_viethoa++;
      g_last_engine = "viethoa";
      g_last_match_kind = mm.kind;
      g_last_pos = mm.pos;
      g_last_pos_at = t0;
      g_last_ms = (float)(tr_now_ms() - t0);
      if (push_context) {
        record_sent_locked(mm.known, true, t0);
        g_recent_ctx.push_back(clean_src + " => " + mm.vi);
        while (g_recent_ctx.size() > 4) g_recent_ctx.pop_front();
      }
      out->ok = true;
      out->translated = true;
      out->script_pos = mm.pos;
      out->score = mm.score;
      out->matched_key = mm.known;
      out->match_kind = mm.kind;
      out->text = mm.vi;
      out->source = "viethoa";
      out->elapsed_ms = g_last_ms;
      return;
    }

    if (g_active_cache.find(clean_src, -1, &mm)) {
      g_hits_cache++;
      g_last_engine = "cache";
      g_last_match_kind = mm.kind;
      g_last_ms = (float)(tr_now_ms() - t0);
      if (push_context) {
        record_sent_locked(clean_src, false, t0);
        g_recent_ctx.push_back(clean_src + " => " + mm.vi);
        while (g_recent_ctx.size() > 4) g_recent_ctx.pop_front();
      }
      out->ok = true;
      out->translated = true;
      out->script_pos = mm.pos;
      out->score = mm.score;
      out->matched_key = mm.known;
      out->match_kind = "cache";
      out->text = mm.vi;
      out->source = "cache";
      out->elapsed_ms = g_last_ms;
      return;
    }

    if (cfg.mode == TM_TR_OFFLINE_ONLY) {
      out->ok = false;
      out->translated = false;
      out->text = clean_src;
      out->source = "offline_miss";
      out->match_kind = "miss";
      out->error = "Chưa có câu này trong gói Việt Hóa offline";
      out->elapsed_ms = (float)(tr_now_ms() - t0);
      return;
    }

    const GameProfile& gp = current_profile_locked();
    sys_prompt = gp.prompt + build_glossary_block(gp, clean_src, g_recent_ctx);
    if (!trim_str(cfg.extra_prompt).empty())
      sys_prompt += "\nGHI CHÚ THÊM CỦA NGƯỜI CHƠI:\n" + trim_str(cfg.extra_prompt);
    user_prompt = build_user_prompt(clean_src, g_recent_ctx);
  }

  /* 2. Tier 3: Native PS5 HTTPS Online Translation */
  std::string prov = trim_str(cfg.provider);
  if (prov.empty()) prov = "auto";

  std::vector<std::string> chain;
  if (prov == "auto") {
    if (!trim_str(cfg.gemini_key).empty()) chain.push_back("gemini");
    if (!trim_str(cfg.groq_key).empty()) chain.push_back("groq");
    if (!trim_str(cfg.custom_endpoint).empty() && !trim_str(cfg.custom_key).empty()) chain.push_back("custom");
    chain.push_back("google_free");
  } else {
    chain.push_back(prov);
  }

  std::string vi, err, used_prov;
  bool ok = false;
  for (const std::string& p : chain) {
    err.clear();
    if (p == "gemini") {
      if (trim_str(cfg.gemini_key).empty()) { err = "Chưa nhập Gemini API Key"; continue; }
      ok = call_gemini(cfg.gemini_key, cfg.gemini_model, sys_prompt, user_prompt, &vi, &err);
    } else if (p == "groq") {
      if (trim_str(cfg.groq_key).empty()) { err = "Chưa nhập Groq API Key"; continue; }
      ok = call_groq(cfg.groq_key, cfg.groq_model, sys_prompt, user_prompt, &vi, &err);
    } else if (p == "custom") {
      ok = call_custom_openai(cfg.custom_endpoint, cfg.custom_key, cfg.custom_model, sys_prompt, user_prompt, &vi, &err);
    } else {
      ok = call_google_free(clean_src, &vi, &err);
    }
    if (ok && !vi.empty()) { used_prov = p; break; }
  }

  float elapsed = (float)(tr_now_ms() - t0);
  {
    std::lock_guard<std::mutex> g(g_tr_mu);
    g_last_ms = elapsed;
    if (ok && !vi.empty()) {
      g_hits_online++;
      g_last_engine = used_prov;
      g_last_match_kind = "online";
      g_last_error.clear();
      append_cache_line_locked(clean_src, vi);
      if (push_context) {
        record_sent_locked(clean_src, false, tr_now_ms());
        g_recent_ctx.push_back(clean_src + " => " + vi);
        while (g_recent_ctx.size() > 4) g_recent_ctx.pop_front();
      }
    } else {
      g_errors_online++;
      g_last_error = err;
    }
  }

  if (ok && !vi.empty()) {
    out->ok = true;
    out->translated = true;
    out->text = vi;
    out->source = used_prov;
    out->match_kind = "online";
    out->elapsed_ms = elapsed;
  } else {
    out->ok = false;
    out->translated = false;
    out->text = clean_src;
    out->source = "error";
    out->match_kind = "error";
    out->error = err.empty() ? "Không dịch được" : err;
    out->elapsed_ms = elapsed;
  }
}

/* Live Compare-Text Test & 1:1 TranslationMemoryChecks Suite on PS5 */
std::string tm_tr_compare_test_json(const std::string& query, int after_pos, bool run_suite) {
  std::lock_guard<std::mutex> g(g_tr_mu);
  char b[512];
  if (!run_suite) {
    double t0 = tr_now_ms();
    int use_after = after_pos >= 0 ? after_pos : g_last_pos;
    std::string ui_hit;
    if (lookup_common_ui_locked(query, &ui_hit)) {
      snprintf(b, sizeof b, "{\"ok\":true,\"hit\":true,\"kind\":\"ui\",\"pos\":-1,\"score\":2.0,\"ms\":%.3f,",
               tr_now_ms() - t0);
      return std::string(b) + "\"key\":\"" + json_escape(ui_label_key(query)) +
             "\",\"vi\":\"" + json_escape(ui_hit) + "\"}";
    }
    MemMatch mm;
    bool hit = g_active_viethoa.find(query, use_after, &mm);
    double ms = tr_now_ms() - t0;
    snprintf(b, sizeof b, "{\"ok\":true,\"hit\":%s,\"kind\":\"%s\",\"pos\":%d,\"score\":%.3f,\"ms\":%.3f,",
             hit ? "true" : "false", hit ? mm.kind : "miss", hit ? mm.pos : -1, hit ? mm.score : 0.0, ms);
    return std::string(b) + "\"query_key\":\"" + json_escape(tm_mem_key(query)) +
           "\",\"matched_key\":\"" + json_escape(mm.known) +
           "\",\"vi\":\"" + json_escape(mm.vi) +
           "\",\"pack_id\":\"" + json_escape(g_active_id) +
           "\",\"pack_lines\":" + std::to_string(g_active_viethoa.count()) + "}";
  }

  /* Run 1:1 Console Translator TranslationMemoryChecks unit suite + live pack benchmark on PS5! */
  int total = 0, passed = 0;
  std::string details = "[";
  auto add_case = [&](const char* name, bool ok, const std::string& info) {
    if (total > 0) details += ",";
    total++;
    if (ok) passed++;
    details += "{\"name\":\"" + json_escape(name) + "\",\"ok\":" + (ok ? "true" : "false") +
               ",\"info\":\"" + json_escape(info) + "\"}";
  };

  /* Build fixture memory matching TranslationMemoryChecks.cs */
  FrozenMemory fx;
  fx.add_dynamic("Hello there.", "Xin chào.");
  fx.add_dynamic("Nasty wound. Run into a drowner?", "Vết thương tệ nhỉ.");
  fx.add_dynamic("Listen, we can work this out man to man. I give you gold, you don't turn me in.", "Nghe đây.");
  fx.add_dynamic("There is a conflict in key bindings.", "Phím được chọn bị trùng");
  fx.add_dynamic("Bean wants something taken care of", "Bean muốn xử lý một việc");
  fx.add_dynamic("But what I don't understand is...", "Điều ta không hiểu là...");
  fx.add_dynamic("Stay with me.", "Ở bên tôi.");
  fx.add_dynamic("Something far away in another chapter.", "Một cảnh khác.");
  fx.add_dynamic("Stay with me.", "Đi sát tao.");

  MemMatch m;
  /* Case 1: Key folding (1/|/!->l, 0->o, 5->s, rn->m, Speaker: strip) */
  std::string k1 = tm_mem_key("Wukong: There is a confl1ct in key bindlngs.");
  std::string k2 = tm_mem_key("He1p rne 0ut!");
  add_case("Gộp ký tự OCR nhầm (1/l, 0/o, 5/s, rn/m, Tên:)",
           k1 == "there is a confllct in key bindlngs" && k2 == "help me outl",
           k1 + " | " + k2);

  /* Case 2: Near match despite OCR mistakes */
  bool c2 = fx.find("Wukong: There is a confl1ct in key bindlngs", -1, &m) && m.vi == "Phím được chọn bị trùng";
  add_case("So khớp mờ (Near >= 90%) câu dài bị lỗi OCR", c2, m.vi);

  /* Case 3: WordsAgree prevents wrong proper name ("Brian" != "Bean") */
  bool c3 = !fx.find("Brian wants something taken care of", -1, &m);
  add_case("Chặn nhầm tên riêng (WordsAgree: Brian vs Bean)", c3, c3 ? "Đã chặn đúng" : "Bị nhầm");

  /* Case 4: Opening fade-in prefix (>= 60% unique prefix) */
  bool c4 = fx.find("But what I don't unde", -1, &m) && m.vi == "Điều ta không hiểu là...";
  add_case("Bắt sớm phụ đề đang hiện dần (Opening >= 60%)", c4, m.vi);

  /* Case 5: Conversation Following [-3..+15] rescues heavy OCR corruption (75%) */
  MemMatch m_prev;
  fx.find("Nasty wound. Run into a drowner?", -1, &m_prev);
  bool c5_no_ctx = !fx.find("Listen, we can wark this aut man ta man", -1, &m);
  bool c5_ctx = fx.find("Listen, we can wark this aut man ta man", m_prev.pos, &m) && m.vi == "Nghe đây.";
  add_case("Bám mạch hội thoại kế tiếp (Following 75% + trailing junk)", c5_no_ctx && c5_ctx, m.vi);

  /* Case 6: Closest script position disambiguates duplicate English lines */
  MemMatch m_early, m_late;
  fx.find("Stay with me.", 5, &m_early);
  fx.find("Stay with me.", 8, &m_late);
  add_case("Chọn bản dịch đúng ngữ cảnh cảnh phim (Closest Position)",
           m_early.vi == "Ở bên tôi." && m_late.vi == "Đi sát tao.",
           m_early.vi + " / " + m_late.vi);

  /* Case 7: IsFragment drops fading subtitle pieces */
  const std::string full_ln = "to threaten me to obey and serve once more. Hmm, I understand that too.";
  bool c7 = tm_is_fragment("nce more. Hmm, 1 ur / hat too.", full_ln, false) &&
            !tm_is_fragment("How far to the Goh mart?", "Can we stop by the Goh mart?", false);
  add_case("Lọc mảnh chữ đang mờ đi (IsFragment)", c7, c7 ? "Chuẩn 1:1" : "Lỗi");

  /* Benchmark on active game pack (e.g. 629,280 lines of GTA VI!) */
  int bench_n = 0, bench_hits = 0;
  double bench_ms = 0.0;
  if (g_active_viethoa.count() > 0) {
    int cnt = g_active_viethoa.count();
    int trials = std::min(400, cnt);
    uint32_t rng = 20261212u;
    double bt0 = tr_now_ms();
    for (int i = 0; i < trials; i++) {
      rng = rng * 1664525u + 1013904223u;
      int p = (int)(rng % (uint32_t)cnt);
      std::string k(g_active_viethoa.key_at(p));
      if (k.size() >= 18 && (i % 3) == 1) {
        /* Inject a realistic 1-char OCR typo on 4+ word lines */
        if (count_words_sv(k) >= 4) {
          size_t mid = k.size() / 2;
          if (k[mid] != ' ') k[mid] = (k[mid] == 'e') ? 'a' : 'e';
        }
      }
      MemMatch bm;
      if (g_active_viethoa.find(k, (i % 2 == 0) ? std::max(0, p - 1) : -1, &bm)) bench_hits++;
      bench_n++;
    }
    bench_ms = tr_now_ms() - bt0;
    char bi[192];
    snprintf(bi, sizeof bi, "%d/%d khớp trên gói %s (%d câu) — trung bình %.3f ms/câu",
             bench_hits, bench_n, g_active_id.c_str(), cnt, bench_ms / std::max(1, bench_n));
    add_case("Benchmark thực tế trên PS5", bench_hits >= (bench_n * 95) / 100, bi);
  }
  details += "]";

  snprintf(b, sizeof b,
           "{\"ok\":true,\"passed\":%d,\"total\":%d,\"pack_id\":\"%s\",\"pack_lines\":%d,"
           "\"bench_queries\":%d,\"bench_hits\":%d,\"avg_ms\":%.4f,\"cases\":",
           passed, total, json_escape(g_active_id).c_str(), g_active_viethoa.count(),
           bench_n, bench_hits, bench_n ? (bench_ms / bench_n) : 0.0);
  return std::string(b) + details + "}";
}

TmTrStats tm_tr_stats() {
  std::lock_guard<std::mutex> g(g_tr_mu);
  const GameProfile& gp = current_profile_locked();
  TmTrStats s;
  s.http_ready = g_http_ready;
  s.catalog_games = (int)g_profiles.size();
  s.active_viethoa_lines = g_active_viethoa.count();
  s.active_unique_keys = g_active_viethoa.unique_count();
  s.active_cache_lines = g_active_cache.count();
  s.common_ui_lines = (int)g_common_ui.size();
  s.hits_viethoa = g_hits_viethoa;
  s.hits_cache = g_hits_cache;
  s.hits_online = g_hits_online;
  s.errors_online = g_errors_online;
  s.last_script_pos = g_last_pos;
  s.last_ms = g_last_ms;
  s.active_id = g_active_id;
  s.active_name = gp.name;
  s.active_genre = gp.genre;
  s.last_engine = g_last_engine;
  s.last_match_kind = g_last_match_kind;
  s.last_error = g_last_error;
  return s;
}

std::string tm_tr_catalog_json() {
  std::string path;
  {
    std::lock_guard<std::mutex> g(g_tr_mu);
    path = g_vh_dir + "/catalog_ui.json";
  }
  FILE* f = fopen(path.c_str(), "rb");
  if (f) {
    std::string data;
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) data.append(buf, n);
    fclose(f);
    if (!data.empty()) return data;
  }
  return "{\"revision\":0,\"count\":0,\"games\":[]}";
}

bool tm_tr_save_custom_tsv(const std::string& catalog_id, const std::string& tsv_body, int* lines_out, std::string* err_out) {
  std::string id;
  for (char c : catalog_id) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')
      id += c;
  }
  if (id.empty()) {
    if (err_out) *err_out = "Mã hồ sơ game không hợp lệ";
    return false;
  }
  size_t p = 0;
  int valid_lines = 0;
  std::string clean_tsv;
  clean_tsv.reserve(tsv_body.size());
  while (p < tsv_body.size()) {
    size_t nl = tsv_body.find('\n', p);
    std::string ln = (nl == std::string::npos) ? tsv_body.substr(p) : tsv_body.substr(p, nl - p);
    if (!ln.empty() && ln.back() == '\r') ln.pop_back();
    size_t tab = ln.find('\t');
    if (tab != std::string::npos && tab > 0 && tab + 1 < ln.size()) {
      clean_tsv += ln + "\n";
      valid_lines++;
    }
    if (nl == std::string::npos) break;
    p = nl + 1;
  }
  if (valid_lines == 0) {
    if (err_out) *err_out = "File TSV không có dòng 'English<TAB>Tiếng Việt' hợp lệ";
    return false;
  }
  std::lock_guard<std::mutex> g(g_tr_mu);
  mkdir(TM_ROOT, 0777);
  mkdir(g_vh_dir.c_str(), 0777);
  std::string out_path = g_vh_dir + "/" + id + ".tsv";
  FILE* f = fopen(out_path.c_str(), "wb");
  if (!f) {
    if (err_out) *err_out = "Không ghi được file vào /data/thuyetminh/viethoa";
    return false;
  }
  fwrite(clean_tsv.data(), 1, clean_tsv.size(), f);
  fclose(f);
  if (id == g_active_id) reload_active_packs_locked(id);
  if (lines_out) *lines_out = valid_lines;
  tm_log("viethoa: đã lưu gói TSV '%s' (%d dòng)", id.c_str(), valid_lines);
  return true;
}

std::string tm_tr_mask_key(const std::string& key) {
  std::string k = trim_str(key);
  if (k.empty()) return "";
  if (k.size() <= 8) return "****";
  return k.substr(0, 4) + "..." + k.substr(k.size() - 4);
}
