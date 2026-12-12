/* PSVIETHOA Thuyet Minh: see psvh_tm_launch.h.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "psvh_tm_launch.h"

#include "notify.h"
#include "psvh_lang_loader.h"
#include "psvh_tile.h"
#include "psvh_tm_assets.h"
#include "../common/log.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#define TM_TILE_ID     "FAKE08390"
#define ELFLDR_PORT    9021
#define TM_MODE_FILE   PSVH_TM_ROOT "/service_mode.txt"

/* What the engine needs.  `need` = engine cannot work without it. */
static const struct {
  const char *path;
  const char *what;
  int need;
} k_files[] = {
  {PSVH_TM_ROOT "/tm_engine.elf", "tm_engine.elf", 1},
  {PSVH_TM_ROOT "/models/ocr/det.ort", "models/ocr/det.ort", 1},
  {PSVH_TM_ROOT "/models/ocr/rec.ort", "models/ocr/rec.ort", 1},
  {PSVH_TM_ROOT "/models/tts/kokoro_vi_lite.ort", "models/tts/kokoro_vi_lite.ort", 0},
  {PSVH_TM_ROOT "/models/tts/trada_enc.ort", "models/tts/trada_enc.ort", 0},
  {PSVH_TM_ROOT "/models/tts/piper_csa.ort", "models/tts/piper_csa.ort", 0},
};

int psvh_tm_get_mode(void) {
  int fd = open(TM_MODE_FILE, O_RDONLY);
  if (fd < 0) return 1; /* default ON */
  char b[16] = {0};
  ssize_t r = read(fd, b, sizeof(b) - 1);
  close(fd);
  if (r <= 0) return 1;
  return b[0] != '0';
}

void psvh_tm_set_mode(int on) {
  int fd = open(TM_MODE_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd < 0) return;
  const char *s = on ? "1\n" : "0\n";
  (void)!write(fd, s, 2);
  close(fd);
}

static int file_ok(const char *p) {
  struct stat st;
  return stat(p, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
}

static int engine_listening(void) {
  int c = socket(AF_INET, SOCK_STREAM, 0);
  if (c < 0) return 0;
  struct timeval tv = {0, 800000};
  setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_port = htons(PSVH_TM_PORT);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  int ok = 0;
  if (connect(c, (struct sockaddr *)&a, sizeof a) == 0) {
    static const char req[] = "GET /api/tm/overlay.txt HTTP/1.0\r\n\r\n";
    if (send(c, req, sizeof(req) - 1, 0) == (ssize_t)(sizeof(req) - 1)) {
      char buf[32] = {0};
      ssize_t rn = recv(c, buf, sizeof(buf) - 1, 0);
      if (rn >= 12 && strncmp(buf, "HTTP/1.", 7) == 0) ok = 1;
    }
  }
  close(c);
  return ok;
}

int psvh_tm_check_json(char *out, size_t out_size) {
  int n = snprintf(out, out_size, "{\"missing\":[");
  int missing_needed = 0, first = 1;
  for (size_t i = 0; i < sizeof k_files / sizeof *k_files; i++) {
    if (file_ok(k_files[i].path)) continue;
    if (k_files[i].need) missing_needed++;
    n += snprintf(out + n, out_size > (size_t)n ? out_size - n : 0,
                  "%s{\"file\":\"%s\",\"need\":%s}", first ? "" : ",", k_files[i].what,
                  k_files[i].need ? "true" : "false");
    first = 0;
  }
  n += snprintf(out + n, out_size > (size_t)n ? out_size - n : 0,
                "],\"ok\":%s,\"running\":%s,\"mode\":%s,\"root\":\"" PSVH_TM_ROOT "\"}",
                missing_needed ? "false" : "true",
                engine_listening() ? "true" : "false",
                psvh_tm_get_mode() ? "true" : "false");
  return missing_needed;
}

/* Hand the engine ELF to elfldr, exactly like sending it from a PC. */
static int send_to_elfldr(const char *path, char *msg, size_t msg_size) {
  int fd = open(path, O_RDONLY);
  if (fd < 0) {
    snprintf(msg, msg_size, "không mở được %s", path);
    return -1;
  }
  struct stat st;
  fstat(fd, &st);
  size_t size = (size_t)st.st_size;
  unsigned char *buf = malloc(size);
  if (!buf) {
    close(fd);
    snprintf(msg, msg_size, "thiếu bộ nhớ (%zu byte)", size);
    return -1;
  }
  size_t got = 0;
  while (got < size) {
    ssize_t r = read(fd, buf + got, size - got);
    if (r <= 0) break;
    got += (size_t)r;
  }
  close(fd);
  if (got != size) {
    free(buf);
    snprintf(msg, msg_size, "đọc %s lỗi", path);
    return -1;
  }
  int c = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_port = htons(ELFLDR_PORT);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (c < 0 || connect(c, (struct sockaddr *)&a, sizeof a) != 0) {
    if (c >= 0) close(c);
    free(buf);
    snprintf(msg, msg_size, "không gọi được elfldr (cổng %d)", ELFLDR_PORT);
    return -1;
  }
  size_t sent = 0;
  while (sent < size) {
    ssize_t w = send(c, buf + sent, size - sent, 0);
    if (w <= 0) break;
    sent += (size_t)w;
  }
  close(c);
  free(buf);
  if (sent != size) {
    snprintf(msg, msg_size, "gửi engine cho elfldr bị ngắt");
    return -1;
  }
  snprintf(msg, msg_size, "đã gửi tm_engine.elf (%zu byte) cho elfldr", size);
  return 0;
}

int psvh_tm_start_engine(char *msg, size_t msg_size) {
  psvh_tm_set_mode(1);
  if (engine_listening()) {
    snprintf(msg, msg_size, "engine đang chạy");
    return 0;
  }
  for (size_t i = 0; i < sizeof k_files / sizeof *k_files; i++) {
    if (k_files[i].need && !file_ok(k_files[i].path)) {
      snprintf(msg, msg_size, "thiếu %s/%s", PSVH_TM_ROOT, k_files[i].what);
      return -1;
    }
  }
  return send_to_elfldr(PSVH_TM_ROOT "/tm_engine.elf", msg, msg_size);
}

int psvh_tm_stop_engine(char *msg, size_t msg_size) {
  psvh_tm_set_mode(0);
  int c = socket(AF_INET, SOCK_STREAM, 0);
  int got_reply = 0;
  if (c >= 0) {
    struct timeval tv = {1, 0};
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(PSVH_TM_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(c, (struct sockaddr *)&a, sizeof a) == 0) {
      const char *req = "POST /api/tm/quit HTTP/1.0\r\nContent-Length: 0\r\n\r\n";
      (void)!send(c, req, strlen(req), 0);
      char buf[128];
      if (recv(c, buf, sizeof buf, 0) > 0) got_reply = 1;
    }
    close(c);
  }
  if (!got_reply) {
    FILE *pf = fopen(PSVH_TM_ROOT "/engine.pid", "r");
    if (pf) {
      int pid = 0;
      if (fscanf(pf, "%d", &pid) == 1 && pid > 1 && pid != (int)getpid()) {
        kill((pid_t)pid, SIGKILL);
      }
      fclose(pf);
    }
  }
  snprintf(msg, msg_size, "đã tắt chế độ Thuyết Minh (0%% CPU/RAM)");
  return 0;
}

int psvh_tm_install_tile(void) {
  char msg[256];
  int rc = psvh_tile_install_custom(TM_TILE_ID, psvh_tm_icon_png, psvh_tm_icon_png_len,
                                    psvh_tm_param_json, psvh_tm_param_json_len, msg,
                                    sizeof msg);
  if (rc == 0) LOG_INFO("Tile Thuyet Minh: %s", msg);
  else LOG_WARN("Tile Thuyet Minh chua tao duoc (%d): %s", rc, msg);
  return rc;
}

static void *tm_thread(void *arg) {
  (void)arg;
  /* let the cheat service and the notifications go first */
  sleep(2);

  if (!psvh_tm_get_mode()) {
    LOG_INFO("Thuyet Minh: dang o che do TAT (tiet kiem CPU/RAM) — khong tu chay engine");
    return NULL;
  }

  char msg[256];
  int rc = -1;

  /* missing files: tell the user once, in plain words */
  char missing[512] = {0};
  int n = 0, need = 0;
  for (size_t i = 0; i < sizeof k_files / sizeof *k_files; i++) {
    if (!k_files[i].need || file_ok(k_files[i].path)) continue;
    need++;
    n += snprintf(missing + n, sizeof missing > (size_t)n ? sizeof missing - n : 0, "\n- %s",
                  k_files[i].what);
  }
  if (need) {
    LOG_WARN("Thuyet Minh: thieu %d file trong " PSVH_TM_ROOT, need);
    notify_send(PSVH_T("Thuyết Minh: chưa đủ dữ liệu. Chép thư mục \"thuyetminh\" "
                       "vào /data/ (qua FTP). Còn thiếu:%s",
                       "Narration: data missing. Copy the \"thuyetminh\" folder "
                       "to /data/ (via FTP). Missing:%s"),
                missing);
    return NULL;
  }

  for (int attempt = 0; attempt < 3; attempt++) {
    rc = psvh_tm_start_engine(msg, sizeof msg);
    LOG_INFO("Thuyet Minh engine [try %d] (%d): %s", attempt + 1, rc, msg);
    if (rc == 0) break;
    sleep(1);
  }
  if (rc != 0)
    notify_send(PSVH_T("Thuyết Minh: không bật được engine — %s",
                       "Narration: could not start the engine — %s"), msg);
  return NULL;
}

void psvh_tm_autostart(void) {
  pthread_t t;
  if (pthread_create(&t, NULL, tm_thread, NULL) == 0) pthread_detach(t);
}
