/* PSVIETHOA: xem psvh_mvfg.h. */
#include "psvh_mvfg.h"

#include "psvh_lang_loader.h"
#include "../common/log.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define FG_DIR        "/data/PSVIETHOA/mvfg"
#define FG_AUTOSTART  FG_DIR "/autostart"
#define FG_AUTO_LOCK  "/data/ps5-fg-auto.pid"   /* launcher dang chay (ps5fg_auto.c) */
#define FG_AUTO_STOP  "/data/ps5-fg-auto-stop"  /* xin launcher thoat */
#define FG_ELFLDR_PORT 9021

/* Cac cong tac menu cheat duoc phep doi — dung ten mvfg doc (menu.inc cua
 * no: flag_on / flag_set). Chi nhung ten nay, de khong ai mkdir/unlink duoc
 * duong dan tuy y qua cong 8387. */
static const char *const k_flags[] = {
    "gens0", "gens1", "lsfg", "mvfg", "hudalways", "huddetect", "nostale",
    "nocut", "nohudmask", "lsfg-hdr", "flow50", "flow75", "flow100", "stats",
    "patch-fps-unlock", "patch-fps-40", "patch-fps-full", "patch-120hz",
    "patch-noblur", "patch-fpscounter", "patch-gpumem", "patch-skipintro",
    "patch-closefix",
    /* mvfg V0.6 (ban FSR3) */
    "fsr3", "rcas-low", "rcas-med", "rcas-high", "color-subtle", "color-vivid", "color-cinema", "profile-balanced", "profile-fast", "profile-perf",
};
#define K_FLAGS (sizeof(k_flags) / sizeof(k_flags[0]))

static int exists(const char *p) {
  struct stat st;
  return stat(p, &st) == 0;
}

/* File ELF cua mvfg nam GON trong thu muc backport GTA VI cua ShadowMount+.
 *
 * SM+ (src/sm_scan.c resolve_backport_path_for_scan_root): backport cua mot
 * game la <goc quet>/backports/<ma game>, hoac thu muc nao trong backports/
 * co ten BAT DAU bang ma game. Goc quet mac dinh: include/sm_paths.h
 * SM_DEFAULT_SCAN_PATHS_INITIALIZER. Trong thu muc do (hoac thu muc con
 * mvfg/) lay file .elf dau tien co chu "mvfg" trong ten. */
static const char *const k_scan_roots[] = {
    "/data/homebrew", "/data/etaHEN/games",
    "/mnt/ext0/homebrew", "/mnt/ext0/etaHEN/games",
    "/mnt/ext1/homebrew", "/mnt/ext1/etaHEN/games",
    "/mnt/usb0/homebrew", "/mnt/usb1/homebrew", "/mnt/usb2/homebrew",
    "/mnt/usb3/homebrew", "/mnt/usb4/homebrew", "/mnt/usb5/homebrew",
    "/mnt/usb6/homebrew", "/mnt/usb7/homebrew",
};
static const char *const k_gta6_ids[] = {"PPSA38500", "PPSA01547", "PPSA29660"};

/* Cho cu (truoc khi doi sang thu muc backport) — van nhan. */
static const char *const k_elf_paths_old[] = {
    FG_DIR "/auto-mvfg120.elf",
    FG_DIR "/auto-mvfg60.elf",
    FG_DIR "/auto-mvfg.elf",
    "/data/auto-mvfg120.elf",
};

static char s_elf_path[320];

static int is_mvfg_elf(const char *name) {
  size_t n = strlen(name);
  return n > 4 && !strcasecmp(name + n - 4, ".elf") && strcasestr(name, "mvfg");
}

/* Tim file mvfg .elf trong `dir`. */
static int find_in_dir(const char *dir) {
  DIR *d = opendir(dir);
  if (!d) return 0;
  struct dirent *e;
  int found = 0;
  while (!found && (e = readdir(d)) != NULL) {
    if (!is_mvfg_elf(e->d_name)) continue;
    snprintf(s_elf_path, sizeof(s_elf_path), "%s/%s", dir, e->d_name);
    struct stat st;
    found = stat(s_elf_path, &st) == 0 && S_ISREG(st.st_mode);
  }
  closedir(d);
  return found;
}

static const char *find_elf(void) {
  for (size_t r = 0; r < sizeof(k_scan_roots) / sizeof(k_scan_roots[0]); r++) {
    char root[160];
    snprintf(root, sizeof(root), "%s/backports", k_scan_roots[r]);
    DIR *d = opendir(root);
    if (!d) continue;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
      int gta = 0;
      for (size_t g = 0; g < sizeof(k_gta6_ids) / sizeof(k_gta6_ids[0]); g++)
        if (!strncmp(e->d_name, k_gta6_ids[g], 9)) gta = 1;
      if (!gta) continue;
      char dir[256], sub[272];
      snprintf(dir, sizeof(dir), "%s/%s", root, e->d_name);
      snprintf(sub, sizeof(sub), "%s/mvfg", dir);
      if (find_in_dir(dir) || find_in_dir(sub)) {
        closedir(d);
        return s_elf_path;
      }
    }
    closedir(d);
  }
  for (size_t i = 0; i < sizeof(k_elf_paths_old) / sizeof(k_elf_paths_old[0]); i++)
    if (exists(k_elf_paths_old[i])) {
      snprintf(s_elf_path, sizeof(s_elf_path), "%s", k_elf_paths_old[i]);
      return s_elf_path;
    }
  return NULL;
}

static int flag_known(const char *name) {
  for (size_t i = 0; i < K_FLAGS; i++)
    if (!strcmp(name, k_flags[i])) return 1;
  return 0;
}

static pid_t launcher_pid(void) {
  char b[32] = {0};
  int fd = open(FG_AUTO_LOCK, O_RDONLY);
  if (fd < 0) return 0;
  ssize_t n = read(fd, b, sizeof(b) - 1);
  close(fd);
  if (n <= 0) return 0;
  pid_t p = (pid_t)atoi(b);
  if (p <= 0 || p == getpid()) return 0;
  if (kill(p, 0) == 0 || errno == EPERM) return p;
  return 0;
}

int psvh_mvfg_status(char *out, size_t cap) {
  size_t len = (size_t)snprintf(out, cap, "S|%d|%d|%d\n", launcher_pid() > 0,
                                find_elf() != NULL, exists(FG_AUTOSTART));
  for (size_t i = 0; i < K_FLAGS && len + 40 < cap; i++) {
    char p[64];
    snprintf(p, sizeof(p), "/data/ps5-fg-%s", k_flags[i]);
    len += (size_t)snprintf(out + len, cap - len, "F|%s|%d\n", k_flags[i],
                            exists(p));
  }
  return (int)len;
}

int psvh_mvfg_set(const char *name, int on, char *reply, size_t cap) {
  if (!strcmp(name, "psvh-autostart")) {
    mkdir("/data/PSVIETHOA", 0777);
    mkdir(FG_DIR, 0777);
    if (on) {
      int fd = open(FG_AUTOSTART, O_WRONLY | O_CREAT | O_TRUNC, 0666);
      if (fd >= 0) close(fd);
    } else {
      unlink(FG_AUTOSTART);
    }
    snprintf(reply, cap, "OK\n");
    return 0;
  }
  if (!flag_known(name)) {
    snprintf(reply, cap, "ERR ten cong tac khong hop le\n");
    return -1;
  }
  char p[64];
  snprintf(p, sizeof(p), "/data/ps5-fg-%s", name);
  /* Giong flag_set cua mvfg: BAT = thu muc; TAT = go thu muc hoac file. */
  if (on) {
    if (mkdir(p, 0777) != 0 && errno != EEXIST) {
      snprintf(reply, cap, "ERR mkdir %d\n", errno);
      return -1;
    }
  } else if (rmdir(p) != 0) {
    (void)unlink(p);
  }
  snprintf(reply, cap, "OK\n");
  return 0;
}

/* ---- khoi chay: gui ELF sang elfldr cua chinh may (127.0.0.1:9021) ---- */

static volatile int s_sending = 0;

static int send_elf(const char *path) {
  int in = open(path, O_RDONLY);
  if (in < 0) return -1;
  int s = socket(AF_INET, SOCK_STREAM, 0);
  if (s < 0) {
    close(in);
    return -2;
  }
  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(FG_ELFLDR_PORT);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (connect(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
    close(s);
    close(in);
    return -3;
  }
  char *buf = malloc(65536);
  int rc = buf ? 0 : -4;
  long total = 0;
  while (!rc) {
    ssize_t n = read(in, buf, 65536);
    if (n < 0) { rc = -5; break; }
    if (n == 0) break;
    for (ssize_t off = 0; off < n;) {
      ssize_t w = write(s, buf + off, (size_t)(n - off));
      if (w <= 0) { rc = -6; break; }
      off += w;
    }
    total += n;
  }
  free(buf);
  close(s);
  close(in);
  LOG_INFO("psvh_mvfg: gui %s sang elfldr: %ld byte, rc %d", path, total, rc);
  return rc;
}

static void *send_thread(void *arg) {
  const char *path = (const char *)arg;
  /* Launcher cu (neu co) tu nhuong cho ban moi: no doc khoa roi thoat. */
  (void)unlink(FG_AUTO_STOP);
  (void)send_elf(path);
  s_sending = 0;
  return NULL;
}

static char s_send_path[320];

static int start_send(const char *path) {
  if (s_sending) return 1;
  s_sending = 1;
  /* Ban sao rieng: FGSTAT doc lai s_elf_path moi 2 giay. */
  snprintf(s_send_path, sizeof(s_send_path), "%s", path);
  pthread_t t;
  if (pthread_create(&t, NULL, send_thread, (void *)s_send_path) != 0) {
    s_sending = 0;
    return -1;
  }
  pthread_detach(t);
  return 0;
}

int psvh_mvfg_run(char *reply, size_t cap) {
  const char *path = find_elf();
  if (!path) {
    snprintf(reply, cap, "ERR|%s\n",
             PSVH_T("Chưa có file: chép auto-mvfg120.elf vào /data/homebrew/backports/PPSA38500/",
                    "No file: copy auto-mvfg120.elf to /data/homebrew/backports/PPSA38500/"));
    return -1;
  }
  if (launcher_pid() > 0) {
    snprintf(reply, cap, "OK|%s\n",
             PSVH_T("mvfg đang chạy rồi", "mvfg is already running"));
    return 0;
  }
  if (start_send(path) < 0) {
    snprintf(reply, cap, "ERR|%s\n",
             PSVH_T("Không tạo được luồng gửi ELF", "Cannot start the ELF sender"));
    return -1;
  }
  snprintf(reply, cap, "OK|%s\n",
           PSVH_T("Đã khởi chạy mvfg — có tác dụng từ lần mở game sau",
                  "mvfg started — takes effect from the next game launch"));
  return 0;
}

int psvh_mvfg_stop(char *reply, size_t cap) {
  if (launcher_pid() <= 0) {
    snprintf(reply, cap, "OK|%s\n", PSVH_T("mvfg không chạy", "mvfg is not running"));
    return 0;
  }
  /* Cach chinh launcher dung de nhuong cho ban moi (check_stop): khoa khong
   * con ghi pid cua no + co AUTO_STOP -> no tu thoat o lan cho ke tiep. */
  int fd = open(FG_AUTO_LOCK, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd >= 0) {
    (void)write(fd, "0\n", 2);
    close(fd);
  }
  fd = open(FG_AUTO_STOP, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd >= 0) close(fd);
  LOG_INFO("psvh_mvfg: da xin launcher mvfg thoat");
  snprintf(reply, cap, "OK|%s\n",
           PSVH_T("Đã dừng mvfg — game mở lần sau sẽ không có tạo khung hình",
                  "mvfg stopped — the next launch has no frame generation"));
  return 0;
}

void psvh_mvfg_autostart(void) {
  if (!exists(FG_AUTOSTART)) return;
  const char *path = find_elf();
  if (!path) {
    LOG_WARN("psvh_mvfg: bat tu chay nhung khong thay file ELF mvfg");
    return;
  }
  if (launcher_pid() > 0) {
    LOG_INFO("psvh_mvfg: launcher mvfg da chay san, khong gui lai");
    return;
  }
  LOG_INFO("psvh_mvfg: tu chay mvfg cung overlay (%s)", path);
  (void)start_send(path);
}
