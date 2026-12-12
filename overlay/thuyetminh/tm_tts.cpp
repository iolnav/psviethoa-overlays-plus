/* Thuyet Minh: Fast Zero-Delay Vietnamese TTS on ONNX Runtime + PS5 sceAudioOut.
 *
 * 3 Single-Pass / 2-Step Zero-Delay Engines (VieNeu Nano removed):
 *   1. Kokoro-Vietnamese-Lite (12.76 MB .ort, 24 kHz, 1-pass ~130-400 ms, 2 studio voices)
 *   2. Trà Đá TTS 10M         (38.2 MB .ort,  24 kHz, 2-step ~80-180 ms, 11 voices incl. Southern VN)
 *   3. Piper VITS Vietnamese  (77.8 MB .ort,  22.05 kHz, 1-pass ~380 ms, 6 voices incl. Yến Nhi South)
 *
 * Audio output resamples cleanly (22050/24000 Hz -> 48000 Hz stereo S16) and streams
 * over 127.0.0.1:8391 to SceShellUI's HDMI audio bridge (mixes cleanly over any game).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "tm_tts.h"
#include "tm_service.h"

#include <onnxruntime_cxx_api.h>
#include <ps5/kernel.h>

#include <arpa/inet.h>
#include <dlfcn.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

constexpr int   kSpkDim       = 192;
constexpr int   kStyleTokens  = 50;
constexpr int   kStyleDim     = 256;
constexpr int   kStyleElems   = kStyleTokens * kStyleDim;
constexpr int   kLatentCh     = 144;
constexpr float kFlowFps      = 15.625f;
constexpr float kMaxChunkSec  = 15.0f;
constexpr int   kMinFrames    = 2;
constexpr int   kFlowSteps    = 5;     /* 5 steps sway=-1, CFG 3.0 on steps 0..3 -> ~0.7s streaming phrase */
constexpr float kFlowSway     = -1.0f;
constexpr float kFlowCfg      = 3.0f;
constexpr int   kSampleRate   = 24000;
constexpr int   kOutRate      = 48000;
constexpr int   kAudioGrain   = 1024;  /* 21.3 ms @ 48 kHz */
constexpr int   kTradaLatDim  = 32;
constexpr int   kTradaEncDim  = 256;
constexpr int   kTradaNfft    = 1920;
constexpr int   kTradaHop     = 480;
constexpr int   kTradaBins    = kTradaNfft / 2 + 1; /* 961 */

struct VocabEntry { const char* sym; int id; };
const VocabEntry kVieNeuVocab[] = {
    {"<pad>", 0}, {"<bos>", 1}, {"<eos>", 2},
    {" ", 3}, {"!", 4}, {",", 5}, {"-", 6}, {".", 7},
    {"1", 8}, {"2", 9}, {"4", 10}, {"5", 11}, {"6", 12}, {"7", 13}, {"?", 14},
    {"a", 15}, {"b", 16}, {"c", 17}, {"d", 18}, {"e", 19}, {"f", 20}, {"h", 21},
    {"i", 22}, {"j", 23}, {"k", 24}, {"l", 25}, {"m", 26}, {"n", 27}, {"o", 28},
    {"p", 29}, {"s", 30}, {"t", 31}, {"u", 32}, {"v", 33}, {"w", 34}, {"x", 35},
    {"y", 36}, {"z", 37},
    {"æ", 38}, {"ð", 39}, {"ŋ", 40}, {"ɐ", 41}, {"ɑ", 42}, {"ɔ", 43}, {"ɗ", 44},
    {"ə", 45}, {"ɚ", 46}, {"ɛ", 47}, {"ɜ", 48}, {"ɡ", 49}, {"ɣ", 50}, {"ɪ", 51},
    {"ɲ", 52}, {"ɹ", 53}, {"ɾ", 54}, {"ʃ", 55}, {"ʊ", 56}, {"ʌ", 57}, {"ʐ", 58},
    {"ʒ", 59}, {"ˈ", 60}, {"ˌ", 61}, {"ː", 62}, {"̪", 63}, {"θ", 64}, {"ᵻ", 65},
    {"ʔ", 66}, {"̩", 67}, {"̃", 68}, {"ʲ", 69}, {"ɬ", 70}, {"r", 71},
    {"①", 72}, {"②", 73}, {"③", 74}, {"④", 75}, {"⑤", 76}, {"⑥", 77}, {"⑦", 78},
    {"⑧", 79}, {"⑨", 80},
};

enum EngineKind {
  ENG_KOKORO = 0,
  ENG_TRADA  = 1,
  ENG_PIPER  = 2,
  ENG_VIENEU = 3,
};

struct Voice {
  std::string id;
  std::string name;
  std::string gender;
  std::string desc;
  EngineKind engine = ENG_KOKORO;
  int kokoro_vid = 0;
  int piper_sid = 0;
  float piper_pitch = 1.0f;
  float piper_rate = 1.0f;
  float spk[kSpkDim] = {};
  float style[kStyleElems] = {};
};

struct SpeechJob {
  std::string text;
  std::string voice;
  float speed;
  int volume;
};

/* ----------------------------------------------------------- sceAudioOut */

typedef int (*fn_audio_init_t)(void);
typedef int (*fn_audio_open_t)(int32_t user_id, int32_t type, int32_t index,
                               uint32_t len, uint32_t freq, uint32_t param);
typedef int (*fn_audio_output_t)(int32_t handle, const void* ptr);
typedef int (*fn_audio_setvol_t)(int32_t handle, uint32_t flag, int32_t* vol);
typedef int (*fn_audio_close_t)(int32_t handle);
typedef int (*fn_audio_getfocus_t)(int32_t* pid);
typedef int (*fn_audio_attach_t)(int32_t pid);
typedef int (*fn_audio_portstate_t)(int32_t handle, void* state);
typedef int (*fn_audio_sysopen_t)(int32_t user_id, int32_t type, int32_t index,
                                  uint32_t len, uint32_t freq, uint32_t param);

extern "C" {
typedef struct {
  uint32_t app_id;
  uint64_t unknown1;
  char title_id[14];
  char padding[0x60];
} tm_tts_app_info_t;
int sceKernelGetAppInfo(pid_t pid, tm_tts_app_info_t* info);
}

static pid_t find_game_or_shell_pid(bool want_shell) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
  size_t sz = 0;
  if (sysctl(mib, 4, nullptr, &sz, nullptr, 0) != 0 || !sz) return -1;
  sz += sz / 4;
  std::vector<char> buf(sz);
  if (sysctl(mib, 4, buf.data(), &sz, nullptr, 0) != 0) return -1;
  for (char* p = buf.data(); p < buf.data() + sz;) {
    auto* ki = (struct kinfo_proc*)p;
    if (ki->ki_structsize <= 0) break;
    p += ki->ki_structsize;
    if (want_shell) {
      if (strcmp(ki->ki_comm, "SceShellUI") == 0) return ki->ki_pid;
    } else {
      tm_tts_app_info_t ai{};
      if (sceKernelGetAppInfo(ki->ki_pid, &ai) == 0 && ai.title_id[0] &&
          strncmp(ai.title_id, "NPXS", 4) != 0) {
        return ki->ki_pid;
      }
    }
  }
  return -1;
}

struct AudioOut {
  void* lib = nullptr;
  fn_audio_init_t init = nullptr;
  fn_audio_open_t open = nullptr;
  fn_audio_sysopen_t sysopen = nullptr;
  fn_audio_output_t output = nullptr;
  fn_audio_setvol_t setvol = nullptr;
  fn_audio_close_t fn_close = nullptr;
  fn_audio_getfocus_t getfocus = nullptr;
  fn_audio_attach_t attach = nullptr;
  fn_audio_portstate_t portstate = nullptr;
  int32_t handle = -1;
  int32_t attached_pid = -1;

  void attach_focus() {
    if (!attach) return;
    int32_t cand[3] = {-1, -1, -1};
    cand[0] = (int32_t)find_game_or_shell_pid(false);
    cand[1] = (int32_t)find_game_or_shell_pid(true);
    if (getfocus) getfocus(&cand[2]);
    for (int32_t fpid : cand) {
      if (fpid <= 0) continue;
      if (fpid == attached_pid) return;
      int arc = attach(fpid);
      tm_log("TTS audio: attach pid=%d rc=0x%x", (int)fpid, (unsigned)arc);
      if (arc == 0) { attached_pid = fpid; return; }
    }
  }

  bool ensure_open() {
    uint64_t old_auth = kernel_get_ucred_authid(getpid());
    kernel_set_ucred_authid(getpid(), 0x4801000000000013ULL);
    if (!lib) {
      const char* names[] = {
          "libSceAudioOut.sprx",
          "/system/common/lib/libSceAudioOut.sprx",
          "libSceAudioOut.prx",
          "libSceAudioOut.so",
      };
      for (const char* n : names) {
        lib = dlopen(n, RTLD_NOW);
        if (lib) { tm_log("TTS audio: dlopen(%s) ok", n); break; }
      }
      if (!lib) {
        tm_log("TTS audio: dlopen libSceAudioOut failed: %s", dlerror() ? dlerror() : "?");
        if (old_auth) kernel_set_ucred_authid(getpid(), old_auth);
        return false;
      }
      init      = (fn_audio_init_t)dlsym(lib, "sceAudioOutInit");
      open      = (fn_audio_open_t)dlsym(lib, "sceAudioOutOpen");
      sysopen   = (fn_audio_sysopen_t)dlsym(lib, "sceAudioOutSysOpen");
      output    = (fn_audio_output_t)dlsym(lib, "sceAudioOutOutput");
      setvol    = (fn_audio_setvol_t)dlsym(lib, "sceAudioOutSetVolume");
      fn_close  = (fn_audio_close_t)dlsym(lib, "sceAudioOutClose");
      getfocus  = (fn_audio_getfocus_t)dlsym(lib, "sceAudioOutGetFocusEnablePid");
      attach    = (fn_audio_attach_t)dlsym(lib, "sceAudioOutAttachToApplicationByPid");
      portstate = (fn_audio_portstate_t)dlsym(lib, "sceAudioOutGetPortState");
      if (!open || !output) {
        if (old_auth) kernel_set_ucred_authid(getpid(), old_auth);
        return false;
      }
      if (init) init();
    }
    attach_focus();
    if (handle >= 0) {
      if (old_auth) kernel_set_ucred_authid(getpid(), old_auth);
      return true;
    }
    int32_t init_uid = -1;
    if (void* ulib = dlopen("libSceUserService.sprx", RTLD_NOW)) {
      typedef int (*fn_uinit_t)(const void*);
      typedef int (*fn_uget_t)(int32_t*);
      auto uinit = (fn_uinit_t)dlsym(ulib, "sceUserServiceInitialize");
      auto uget  = (fn_uget_t)dlsym(ulib, "sceUserServiceGetInitialUser");
      if (uinit) uinit(nullptr);
      if (uget) uget(&init_uid);
    }
    int32_t users[2] = {255, init_uid};
    const int32_t types[] = {127, 0, 1, 2, 5};
    int32_t fallback_h = -1;
    for (int use_sys = 1; use_sys >= 0; use_sys--) {
      fn_audio_open_t fn = use_sys ? sysopen : open;
      if (!fn) continue;
      for (int ui = 0; ui < 2; ui++) {
        int32_t u = users[ui];
        if (u < 0) continue;
        for (int32_t t : types) {
          int32_t h = fn(u, t, 0, kAudioGrain, kOutRate, 1);
          if (h < 0) continue;
          uint16_t st[16] = {};
          if (portstate) portstate(h, st);
          if (st[0] != 0) {
            handle = h;
            if (fallback_h >= 0 && fn_close) fn_close(fallback_h);
            if (setvol) { int32_t vol[2] = {32768, 32768}; setvol(handle, 0x3, vol); }
            if (old_auth) kernel_set_ucred_authid(getpid(), old_auth);
            return true;
          }
          if (fallback_h < 0) fallback_h = h;
          else if (fn_close) fn_close(h);
        }
      }
    }
    if (fallback_h >= 0) {
      handle = fallback_h;
      if (setvol) { int32_t vol[2] = {32768, 32768}; setvol(handle, 0x3, vol); }
      if (old_auth) kernel_set_ucred_authid(getpid(), old_auth);
      return true;
    }
    if (old_auth) kernel_set_ucred_authid(getpid(), old_auth);
    return false;
  }

  void play_mono(const float* wav, size_t n, int src_sr, int volume, std::atomic<bool>& abort_flag) {
    if (!n || src_sr < 8000) return;
    float gain = std::max(0.0f, std::min((float)volume / 100.0f, 1.5f)) * 32767.0f;
    std::vector<int16_t> chunk(kAudioGrain * 2);
    const double step = (double)src_sr / (double)kOutRate;
    size_t total_out = (size_t)std::llround((double)n * (double)kOutRate / (double)src_sr);
    if (!total_out) return;

    auto fill_grain = [&](size_t pos, size_t count) {
      for (size_t i = 0; i < count; i++) {
        double src_pos = (double)(pos + i) * step;
        size_t s0 = (size_t)src_pos;
        if (s0 >= n) s0 = n - 1;
        size_t s1 = (s0 + 1 < n) ? (s0 + 1) : s0;
        float frac = (float)(src_pos - (double)s0);
        float v = wav[s0] * (1.0f - frac) + wav[s1] * frac;
        int32_t s16 = (int32_t)std::lround(v * gain);
        if (s16 > 32767) s16 = 32767;
        if (s16 < -32768) s16 = -32768;
        chunk[i * 2]     = (int16_t)s16;
        chunk[i * 2 + 1] = (int16_t)s16;
      }
      if (count < kAudioGrain)
        memset(&chunk[count * 2], 0, (kAudioGrain - count) * 2 * sizeof(int16_t));
    };

    /* Primary path: stream 48 kHz stereo S16 PCM to SceShellUI audio bridge (127.0.0.1:8391). */
    int bfd = socket(AF_INET, SOCK_STREAM, 0);
    if (bfd >= 0) {
      struct sockaddr_in a{};
      a.sin_family = AF_INET;
      a.sin_port = htons(8391);
      a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      if (connect(bfd, (struct sockaddr*)&a, sizeof a) == 0) {
        tm_log("TTS audio: streaming %zu stereo frames (%dHz->48k) via SceShellUI bridge", total_out, src_sr);
        size_t pos = 0;
        while (pos < total_out && !abort_flag.load()) {
          size_t count = std::min((size_t)kAudioGrain, total_out - pos);
          fill_grain(pos, count);
          const char* p = reinterpret_cast<const char*>(chunk.data());
          size_t rem = chunk.size() * sizeof(int16_t);
          bool ok = true;
          while (rem) {
            ssize_t w = send(bfd, p, rem, 0);
            if (w <= 0) { ok = false; break; }
            p += w;
            rem -= (size_t)w;
          }
          if (!ok) break;
          pos += count;
        }
        ::close(bfd);
        return;
      }
      ::close(bfd);
    }

    /* Fallback: local sceAudioOut if SceShellUI bridge is unavailable */
    if (!ensure_open()) return;
    size_t pos = 0;
    while (pos < total_out && !abort_flag.load()) {
      size_t count = std::min((size_t)kAudioGrain, total_out - pos);
      fill_grain(pos, count);
      output(handle, chunk.data());
      pos += count;
    }
    if (!abort_flag.load()) {
      memset(chunk.data(), 0, chunk.size() * sizeof(int16_t));
      output(handle, chunk.data());
    }
  }
};

/* --------------------------------------------------- Vietnamese text utils */

unsigned next_utf8(const std::string& s, size_t& i) {
  unsigned char c = (unsigned char)s[i];
  int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
  unsigned cp = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
  for (int k = 1; k < n && i + k < s.size(); k++)
    cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
  i += (size_t)n;
  return cp;
}

void append_utf8(std::string& o, unsigned cp) {
  if (cp < 0x80) o += (char)cp;
  else if (cp < 0x800) {
    o += (char)(0xC0 | (cp >> 6));
    o += (char)(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    o += (char)(0xE0 | (cp >> 12));
    o += (char)(0x80 | ((cp >> 6) & 0x3F));
    o += (char)(0x80 | (cp & 0x3F));
  } else {
    o += (char)(0xF0 | (cp >> 18));
    o += (char)(0x80 | ((cp >> 12) & 0x3F));
    o += (char)(0x80 | ((cp >> 6) & 0x3F));
    o += (char)(0x80 | (cp & 0x3F));
  }
}

unsigned vi_tolower_cp(unsigned cp) {
  if (cp >= 'A' && cp <= 'Z') return cp + 32;
  if (cp >= 0xC0 && cp <= 0xDE && cp != 0xD7) return cp + 32;
  if (cp == 0x102) return 0x103; /* Ă -> ă */
  if (cp == 0x110) return 0x111; /* Đ -> đ */
  if (cp == 0x128) return 0x129; /* Ĩ -> ĩ */
  if (cp == 0x168) return 0x169; /* Ũ -> ũ */
  if (cp == 0x1A0) return 0x1A1; /* Ơ -> ơ */
  if (cp == 0x1AF) return 0x1B0; /* Ư -> ư */
  if (cp >= 0x1EA0 && cp <= 0x1EF8 && (cp & 1) == 0) return cp + 1; /* Ạ..Ỹ */
  return cp;
}

bool is_word_cp(unsigned cp) {
  if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z')) return true;
  if (cp >= 0xC0 && cp <= 0x1EFF) return true;
  return false;
}

std::string vi_number_group(int n, bool full_hundred) {
  static const char* kD[] = {"không", "một", "hai", "ba", "bốn", "năm", "sáu", "bảy", "tám", "chín"};
  int h = n / 100, t = (n / 10) % 10, u = n % 10;
  std::string o;
  if (h > 0 || full_hundred) {
    o += kD[h];
    o += " trăm";
  }
  if (t > 1) {
    if (!o.empty()) o += ' ';
    o += kD[t];
    o += " mươi";
    if (u == 1) o += " mốt";
    else if (u == 5) o += " lăm";
    else if (u > 0) { o += ' '; o += kD[u]; }
  } else if (t == 1) {
    if (!o.empty()) o += ' ';
    o += "mười";
    if (u == 5) o += " lăm";
    else if (u > 0) { o += ' '; o += kD[u]; }
  } else {
    if (u > 0) {
      if (!o.empty()) o += " lẻ ";
      o += kD[u];
    } else if (o.empty()) {
      o = "không";
    }
  }
  return o;
}

std::string vi_number(long long v) {
  if (v == 0) return "không";
  std::string o;
  if (v < 0) { o = "âm "; v = -v; }
  long long bil = v / 1000000000LL;
  long long mil = (v / 1000000LL) % 1000;
  long long tho = (v / 1000LL) % 1000;
  long long rem = v % 1000;
  bool started = false;
  if (bil > 0) { o += vi_number_group((int)(bil % 1000), false) + " tỷ"; started = true; }
  if (mil > 0) { if (started) o += ' '; o += vi_number_group((int)mil, started) + " triệu"; started = true; }
  if (tho > 0) { if (started) o += ' '; o += vi_number_group((int)tho, started) + " nghìn"; started = true; }
  if (rem > 0) { if (started) o += ' '; o += vi_number_group((int)rem, started); }
  return o;
}

/* Chunking modes:
 *  0 = unbroken <=240B (Kokoro & Trà Đá: 1-pass ~120-400 ms, 0.00s gap at '.')
 *  1 = short sentence split (Piper VITS: PSTranslate Pieces(90))
 *  2 = balanced phrase streaming (VieNeu Nano "tạo tới đâu đọc tới đó":
 *      ~5-7 word phrases -> ~0.7s first-word start, next phrase finishes while playing!) */
std::vector<std::string> normalize_and_chunk(const std::string& raw, int chunk_mode) {
  std::string norm;
  norm.reserve(raw.size() * 2);
  for (size_t i = 0; i < raw.size();) {
    unsigned char c = (unsigned char)raw[i];
    if (c >= '0' && c <= '9') {
      long long val = 0;
      size_t j = i;
      while (j < raw.size() && ((raw[j] >= '0' && raw[j] <= '9') ||
             ((raw[j] == ',' || raw[j] == '.') && j + 1 < raw.size() && raw[j+1] >= '0' && raw[j+1] <= '9'))) {
        if (raw[j] >= '0' && raw[j] <= '9') {
          if (val < 100000000000LL) val = val * 10 + (raw[j] - '0');
        }
        j++;
      }
      if (!norm.empty() && norm.back() != ' ') norm += ' ';
      norm += vi_number(val);
      norm += ' ';
      i = j;
      continue;
    }
    if (c == '%') { norm += " phần trăm "; i++; continue; }
    if (c == '$') { norm += " đô la "; i++; continue; }
    if (c == '&') { norm += " và "; i++; continue; }
    if (c == '\n' || c == '\r') { norm += ' '; i++; continue; }
    if (c == ';' || c == ':') { norm += ", "; i++; continue; }
    if (c == '-' && !norm.empty() && norm.back() != ' ' && i + 1 < raw.size() && raw[i + 1] != ' ') {
      i++;
      continue;
    }
    unsigned cp = next_utf8(raw, i);
    append_utf8(norm, vi_tolower_cp(cp));
  }

  std::vector<std::string> chunks;
  if (chunk_mode == 2) {
    /* VieNeu Nano balanced phrase streaming ("tạo tới đâu đọc tới đó"):
     * split into 5..8 word phrases so Phrase 1 starts speaking in ~0.7s while
     * Phrase 2 synthesizes in parallel before Phrase 1 finishes! */
    std::string cur;
    int words = 0;
    size_t i = 0;
    while (i < norm.size()) {
      while (i < norm.size() && norm[i] == ' ') i++;
      if (i >= norm.size()) break;
      size_t j = i;
      while (j < norm.size() && norm[j] != ' ') j++;
      std::string tok = norm.substr(i, j - i);
      i = j;
      if (!cur.empty()) cur += ' ';
      cur += tok;
      words++;
      char last = tok.back();
      bool hard = (last == '.' || last == '!' || last == '?' || last == ';');
      bool soft = (last == ',');
      if ((hard && words >= 3) || (soft && words >= 4) || words >= 7) {
        chunks.push_back(cur);
        cur.clear();
        words = 0;
      }
    }
    if (!cur.empty()) chunks.push_back(cur);
    if (chunks.size() >= 2 && words > 0 && words <= 2) {
      chunks[chunks.size() - 2] += ' ';
      chunks[chunks.size() - 2] += chunks.back();
      chunks.pop_back();
    }
    return chunks;
  }

  if (chunk_mode == 1) {
    if (norm.size() <= 75) {
      if (!norm.empty()) chunks.push_back(norm);
      return chunks;
    }
    std::string cur;
    size_t i = 0;
    while (i < norm.size()) {
      while (i < norm.size() && norm[i] == ' ') i++;
      if (i >= norm.size()) break;
      size_t j = i;
      while (j < norm.size() && norm[j] != ' ') j++;
      std::string tok = norm.substr(i, j - i);
      i = j;
      if (!cur.empty() && cur.size() + tok.size() + 1 > 95) {
        chunks.push_back(cur);
        cur.clear();
      }
      if (!cur.empty()) cur += ' ';
      cur += tok;
      char last = tok.back();
      if (((last == '.' || last == '!' || last == '?' || last == ';') && cur.size() >= 18) ||
          (last == ',' && cur.size() >= 48)) {
        chunks.push_back(cur);
        cur.clear();
      }
    }
    if (!cur.empty()) chunks.push_back(cur);
    if (chunks.size() >= 2 && chunks.back().size() < 16) {
      chunks[chunks.size() - 2] += ' ';
      chunks[chunks.size() - 2] += chunks.back();
      chunks.pop_back();
    }
    return chunks;
  }

  /* Kokoro & Trà Đá: keep every normal game subtitle (<= 240 bytes) in 1 single
   * continuous chunk -> 0.00s gap at '.', blazing fast (~100-400 ms on PS5). */
  if (norm.size() <= 240) {
    if (!norm.empty()) chunks.push_back(norm);
    return chunks;
  }
  std::string cur;
  size_t i = 0;
  while (i < norm.size()) {
    while (i < norm.size() && norm[i] == ' ') i++;
    if (i >= norm.size()) break;
    size_t j = i;
    while (j < norm.size() && norm[j] != ' ') j++;
    std::string tok = norm.substr(i, j - i);
    i = j;
    if (!cur.empty() && cur.size() + tok.size() + 1 > 220) {
      chunks.push_back(cur);
      cur.clear();
    }
    if (!cur.empty()) cur += ' ';
    cur += tok;
    char last = tok.back();
    if ((last == '.' || last == '!' || last == '?') && cur.size() >= 110) {
      chunks.push_back(cur);
      cur.clear();
    }
  }
  if (!cur.empty()) chunks.push_back(cur);
  if (chunks.size() >= 2 && chunks.back().size() < 28) {
    chunks[chunks.size() - 2] += ' ';
    chunks[chunks.size() - 2] += chunks.back();
    chunks.pop_back();
  }
  return chunks;
}

/* Exact 1:1 port of PSTranslate.Core.Speech.TimeStretcher (WSOLA, 40 ms Hann
 * window, 20 ms hop, +/-12 ms cross-correlation search). */
std::vector<float> pstranslate_time_stretch(const std::vector<float>& in, float rate, int sr = kSampleRate) {
  double r = std::max(0.5, std::min((double)rate, 4.0));
  if (in.empty() || std::fabs(r - 1.0) < 0.01) return in;

  const int frame = std::max(256, sr / 25) & ~1;
  const int hop = frame / 2;
  const int tol = sr * 12 / 1000;

  std::vector<float> win(frame);
  for (int i = 0; i < frame; i++)
    win[i] = (float)(0.5 - 0.5 * std::cos(6.283185307179586 * (double)i / (double)frame));

  std::vector<float> buf = in;
  buf.resize(in.size() + (size_t)(frame + tol), 0.0f);
  const long long N = (long long)buf.size();

  std::vector<float> tail(hop, 0.0f);
  std::vector<float> out;
  out.reserve((size_t)((double)in.size() / r) + (size_t)frame);

  double analysis = 0.0;
  long long prev_start = -1;
  while ((long long)std::llround(analysis) + frame <= N) {
    long long target = (long long)std::llround(analysis);
    long long best = target;
    if (prev_start >= 0) {
      long long ref = prev_start + hop;
      long long lo = std::max(0LL, target - tol);
      long long hi = std::min(N - frame, target + tol);
      if (ref + frame > N || lo > hi) break;
      double best_corr = -1e300;
      const float* ref_p = buf.data() + ref;
      for (long long cand = lo; cand <= hi; cand++) {
        const float* cp = buf.data() + cand;
        double corr = 0.0;
        for (int i = 0; i < frame; i += 2) corr += (double)cp[i] * (double)ref_p[i];
        if (corr > best_corr) { best_corr = corr; best = cand; }
      }
    } else if (best + frame > N) {
      break;
    }
    const float* bp = buf.data() + best;
    for (int j = 0; j < hop; j++) out.push_back(tail[j] + bp[j] * win[j]);
    for (int k = 0; k < hop; k++) tail[k] = bp[hop + k] * win[hop + k];
    prev_start = best;
    analysis += (double)hop * r;
  }
  out.insert(out.end(), tail.begin(), tail.end());
  return out;
}

/* ------------------------------------------- Trà Đá 10M helpers (ISTFT + G2P) */

/* Exact 1920-point mixed-radix (15 x 128) ISTFT matching torch.istft(n_fft=1920,
 * hop=480, periodic Hann, center=True). Runs 200 frames in ~1.5 ms on PS5! */
struct TradaIstft {
  static constexpr int N = kTradaNfft; /* 1920 = 15 * 128 */
  static constexpr int M = 15;
  static constexpr int P = 128;
  float hann[N];
  float tw128_re[P / 2];
  float tw128_im[P / 2];
  float comb_re[M][N];
  float comb_im[M][N];
  uint8_t bitrev[P];
  bool inited = false;

  void init() {
    if (inited) return;
    const double two_pi = 6.2831853071795864769;
    for (int i = 0; i < N; i++)
      hann[i] = (float)(0.5 - 0.5 * std::cos(two_pi * (double)i / (double)N));
    for (int k = 0; k < P / 2; k++) {
      double a = two_pi * (double)k / (double)P;
      tw128_re[k] = (float)std::cos(a);
      tw128_im[k] = (float)std::sin(a);
    }
    for (int m = 0; m < M; m++) {
      for (int n = 0; n < N; n++) {
        double a = two_pi * (double)(m * n) / (double)N;
        comb_re[m][n] = (float)(std::cos(a) / (double)N);
        comb_im[m][n] = (float)(std::sin(a) / (double)N);
      }
    }
    for (int i = 0; i < P; i++) {
      int r = 0;
      for (int b = 0; b < 7; b++) r = (r << 1) | ((i >> b) & 1);
      bitrev[i] = (uint8_t)r;
    }
    inited = true;
  }

  void ifft128(float* re, float* im) const {
    for (int i = 0; i < P; i++) {
      int j = bitrev[i];
      if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
    }
    for (int len = 2; len <= P; len <<= 1) {
      int half = len >> 1;
      int step = P / len;
      for (int i = 0; i < P; i += len) {
        for (int j = 0; j < half; j++) {
          float wr = tw128_re[j * step];
          float wi = tw128_im[j * step];
          int u = i + j, v = u + half;
          float tr = re[v] * wr - im[v] * wi;
          float ti = re[v] * wi + im[v] * wr;
          re[v] = re[u] - tr;
          im[v] = im[u] - ti;
          re[u] += tr;
          im[u] += ti;
        }
      }
    }
  }

  /* mag & phase layout: [F=961, T2] row-major */
  std::vector<float> run(const float* mag, const float* phase, int T2) {
    init();
    if (T2 <= 0) return {};
    const int total = kTradaHop * (T2 - 1) + N;
    std::vector<float> out((size_t)total, 0.0f);
    std::vector<float> ws((size_t)total, 0.0f);
    float spec_re[N], spec_im[N];
    float y_re[M][P], y_im[M][P];

    for (int f = 0; f < T2; f++) {
      for (int k = 0; k < kTradaBins; k++) {
        float m = mag[(size_t)k * (size_t)T2 + (size_t)f];
        float p = phase[(size_t)k * (size_t)T2 + (size_t)f];
        spec_re[k] = m * std::cos(p);
        spec_im[k] = m * std::sin(p);
      }
      for (int k = 1; k < kTradaBins - 1; k++) {
        spec_re[N - k] = spec_re[k];
        spec_im[N - k] = -spec_im[k];
      }
      for (int m = 0; m < M; m++) {
        for (int j = 0; j < P; j++) {
          int idx = M * j + m;
          y_re[m][j] = spec_re[idx];
          y_im[m][j] = spec_im[idx];
        }
        ifft128(y_re[m], y_im[m]);
      }
      const int base = f * kTradaHop;
      for (int n = 0; n < N; n++) {
        int j = n & (P - 1);
        float sum = 0.0f;
        for (int m = 0; m < M; m++)
          sum += y_re[m][j] * comb_re[m][n] - y_im[m][j] * comb_im[m][n];
        float w = hann[n];
        out[base + n] += sum * w;
        ws[base + n] += w * w;
      }
    }
    const int pad = N / 2;
    if (total <= 2 * pad) return {};
    std::vector<float> res((size_t)(total - 2 * pad));
    for (int i = pad; i < total - pad; i++)
      res[i - pad] = (ws[i] > 1e-8f) ? (out[i] / ws[i]) : 0.0f;
    return res;
  }
};

/* Decompose lowercase Vietnamese codepoint into (base_cp without tone, tone 1..6).
 * Keeps ă, â, đ, ê, ô, ơ, ư intact exactly like trada_tts/text.py. */
void trada_strip_tone(unsigned cp, unsigned& base, int& tone) {
  tone = 0;
  base = cp;
  switch (cp) {
    /* a */
    case 0x00E0: base = 'a';   tone = 2; break; /* à */
    case 0x00E1: base = 'a';   tone = 3; break; /* á */
    case 0x1EA3: base = 'a';   tone = 4; break; /* ả */
    case 0x00E3: base = 'a';   tone = 5; break; /* ã */
    case 0x1EA1: base = 'a';   tone = 6; break; /* ạ */
    /* ă */
    case 0x1EB1: base = 0x103; tone = 2; break; /* ằ */
    case 0x1EAF: base = 0x103; tone = 3; break; /* ắ */
    case 0x1EB3: base = 0x103; tone = 4; break; /* ẳ */
    case 0x1EB5: base = 0x103; tone = 5; break; /* ẵ */
    case 0x1EB7: base = 0x103; tone = 6; break; /* ặ */
    /* â */
    case 0x1EA7: base = 0x0E2; tone = 2; break; /* ầ */
    case 0x1EA5: base = 0x0E2; tone = 3; break; /* ấ */
    case 0x1EA9: base = 0x0E2; tone = 4; break; /* ẩ */
    case 0x1EAB: base = 0x0E2; tone = 5; break; /* ẫ */
    case 0x1EAD: base = 0x0E2; tone = 6; break; /* ậ */
    /* e */
    case 0x00E8: base = 'e';   tone = 2; break; /* è */
    case 0x00E9: base = 'e';   tone = 3; break; /* é */
    case 0x1EBB: base = 'e';   tone = 4; break; /* ẻ */
    case 0x1EBD: base = 'e';   tone = 5; break; /* ẽ */
    case 0x1EB9: base = 'e';   tone = 6; break; /* ẹ */
    /* ê */
    case 0x1EC1: base = 0x0EA; tone = 2; break; /* ề */
    case 0x1EBF: base = 0x0EA; tone = 3; break; /* ế */
    case 0x1EC3: base = 0x0EA; tone = 4; break; /* ể */
    case 0x1EC5: base = 0x0EA; tone = 5; break; /* ễ */
    case 0x1EC7: base = 0x0EA; tone = 6; break; /* ệ */
    /* i */
    case 0x00EC: base = 'i';   tone = 2; break; /* ì */
    case 0x00ED: base = 'i';   tone = 3; break; /* í */
    case 0x1EC9: base = 'i';   tone = 4; break; /* ỉ */
    case 0x0129: base = 'i';   tone = 5; break; /* ĩ */
    case 0x1ECB: base = 'i';   tone = 6; break; /* ị */
    /* o */
    case 0x00F2: base = 'o';   tone = 2; break; /* ò */
    case 0x00F3: base = 'o';   tone = 3; break; /* ó */
    case 0x1ECF: base = 'o';   tone = 4; break; /* ỏ */
    case 0x00F5: base = 'o';   tone = 5; break; /* õ */
    case 0x1ECD: base = 'o';   tone = 6; break; /* ọ */
    /* ô */
    case 0x1ED3: base = 0x0F4; tone = 2; break; /* ồ */
    case 0x1ED1: base = 0x0F4; tone = 3; break; /* ố */
    case 0x1ED5: base = 0x0F4; tone = 4; break; /* ổ */
    case 0x1ED7: base = 0x0F4; tone = 5; break; /* ỗ */
    case 0x1ED9: base = 0x0F4; tone = 6; break; /* ộ */
    /* ơ */
    case 0x1EDD: base = 0x1A1; tone = 2; break; /* ờ */
    case 0x1EDB: base = 0x1A1; tone = 3; break; /* ớ */
    case 0x1EDF: base = 0x1A1; tone = 4; break; /* ở */
    case 0x1EE1: base = 0x1A1; tone = 5; break; /* ỡ */
    case 0x1EE3: base = 0x1A1; tone = 6; break; /* ợ */
    /* u */
    case 0x00F9: base = 'u';   tone = 2; break; /* ù */
    case 0x00FA: base = 'u';   tone = 3; break; /* ú */
    case 0x1EE7: base = 'u';   tone = 4; break; /* ủ */
    case 0x0169: base = 'u';   tone = 5; break; /* ũ */
    case 0x1EE5: base = 'u';   tone = 6; break; /* ụ */
    /* ư */
    case 0x1EEB: base = 0x1B0; tone = 2; break; /* ừ */
    case 0x1EE9: base = 0x1B0; tone = 3; break; /* ứ */
    case 0x1EED: base = 0x1B0; tone = 4; break; /* ử */
    case 0x1EEF: base = 0x1B0; tone = 5; break; /* ữ */
    case 0x1EF1: base = 0x1B0; tone = 6; break; /* ự */
    /* y */
    case 0x1EF3: base = 'y';   tone = 2; break; /* ỳ */
    case 0x00FD: base = 'y';   tone = 3; break; /* ý */
    case 0x1EF7: base = 'y';   tone = 4; break; /* ỷ */
    case 0x1EF9: base = 'y';   tone = 5; break; /* ỹ */
    case 0x1EF5: base = 'y';   tone = 6; break; /* ỵ */
    default: break;
  }
}

/* Exact symbol table matching trada-tts config.json ("<pad>", "<unk>", LETTERS, PUNCT) */
int trada_sym_id(unsigned cp) {
  static const unsigned kSyms[] = {
      0, 0,
      'a', 0x103, 0x0E2, 'b', 'c', 'd', 0x111, 'e', 0x0EA, 'f', 'g', 'h', 'i',
      'j', 'k', 'l', 'm', 'n', 'o', 0x0F4, 0x1A1, 'p', 'q', 'r', 's', 't',
      'u', 0x1B0, 'v', 'w', 'x', 'y', 'z',
      '0', '1', '2', '3', '4', '5', '6', '7', '8', '9',
      ',', '.', '!', '?', ';', ':', '-', 0x2026, '"', '\'', '(', ')'
  };
  for (int i = 2; i < (int)(sizeof(kSyms) / sizeof(kSyms[0])); i++)
    if (kSyms[i] == cp) return i;
  return 1; /* <unk> */
}

bool trada_is_vowel_id(int id) {
  /* a(2), ă(3), â(4), e(9), ê(10), i(14), o(20), ô(21), ơ(22), u(28), ư(29), y(33) */
  return id == 2 || id == 3 || id == 4 || id == 9 || id == 10 || id == 14 ||
         id == 20 || id == 21 || id == 22 || id == 28 || id == 29 || id == 33;
}

/* ------------------------------------------------------------------ State */

struct TtsState {
  std::unique_ptr<Ort::Env> env;
  std::unique_ptr<Ort::Session> s_kokoro;
  std::unique_ptr<Ort::Session> s_trada_enc;
  std::unique_ptr<Ort::Session> s_trada_cfm;
  std::unique_ptr<Ort::Session> s_trada_dec;
  std::unique_ptr<Ort::Session> s_piper;
  std::unique_ptr<Ort::Session> s_vn_text;
  std::unique_ptr<Ort::Session> s_vn_dur;
  std::unique_ptr<Ort::Session> s_vn_ve;
  std::unique_ptr<Ort::Session> s_vn_dec;
  bool has_kokoro = false;
  bool has_trada = false;
  bool has_piper = false;
  bool has_vieneu = false;

  TradaIstft istft;

  std::unordered_map<std::string, int> kokoro_vocab;
  std::unordered_map<std::string, std::string> kokoro_lex;
  std::unordered_map<std::string, int> piper_vocab;
  std::unordered_map<std::string, std::string> piper_lex;
  int piper_pad = 0, piper_bos = 1, piper_eos = 2;
  std::unordered_map<std::string, int> vn_vocab;
  std::unordered_map<std::string, std::string> vn_lex;
  float null_spk[kSpkDim] = {};
  float null_style[kStyleElems] = {};
  std::vector<float> null_ctx;
  std::vector<Voice> voices;
  int default_voice = 0;

  AudioOut audio;
  std::mutex mu;
  pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
  pthread_mutex_t q_mu = PTHREAD_MUTEX_INITIALIZER;
  std::deque<SpeechJob> queue;

  struct PlayItem {
    std::vector<float> wav;
    int sample_rate;
    int volume;
    uint32_t gen;
  };
  pthread_cond_t p_cv = PTHREAD_COND_INITIALIZER;
  pthread_mutex_t p_mu = PTHREAD_MUTEX_INITIALIZER;
  std::deque<PlayItem> play_q;
  std::atomic<uint32_t> play_gen{1};

  std::atomic<bool> abort_flag{false};
  std::atomic<bool> speaking{false};
  std::atomic<bool> playing{false};
  bool worker_started = false;
  bool ready = false;
  char status[256] = "chưa nạp bộ giọng TTS";
  uint64_t rng_state = 0x9E3779B97F4A7C15ULL;

  float randn() {
    auto next_u = [&]() -> double {
      uint64_t z = (rng_state += 0x9E3779B97F4A7C15ULL);
      z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
      z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
      z = z ^ (z >> 31);
      return ((z >> 11) + 0.5) * (1.0 / 9007199254740992.0);
    };
    double u1 = std::max(1e-12, next_u());
    double u2 = next_u();
    return (float)(std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * u2));
  }

  /* 1. Kokoro-Vietnamese-Lite (12.76 MB .ort, 24 kHz, 1-pass ~130-400 ms) */
  std::vector<float> synthesize_kokoro_chunk(const std::string& chunk, const Voice& v, float speed) {
    if (!s_kokoro) return {};
    std::string ipa;
    size_t i = 0;
    while (i < chunk.size()) {
      unsigned cp = next_utf8(chunk, i);
      if (is_word_cp(cp)) {
        std::string w;
        append_utf8(w, cp);
        while (i < chunk.size()) {
          size_t save = i;
          unsigned nc = next_utf8(chunk, i);
          if (is_word_cp(nc)) append_utf8(w, nc);
          else { i = save; break; }
        }
        if (!ipa.empty() && ipa.back() != ' ') ipa += ' ';
        auto it = kokoro_lex.find(w);
        if (it != kokoro_lex.end()) {
          ipa += it->second;
        } else {
          for (size_t k = 0; k < w.size();) {
            unsigned lcp = next_utf8(w, k);
            std::string ch;
            append_utf8(ch, lcp);
            if (kokoro_vocab.count(ch)) ipa += ch;
          }
        }
      } else if (cp == ',' || cp == '.' || cp == '!' || cp == '?' || cp == ';' || cp == ':') {
        if (!ipa.empty() && ipa.back() != ',' && ipa.back() != '.' &&
            ipa.back() != '!' && ipa.back() != '?' && ipa.back() != ';' && ipa.back() != ':') {
          if (ipa.back() != ' ') ipa += ' ';
          ipa += (char)cp;
        }
      }
    }
    while (!ipa.empty() && ipa.back() == ' ') ipa.pop_back();
    if (ipa.empty()) return {};

    std::vector<int64_t> ids;
    ids.reserve(ipa.size() + 4);
    ids.push_back(0);
    for (size_t k = 0; k < ipa.size() && ids.size() < 510;) {
      size_t s0 = k;
      next_utf8(ipa, k);
      std::string sym = ipa.substr(s0, k - s0);
      auto it = kokoro_vocab.find(sym);
      if (it != kokoro_vocab.end()) ids.push_back(it->second);
    }
    ids.push_back(0);
    if (ids.size() <= 2) return {};

    /* Synthesize at pure 1.0x native neural speed so ALL Vietnamese tones
     * (ngang/huyền/sắc/hỏi/ngã/nặng) stay 100% crisp, then speed up via WSOLA! */
    float req_spd = std::max(0.5f, std::min(speed, 2.5f));
    float native_spd = 1.0f;

    int64_t L = (int64_t)ids.size();
    int64_t vid = (int64_t)v.kokoro_vid;
    const int64_t in_shape[2] = {1, L};
    const int64_t one_shape[1] = {1};

    Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    Ort::Value vals[3] = {
        Ort::Value::CreateTensor<int64_t>(mem, ids.data(), ids.size(), in_shape, 2),
        Ort::Value::CreateTensor<float>(mem, &native_spd, 1, one_shape, 1),
        Ort::Value::CreateTensor<int64_t>(mem, &vid, 1, one_shape, 1),
    };
    const char* in_n[] = {"input_ids", "speed", "voice"};
    const char* out_n[] = {"waveform"};
    auto outs = s_kokoro->Run(Ort::RunOptions{nullptr}, in_n, vals, 3, out_n, 1);
    auto info = outs[0].GetTensorTypeAndShapeInfo();
    size_t n = info.GetElementCount();
    const float* raw = outs[0].GetTensorData<float>();
    if (!n) return {};

    size_t a = 0, b = n;
    while (a < b && std::fabs(raw[a]) < 0.004f) a++;
    while (b > a && std::fabs(raw[b - 1]) < 0.004f) b--;
    if (a > 480) a -= 480; else a = 0;
    if (b + 480 < n) b += 480; else b = n;
    size_t len = b > a ? (b - a) : 0;
    if (!len) return {};

    double sq = 0.0;
    int active = 0;
    for (size_t k = 0; k < len; k++) {
      float s0 = raw[a + k];
      if (std::fabs(s0) > 0.005f) { sq += (double)s0 * s0; active++; }
    }
    float gain = 1.25f;
    if (active > 100) {
      float rms = std::sqrt((float)(sq / (double)active));
      gain = std::max(0.75f, std::min(0.24f / std::max(rms, 1e-4f), 2.4f));
    }
    std::vector<float> wav(len);
    for (size_t k = 0; k < len; k++) wav[k] = std::tanh(raw[a + k] * gain);

    wav = pstranslate_time_stretch(wav, req_spd, kSampleRate);
    size_t fade = std::min((size_t)(kSampleRate / 200), wav.size() / 2);
    for (size_t k = 0; k < fade; k++) {
      float w = (float)k / (float)fade;
      wav[k] *= w;
      wav[wav.size() - 1 - k] *= w;
    }
    return wav;
  }

  /* 2. Trà Đá TTS 10M (2-step IntMeanFlow 24 kHz, Southern + Game/Style voices, ~80-180 ms!) */
  std::vector<float> synthesize_trada_chunk(const std::string& chunk, const Voice& v, float speed) {
    if (!s_trada_enc || !s_trada_cfm || !s_trada_dec) return {};

    std::vector<int64_t> ids;
    std::vector<int64_t> tones;
    struct WordSpan { size_t start; size_t len; bool is_word; };
    std::vector<WordSpan> spans;

    size_t i = 0;
    while (i < chunk.size()) {
      unsigned cp = next_utf8(chunk, i);
      bool is_alnum = is_word_cp(cp) || (cp >= '0' && cp <= '9');
      if (is_alnum) {
        std::vector<unsigned> raw_cps;
        raw_cps.push_back(cp);
        while (i < chunk.size()) {
          size_t save = i;
          unsigned nc = next_utf8(chunk, i);
          if (is_word_cp(nc) || (nc >= '0' && nc <= '9')) raw_cps.push_back(nc);
          else { i = save; break; }
        }
        int word_tone = 1;
        std::vector<unsigned> bases;
        bases.reserve(raw_cps.size());
        for (unsigned c : raw_cps) {
          unsigned b = c; int t = 0;
          trada_strip_tone(c, b, t);
          if (t > 0) word_tone = t;
          bases.push_back(b);
        }
        size_t s0 = ids.size();
        for (size_t k = 0; k < bases.size(); k++) {
          ids.push_back(trada_sym_id(bases[k]));
          tones.push_back(word_tone + (k == 0 ? 7 : 0));
        }
        spans.push_back({s0, bases.size(), true});
      } else if (cp == ',' || cp == '.' || cp == '!' || cp == '?' ||
                 cp == ';' || cp == ':' || cp == '-' || cp == 0x2026 ||
                 cp == '"' || cp == '\'' || cp == '(' || cp == ')') {
        size_t s0 = ids.size();
        ids.push_back(trada_sym_id(cp));
        tones.push_back(0);
        spans.push_back({s0, 1, false});
      }
    }
    if (ids.empty()) return {};

    /* Always synthesize Trà Đá at native 1.0x duration (min 4 frames/syllable)
     * so Vietnamese tones ('chào', 'nắng', 'sớm'...) are NEVER flattened; apply
     * user speed cleanly via WSOLA! */
    float req_spd = std::max(0.5f, std::min(speed, 2.5f));

    const int64_t N = (int64_t)ids.size();
    const int64_t id_shape[2] = {1, N};
    const int64_t spk_shape[2] = {1, kSpkDim};
    Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

    /* Stage 1: enc(ids, tones, spk) -> h [1, 256, N], logdur [1, N] */
    Ort::Value enc_vals[3] = {
        Ort::Value::CreateTensor<int64_t>(mem, ids.data(), ids.size(), id_shape, 2),
        Ort::Value::CreateTensor<int64_t>(mem, tones.data(), tones.size(), id_shape, 2),
        Ort::Value::CreateTensor<float>(mem, const_cast<float*>(v.spk), kSpkDim, spk_shape, 2),
    };
    const char* enc_in[] = {"ids", "tones", "spk"};
    const char* enc_out[] = {"h", "logdur"};
    auto eo = s_trada_enc->Run(Ort::RunOptions{nullptr}, enc_in, enc_vals, 3, enc_out, 2);
    const float* h_ptr = eo[0].GetTensorData<float>();
    const float* logdur = eo[1].GetTensorData<float>();

    /* Native 1.0x duration expansion + floor_durations(min_syllable_ms=160 -> 4 frames) */
    std::vector<int> dur((size_t)N, 1);
    for (int64_t k = 0; k < N; k++) {
      float d = std::exp(logdur[k]) - 1.0f;
      dur[k] = std::max(1, (int)std::lround(d));
    }
    const int min_frames = 4;
    for (const auto& sp : spans) {
      if (!sp.is_word || sp.len == 0) continue;
      int sum = 0;
      for (size_t j = 0; j < sp.len; j++) sum += dur[sp.start + j];
      if (sum < min_frames) {
        std::vector<size_t> vow;
        for (size_t j = 0; j < sp.len; j++)
          if (trada_is_vowel_id((int)ids[sp.start + j])) vow.push_back(sp.start + j);
        if (vow.empty()) vow.push_back(sp.start + sp.len - 1);
        for (int q = 0; q < min_frames - sum; q++) dur[vow[q % vow.size()]] += 1;
      }
    }

    int64_t T = 0;
    for (int d : dur) T += d;
    if (T < 2) return {};
    if (T > 450) T = 450; /* cap at 18s */

    /* Repeat h [256, N] along axis 2 -> cond [256, T] */
    std::vector<float> cond((size_t)kTradaEncDim * (size_t)T);
    for (int c = 0; c < kTradaEncDim; c++) {
      const float* h_row = h_ptr + (size_t)c * (size_t)N;
      float* c_row = cond.data() + (size_t)c * (size_t)T;
      int64_t pos = 0;
      for (int64_t k = 0; k < N && pos < T; k++) {
        float val = h_row[k];
        int d = dur[k];
        for (int r = 0; r < d && pos < T; r++) c_row[pos++] = val;
      }
    }

    /* Stage 2: 2-step IntMeanFlow Euler loop (CFG baked in!) */
    std::vector<float> x((size_t)kTradaLatDim * (size_t)T);
    for (float& f : x) f = randn();
    const int64_t x_shape[3] = {1, kTradaLatDim, T};
    const int64_t cond_shape[3] = {1, kTradaEncDim, T};
    const int64_t one_shape[1] = {1};
    const char* cfm_in[] = {"x", "cond", "t", "r", "spk"};
    const char* cfm_out[] = {"v"};

    for (int step = 0; step < 2; step++) {
      if (abort_flag.load()) return {};
      float t_val = step * 0.5f;
      float r_val = (step + 1) * 0.5f;
      Ort::Value cv[5] = {
          Ort::Value::CreateTensor<float>(mem, x.data(), x.size(), x_shape, 3),
          Ort::Value::CreateTensor<float>(mem, cond.data(), cond.size(), cond_shape, 3),
          Ort::Value::CreateTensor<float>(mem, &t_val, 1, one_shape, 1),
          Ort::Value::CreateTensor<float>(mem, &r_val, 1, one_shape, 1),
          Ort::Value::CreateTensor<float>(mem, const_cast<float*>(v.spk), kSpkDim, spk_shape, 2),
      };
      auto vo = s_trada_cfm->Run(Ort::RunOptions{nullptr}, cfm_in, cv, 5, cfm_out, 1);
      const float* vel = vo[0].GetTensorData<float>();
      for (size_t k = 0; k < x.size(); k++) x[k] += 0.5f * vel[k];
    }
    if (abort_flag.load()) return {};

    /* Stage 3: dec(z [1, 32, T]) -> mag, phase [1, 961, T2] -> 1920-pt ISTFT */
    const char* dec_in[] = {"z"};
    const char* dec_out[] = {"mag", "phase"};
    Ort::Value dz = Ort::Value::CreateTensor<float>(mem, x.data(), x.size(), x_shape, 3);
    auto dout = s_trada_dec->Run(Ort::RunOptions{nullptr}, dec_in, &dz, 1, dec_out, 2);
    auto mshape = dout[0].GetTensorTypeAndShapeInfo().GetShape();
    if (mshape.size() < 3 || mshape[1] != kTradaBins || mshape[2] <= 0) return {};
    int T2 = (int)mshape[2];
    const float* mag = dout[0].GetTensorData<float>();
    const float* ph  = dout[1].GetTensorData<float>();
    std::vector<float> raw = istft.run(mag, ph, T2);
    if (raw.empty()) return {};

    size_t n = raw.size();
    size_t a = 0, b = n;
    while (a < b && std::fabs(raw[a]) < 0.004f) a++;
    while (b > a && std::fabs(raw[b - 1]) < 0.004f) b--;
    if (a > 480) a -= 480; else a = 0;
    if (b + 480 < n) b += 480; else b = n;
    size_t len = b > a ? (b - a) : 0;
    if (!len) return {};

    double sq = 0.0;
    int active = 0;
    for (size_t k = 0; k < len; k++) {
      float s0 = raw[a + k];
      if (std::fabs(s0) > 0.005f) { sq += (double)s0 * s0; active++; }
    }
    float gain = 1.3f;
    if (active > 100) {
      float rms = std::sqrt((float)(sq / (double)active));
      gain = std::max(0.75f, std::min(0.24f / std::max(rms, 1e-4f), 3.0f));
    }
    std::vector<float> wav(len);
    for (size_t k = 0; k < len; k++) wav[k] = std::tanh(raw[a + k] * gain);

    wav = pstranslate_time_stretch(wav, req_spd, kSampleRate);
    size_t fade = std::min((size_t)(kSampleRate / 200), wav.size() / 2);
    for (size_t k = 0; k < fade; k++) {
      float w = (float)k / (float)fade;
      wav[k] *= w;
      wav[wav.size() - 1 - k] *= w;
    }
    return wav;
  }

  /* 3. Piper VITS Vietnamese (77.8 MB .ort, 22.05 kHz, 1-pass ~380 ms) */
  std::vector<float> synthesize_piper_chunk(const std::string& chunk, const Voice& v, float speed) {
    if (!s_piper) return {};
    std::string ipa;
    int letters = 0;
    size_t i = 0;
    while (i < chunk.size()) {
      unsigned cp = next_utf8(chunk, i);
      if (is_word_cp(cp)) {
        std::string w;
        append_utf8(w, cp);
        letters++;
        while (i < chunk.size()) {
          size_t save = i;
          unsigned nc = next_utf8(chunk, i);
          if (is_word_cp(nc)) { append_utf8(w, nc); letters++; }
          else { i = save; break; }
        }
        if (!ipa.empty() && ipa.back() != ' ') ipa += ' ';
        auto it = piper_lex.find(w);
        if (it != piper_lex.end()) {
          ipa += it->second;
        } else {
          for (size_t k = 0; k < w.size();) {
            unsigned lcp = next_utf8(w, k);
            std::string ch;
            append_utf8(ch, lcp);
            if (piper_vocab.count(ch)) ipa += ch;
          }
        }
      } else if (cp == ',' || cp == '.' || cp == '!' || cp == '?' || cp == ';' || cp == ':') {
        if (!ipa.empty() && ipa.back() != ',' && ipa.back() != '.' &&
            ipa.back() != '!' && ipa.back() != '?') {
          ipa += (char)cp;
        }
      }
    }
    if (ipa.empty()) return {};

    std::vector<int64_t> ids;
    ids.reserve(ipa.size() * 2 + 4);
    ids.push_back(piper_bos);
    ids.push_back(piper_pad);
    for (size_t k = 0; k < ipa.size();) {
      size_t s0 = k;
      next_utf8(ipa, k);
      std::string sym = ipa.substr(s0, k - s0);
      auto it = piper_vocab.find(sym);
      if (it != piper_vocab.end()) {
        ids.push_back(it->second);
        ids.push_back(piper_pad);
      }
    }
    ids.push_back(piper_eos);
    if (ids.size() <= 3) return {};

    /* Keep Piper VITS near native 1.0x baseline so Vietnamese tones never flatten;
     * apply user speed (1.25x..2.5x) via WSOLA time stretcher! */
    double req_spd = std::max(0.5, std::min((double)speed, 2.5));
    double target = req_spd * (double)v.piper_rate / (double)std::max(0.5f, v.piper_pitch);
    float native_spd = (float)std::max(0.75, std::min((double)v.piper_rate, 1.05));
    float rest_spd = (float)(target / (double)native_spd);

    int64_t L = (int64_t)ids.size();
    int64_t len_val = L;
    int64_t sid_val = (int64_t)v.piper_sid;
    float scales[3] = {0.667f, 1.0f / native_spd, 0.8f};
    const int64_t in_shape[2] = {1, L};
    const int64_t one_shape[1] = {1};
    const int64_t sc_shape[1] = {3};

    Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    Ort::Value vals[4] = {
        Ort::Value::CreateTensor<int64_t>(mem, ids.data(), ids.size(), in_shape, 2),
        Ort::Value::CreateTensor<int64_t>(mem, &len_val, 1, one_shape, 1),
        Ort::Value::CreateTensor<float>(mem, scales, 3, sc_shape, 1),
        Ort::Value::CreateTensor<int64_t>(mem, &sid_val, 1, one_shape, 1),
    };
    const char* in_n[] = {"input", "input_lengths", "scales", "sid"};
    const char* out_n[] = {"output"};
    auto outs = s_piper->Run(Ort::RunOptions{nullptr}, in_n, vals, 4, out_n, 1);
    auto info = outs[0].GetTensorTypeAndShapeInfo();
    size_t n = info.GetElementCount();
    const float* raw = outs[0].GetTensorData<float>();
    if (!n) return {};

    const int sr = 22050;
    size_t max_cnt = (size_t)((1.0 + std::max(1, letters) * 0.12 / std::max(0.5f, native_spd)) * sr);
    if (n > max_cnt) n = max_cnt;
    size_t a = 0, b = n;
    while (a < b && std::fabs(raw[a]) < 0.003f) a++;
    while (b > a && std::fabs(raw[b - 1]) < 0.003f) b--;
    if (a > 441) a -= 441; else a = 0;
    if (b + 441 < n) b += 441; else b = n;
    size_t len = b > a ? (b - a) : 0;
    if (!len) return {};

    double sq = 0.0;
    int active = 0;
    for (size_t k = 0; k < len; k++) {
      float s0 = raw[a + k];
      if (std::fabs(s0) > 0.003f) { sq += (double)s0 * s0; active++; }
    }
    float gain = 1.0f;
    if (active > 100) {
      float rms = std::sqrt((float)(sq / (double)active));
      gain = std::max(0.5f, std::min(0.22f / std::max(rms, 1e-4f), 4.5f));
    }
    std::vector<float> wav(len);
    for (size_t k = 0; k < len; k++) wav[k] = std::tanh(raw[a + k] * gain);

    if (v.piper_pitch > 0.0f && std::fabs(v.piper_pitch - 1.0f) > 0.005f && wav.size() >= 2) {
      size_t out_n = (size_t)((double)(wav.size() - 1) / (double)v.piper_pitch);
      std::vector<float> shifted(out_n);
      for (size_t k = 0; k < out_n; k++) {
        float pos = (float)k * v.piper_pitch;
        size_t idx = (size_t)pos;
        size_t idx2 = std::min(idx + 1, wav.size() - 1);
        float f = pos - (float)idx;
        shifted[k] = wav[idx] * (1.0f - f) + wav[idx2] * f;
      }
      wav = std::move(shifted);
    }

    wav = pstranslate_time_stretch(wav, rest_spd, sr);
    size_t fade = std::min((size_t)(sr / 200), wav.size() / 2);
    for (size_t k = 0; k < fade; k++) {
      float w = (float)k / (float)fade;
      wav[k] *= w;
      wav[wav.size() - 1 - k] *= w;
    }
    return wav;
  }

  /* 4. VieNeu-TTS v3 Nano (Balanced Streaming "tạo tới đâu đọc tới đó"):
   * 5 Euler steps sway=-1 (CFG=3.0 on steps 0..3, fast polish step 4 -> 9 passes),
   * native 1.0x duration + WSOLA speed -> ~0.7s per 6-word phrase, 0.00s gap! */
  std::string vieneu_text_to_phones(const std::string& chunk, bool is_final) const {
    std::string out;
    size_t i = 0;
    while (i < chunk.size()) {
      unsigned cp = next_utf8(chunk, i);
      if (is_word_cp(cp)) {
        std::string w;
        append_utf8(w, cp);
        while (i < chunk.size()) {
          size_t save = i;
          unsigned nc = next_utf8(chunk, i);
          if (is_word_cp(nc)) append_utf8(w, nc);
          else { i = save; break; }
        }
        if (!out.empty() && out.back() != ' ') out += ' ';
        auto it = vn_lex.find(w);
        if (it != vn_lex.end()) {
          out += it->second;
        } else {
          for (size_t k = 0; k < w.size();) {
            unsigned lcp = next_utf8(w, k);
            std::string ch;
            append_utf8(ch, lcp);
            if (vn_vocab.count(ch)) out += ch;
          }
        }
      } else if (cp == ',' || cp == '.' || cp == '!' || cp == '?') {
        if (!out.empty() && out.back() != ',' && out.back() != '.' &&
            out.back() != '!' && out.back() != '?') {
          out += (char)cp;
        }
      }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.empty()) return "";
    char last = out.back();
    if (last != '.' && last != '!' && last != '?' && last != ',') {
      out += is_final ? '.' : ',';
    }
    return out;
  }

  std::vector<float> synthesize_vieneu_chunk(const std::string& chunk, const Voice& v,
                                             float speed, bool is_final) {
    if (!s_vn_text || !s_vn_dur || !s_vn_ve || !s_vn_dec) return {};
    std::string phones = vieneu_text_to_phones(chunk, is_final);
    if (phones.empty()) return {};
    std::vector<int64_t> ids;
    ids.reserve(phones.size() + 2);
    ids.push_back(1);
    for (size_t i = 0; i < phones.size();) {
      size_t s0 = i;
      next_utf8(phones, i);
      auto it = vn_vocab.find(phones.substr(s0, i - s0));
      if (it != vn_vocab.end()) ids.push_back(it->second);
    }
    ids.push_back(2);
    if (ids.size() <= 2) return {};

    const int64_t L = (int64_t)ids.size();
    std::vector<uint8_t> mask((size_t)L, 1);
    Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

    const int64_t ids_shape[2] = {1, L};
    const int64_t style_shape[3] = {1, kStyleTokens, kStyleDim};
    const int64_t ctx_shape[3] = {1, L, kStyleDim};
    const int64_t mask_shape[2] = {1, L};
    const int64_t spk_shape[2] = {1, kSpkDim};

    Ort::Value te_vals[2] = {
        Ort::Value::CreateTensor<int64_t>(mem, ids.data(), ids.size(), ids_shape, 2),
        Ort::Value::CreateTensor<float>(mem, const_cast<float*>(v.style), kStyleElems, style_shape, 3),
    };
    const char* te_in[] = {"ids", "style"};
    const char* te_out[] = {"ctx"};
    auto ctx_outs = s_vn_text->Run(Ort::RunOptions{nullptr}, te_in, te_vals, 2, te_out, 1);
    float* ctx_ptr = ctx_outs[0].GetTensorMutableData<float>();

    Ort::Value dp_vals[3] = {
        Ort::Value::CreateTensor<float>(mem, ctx_ptr, (size_t)L * kStyleDim, ctx_shape, 3),
        Ort::Value::CreateTensor<bool>(mem, reinterpret_cast<bool*>(mask.data()), mask.size(), mask_shape, 2),
        Ort::Value::CreateTensor<float>(mem, const_cast<float*>(v.spk), kSpkDim, spk_shape, 2),
    };
    const char* dp_in[] = {"ctx", "ctx_mask", "spk"};
    const char* dp_out[] = {"log_seconds"};
    auto dp_outs = s_vn_dur->Run(Ort::RunOptions{nullptr}, dp_in, dp_vals, 3, dp_out, 1);
    float log_s = dp_outs[0].GetTensorData<float>()[0];

    float req_spd = std::max(0.5f, std::min(speed, 2.5f));
    float secs = std::min(std::exp(log_s) + 0.05f, kMaxChunkSec);
    int64_t T = std::max((int64_t)kMinFrames, (int64_t)std::lround(secs * kFlowFps));

    std::vector<float> x((size_t)kLatentCh * (size_t)T);
    for (float& f : x) f = randn();

    float tg[kFlowSteps + 1];
    for (int i = 0; i <= kFlowSteps; i++) {
      double u = (double)i / (double)kFlowSteps;
      tg[i] = (float)(u + (double)kFlowSway * (std::cos(1.5707963267948966 * u) - 1.0 + u));
    }

    const int64_t x_shape[3] = {1, kLatentCh, T};
    const int64_t t_shape[1] = {1};
    const int64_t null_ctx_shape[3] = {1, 2, kStyleDim};
    const int64_t null_mask_shape[2] = {1, 2};
    uint8_t null_mask_data[2] = {1, 1};
    const char* ve_in[] = {"x", "t", "ctx", "ctx_mask", "spk", "style"};
    const char* ve_out[] = {"v"};

    for (int step = 0; step < kFlowSteps; step++) {
      if (abort_flag.load()) return {};
      float t_val = tg[step];
      float dt = tg[step + 1] - tg[step];
      Ort::Value c_vals[6] = {
          Ort::Value::CreateTensor<float>(mem, x.data(), x.size(), x_shape, 3),
          Ort::Value::CreateTensor<float>(mem, &t_val, 1, t_shape, 1),
          Ort::Value::CreateTensor<float>(mem, ctx_ptr, (size_t)L * kStyleDim, ctx_shape, 3),
          Ort::Value::CreateTensor<bool>(mem, reinterpret_cast<bool*>(mask.data()), mask.size(), mask_shape, 2),
          Ort::Value::CreateTensor<float>(mem, const_cast<float*>(v.spk), kSpkDim, spk_shape, 2),
          Ort::Value::CreateTensor<float>(mem, const_cast<float*>(v.style), kStyleElems, style_shape, 3),
      };
      auto vc_out = s_vn_ve->Run(Ort::RunOptions{nullptr}, ve_in, c_vals, 6, ve_out, 1);
      const float* vc = vc_out[0].GetTensorData<float>();

      if (step < kFlowSteps - 1) {
        Ort::Value u_vals[6] = {
            Ort::Value::CreateTensor<float>(mem, x.data(), x.size(), x_shape, 3),
            Ort::Value::CreateTensor<float>(mem, &t_val, 1, t_shape, 1),
            Ort::Value::CreateTensor<float>(mem, null_ctx.data(), null_ctx.size(), null_ctx_shape, 3),
            Ort::Value::CreateTensor<bool>(mem, reinterpret_cast<bool*>(null_mask_data), 2, null_mask_shape, 2),
            Ort::Value::CreateTensor<float>(mem, null_spk, kSpkDim, spk_shape, 2),
            Ort::Value::CreateTensor<float>(mem, null_style, kStyleElems, style_shape, 3),
        };
        auto vu_out = s_vn_ve->Run(Ort::RunOptions{nullptr}, ve_in, u_vals, 6, ve_out, 1);
        const float* vu = vu_out[0].GetTensorData<float>();
        for (size_t k = 0; k < x.size(); k++)
          x[k] += dt * (vu[k] + kFlowCfg * (vc[k] - vu[k]));
      } else {
        for (size_t k = 0; k < x.size(); k++) x[k] += dt * vc[k];
      }
    }
    if (abort_flag.load()) return {};

    const char* dec_in[] = {"x"};
    const char* dec_out[] = {"wav"};
    Ort::Value dec_x = Ort::Value::CreateTensor<float>(mem, x.data(), x.size(), x_shape, 3);
    auto dec_outs = s_vn_dec->Run(Ort::RunOptions{nullptr}, dec_in, &dec_x, 1, dec_out, 1);
    auto info = dec_outs[0].GetTensorTypeAndShapeInfo();
    size_t n = info.GetElementCount();
    const float* raw = dec_outs[0].GetTensorData<float>();
    if (!n) return {};

    size_t a = 0, b = n;
    while (a < b && std::fabs(raw[a]) < 0.004f) a++;
    while (b > a && std::fabs(raw[b - 1]) < 0.004f) b--;
    if (a > 240) a -= 240; else a = 0;
    if (b + 300 < n) b += 300; else b = n;
    size_t len = b > a ? (b - a) : 0;
    if (!len) return {};

    std::vector<float> wav(len);
    const float boost = 2.0f;
    const float inv_tanh = 1.0f / std::tanh(boost);
    for (size_t k = 0; k < len; k++) {
      float s0 = std::tanh(raw[a + k] * boost) * inv_tanh;
      wav[k] = std::max(-1.0f, std::min(s0, 1.0f));
    }
    wav = pstranslate_time_stretch(wav, req_spd, kSampleRate);
    size_t fade = std::min((size_t)(kSampleRate / 200), wav.size() / 2);
    for (size_t k = 0; k < fade; k++) {
      float w = (float)k / (float)fade;
      wav[k] *= w;
      wav[wav.size() - 1 - k] *= w;
    }
    return wav;
  }

  const Voice* find_voice(const std::string& id) const {
    if (voices.empty()) return nullptr;
    if (!id.empty()) {
      for (const Voice& v : voices)
        if (v.id == id) return &v;
    }
    int idx = (default_voice >= 0 && default_voice < (int)voices.size()) ? default_voice : 0;
    return &voices[idx];
  }
};

TtsState& st() {
  static TtsState s;
  return s;
}

void* player_main(void*) {
  TtsState& s = st();
  while (true) {
    TtsState::PlayItem item;
    pthread_mutex_lock(&s.p_mu);
    while (s.play_q.empty()) {
      s.playing.store(false);
      pthread_cond_wait(&s.p_cv, &s.p_mu);
    }
    item = std::move(s.play_q.front());
    s.play_q.pop_front();
    s.playing.store(true);
    pthread_mutex_unlock(&s.p_mu);
    if (item.gen != s.play_gen.load()) continue;
    s.audio.play_mono(item.wav.data(), item.wav.size(), item.sample_rate, item.volume, s.abort_flag);
  }
  return nullptr;
}

void* worker_main(void*) {
  TtsState& s = st();
  while (true) {
    SpeechJob job;
    uint32_t my_gen = 0;
    pthread_mutex_lock(&s.q_mu);
    while (s.queue.empty()) {
      s.speaking.store(false);
      pthread_cond_wait(&s.cv, &s.q_mu);
    }
    job = std::move(s.queue.front());
    s.queue.pop_front();
    int waiting = (int)s.queue.size();
    s.abort_flag.store(false);
    my_gen = s.play_gen.load();
    s.speaking.store(true);
    pthread_mutex_unlock(&s.q_mu);

    float eff_speed = job.speed;
    if (waiting >= 3) eff_speed = std::min(2.5f, eff_speed * 1.50f);
    else if (waiting >= 1) eff_speed = std::min(2.5f, eff_speed * 1.25f);

    const Voice* v = s.find_voice(job.voice);
    if (!v) continue;
    int cmode = (v->engine == ENG_VIENEU) ? 2 : (v->engine == ENG_PIPER ? 1 : 0);
    auto chunks = normalize_and_chunk(job.text, cmode);
    tm_log("TTS job [%s] %zu chunks (spd=%.2f q=%d): %s",
           v->id.c_str(), chunks.size(), eff_speed, waiting, job.text.c_str());
    for (size_t ci = 0; ci < chunks.size(); ci++) {
      const std::string& ch = chunks[ci];
      if (s.abort_flag.load() || my_gen != s.play_gen.load()) break;
      try {
        struct timespec ts0{}, ts1{};
        clock_gettime(CLOCK_MONOTONIC, &ts0);
        std::vector<float> wav;
        int sr = kSampleRate;
        const char* eng_tag = "Kokoro";
        if (v->engine == ENG_KOKORO) {
          sr = kSampleRate;
          eng_tag = "Kokoro";
          wav = s.synthesize_kokoro_chunk(ch, *v, eff_speed);
        } else if (v->engine == ENG_TRADA) {
          sr = kSampleRate;
          eng_tag = "TraDa";
          wav = s.synthesize_trada_chunk(ch, *v, eff_speed);
        } else if (v->engine == ENG_VIENEU) {
          sr = kSampleRate;
          eng_tag = "VieNeu";
          wav = s.synthesize_vieneu_chunk(ch, *v, eff_speed, ci + 1 == chunks.size());
        } else {
          sr = 22050;
          eng_tag = "Piper";
          wav = s.synthesize_piper_chunk(ch, *v, eff_speed);
        }
        clock_gettime(CLOCK_MONOTONIC, &ts1);
        double synth_ms = (ts1.tv_sec - ts0.tv_sec) * 1000.0 + (ts1.tv_nsec - ts0.tv_nsec) / 1e6;
        float peak = 0.0f;
        for (float f : wav) peak = std::max(peak, std::fabs(f));
        tm_log("TTS synth [%s]: %.0f ms -> %zu samples (%.2fs @ %dHz) peak=%.3f | %s",
               eng_tag, synth_ms, wav.size(),
               (double)wav.size() / (double)sr, sr, peak, ch.c_str());
        if (!wav.empty() && !s.abort_flag.load() && my_gen == s.play_gen.load()) {
          pthread_mutex_lock(&s.p_mu);
          s.play_q.push_back(TtsState::PlayItem{std::move(wav), sr, job.volume, my_gen});
          pthread_cond_signal(&s.p_cv);
          pthread_mutex_unlock(&s.p_mu);
        }
      } catch (const std::exception& e) {
        tm_log("TTS synth err: %s", e.what());
      } catch (...) {
        tm_log("TTS synth err (unknown)");
      }
    }
  }
  return nullptr;
}

bool load_vieneu_voices_bin(TtsState& s, const std::string& path) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  char magic[4];
  uint32_t ver = 0, count = 0, def_idx = 0;
  if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "VNVO", 4) != 0 ||
      fread(&ver, 4, 1, f) != 1 || ver != 1 ||
      fread(&count, 4, 1, f) != 1 || count == 0 || count > 64 ||
      fread(&def_idx, 4, 1, f) != 1) {
    fclose(f);
    return false;
  }
  if (fread(s.null_spk, sizeof(float), kSpkDim, f) != kSpkDim ||
      fread(s.null_style, sizeof(float), kStyleElems, f) != kStyleElems) {
    fclose(f);
    return false;
  }
  for (uint32_t i = 0; i < count; i++) {
    Voice v;
    char id[64], name[128], gender[16], desc[128];
    if (fread(id, 1, sizeof id, f) != sizeof id ||
        fread(name, 1, sizeof name, f) != sizeof name ||
        fread(gender, 1, sizeof gender, f) != sizeof gender ||
        fread(desc, 1, sizeof desc, f) != sizeof desc ||
        fread(v.spk, sizeof(float), kSpkDim, f) != kSpkDim ||
        fread(v.style, sizeof(float), kStyleElems, f) != kStyleElems) {
      fclose(f);
      return false;
    }
    id[63] = name[127] = gender[15] = desc[127] = '\0';
    v.id = id;
    v.name = name;
    v.gender = gender;
    std::string ds = desc;
    /* Normalize "Nam · Nam · ..." / "Nữ · Nam · ..." -> "Miền Nam · ..." for Southern filter */
    if (ds.find("· Nam ·") != std::string::npos) {
      ds = std::string("Miền Nam · ") + (v.gender == "female" ? "Nữ · " : "Nam · ") + "VieNeu Stream";
    } else {
      ds = std::string("Miền Bắc · ") + (v.gender == "female" ? "Nữ · " : "Nam · ") + "VieNeu Stream";
    }
    v.desc = ds;
    v.engine = ENG_VIENEU;
    s.voices.push_back(std::move(v));
  }
  fclose(f);
  return true;
}

bool load_trada_voices_bin(TtsState& s, const std::string& path) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  char magic[4];
  uint32_t ver = 0, count = 0;
  if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "TDVO", 4) != 0 ||
      fread(&ver, 4, 1, f) != 1 || ver != 1 ||
      fread(&count, 4, 1, f) != 1 || count == 0 || count > 64) {
    fclose(f);
    return false;
  }
  for (uint32_t i = 0; i < count; i++) {
    Voice v;
    char id[64], name[128], gender[16], desc[128];
    if (fread(id, 1, sizeof id, f) != sizeof id ||
        fread(name, 1, sizeof name, f) != sizeof name ||
        fread(gender, 1, sizeof gender, f) != sizeof gender ||
        fread(desc, 1, sizeof desc, f) != sizeof desc ||
        fread(v.spk, sizeof(float), kSpkDim, f) != kSpkDim) {
      fclose(f);
      return false;
    }
    id[63] = name[127] = gender[15] = desc[127] = '\0';
    v.id = id;
    v.name = name;
    v.gender = gender;
    v.desc = desc;
    v.engine = ENG_TRADA;
    s.voices.push_back(std::move(v));
  }
  fclose(f);
  return true;
}

bool load_piper_tokens(TtsState& s, const std::string& path) {
  std::ifstream f(path);
  if (!f.is_open()) return false;
  s.piper_vocab.clear();
  std::string line;
  while (std::getline(f, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    size_t sp = line.rfind(' ');
    if (sp == std::string::npos || sp == 0) continue;
    std::string sym = line.substr(0, sp);
    int id = atoi(line.c_str() + sp + 1);
    s.piper_vocab[sym] = id;
  }
  if (s.piper_vocab.count("_")) s.piper_pad = s.piper_vocab["_"];
  if (s.piper_vocab.count("^")) s.piper_bos = s.piper_vocab["^"];
  if (s.piper_vocab.count("$")) s.piper_eos = s.piper_vocab["$"];
  return !s.piper_vocab.empty();
}

bool load_kokoro_vocab(TtsState& s, const std::string& path) {
  std::ifstream f(path);
  if (!f.is_open()) return false;
  s.kokoro_vocab.clear();
  std::string line;
  while (std::getline(f, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    size_t tab = line.find('\t');
    if (tab == std::string::npos || tab == 0) continue;
    std::string sym = line.substr(0, tab);
    int id = atoi(line.c_str() + tab + 1);
    s.kokoro_vocab[sym] = id;
  }
  return !s.kokoro_vocab.empty();
}

bool load_lexicon_map(std::unordered_map<std::string, std::string>& dst, const std::string& path) {
  std::ifstream f(path);
  if (!f.is_open()) return false;
  dst.clear();
  dst.reserve(34000);
  std::string line;
  while (std::getline(f, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    size_t tab = line.find('\t');
    if (tab == std::string::npos || tab == 0) continue;
    dst.emplace(line.substr(0, tab), line.substr(tab + 1));
  }
  return !dst.empty();
}

}  // namespace

struct CustomThreadArg {
  OrtThreadWorkerFn fn;
  void* param;
};

static void* custom_ort_thread_trampoline(void* p) {
  auto* arg = static_cast<CustomThreadArg*>(p);
  OrtThreadWorkerFn fn = arg->fn;
  void* param = arg->param;
  delete arg;
  fn(param);
  return nullptr;
}

static OrtCustomThreadHandle custom_ort_create_thread(void*, OrtThreadWorkerFn fn, void* param) {
  pthread_t t{};
  pthread_attr_t at;
  pthread_attr_init(&at);
  pthread_attr_setstacksize(&at, 2 * 1024 * 1024);
  auto* arg = new CustomThreadArg{fn, param};
  if (pthread_create(&t, &at, custom_ort_thread_trampoline, arg) != 0) {
    delete arg;
    pthread_attr_destroy(&at);
    return nullptr;
  }
  pthread_attr_destroy(&at);
  return reinterpret_cast<OrtCustomThreadHandle>(t);
}

static void custom_ort_join_thread(OrtCustomThreadHandle h) {
  if (!h) return;
  pthread_join(reinterpret_cast<pthread_t>(const_cast<OrtCustomHandleType*>(h)), nullptr);
}

static void log_and_unlock_cpuset() {
  uint64_t rmask[2] = {0, 0}, cmask[2] = {0, 0}, wmask[2] = {0, 0};
  syscall(487, 1, 2, (int64_t)-1, sizeof(rmask), rmask);
  syscall(487, 2, 2, (int64_t)-1, sizeof(cmask), cmask);
  syscall(487, 3, 2, (int64_t)-1, sizeof(wmask), wmask);
  uint64_t old_auth = kernel_get_ucred_authid(getpid());
  kernel_set_ucred_authid(getpid(), 0x4801000000000013ULL);
  uint64_t want[2] = {0xFF00ULL, 0};
  int c_rc = (int)syscall(488, 2, 2, (int64_t)-1, sizeof(want), want);
  int w_rc = (int)syscall(488, 3, 2, (int64_t)-1, sizeof(want), want);
  if (old_auth) kernel_set_ucred_authid(getpid(), old_auth);
  uint64_t after[2] = {0, 0};
  syscall(487, 3, 2, (int64_t)-1, sizeof(after), after);
  tm_log("CPU root=0x%lx cset=0x%lx which=0x%lx -> set(c=%d,w=%d) now=0x%lx",
         (unsigned long)rmask[0], (unsigned long)cmask[0], (unsigned long)wmask[0],
         c_rc, w_rc, (unsigned long)after[0]);
}

extern "C" int tm_tts_init(const char* dir, int threads) {
  TtsState& s = st();
  std::lock_guard<std::mutex> g(s.mu);
  if (s.ready) return 0;
  log_and_unlock_cpuset();
  std::string d(dir);
  s.voices.clear();
  s.default_voice = 0;

  try {
    int nthr = threads > 0 ? threads : 1;
    if (!s.env) {
      if (nthr > 1) {
        Ort::ThreadingOptions to;
        to.SetGlobalIntraOpNumThreads(nthr);
        to.SetGlobalInterOpNumThreads(1);
        to.SetGlobalSpinControl(0);
        to.SetGlobalCustomCreateThreadFn(custom_ort_create_thread);
        to.SetGlobalCustomJoinThreadFn(custom_ort_join_thread);
        s.env.reset(new Ort::Env(to, ORT_LOGGING_LEVEL_WARNING, "thuyetminh_tts"));
      } else {
        s.env.reset(new Ort::Env(ORT_LOGGING_LEVEL_WARNING, "thuyetminh_tts"));
      }
    }
    Ort::SessionOptions so;
    if (nthr > 1) {
      so.DisablePerSessionThreads();
    } else {
      so.SetIntraOpNumThreads(1);
      so.SetInterOpNumThreads(1);
    }
    so.AddConfigEntry("session.load_model_format", "ORT");
    so.AddConfigEntry("session.intra_op.allow_spinning", "0");

    /* 1. Kokoro-Vietnamese-Lite (24 kHz studio voices, 1-pass ~0.2s) */
    std::string k_model = d + "/kokoro_vi_lite.ort";
    if (FILE* fk = fopen(k_model.c_str(), "rb")) {
      fclose(fk);
      if (load_kokoro_vocab(s, d + "/kokoro_vocab.txt") &&
          load_lexicon_map(s.kokoro_lex, d + "/kokoro_vi_g2p.tsv")) {
        s.s_kokoro.reset(new Ort::Session(*s.env, k_model.c_str(), so));
        s.has_kokoro = true;
        struct KokoroPreset { const char* id; const char* name; const char* gender; const char* desc; int vid; };
        static const KokoroPreset kKokoro[] = {
            {"kokoro:diemtrinh", "Diễm Trinh", "female",
             "Miền Bắc · Nữ tự nhiên chuẩn studio, 24 kHz (~0,2s)", 0},
            {"kokoro:ducduy",    "Đức Duy",    "male",
             "Miền Bắc · Nam tự nhiên chuẩn studio, 24 kHz (~0,2s)", 1},
        };
        for (const auto& kp : kKokoro) {
          Voice v;
          v.id = kp.id; v.name = kp.name; v.gender = kp.gender; v.desc = kp.desc;
          v.engine = ENG_KOKORO; v.kokoro_vid = kp.vid;
          s.voices.push_back(std::move(v));
        }
        s.default_voice = 0;
        tm_log("TTS: Kokoro-Vi-Lite sẵn sàng (2 giọng 24kHz, %zu từ)", s.kokoro_lex.size());
      }
    }

    /* 2. Trà Đá TTS 10M (24 kHz, 2-step ~0.1s, 3 giọng Miền Nam + 8 giọng phong cách) */
    std::string td_enc = d + "/trada_enc.ort";
    if (FILE* ft = fopen(td_enc.c_str(), "rb")) {
      fclose(ft);
      size_t before_td = s.voices.size();
      if (load_trada_voices_bin(s, d + "/trada_voices.bin")) {
        s.s_trada_enc.reset(new Ort::Session(*s.env, td_enc.c_str(), so));
        s.s_trada_cfm.reset(new Ort::Session(*s.env, (d + "/trada_cfm2.ort").c_str(), so));
        s.s_trada_dec.reset(new Ort::Session(*s.env, (d + "/trada_dec.ort").c_str(), so));
        s.istft.init();
        s.has_trada = true;
        tm_log("TTS: Trà Đá 10M sẵn sàng (%zu giọng 24kHz siêu tốc)", s.voices.size() - before_td);
      }
    }

    /* 3. Piper VITS Vietnamese (22.05 kHz, 1-pass ~0.35s, 5 Bắc + 1 Miền Nam) */
    std::string p_model = d + "/piper_csa.ort";
    if (FILE* fp = fopen(p_model.c_str(), "rb")) {
      fclose(fp);
      if (load_piper_tokens(s, d + "/piper_tokens.txt") &&
          load_lexicon_map(s.piper_lex, d + "/vi_piper_g2p.tsv")) {
        s.s_piper.reset(new Ort::Session(*s.env, p_model.c_str(), so));
        s.has_piper = true;
        struct PiperPreset { const char* id; const char* name; const char* gender; const char* desc; int sid; float pitch; float rate; };
        static const PiperPreset kPiper[] = {
            {"piper:hatde",    "Hạt Dẻ",             "female", "Miền Bắc · Nữ ấm áp, không trễ (~0,3s)",       0, 1.00f, 0.99f},
            {"piper:quanghuy", "Quang Huy",          "male",   "Miền Bắc · Nam ấm áp, không trễ (~0,3s)",      2, 1.00f, 0.65f},
            {"piper:daihai",   "Đại Hải",            "male",   "Miền Bắc · Nam trầm, không trễ (~0,3s)",       2, 0.88f, 0.65f},
            {"piper:lyly",     "Ly Ly",              "female", "Miền Bắc · Nữ trong trẻo, không trễ (~0,3s)",  1, 1.00f, 0.57f},
            {"piper:thuha",    "Thu Hà",             "female", "Miền Bắc · Nữ tự nhiên, không trễ (~0,3s)",    3, 1.00f, 0.75f},
            {"piper:yennhi",   "Yến Nhi (Miền Nam)", "female", "Miền Nam · Nữ nhẹ nhàng, không trễ (~0,3s)",   4, 1.00f, 1.00f},
        };
        for (const auto& pp : kPiper) {
          Voice v;
          v.id = pp.id; v.name = pp.name; v.gender = pp.gender; v.desc = pp.desc;
          v.engine = ENG_PIPER; v.piper_sid = pp.sid; v.piper_pitch = pp.pitch; v.piper_rate = pp.rate;
          s.voices.push_back(std::move(v));
        }
        tm_log("TTS: Piper VITS sẵn sàng (6 giọng siêu tốc, %zu từ)", s.piper_lex.size());
      }
    }

    /* 4. VieNeu-TTS v3 Nano (Balanced Streaming "tạo tới đâu đọc tới đó", 11 studio voices) */
    for (const auto& e : kVieNeuVocab) s.vn_vocab[e.sym] = e.id;
    std::string vn_te = d + "/text_encoder.ort";
    if (FILE* fv = fopen(vn_te.c_str(), "rb")) {
      fclose(fv);
      if (load_vieneu_voices_bin(s, d + "/voices_v3_nano.bin") &&
          load_lexicon_map(s.vn_lex, d + "/vi_g2p.tsv")) {
        s.s_vn_text.reset(new Ort::Session(*s.env, vn_te.c_str(), so));
        s.s_vn_dur.reset(new Ort::Session(*s.env, (d + "/duration_predictor.ort").c_str(), so));
        s.s_vn_ve.reset(new Ort::Session(*s.env, (d + "/vector_estimator.ort").c_str(), so));
        s.s_vn_dec.reset(new Ort::Session(*s.env, (d + "/codec_decoder.ort").c_str(), so));
        Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        int64_t null_ids[2] = {1, 2};
        const int64_t ids_shape[2] = {1, 2};
        const int64_t style_shape[3] = {1, kStyleTokens, kStyleDim};
        Ort::Value vals[2] = {
            Ort::Value::CreateTensor<int64_t>(mem, null_ids, 2, ids_shape, 2),
            Ort::Value::CreateTensor<float>(mem, s.null_style, kStyleElems, style_shape, 3),
        };
        const char* in_n[] = {"ids", "style"};
        const char* out_n[] = {"ctx"};
        auto out = s.s_vn_text->Run(Ort::RunOptions{nullptr}, in_n, vals, 2, out_n, 1);
        const float* p = out[0].GetTensorData<float>();
        s.null_ctx.assign(p, p + 2 * kStyleDim);
        s.has_vieneu = true;
        tm_log("TTS: VieNeu Stream sẵn sàng (11 giọng 24kHz, %zu từ)", s.vn_lex.size());
      }
    }

    if (!s.has_kokoro && !s.has_trada && !s.has_piper && !s.has_vieneu) {
      snprintf(s.status, sizeof s.status, "thiếu model TTS trong %s", dir);
      return -1;
    }

    if (!s.worker_started) {
      pthread_t t, tp;
      pthread_attr_t at;
      pthread_attr_init(&at);
      pthread_attr_setstacksize(&at, 2 * 1024 * 1024);
      pthread_create(&t, &at, worker_main, nullptr);
      pthread_detach(t);
      pthread_create(&tp, &at, player_main, nullptr);
      pthread_detach(tp);
      pthread_attr_destroy(&at);
      s.worker_started = true;
    }

    s.ready = true;
    std::string engs;
    if (s.has_kokoro) engs += "Kokoro";
    if (s.has_trada)  { if (!engs.empty()) engs += " + "; engs += "Trà Đá"; }
    if (s.has_piper)  { if (!engs.empty()) engs += " + "; engs += "Piper"; }
    if (s.has_vieneu) { if (!engs.empty()) engs += " + "; engs += "VieNeu Stream"; }
    snprintf(s.status, sizeof s.status, "%s sẵn sàng (%zu giọng)",
             engs.c_str(), s.voices.size());
    return 0;
  } catch (const std::exception& e) {
    snprintf(s.status, sizeof s.status, "nạp TTS lỗi: %s", e.what());
  } catch (...) {
    snprintf(s.status, sizeof s.status, "nạp TTS lỗi (không rõ)");
  }
  s.s_kokoro.reset();
  s.s_trada_enc.reset();
  s.s_trada_cfm.reset();
  s.s_trada_dec.reset();
  s.s_piper.reset();
  s.s_vn_text.reset();
  s.s_vn_dur.reset();
  s.s_vn_ve.reset();
  s.s_vn_dec.reset();
  return -1;
}

extern "C" int tm_tts_ready(void) { return st().ready ? 1 : 0; }
extern "C" const char* tm_tts_status(void) { return st().status; }
extern "C" int tm_tts_voice_count(void) { return (int)st().voices.size(); }
extern "C" const char* tm_tts_voice_id(int i) {
  auto& v = st().voices;
  return (i >= 0 && i < (int)v.size()) ? v[i].id.c_str() : "";
}
extern "C" const char* tm_tts_voice_name(int i) {
  auto& v = st().voices;
  return (i >= 0 && i < (int)v.size()) ? v[i].name.c_str() : "";
}
extern "C" const char* tm_tts_voice_gender(int i) {
  auto& v = st().voices;
  return (i >= 0 && i < (int)v.size()) ? v[i].gender.c_str() : "";
}
extern "C" const char* tm_tts_voice_desc(int i) {
  auto& v = st().voices;
  return (i >= 0 && i < (int)v.size()) ? v[i].desc.c_str() : "";
}

extern "C" int tm_tts_say(const char* text, const char* voice, float speed, int volume,
                          int interrupt) {
  TtsState& s = st();
  if (!s.ready || !text || !*text) return -1;
  pthread_mutex_lock(&s.q_mu);
  if (interrupt == 1) {
    s.queue.clear();
    s.play_gen.fetch_add(1);
    s.abort_flag.store(true);
    pthread_mutex_lock(&s.p_mu);
    s.play_q.clear();
    pthread_mutex_unlock(&s.p_mu);
  } else if (interrupt == 2) {
    s.queue.clear();
    if (s.speaking.load() && !s.playing.load()) {
      s.play_gen.fetch_add(1);
      s.abort_flag.store(true);
      pthread_mutex_lock(&s.p_mu);
      s.play_q.clear();
      pthread_mutex_unlock(&s.p_mu);
    }
  } else if (s.queue.size() >= 4) {
    s.queue.pop_front();
  }
  s.queue.push_back(SpeechJob{text, voice ? voice : "", speed, volume});
  pthread_cond_signal(&s.cv);
  pthread_mutex_unlock(&s.q_mu);
  return 0;
}

extern "C" int tm_tts_bench(char* out, int out_sz) {
  int prio = getpriority(PRIO_PROCESS, 0);
  snprintf(out, (size_t)out_sz, "{\"ok\":true,\"prio\":%d,\"voices\":%d}",
           prio, tm_tts_voice_count());
  return 0;
}

extern "C" void tm_tts_stop(void) {
  TtsState& s = st();
  pthread_mutex_lock(&s.q_mu);
  s.queue.clear();
  s.play_gen.fetch_add(1);
  s.abort_flag.store(true);
  pthread_mutex_unlock(&s.q_mu);
  pthread_mutex_lock(&s.p_mu);
  s.play_q.clear();
  pthread_mutex_unlock(&s.p_mu);
}

extern "C" int tm_tts_busy(void) {
  TtsState& s = st();
  if (s.speaking.load() || s.playing.load()) return 1;
  pthread_mutex_lock(&s.q_mu);
  int b = !s.queue.empty() ? 1 : 0;
  pthread_mutex_unlock(&s.q_mu);
  return b;
}

extern "C" int tm_tts_synthesizing(void) {
  return st().speaking.load() ? 1 : 0;
}
