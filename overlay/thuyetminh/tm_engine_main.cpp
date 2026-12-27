/* Thuyet Minh engine (tm_engine.elf): lives in /data/thuyetminh and is started
 * by the PSVIETHOA overlay loader (or sent by hand to elfldr on 9021).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>

#include <ps5/kernel.h>
#include <ps5/klog.h>

#include "tm_service.h"

extern "C" {
typedef struct notify_request {
  char useless1[45];
  char message[3075];
} notify_request_t;
int sceKernelSendNotificationRequest(int, notify_request_t*, size_t, int);
}

/* Boot markers: written with raw syscalls, the first one before any static
 * constructor of ONNX Runtime runs.  If the console ever dies while loading,
 * /data/thuyetminh/boot.txt says how far it got. */
static void boot_mark(const char* what) {
  klog_printf("[thuyetminh] boot %s\n", what);
  mkdir("/data/thuyetminh", 0777);
  int fd = open("/data/thuyetminh/boot.txt", O_WRONLY | O_CREAT | O_APPEND, 0666);
  if (fd < 0) return;
  write(fd, what, strlen(what));
  write(fd, "\n", 1);
  fsync(fd);
  close(fd);
}

__attribute__((constructor(101))) static void early_mark() {
  int fd = open("/data/thuyetminh/boot.txt", O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd >= 0) close(fd);
  boot_mark("1 loaded (before static init)");
}

static void notify(const char* msg) {
  notify_request_t req;
  memset(&req, 0, sizeof req);
  snprintf(req.message, sizeof req.message, "%s", msg);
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

static void crash_handler(int sig, siginfo_t* si, void* uctx) {
  (void)uctx;
  char msg[160];
  int n = snprintf(msg, sizeof msg, "CRASH sig=%d code=%d addr=%p\n",
                   sig, si ? si->si_code : 0, si ? si->si_addr : nullptr);
  int fd = open("/data/thuyetminh/crash.txt", O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd >= 0) {
    if (n > 0) write(fd, msg, (size_t)n);
    fsync(fd);
    close(fd);
  }
  klog_printf("[thuyetminh] %s", msg);
  _exit(128 + sig);
}

static void install_crash_handlers() {
  signal(SIGPIPE, SIG_IGN);
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_sigaction = crash_handler;
  sa.sa_flags = SA_SIGINFO;
  int sigs[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGSYS};
  for (int s : sigs) sigaction(s, &sa, nullptr);
}

int main() {
  install_crash_handlers();
  boot_mark("2 main");
  jailbreak_self();
  boot_mark("3 jailbreak ok");
  tm_log("==== Thuyet Minh engine " TM_VERSION " pid %d ====", (int)getpid());
  tm_service_ask_old_to_quit();
  if (tm_service_start() != 0) {
    notify("Thuyết Minh: không mở được cổng 8390");
    boot_mark("4 port busy");
    return 1;
  }
  boot_mark("4 service up");
  notify("Thuyết Minh (Tiếng Việt) đã chạy.\nMở trình duyệt tại http://<IP-PS5>:8390 để cấu hình.");
  while (tm_service_alive()) sleep(1);
  tm_log("engine thoát");
  boot_mark("5 exit");
  _exit(0);
}
