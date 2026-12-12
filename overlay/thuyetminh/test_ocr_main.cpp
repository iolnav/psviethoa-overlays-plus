/* Standalone check: ONNX Runtime + OCR running inside a PS5 payload.
 * Grabs the current frame, OCRs it, writes /data/thuyetminh/ocrtest.txt and
 * shows a notification.  Not part of the overlay build.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>

#include <ps5/kernel.h>

#include "tm_capture.h"
#include "tm_ocr.h"

extern "C" {
typedef struct notify_request {
  char useless1[45];
  char message[3075];
} notify_request_t;
int sceKernelSendNotificationRequest(int, notify_request_t*, size_t, int);
}

static void notify(const std::string& s) {
  notify_request_t req;
  memset(&req, 0, sizeof req);
  snprintf(req.message, sizeof req.message, "%s", s.c_str());
  sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
}

static void jailbreak_self() {
  intptr_t ucred = kernel_get_proc_ucred(getpid());
  if (!ucred) return;
  uint32_t zero = 0;
  int64_t caps = -1;
  uint8_t attr = 0x80;
  kernel_copyin(&zero, ucred + 0x04, 4);
  kernel_copyin(&zero, ucred + 0x08, 4);
  kernel_copyin(&zero, ucred + 0x0C, 4);
  kernel_copyin(&zero, ucred + 0x14, 4);
  kernel_copyin(&caps, ucred + 0x60, 8);
  kernel_copyin(&caps, ucred + 0x68, 8);
  kernel_copyin(&attr, ucred + 0x83, 1);
}

int main() {
  jailbreak_self();
  mkdir("/data/thuyetminh", 0777);
  FILE* f = fopen("/data/thuyetminh/ocrtest.txt", "w");
  auto log = [&](const char* fmt, auto... a) {
    if (f) { fprintf(f, fmt, a...); fputc('\n', f); fflush(f); }
  };
  auto t0 = std::chrono::steady_clock::now();
  int rc = tm_ocr_init("/data/thuyetminh/models/ocr", 2);
  double init_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  log("init rc=%d %.0f ms: %s", rc, init_ms, tm_ocr_status());
  if (rc) {
    notify(std::string("Thuyet Minh OCR test: ") + tm_ocr_status());
    if (f) fclose(f);
    return 1;
  }
  static tm_ocr_line_t lines[64];
  tm_ocr_timing_t tm{};
  std::string summary;
  for (int pass = 0; pass < 3; pass++) {
    tm_cap_lock();
    int g = tm_cap_grab();
    if (g) {
      log("grab failed: %s", tm_cap_status());
      tm_cap_unlock();
      break;
    }
    int n;
    if (pass < 2) {
      n = tm_ocr_run(tm_cap_luma(), TM_W, TM_H, TM_PITCH, lines, 64, &tm);
      log("pass %d full frame: %d lines det %.1f ms rec %.1f ms", pass, n, tm.det_ms, tm.rec_ms);
    } else {
      /* a subtitle-sized strip in the middle-bottom */
      const uint8_t* p = tm_cap_luma() + (size_t)580 * TM_PITCH + 600;
      n = tm_ocr_run(p, 720, 260, TM_PITCH, lines, 64, &tm);
      log("pass %d region 720x260: %d lines det %.1f ms rec %.1f ms", pass, n, tm.det_ms, tm.rec_ms);
    }
    tm_cap_unlock();
    for (int i = 0; i < n; i++) {
      log("  [%d,%d,%d,%d] det %.2f conf %.2f  %s", lines[i].x0, lines[i].y0, lines[i].x1,
          lines[i].y1, lines[i].det, lines[i].conf, lines[i].text);
      if (pass == 0 && lines[i].conf > 0.9f && summary.size() < 300) {
        summary += lines[i].text;
        summary += " | ";
      }
    }
  }
  char head[160];
  snprintf(head, sizeof head, "Thuyet Minh OCR test: det %.0f ms, rec %.0f ms\n", tm.det_ms, tm.rec_ms);
  notify(head + summary);
  if (f) fclose(f);
  return 0;
}
