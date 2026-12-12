/* Thuyet Minh: OCR on the PS5 with ONNX Runtime (minimal build, .ort models).
 *
 * Mirrors tools/ocr_ref.py step for step:
 *   detection   PP-OCRv5 mobile det (Apache-2.0, PaddlePaddle)
 *   recognition VieSVTR v7 (CC BY-NC 4.0, MLCV lab UIT) — 229 Vietnamese chars
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "tm_ocr.h"

#include <onnxruntime_cxx_api.h>
#include <pthread.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {

constexpr int   kDetLimit  = 640;
constexpr float kDetThresh = 0.3f;
constexpr float kBoxThresh = 0.55f;
constexpr float kUnclip    = 1.6f;
constexpr int   kMinSide   = 3;
constexpr int   kRecH      = 64;
constexpr int   kRecMaxW   = 1600;

/* VietOCR charset, index i+1 in the model output (0 = CTC blank). */
const char kVocab[] =
    "aAàÀảẢãÃáÁạẠăĂằẰẳẲẵẴắẮặẶâÂầẦẩẨẫẪấẤậẬbBcCdDđĐeEèÈẻẺẽẼéÉẹẸêÊềỀểỂễỄếẾệỆ"
    "fFgGhHiIìÌỉỈĩĨíÍịỊjJkKlLmMnNoOòÒỏỎõÕóÓọỌôÔồỒổỔỗỖốỐộỘơƠờỜởỞỡỠớỚợỢpPqQrR"
    "sStTuUùÙủỦũŨúÚụỤưƯừỪửỬữỮứỨựỰvVwWxXyYỳỲỷỶỹỸýÝỵỴzZ0123456789"
    "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~ ";

struct State {
  std::unique_ptr<Ort::Env> env;
  std::unique_ptr<Ort::Session> det;
  std::unique_ptr<Ort::Session> rec;
  std::vector<std::string> vocab;
  std::mutex lock;
  bool ready = false;
  char status[256] = "chưa nạp model OCR";
};

State& st() {
  static State s;
  return s;
}

void split_utf8(const char* s, std::vector<std::string>& out) {
  out.clear();
  while (*s) {
    unsigned char c = (unsigned char)*s;
    int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
    out.emplace_back(s, (size_t)n);
    s += n;
  }
}

double now_ms() {
  using namespace std::chrono;
  return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

/* Bilinear resize of a gray crop into a float CHW tensor (3 equal channels),
 * value = (pix/255 - mean[c]) / std[c]. */
void resize_norm(const uint8_t* src, int sw, int sh, int pitch, int dw, int dh,
                 const float mean[3], const float stdv[3], float* dst) {
  const float sx = (float)sw / (float)dw, sy = (float)sh / (float)dh;
  const size_t plane = (size_t)dw * dh;
  for (int y = 0; y < dh; y++) {
    float fy = ((float)y + 0.5f) * sy - 0.5f;
    if (fy < 0) fy = 0;
    int y0 = (int)fy;
    int y1 = y0 + 1 < sh ? y0 + 1 : sh - 1;
    float wy = fy - (float)y0;
    const uint8_t* r0 = src + (size_t)y0 * pitch;
    const uint8_t* r1 = src + (size_t)y1 * pitch;
    for (int x = 0; x < dw; x++) {
      float fx = ((float)x + 0.5f) * sx - 0.5f;
      if (fx < 0) fx = 0;
      int x0 = (int)fx;
      int x1 = x0 + 1 < sw ? x0 + 1 : sw - 1;
      float wx = fx - (float)x0;
      float top = r0[x0] + (r0[x1] - r0[x0]) * wx;
      float bot = r1[x0] + (r1[x1] - r1[x0]) * wx;
      float v = (top + (bot - top) * wy) / 255.0f;
      size_t i = (size_t)y * dw + x;
      dst[i] = (v - mean[0]) / stdv[0];
      dst[plane + i] = (v - mean[1]) / stdv[1];
      dst[2 * plane + i] = (v - mean[2]) / stdv[2];
    }
  }
}

struct Box {
  int x0, y0, x1, y1;
  float score;
};

std::vector<Box> detect(State& s, const uint8_t* gray, int w, int h, int pitch) {
  float r = std::min(1.0f, (float)kDetLimit / (float)std::max(w, h));
  int nh = std::max(32, (int)std::lround(h * r / 32.0f) * 32);
  int nw = std::max(32, (int)std::lround(w * r / 32.0f) * 32);

  static const float mean[3] = {0.485f, 0.456f, 0.406f};
  static const float stdv[3] = {0.229f, 0.224f, 0.225f};
  std::vector<float> input((size_t)3 * nw * nh);
  resize_norm(gray, w, h, pitch, nw, nh, mean, stdv, input.data());

  Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
  const int64_t shape[4] = {1, 3, nh, nw};
  Ort::Value x = Ort::Value::CreateTensor<float>(mem, input.data(), input.size(), shape, 4);
  const char* in_names[] = {"x"};
  Ort::AllocatedStringPtr out_name = s.det->GetOutputNameAllocated(0, Ort::AllocatorWithDefaultOptions());
  const char* out_names[] = {out_name.get()};
  auto outs = s.det->Run(Ort::RunOptions{nullptr}, in_names, &x, 1, out_names, 1);
  const float* prob = outs[0].GetTensorData<float>();

  /* 4-connected components of prob > thresh */
  std::vector<int> label((size_t)nw * nh, 0);
  std::vector<int> stack;
  std::vector<Box> boxes;
  const float sxf = (float)w / nw, syf = (float)h / nh;
  int next = 0;
  for (int y = 0; y < nh; y++) {
    for (int x0 = 0; x0 < nw; x0++) {
      size_t i0 = (size_t)y * nw + x0;
      if (label[i0] || prob[i0] <= kDetThresh) continue;
      ++next;
      int bx0 = x0, bx1 = x0, by0 = y, by1 = y;
      double sum = 0;
      int cnt = 0;
      stack.clear();
      stack.push_back((int)i0);
      label[i0] = next;
      while (!stack.empty()) {
        int i = stack.back();
        stack.pop_back();
        int cx = i % nw, cy = i / nw;
        sum += prob[i];
        cnt++;
        bx0 = std::min(bx0, cx); bx1 = std::max(bx1, cx);
        by0 = std::min(by0, cy); by1 = std::max(by1, cy);
        const int nb[4][2] = {{cx - 1, cy}, {cx + 1, cy}, {cx, cy - 1}, {cx, cy + 1}};
        for (auto& p : nb) {
          if (p[0] < 0 || p[0] >= nw || p[1] < 0 || p[1] >= nh) continue;
          size_t j = (size_t)p[1] * nw + p[0];
          if (label[j] || prob[j] <= kDetThresh) continue;
          label[j] = next;
          stack.push_back((int)j);
        }
      }
      int bw = bx1 - bx0 + 1, bh = by1 - by0 + 1;
      if (std::min(bw, bh) < kMinSide) continue;
      float score = (float)(sum / cnt);
      if (score < kBoxThresh) continue;
      float d = (float)bw * bh * kUnclip / (2.0f * (bw + bh));
      Box b;
      b.x0 = std::max(0, (int)((bx0 - d) * sxf));
      b.y0 = std::max(0, (int)((by0 - d) * syf));
      b.x1 = std::min(w, (int)std::ceil((bx1 + 1 + d) * sxf));
      b.y1 = std::min(h, (int)std::ceil((by1 + 1 + d) * syf));
      b.score = score;
      if (b.x1 - b.x0 >= 6 && b.y1 - b.y0 >= 6) boxes.push_back(b);
    }
  }
  std::sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) {
    int ra = (int)std::lround(a.y0 / 16.0), rb = (int)std::lround(b.y0 / 16.0);
    return ra != rb ? ra < rb : a.x0 < b.x0;
  });
  return boxes;
}

float recognize(State& s, const uint8_t* gray, int w, int h, int pitch, std::string& text) {
  int tw = (int)std::ceil((double)kRecH * w / h / 4.0) * 4;
  tw = std::max(32, std::min(tw, kRecMaxW));
  static const float mean[3] = {0.5f, 0.5f, 0.5f};
  static const float stdv[3] = {0.5f, 0.5f, 0.5f};
  std::vector<float> input((size_t)3 * tw * kRecH);
  resize_norm(gray, w, h, pitch, tw, kRecH, mean, stdv, input.data());

  Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
  const int64_t shape[4] = {1, 3, kRecH, tw};
  Ort::Value x = Ort::Value::CreateTensor<float>(mem, input.data(), input.size(), shape, 4);
  const char* in_names[] = {"image"};
  const char* out_names[] = {"logits"};
  auto outs = s.rec->Run(Ort::RunOptions{nullptr}, in_names, &x, 1, out_names, 1);
  auto info = outs[0].GetTensorTypeAndShapeInfo();
  auto dims = info.GetShape();
  const int steps = (int)dims[1], ncls = (int)dims[2];
  const float* lg = outs[0].GetTensorData<float>();

  text.clear();
  double conf_sum = 0;
  int conf_n = 0, prev = -1;
  for (int t = 0; t < steps; t++) {
    const float* row = lg + (size_t)t * ncls;
    int best = 0;
    float mx = row[0];
    for (int c = 1; c < ncls; c++)
      if (row[c] > mx) { mx = row[c]; best = c; }
    if (best != 0) {
      double z = 0;
      for (int c = 0; c < ncls; c++) z += std::exp((double)(row[c] - mx));
      conf_sum += 1.0 / z;
      conf_n++;
      if (best != prev && best - 1 < (int)s.vocab.size()) text += s.vocab[best - 1];
    }
    prev = best;
  }
  return conf_n ? (float)(conf_sum / conf_n) : 0.0f;
}

}  // namespace

struct OcrThreadArg {
  OrtThreadWorkerFn fn;
  void* param;
};

static void* ocr_ort_thread_trampoline(void* p) {
  auto* arg = static_cast<OcrThreadArg*>(p);
  OrtThreadWorkerFn fn = arg->fn;
  void* param = arg->param;
  delete arg;
  fn(param);
  return nullptr;
}

static OrtCustomThreadHandle ocr_ort_create_thread(void*, OrtThreadWorkerFn fn, void* param) {
  pthread_t t{};
  pthread_attr_t at;
  pthread_attr_init(&at);
  pthread_attr_setstacksize(&at, 2 * 1024 * 1024);
  auto* arg = new OcrThreadArg{fn, param};
  if (pthread_create(&t, &at, ocr_ort_thread_trampoline, arg) != 0) {
    delete arg;
    pthread_attr_destroy(&at);
    return nullptr;
  }
  pthread_attr_destroy(&at);
  return reinterpret_cast<OrtCustomThreadHandle>(t);
}

static void ocr_ort_join_thread(OrtCustomThreadHandle h) {
  if (!h) return;
  pthread_join(reinterpret_cast<pthread_t>(const_cast<OrtCustomHandleType*>(h)), nullptr);
}

extern "C" int tm_ocr_init(const char* dir, int threads) {
  State& s = st();
  std::lock_guard<std::mutex> g(s.lock);
  if (s.ready) return 0;
  try {
    split_utf8(kVocab, s.vocab);
    int nthr = threads > 0 ? threads : 3;
    if (!s.env) {
      if (nthr > 1) {
        Ort::ThreadingOptions to;
        to.SetGlobalIntraOpNumThreads(nthr);
        to.SetGlobalInterOpNumThreads(1);
        to.SetGlobalSpinControl(0);
        to.SetGlobalCustomCreateThreadFn(ocr_ort_create_thread);
        to.SetGlobalCustomJoinThreadFn(ocr_ort_join_thread);
        s.env.reset(new Ort::Env(to, ORT_LOGGING_LEVEL_WARNING, "thuyetminh"));
      } else {
        s.env.reset(new Ort::Env(ORT_LOGGING_LEVEL_WARNING, "thuyetminh"));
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
    std::string d(dir);
    std::string det = d + "/det.ort", rec = d + "/rec.ort";
    s.det.reset(new Ort::Session(*s.env, det.c_str(), so));
    s.rec.reset(new Ort::Session(*s.env, rec.c_str(), so));
    s.ready = true;
    snprintf(s.status, sizeof s.status, "OCR sẵn sàng (%zu ký tự, %d luồng)", s.vocab.size(),
             threads);
    return 0;
  } catch (const std::exception& e) {
    snprintf(s.status, sizeof s.status, "nạp model OCR lỗi: %s", e.what());
  } catch (...) {
    snprintf(s.status, sizeof s.status, "nạp model OCR lỗi (không rõ)");
  }
  s.det.reset();
  s.rec.reset();
  return -1;
}

extern "C" int tm_ocr_ready(void) { return st().ready ? 1 : 0; }
extern "C" const char* tm_ocr_status(void) { return st().status; }

extern "C" int tm_ocr_run(const uint8_t* gray, int w, int h, int pitch, tm_ocr_line_t* out,
                          int max, tm_ocr_timing_t* timing) {
  State& s = st();
  std::lock_guard<std::mutex> g(s.lock);
  if (!s.ready || w < 8 || h < 8) return -1;
  try {
    double t0 = now_ms();
    std::vector<Box> boxes = detect(s, gray, w, h, pitch);
    double t1 = now_ms();
    int n = 0;
    std::string text;
    for (const Box& b : boxes) {
      if (n >= max) break;
      float conf = recognize(s, gray + (size_t)b.y0 * pitch + b.x0, b.x1 - b.x0, b.y1 - b.y0,
                             pitch, text);
      tm_ocr_line_t& L = out[n++];
      L.x0 = b.x0; L.y0 = b.y0; L.x1 = b.x1; L.y1 = b.y1;
      L.det = b.score;
      L.conf = conf;
      snprintf(L.text, sizeof L.text, "%s", text.c_str());
    }
    double t2 = now_ms();
    if (timing) {
      timing->det_ms = (float)(t1 - t0);
      timing->rec_ms = (float)(t2 - t1);
    }
    return n;
  } catch (const std::exception& e) {
    snprintf(s.status, sizeof s.status, "OCR lỗi: %s", e.what());
  } catch (...) {
    snprintf(s.status, sizeof s.status, "OCR lỗi (không rõ)");
  }
  return -1;
}
