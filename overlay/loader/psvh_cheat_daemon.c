/* PSVIETHOA: xem psvh_cheat_daemon.h. */
#include "psvh_cheat_daemon.h"

#include "psvh_cheat.h"
#include "psvh_cheat_mem.h"
#include "proc.h"
#include "notify.h"
#include "psvh_lang_loader.h"
#include "psvh_dns.h"
#include "psvh_mvfg.h"
#include "psvh_tm_launch.h"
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
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <unistd.h>

/* Khong co trong header cua SDK; chi can title_id nen khai bao vua du va cho
 * du bo dem (struct that dai hon, truyen thieu la ghi tran stack cua minh). */
typedef struct {
  uint32_t app_id;
  uint64_t unknown1;
  char title_id[14];
  char padding[0x60];
} psvh_app_info_t;

int sceKernelGetAppInfo(pid_t pid, psvh_app_info_t *info);

/* ------------------------------------------------------------- trang thai -- */

/* Thu muc cheat CHINH CHU cua minh. Dung y nguyen hoa thuong nhu the nay —
 * /data cua PS5 phan biet hoa thuong, "Cheat" voi "cheat" la hai cho khac
 * nhau. Dich vu tu tao thu muc nay luc khoi dong (xem ensure_cheat_dir). */
#define PSVH_CHEAT_DIR "/data/PSVIETHOA/cheat"
#define PSVH_CHEAT_DIR_PARENT "/data/PSVIETHOA"

/* CHI doc thu muc cua minh. Khong dinh toi /data/kylin, /data/etaHEN hay
 * /data/GoldHEN nua: file cheat do nguoi dung tu chep vao va tu cap nhat, nen
 * di doc gop thu muc cua cong cu khac chi lam no nap nham mot file cu ma
 * khong ai biet tai sao.
 *
 * Hai dong sau la de phong go nham: /data cua PS5 phan biet hoa thuong, lech
 * mot chu la bao "khong co file cheat" ma chang ro vi sao. */
#define PSVH_MAX_CHEAT_DIRS 3

static const char *const k_cheat_dirs[PSVH_MAX_CHEAT_DIRS] = {
    PSVH_CHEAT_DIR,           /* cho chinh — nguoi dung tu chep file vao day */
    "/data/PSVIETHOA/cheats", /* lo tay go them chu s */
    "/data/psviethoa/cheat",  /* lo go thuong het */
};

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

static struct {
  pid_t pid;          /* pid cua game, 0 = khong co game */
  char title_id[16];
  char version[32];
  char title_name[160];
  uintptr_t eboot_base;

  psvh_cheatfile_t *cf;
  char file_note[256];  /* ly do khong co cheat, hoac canh bao sai phien ban */
  int version_mismatch; /* 1 = file cheat la cua phien ban khac */
  int listening;

  /* Dem nguoc (theo nhip ~2 giay cua monitor_thread) toi luc tu bat lai cac
   * cheat da nho cho game vua vao. -1 = khong co gi cho. */
  int autoload_wait;
} s_state = {.autoload_wait = -1};

static volatile int s_running = 1;
static pid_t s_held_pid = 0;

static void release_held_game_locked(void) {
  if (s_held_pid > 0) {
    kill(s_held_pid, SIGCONT);
    LOG_INFO("psvh_cheat: GAMEHOLD release -> SIGCONT pid=%d", (int)s_held_pid);
    s_held_pid = 0;
  }
}

/* ----------------------------------------------------- doc phien ban game -- */

/* Tim "key": "value" trong van ban JSON. Du cho param.json — khong can dung
 * ca trinh doc JSON o day. */
static int json_scan_string(const char *text, const char *key, char *out,
                            size_t out_size) {
  char needle[64];
  snprintf(needle, sizeof(needle), "\"%s\"", key);

  const char *p = strstr(text, needle);
  if (!p) return 0;
  p += strlen(needle);

  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
  if (*p != ':') return 0;
  p++;
  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
  if (*p != '"') return 0;
  p++;

  size_t n = 0;
  while (*p && *p != '"' && n + 1 < out_size) out[n++] = *p++;
  out[n] = '\0';
  return n > 0;
}

static int read_text_file(const char *path, char *out, size_t out_size) {
  int fd = open(path, O_RDONLY);
  if (fd < 0) return 0;
  ssize_t n = read(fd, out, out_size - 1);
  close(fd);
  if (n <= 0) return 0;
  out[n] = '\0';
  return 1;
}

/* Doc phien ban cua title dang chay. Thu lan luot cac cho ma Kylin thu, cong
 * them hop cat cua SM+ — game cua may hay chay tu fPKG da cai hoac tu thu muc
 * backport, nen khong cho nao chac an. */
static void read_title_version(const char *title_id, char *ver, size_t ver_size,
                               char *name, size_t name_size) {
  static const char *const patterns[] = {
      "/user/patch/%s/sce_sys/param.json", /* ban cap nhat — phien ban that */
      "/system_data/priv/appmeta/%s/param.json",
      "/system_data/priv/appmeta/external/%s/param.json",
      "/user/app/%s/sce_sys/param.json",
      "/system_ex/app/%s/sce_sys/param.json",
      "/data/homebrew/backports/%s/param.json",
      "/mnt/sandbox/%s_000/app0/sce_sys/param.json",
  };

  ver[0] = '\0';
  if (name && name_size) name[0] = '\0';

  /* param.json cua PS5 co the lon; 96 KB la du cho phan dau co version. */
  char *buf = malloc(96 * 1024);
  if (!buf) return;

  for (size_t i = 0; i < sizeof(patterns) / sizeof(*patterns); i++) {
    char path[320];
    snprintf(path, sizeof(path), patterns[i], title_id);
    if (!read_text_file(path, buf, 96 * 1024)) continue;

    char tmp[32];
    if (json_scan_string(buf, "contentVersion", tmp, sizeof(tmp)) ||
        json_scan_string(buf, "version", tmp, sizeof(tmp)) ||
        json_scan_string(buf, "appVersion", tmp, sizeof(tmp))) {
      snprintf(ver, ver_size, "%s", tmp);
    }

    if (name && name_size && !name[0]) {
      char nm[160];
      /* "titleName" nam trong localizedParameters; tim thang la duoc. */
      if (json_scan_string(buf, "titleName", nm, sizeof(nm)))
        snprintf(name, name_size, "%s", nm);
    }

    if (ver[0]) {
      LOG_INFO("psvh_cheat: phien ban %s doc tu %s", ver, path);
      break;
    }
  }

  free(buf);
}

/* ----------------------------------------------------- chon file cheat ----- */

static int ends_with_ci(const char *s, const char *suffix) {
  size_t sl = strlen(s), fl = strlen(suffix);
  if (fl > sl) return 0;
  const char *p = s + sl - fl;
  for (size_t i = 0; i < fl; i++) {
    char a = p[i], b = suffix[i];
    if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
    if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
    if (a != b) return 0;
  }
  return 1;
}

static int is_cheat_name(const char *name) {
  return ends_with_ci(name, ".json") || ends_with_ci(name, ".shn") ||
         ends_with_ci(name, ".mc4");
}

/* Tim file cheat cho title + version. Uu tien:
 *   1. khop ca title va version
 *   2. chi co title, khong co doan version trong ten
 *   3. title dung nhung version KHAC  -> van nap, nhung danh dau canh bao
 * Duoi mot thu muc thi thu tu phan mo rong la .json, .shn, .mc4 (giong Kylin),
 * nhung o day nhan dang la theo NOI DUNG nen phan mo rong chi de xep thu tu. */
static int find_cheat_file(const char *title_id, const char *version,
                           char *out, size_t out_size, int *mismatch) {
  static const char *const exts[] = {".json", ".shn", ".mc4"};

  char best_any[320] = {0};
  char best_generic[320] = {0};
  *mismatch = 0;

  if (!title_id || !title_id[0]) return 0;

  for (size_t d = 0; d < PSVH_MAX_CHEAT_DIRS; d++) {
    /* 1 + 2: thu truc tiep ten file, khong can liet ke thu muc. */
    for (size_t e = 0; e < 3; e++) {
      char path[320];
      struct stat st;

      if (version && version[0]) {
        snprintf(path, sizeof(path), "%s/%s_%s%s", k_cheat_dirs[d], title_id,
                 version, exts[e]);
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
          snprintf(out, out_size, "%s", path);
          return 1;
        }
      }
      snprintf(path, sizeof(path), "%s/%s%s", k_cheat_dirs[d], title_id,
               exts[e]);
      if (!best_generic[0] && stat(path, &st) == 0 && S_ISREG(st.st_mode))
        snprintf(best_generic, sizeof(best_generic), "%s", path);
    }

    /* 3: quet thu muc tim bat ky file nao bat dau bang title id. */
    if (best_any[0]) continue;
    DIR *dir = opendir(k_cheat_dirs[d]);
    if (!dir) continue;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
      if (strncmp(ent->d_name, title_id, strlen(title_id)) != 0) continue;
      if (!is_cheat_name(ent->d_name)) continue;
      snprintf(best_any, sizeof(best_any), "%s/%s", k_cheat_dirs[d],
               ent->d_name);
      break;
    }
    closedir(dir);
  }

  if (best_generic[0]) {
    snprintf(out, out_size, "%s", best_generic);
    return 1;
  }
  if (best_any[0]) {
    snprintf(out, out_size, "%s", best_any);
    *mismatch = 1;
    return 1;
  }
  return 0;
}

/* ---------------------------------------------------------- ap dung cheat -- */

/* Dia chi dich cua mot mieng. Tra ve 0 neu khong giai duoc. */
static uintptr_t patch_addr(pid_t pid, const psvh_patch_t *p,
                            uintptr_t eboot_base) {
  if (p->absolute) return (uintptr_t)p->offset;

  uintptr_t base = 0;
  if (p->section > 0) base = psvh_module_base_by_index(pid, p->section);
  if (!base) base = eboot_base;
  if (!base) return 0;

  return base + (uintptr_t)p->offset;
}

/* Khoang hop le quanh eboot. Offset cheat la do lech trong eboot, file cheat
 * sai phien ban co the cho mot so rat lon — chan o day de khong ghi bua vao
 * giua vung nho khac. 1 GB la rong hon moi eboot tung thay. */
#define PSVH_MAX_EBOOT_SPAN (1024ul * 1024ul * 1024ul)

static int addr_sane(uintptr_t va, uintptr_t base, uint32_t len) {
  if (va < 0x1000) return 0;
  if (va > 0x7ffffffffffful) return 0;
  if (base && (va < base || va - base > PSVH_MAX_EBOOT_SPAN)) return 0;
  (void)len;
  return 1;
}

/* Bat hoac tat mot cheat. Tat ca hoac khong gi: kiem tra het truoc khi ghi,
 * va neu ghi giua duong that bai thi lui lai nhung mieng da ghi. */
static int apply_cheat(psvh_cheat_t *c, int on, char *msg, size_t msg_size) {
  pid_t pid = s_state.pid;
  uintptr_t eboot = s_state.eboot_base;

  if (!pid) {
    snprintf(msg, msg_size, "%s", PSVH_T("Không có game nào đang chạy", "No game is running"));
    return -1;
  }

  /* --- luot 1: giai dia chi, doc hien truong, kiem tra --- */
  for (uint32_t i = 0; i < c->patch_count; i++) {
    psvh_patch_t *p = &c->patches[i];
    uintptr_t va = patch_addr(pid, p, eboot);

    if (!va || !addr_sane(va, p->absolute ? 0 : eboot, p->len)) {
      snprintf(msg, msg_size,
               PSVH_T("Dòng cheat thứ %u trỏ ra ngoài vùng hợp lệ (0x%llX) — file "
                      "cheat có lẽ của bản game khác",
                      "Cheat line %u points outside the valid range (0x%llX) — "
                      "the cheat file is probably for another game version"),
               i + 1, (unsigned long long)va);
      return -1;
    }

    uint8_t cur[PSVH_PATCH_MAX_BYTES];
    if (psvh_mem_read(pid, va, cur, p->len) != 0) {
      snprintf(msg, msg_size, PSVH_T("Không đọc được bộ nhớ game ở 0x%llX (%s)",
                                     "Cannot read game memory at 0x%llX (%s)"),
               (unsigned long long)va, psvh_mem_last_error());
      return -1;
    }

    /* Lan dau cham vao mieng nay: nho lai hien truong that de con duong ve. */
    if (!p->orig) {
      p->orig = malloc(p->len);
      if (!p->orig) {
        snprintf(msg, msg_size, "%s", PSVH_T("Hết bộ nhớ", "Out of memory"));
        return -1;
      }
      /* Neu luc chup ma bo nho DA la byte bat (dich vu vua nap lai trong luc
       * cheat dang bat) thi hien truong do khong phai byte goc — lay `off`
       * cua file thay vao, khong thi tat cheat se ghi lai chinh byte bat. */
      if (p->off && memcmp(cur, p->on, p->len) == 0 &&
          memcmp(cur, p->off, p->len) != 0)
        memcpy(p->orig, p->off, p->len);
      else
        memcpy(p->orig, cur, p->len);
    }

    /* Luc BAT: hien truong phai la byte tat, hoac da la byte bat san. Khong
     * khop ca hai nghia la cheat nay viet cho ban game khac — ghi vao la de
     * sap game. Day la cho dang tu choi, khong phai dang canh bao. */
    if (on && p->off && memcmp(cur, p->off, p->len) != 0 &&
        memcmp(cur, p->on, p->len) != 0) {
      snprintf(msg, msg_size,
               PSVH_T("Bộ nhớ game ở 0x%llX không khớp với file cheat — sai bản "
                      "game, không ghi",
                      "Game memory at 0x%llX does not match the cheat file — "
                      "wrong game version, nothing written"),
               (unsigned long long)va);
      return -1;
    }
  }

  /* --- luot 2: ghi, co duong lui --- */
  uint32_t done = 0;
  for (uint32_t i = 0; i < c->patch_count; i++) {
    psvh_patch_t *p = &c->patches[i];
    uintptr_t va = patch_addr(pid, p, eboot);

    /* Luc TAT thi uu tien hien truong THAT da chup duoc, chu khong phai truong
     * `off` cua file. Nhieu file cheat ghi `off` toan 00 cho vung code cave —
     * tin vao do la dap mat byte goc cua game. `off` chi dung khi vi ly do nao
     * do chua chup duoc hien truong. */
    const uint8_t *src = on ? p->on : (p->orig ? p->orig : p->off);
    if (!src) continue;

    if (psvh_mem_write(pid, va, src, p->len) != 0) {
      snprintf(msg, msg_size, PSVH_T("Ghi thất bại ở 0x%llX (%s) — đã lùi lại",
                                     "Write failed at 0x%llX (%s) — changes rolled back"),
               (unsigned long long)va, psvh_mem_last_error());
      /* Lui nhung mieng vua ghi ve hien truong. */
      for (uint32_t j = 0; j < done; j++) {
        psvh_patch_t *q = &c->patches[j];
        uintptr_t qva = patch_addr(pid, q, eboot);
        if (qva && q->orig) psvh_mem_write(pid, qva, q->orig, q->len);
      }
      return -1;
    }
    done++;
  }

  c->enabled = on ? 1 : 0;
  /* So cho ghi (patch_count) chi co nghia voi nguoi viet cheat — tung hien
   * ra "(12 miếng)" va nguoi dung hoi "12 miếng là cái gì". Chi ghi vao log. */
  snprintf(msg, msg_size, "%s \"%s\"", on ? PSVH_T("Đã bật", "Enabled") : PSVH_T("Đã tắt", "Disabled"),
           c->name);
  LOG_INFO("psvh_cheat: %s '%s' — ghi %u cho", on ? "bat" : "tat", c->name,
           c->patch_count);
  return 0;
}

static void all_off_locked(void) {
  if (!s_state.cf) return;
  char msg[256];
  for (uint32_t i = 0; i < s_state.cf->cheat_count; i++) {
    if (s_state.cf->cheats[i].enabled)
      apply_cheat(&s_state.cf->cheats[i], 0, msg, sizeof(msg));
  }
}

/* ------------------------------------------------------------ do game ----- */

/* Mot title id "that" co dang 4 chu + 5 so: PPSA12345 (PS5), CUSA12345 (PS4),
 * FAKE08585 (homebrew). NPXS** la app he thong — trinh duyet, cai dat, trinh
 * phat nhac — khong phai game. */
static int looks_like_game_title(const char *id) {
  if (!id || !id[0]) return 0;
  if (!strncmp(id, "NPXS", 4)) return 0;

  for (int i = 0; i < 4; i++)
    if (id[i] < 'A' || id[i] > 'Z') return 0;
  for (int i = 4; i < 9; i++)
    if (id[i] < '0' || id[i] > '9') return 0;
  return id[9] == '\0';
}

/* Tim tien trinh GAME, va tra ve luon title id cua no.
 *
 * Khong dung find_process_by_name("eboot.bin") duoc: moi app deu ten eboot.bin,
 * ke ca app he thong, va ham do tra ve cai dau tien gap duoc. Lan nap dau tien
 * no bat ngay NPXS40039 roi bao do la game. Phai duyet HET roi loc theo title
 * id. */
static pid_t find_game_process(char *title_out, size_t title_size) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
  size_t buf_size = 0;

  title_out[0] = '\0';

  if (sysctl(mib, 4, NULL, &buf_size, NULL, 0) != 0 || buf_size == 0) return 0;

  char *buf = malloc(buf_size);
  if (!buf) return 0;

  if (sysctl(mib, 4, buf, &buf_size, NULL, 0) != 0) {
    free(buf);
    return 0;
  }

  pid_t found = 0;
  for (char *p = buf; p < buf + buf_size;) {
    struct kinfo_proc *ki = (struct kinfo_proc *)p;
    if (ki->ki_structsize <= 0) break;
    p += ki->ki_structsize;

    if (!ki->ki_comm[0] || !strstr(ki->ki_comm, "eboot.bin")) continue;

    psvh_app_info_t info;
    memset(&info, 0, sizeof(info));
    if (sceKernelGetAppInfo(ki->ki_pid, &info) != 0) continue;

    char id[16] = {0};
    snprintf(id, sizeof(id), "%.9s", info.title_id);
    if (!looks_like_game_title(id)) continue;

    found = ki->ki_pid;
    snprintf(title_out, title_size, "%s", id);
    break;
  }

  free(buf);
  return found;
}

static void load_cheats_locked(void) {
  if (s_state.cf) {
    psvh_cheat_free(s_state.cf);
    s_state.cf = NULL;
  }
  s_state.file_note[0] = '\0';
  s_state.version_mismatch = 0;

  if (!s_state.title_id[0]) {
    snprintf(s_state.file_note, sizeof(s_state.file_note),
             "%s", PSVH_T("Chưa nhận ra title id của game",
                          "Could not identify the game's title ID"));
    return;
  }

  char path[320];
  int mismatch = 0;
  if (!find_cheat_file(s_state.title_id, s_state.version, path, sizeof(path),
                       &mismatch)) {
    snprintf(s_state.file_note, sizeof(s_state.file_note),
             PSVH_T("Không có file cheat cho %s (%s). Chép file vào "
                    PSVH_CHEAT_DIR ", đặt tên <TITLEID>_<phiên bản>.json/.shn/.mc4",
                    "No cheat file for %s (%s). Copy one into "
                    PSVH_CHEAT_DIR ", named <TITLEID>_<version>.json/.shn/.mc4"),
             s_state.title_id,
             s_state.version[0] ? s_state.version
                                : PSVH_T("không rõ phiên bản", "unknown version"));
    return;
  }

  char err[256] = {0};
  s_state.cf = psvh_cheat_load(path, err, sizeof(err));
  if (!s_state.cf) {
    snprintf(s_state.file_note, sizeof(s_state.file_note), "%s: %s", path,
             err[0] ? err : PSVH_T("đọc không được", "unreadable"));
    LOG_WARN("psvh_cheat: %s", s_state.file_note);
    return;
  }

  s_state.version_mismatch = mismatch;
  if (mismatch) {
    snprintf(s_state.file_note, sizeof(s_state.file_note),
             PSVH_T("File cheat này là của phiên bản %s, game đang chạy %s. Cheat "
                    "sai phiên bản sẽ bị từ chối khi bật.",
                    "This cheat file is for version %s, the game is running %s. "
                    "Cheats that don't match will be refused."),
             s_state.cf->version[0] ? s_state.cf->version : "?",
             s_state.version[0] ? s_state.version : "?");
  }

  LOG_INFO("psvh_cheat: nap %s — %u cheat, dinh dang %d%s", path,
           s_state.cf->cheat_count, s_state.cf->format,
           mismatch ? " (SAI PHIEN BAN)" : "");
}

static void refresh_game_locked(void) {
  char found_title[16] = {0};
  pid_t pid = find_game_process(found_title, sizeof(found_title));

  if (pid <= 0) {
    if (s_state.pid) {
      LOG_INFO("psvh_cheat: game da thoat");
      if (s_state.cf) {
        psvh_cheat_free(s_state.cf);
        s_state.cf = NULL;
      }
      memset(&s_state.title_id, 0, sizeof(s_state.title_id));
      memset(&s_state.version, 0, sizeof(s_state.version));
      memset(&s_state.title_name, 0, sizeof(s_state.title_name));
      s_state.eboot_base = 0;
      s_state.pid = 0;
      s_state.autoload_wait = -1;
      snprintf(s_state.file_note, sizeof(s_state.file_note),
               "%s", PSVH_T("Chưa có game nào đang chạy", "No game is running yet"));
    }
    return;
  }

  if (pid == s_state.pid) return; /* van la game cu */

  LOG_INFO("psvh_cheat: thay game moi, pid=%d", (int)pid);
  s_state.pid = pid;

  snprintf(s_state.title_id, sizeof(s_state.title_id), "%s", found_title);

  s_state.eboot_base = psvh_module_base(pid, "eboot.bin");
  if (!s_state.eboot_base)
    s_state.eboot_base = psvh_module_base_by_index(pid, 0);

  read_title_version(s_state.title_id, s_state.version, sizeof(s_state.version),
                     s_state.title_name, sizeof(s_state.title_name));

  LOG_INFO("psvh_cheat: title=%s ver=%s base=0x%lx", s_state.title_id,
           s_state.version, (unsigned long)s_state.eboot_base);

  load_cheats_locked();

  /* Cho vai giay roi moi tu bat lai cheat da nho: game vua mo con dang khoi
   * tao, de no on dinh da. 3 nhip x ~2 giay cua monitor_thread. */
  s_state.autoload_wait = s_state.cf ? 3 : -1;
}

/* ------------------------------------------------- nho cheat da chon ------ */

/* Danh sach cheat nguoi dung da bat, theo tung game. Nam canh config.ini de
 * xem / sua tay qua FTP. Moi dong:  <TITLEID><TAB><ten cheat dung nhu file>
 *
 * Khop theo TEN chu khong theo so thu tu: nguoi dung cap nhat file cheat thi
 * thu tu co the doi, ten thi thuong giu. Khong theo phien ban game: cap nhat
 * game ma file cheat moi giu ten cu thi van tu bat duoc — con byte khong khop
 * thi apply_cheat tu choi nhu moi khi, khong co gi bi ghi bua. */
#define PSVH_SAVED_FILE PSVH_CHEAT_DIR_PARENT "/cheat_tu_bat.txt"
#define PSVH_SAVED_MAX (64 * 1024)

static char *saved_read_all(void) {
  char *buf = malloc(PSVH_SAVED_MAX);
  if (!buf) return NULL;
  buf[0] = '\0';
  int fd = open(PSVH_SAVED_FILE, O_RDONLY);
  if (fd < 0) return buf;
  size_t n = 0;
  while (n < PSVH_SAVED_MAX - 1) {
    ssize_t r = read(fd, buf + n, PSVH_SAVED_MAX - 1 - n);
    if (r <= 0) break;
    n += (size_t)r;
  }
  close(fd);
  buf[n] = '\0';
  return buf;
}

/* Ten dua vao file: bo tab va xuong dong de khong vo khuon mot-dong-mot-cheat. */
static void saved_clean_name(const char *in, char *out, size_t out_size) {
  size_t n = 0;
  for (; *in && n + 1 < out_size; in++)
    out[n++] = (*in == '\t' || *in == '\r' || *in == '\n') ? ' ' : *in;
  out[n] = '\0';
}

/* Ghi lai danh sach cho game dang chay = dung nhung cheat dang bat luc nay.
 * Dong cua game khac giu nguyen. CHI goi sau thao tac cua nguoi dung — khong
 * goi tu all_off_locked (QUIT/RELOAD tat het la viec ky thuat, khong phai
 * nguoi dung bo chon). */
static void saved_store_locked(void) {
  if (!s_state.cf || !s_state.title_id[0]) return;

  char *old = saved_read_all();
  if (!old) return;
  char *out = malloc(PSVH_SAVED_MAX);
  if (!out) {
    free(old);
    return;
  }

  size_t n = 0;
  n += (size_t)snprintf(out + n, PSVH_SAVED_MAX - n,
      "# PSVIETHOA - cheat tu bat lai khi vao game. Moi dong: TITLEID<TAB>ten cheat\n"
      "# Tu ghi moi khi bat/tat cheat. Xoa dong nao thi lan sau khong tu bat nua.\n");

  size_t tlen = strlen(s_state.title_id);
  for (char *line = old; *line;) {
    char *eol = strchr(line, '\n');
    size_t len = eol ? (size_t)(eol - line) : strlen(line);
    int keep = len > 0 && line[0] != '#' &&
               !(len > tlen && !strncmp(line, s_state.title_id, tlen) &&
                 line[tlen] == '\t');
    if (keep && n + len + 2 < PSVH_SAVED_MAX) {
      memcpy(out + n, line, len);
      n += len;
      out[n++] = '\n';
    }
    if (!eol) break;
    line = eol + 1;
  }

  unsigned count = 0;
  for (uint32_t i = 0; i < s_state.cf->cheat_count; i++) {
    const psvh_cheat_t *c = &s_state.cf->cheats[i];
    if (!c->enabled) continue;
    char nm[200];
    saved_clean_name(c->name, nm, sizeof(nm));
    int w = snprintf(out + n, PSVH_SAVED_MAX - n, "%s\t%s\n",
                     s_state.title_id, nm);
    if (w <= 0 || (size_t)w >= PSVH_SAVED_MAX - n) break;
    n += (size_t)w;
    count++;
  }

  mkdir(PSVH_CHEAT_DIR_PARENT, 0777);
  int fd = open(PSVH_SAVED_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd >= 0) {
    size_t off = 0;
    while (off < n) {
      ssize_t w = write(fd, out + off, n - off);
      if (w <= 0) break;
      off += (size_t)w;
    }
    close(fd);
    LOG_INFO("psvh_cheat: nho %u cheat cho %s vao %s", count,
             s_state.title_id, PSVH_SAVED_FILE);
  } else {
    LOG_WARN("psvh_cheat: khong ghi duoc %s (errno %d)", PSVH_SAVED_FILE,
             errno);
  }
  free(out);
  free(old);
}

/* Ten cheat `name` co nam trong danh sach da nho cua game dang chay khong. */
static int saved_has(const char *saved, const char *name) {
  char nm[200];
  saved_clean_name(name, nm, sizeof(nm));
  size_t tlen = strlen(s_state.title_id);
  size_t nlen = strlen(nm);
  for (const char *line = saved; *line;) {
    const char *eol = strchr(line, '\n');
    size_t len = eol ? (size_t)(eol - line) : strlen(line);
    if (len && line[len - 1] == '\r') len--; /* sua tay tren Windows */
    if (len == tlen + 1 + nlen && !strncmp(line, s_state.title_id, tlen) &&
        line[tlen] == '\t' && !strncmp(line + tlen + 1, nm, nlen))
      return 1;
    if (!eol) break;
    line = eol + 1;
  }
  return 0;
}

/* Bat lai cac cheat da nho cho game dang chay. Mastercode di truoc — nhieu bo
 * cheat doi no bat truoc, khong thi game sap. `note` nhan mot cau de bao cho
 * nguoi dung (rong neu khong co gi da nho). */
static void saved_apply_locked(char *note, size_t note_size) {
  note[0] = '\0';
  s_state.autoload_wait = -1;
  if (!s_state.cf || !s_state.pid) return;

  char *saved = saved_read_all();
  if (!saved) return;

  unsigned want = 0, ok = 0;
  char first_err[160] = "";
  int any_normal = 0;
  for (uint32_t i = 0; i < s_state.cf->cheat_count; i++) {
    const psvh_cheat_t *c = &s_state.cf->cheats[i];
    if (!c->is_mastercode && saved_has(saved, c->name)) any_normal = 1;
  }

  for (int pass = 0; pass < 2; pass++) {
    for (uint32_t i = 0; i < s_state.cf->cheat_count; i++) {
      psvh_cheat_t *c = &s_state.cf->cheats[i];
      int is_master_pass = (pass == 0);
      if (!!c->is_mastercode != is_master_pass) continue;

      int wanted = saved_has(saved, c->name) ||
                   (c->is_mastercode && any_normal);
      if (!wanted) continue;
      want++;
      if (c->enabled) {
        ok++;
        continue;
      }
      char msg[256];
      if (apply_cheat(c, 1, msg, sizeof(msg)) == 0) {
        ok++;
      } else {
        LOG_WARN("psvh_cheat: tu bat '%s' that bai: %s", c->name, msg);
        if (!first_err[0]) snprintf(first_err, sizeof(first_err), "%s", msg);
      }
    }
  }
  free(saved);

  if (!want) return;
  const char *game = s_state.title_name[0] ? s_state.title_name
                                           : s_state.title_id;
  if (ok == want)
    snprintf(note, note_size,
             PSVH_T("Đã tự bật lại %u cheat cho %s",
                    "Re-enabled %u saved cheat(s) for %s"), ok, game);
  else
    snprintf(note, note_size,
             PSVH_T("Tự bật lại %u/%u cheat cho %s. Lỗi: %s",
                    "Re-enabled %u/%u saved cheats for %s. Error: %s"), ok,
             want, game, first_err);
  LOG_INFO("psvh_cheat: %s", note);
}

/* Nguoi dung bam truoc khi kip tu bat: lam ngay phan tu bat, roi moi xu ly
 * thao tac cua ho — khong thi luu sau thao tac se de mat danh sach da nho. */
static void saved_flush_pending_locked(void) {
  if (s_state.autoload_wait < 0) return;
  char note[256];
  saved_apply_locked(note, sizeof(note));
}

/* ------------------------------------------------------------- tra loi ---- */

static void json_escape(const char *in, char *out, size_t out_size) {
  size_t n = 0;
  for (const char *p = in; *p && n + 7 < out_size; p++) {
    unsigned char c = (unsigned char)*p;
    if (c == '"' || c == '\\') {
      out[n++] = '\\';
      out[n++] = (char)c;
    } else if (c == '\n') {
      out[n++] = '\\';
      out[n++] = 'n';
    } else if (c < 0x20) {
      n += (size_t)snprintf(out + n, out_size - n, "\\u%04x", c);
    } else {
      out[n++] = (char)c;
    }
  }
  out[n] = '\0';
}

static void build_state_json(char *out, size_t out_size) {
  char esc[520];
  size_t n = 0;

  n += (size_t)snprintf(out + n, out_size - n, "{\"ok\":true,\"pid\":%d",
                        (int)s_state.pid);

  json_escape(s_state.title_id, esc, sizeof(esc));
  n += (size_t)snprintf(out + n, out_size - n, ",\"title_id\":\"%s\"", esc);
  json_escape(s_state.version, esc, sizeof(esc));
  n += (size_t)snprintf(out + n, out_size - n, ",\"version\":\"%s\"", esc);
  json_escape(s_state.title_name[0] ? s_state.title_name
                                    : (s_state.cf ? s_state.cf->game_name : ""),
              esc, sizeof(esc));
  n += (size_t)snprintf(out + n, out_size - n, ",\"game\":\"%s\"", esc);
  n += (size_t)snprintf(out + n, out_size - n, ",\"base\":\"%lX\"",
                        (unsigned long)s_state.eboot_base);
  json_escape(s_state.file_note, esc, sizeof(esc));
  n += (size_t)snprintf(out + n, out_size - n, ",\"note\":\"%s\"", esc);
  n += (size_t)snprintf(out + n, out_size - n, ",\"mismatch\":%s",
                        s_state.version_mismatch ? "true" : "false");

  if (s_state.cf) {
    json_escape(s_state.cf->path, esc, sizeof(esc));
    n += (size_t)snprintf(out + n, out_size - n, ",\"file\":\"%s\"", esc);
    n += (size_t)snprintf(out + n, out_size - n, ",\"format\":%d",
                          s_state.cf->format);
  } else {
    n += (size_t)snprintf(out + n, out_size - n, ",\"file\":\"\",\"format\":0");
  }

  n += (size_t)snprintf(out + n, out_size - n, ",\"cheats\":[");
  if (s_state.cf) {
    for (uint32_t i = 0; i < s_state.cf->cheat_count; i++) {
      const psvh_cheat_t *c = &s_state.cf->cheats[i];
      /* Chua du cho mot phan tu nua thi dung — tra ve JSON ngan con hon JSON
       * bi cat giua. */
      if (out_size - n < 700) break;
      json_escape(c->name, esc, sizeof(esc));
      n += (size_t)snprintf(out + n, out_size - n,
                            "%s{\"i\":%u,\"name\":\"%s\"", i ? "," : "", i,
                            esc);
      json_escape(c->description, esc, sizeof(esc));
      n += (size_t)snprintf(out + n, out_size - n,
                            ",\"desc\":\"%s\",\"on\":%s,\"master\":%s,"
                            "\"parts\":%u}",
                            esc, c->enabled ? "true" : "false",
                            c->is_mastercode ? "true" : "false",
                            c->patch_count);
    }
  }
  n += (size_t)snprintf(out + n, out_size - n, "]}");
  (void)n;
}

/* Dang gon cho MENU trong payload doc: moi dong mot ban ghi, phan cach bang
 * '|'. Payload chay trong SceShellUI, viet mot trinh doc JSON o do la them
 * mot cho de sai ma khong duoc gi — web da co JSON rieng o tren roi.
 *
 *   G|<ten game>|<title>|<phien ban>|<sai phien ban 0/1>|<ghi chu>
 *   C|<so>|<dang bat 0/1>|<mastercode 0/1>|<ten cheat>
 *
 * Ten cheat co the chua '|' trong ly thuyet; doi thanh '/' de dong khong vo. */
static void sanitize_field(const char *in, char *out, size_t out_size) {
  size_t n = 0;
  for (const char *p = in; *p && n + 1 < out_size; p++) {
    char c = *p;
    if (c == '|' || c == '\n' || c == '\r') c = '/';
    out[n++] = c;
  }
  out[n] = '\0';
}

static void build_list_text(char *out, size_t out_size) {
  char f1[200], f2[200];
  size_t n = 0;

  sanitize_field(s_state.title_name[0] ? s_state.title_name
                 : (s_state.cf && s_state.cf->game_name[0]
                        ? s_state.cf->game_name
                        : PSVH_T("(chưa rõ tên game)", "(unknown game)")),
                 f1, sizeof(f1));
  sanitize_field(s_state.file_note, f2, sizeof(f2));

  n += (size_t)snprintf(out + n, out_size - n, "G|%s|%s|%s|%d|%s\n", f1,
                        s_state.title_id, s_state.version,
                        s_state.version_mismatch ? 1 : 0, f2);

  if (!s_state.cf) {
    out[n] = '\0';
    return;
  }

  for (uint32_t i = 0; i < s_state.cf->cheat_count; i++) {
    const psvh_cheat_t *c = &s_state.cf->cheats[i];
    if (out_size - n < 280) break;
    sanitize_field(c->name, f1, sizeof(f1));
    n += (size_t)snprintf(out + n, out_size - n, "C|%u|%d|%d|%s\n", i,
                          c->enabled ? 1 : 0, c->is_mastercode ? 1 : 0, f1);
  }
  out[n] = '\0';
}

/* ------------------------------------------------- giu ho file cau hinh --- */

/* Vi sao dich vu nay phai giu ho file cau hinh cua payload:
 *
 * Payload nam trong SceShellUI, va /data ma no thay KHAC /data that. File no
 * ghi ra khong hien trong FTP, nen khong ai sua tay duoc. Loader thi chay
 * ngoai sandbox — /data cua no dung la /data ma FTP thay (bang chung: file
 * cheat upload qua FTP thi loader doc duoc).
 *
 * Nen payload gui cau hinh qua day de ghi, va doc lai qua day luc khoi dong.
 * Ket qua: /data/PSVIETHOA/config.ini nam canh thu muc cheat, sua tay duoc,
 * va moi lan nap ELF la doc lai tu do. */
#define PSVH_CFG_FILE PSVH_CHEAT_DIR_PARENT "/config.ini"
#define PSVH_CFG_MAX 8192

/* Tra ve so byte doc duoc; -1 neu file CHUA TON TAI (chi luc do payload moi
 * duoc tao file mac dinh); 0 neu co file ma doc khong duoc / rong. */
static int cfg_read(char *out, size_t out_size) {
  int fd = open(PSVH_CFG_FILE, O_RDONLY);
  if (fd < 0) return errno == ENOENT ? -1 : 0;
  ssize_t n = read(fd, out, out_size - 1);
  close(fd);
  if (n <= 0) return 0;
  out[n] = '\0';
  return (int)n;
}

static int cfg_write(const char *text, size_t len) {
  if (mkdir(PSVH_CHEAT_DIR_PARENT, 0777) != 0 && errno != EEXIST) {
    /* khong sao, co the da co */
  }
  /* Ghi ra file tam roi rename: hai ban ELF cung ghi hay may tat giua chung
   * thi config.ini van con nguyen ban cu hoac ban moi, khong bao gio cut cut.
   * Ban truoc do giu lai o config.ini.bak de lo mat con lay lai duoc. */
  int fd = open(PSVH_CFG_FILE ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd < 0) return -1;

  size_t off = 0;
  while (off < len) {
    ssize_t w = write(fd, text + off, len - off);
    if (w <= 0) break;
    off += (size_t)w;
  }
  if (off == len) fsync(fd);
  close(fd);
  if (off != len) {
    unlink(PSVH_CFG_FILE ".tmp");
    return -1;
  }

  static char old[PSVH_CFG_MAX];
  int n = cfg_read(old, sizeof(old));
  if (n > 0 && ((size_t)n != len || memcmp(old, text, len) != 0)) {
    int bfd = open(PSVH_CFG_FILE ".bak", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (bfd >= 0) {
      if (write(bfd, old, (size_t)n) == n) fsync(bfd);
      close(bfd);
    }
  }
  return rename(PSVH_CFG_FILE ".tmp", PSVH_CFG_FILE) == 0 ? 0 : -1;
}

/* Xu ly mot dong lenh. Tra ve 1 neu phai tat dich vu. */
static int handle_command(const char *cmd, char *reply, size_t reply_size) {
  char msg[256];

  if (!strncmp(cmd, "PING", 4)) {
    snprintf(reply, reply_size, "{\"ok\":true}");
    return 0;
  }

  /* CFGGET -> nguyen van file cau hinh; "#NOFILE" neu chua co file (payload
   * chi tao mac dinh khi nhan dung cau nay); rong neu doc loi. */
  if (!strncmp(cmd, "CFGGET", 6)) {
    int n = cfg_read(reply, reply_size);
    if (n < 0) snprintf(reply, reply_size, "#NOFILE\n");
    else if (n == 0) reply[0] = '\0';
    return 0;
  }

  /* CFGPUT <so byte>\n<noi dung> -> ghi de file cau hinh. */
  if (!strncmp(cmd, "CFGPUT", 6)) {
    int want = 0;
    const char *nl = strchr(cmd, '\n');
    if (!nl || sscanf(cmd + 6, "%d", &want) != 1 || want <= 0 ||
        want >= PSVH_CFG_MAX) {
      snprintf(reply, reply_size, "ERR thieu hoac sai so byte\n");
      return 0;
    }

    const char *body = nl + 1;
    size_t have = strlen(body);
    /* Nhan it hon da bao thi ghi phan nhan duoc con hon vut het, nhung
     * khong bao gio ghi qua. */
    size_t len = have < (size_t)want ? have : (size_t)want;

    int rc = cfg_write(body, len);
    snprintf(reply, reply_size, "%s\n", rc == 0 ? "OK" : "ERR ghi that bai");
    if (rc == 0) {
      LOG_INFO("psvh_cheat: da luu %s (%zu byte)", PSVH_CFG_FILE, len);
      /* Doi ngon ngu tren web thi cau tra loi cua dich vu doi theo ngay. */
      psvh_lang_apply_ini(body);
    }
    return 0;
  }

  /* PSVIETHOA: tao khung hinh mvfg cho GTA VI (xem psvh_mvfg.h). */
  if (!strncmp(cmd, "FGSTAT", 6)) {
    psvh_mvfg_status(reply, reply_size);
    return 0;
  }
  if (!strncmp(cmd, "FGSET ", 6)) {
    char name[40] = {0};
    int on = 0;
    if (sscanf(cmd + 6, "%39s %d", name, &on) != 2) {
      snprintf(reply, reply_size, "ERR cu phap: FGSET <ten> <0|1>\n");
      return 0;
    }
    psvh_mvfg_set(name, on != 0, reply, reply_size);
    return 0;
  }
  if (!strncmp(cmd, "FGRUN", 5)) {
    psvh_mvfg_run(reply, reply_size);
    return 0;
  }
  if (!strncmp(cmd, "FGSTOP", 6)) {
    psvh_mvfg_stop(reply, reply_size);
    return 0;
  }

  /* PSVIETHOA Thuyet Minh: bat/tat dich vu tm_engine.elf de tiet kiem may. */
  if (!strncmp(cmd, "TMSTAT", 6)) {
    psvh_tm_check_json(reply, reply_size);
    return 0;
  }
  if (!strncmp(cmd, "TMSTART", 7)) {
    char m[256] = {0};
    int rc = psvh_tm_start_engine(m, sizeof(m));
    snprintf(reply, reply_size, "{\"ok\":%s,\"mode\":true,\"msg\":\"%s\"}",
             rc == 0 ? "true" : "false", m);
    return 0;
  }
  if (!strncmp(cmd, "TMSTOP", 6)) {
    char m[256] = {0};
    psvh_tm_stop_engine(m, sizeof(m));
    snprintf(reply, reply_size, "{\"ok\":true,\"mode\":false,\"msg\":\"%s\"}", m);
    return 0;
  }
  if (!strncmp(cmd, "GAMEPID", 7)) {
    pthread_mutex_lock(&s_lock);
    refresh_game_locked();
    pid_t gp = s_state.pid;
    pthread_mutex_unlock(&s_lock);
    snprintf(reply, reply_size, "%d\n", (int)gp);
    return 0;
  }
  if (!strncmp(cmd, "GAMEHOLD", 8)) {
    /* Disabled: SIGSTOP triggers PS5 GPU watchdog CE-108255 after ~10s. */
    pthread_mutex_lock(&s_lock);
    release_held_game_locked();
    pthread_mutex_unlock(&s_lock);
    snprintf(reply, reply_size, "OK 0\n");
    return 0;
  }

  /* PSVIETHOA: chan DNS (nanoDNS chay trong loader, xem psvh_dns.c). */
  if (!strncmp(cmd, "DNSGET", 6)) {
    if (psvh_dns_read_ini(reply, reply_size) < 0) reply[0] = '\0';
    return 0;
  }
  if (!strncmp(cmd, "DNSSTAT", 7)) {
    psvh_dns_status_json(reply, reply_size);
    return 0;
  }
  if (!strncmp(cmd, "DNSPUT", 6)) {
    int want = 0;
    const char *nl = strchr(cmd, '\n');
    if (!nl || sscanf(cmd + 6, "%d", &want) != 1 || want <= 0 ||
        want >= PSVH_CFG_MAX) {
      snprintf(reply, reply_size, "ERR thieu hoac sai so byte\n");
      return 0;
    }
    const char *body = nl + 1;
    size_t have = strlen(body);
    size_t len = have < (size_t)want ? have : (size_t)want;
    int rc = psvh_dns_write_ini(body, len);
    snprintf(reply, reply_size, "%s\n", rc == 0 ? "OK" : "ERR ghi that bai");
    if (rc == 0) LOG_INFO("psvh_dns: da luu dns.ini (%zu byte), nap lai", len);
    return 0;
  }

  /* CHTLS -> {"files":[...]} cac file cheat trong thu muc chinh, de trang
   * tai cheat biet file nao da co tren may. */
  if (!strncmp(cmd, "CHTLS", 5)) {
    size_t len = (size_t)snprintf(reply, reply_size, "{\"files\":[");
    DIR *dir = opendir(PSVH_CHEAT_DIR);
    int first = 1;
    if (dir) {
      struct dirent *ent;
      while ((ent = readdir(dir)) != NULL && len + 140 < reply_size) {
        if (!is_cheat_name(ent->d_name)) continue;
        int bad = 0;
        for (const char *p = ent->d_name; *p; p++)
          if (*p == '"' || *p == '\\' || (unsigned char)*p < 0x20) bad = 1;
        if (bad) continue;
        len += (size_t)snprintf(reply + len, reply_size - len, "%s\"%s\"",
                                first ? "" : ",", ent->d_name);
        first = 0;
      }
      closedir(dir);
    }
    snprintf(reply + len, reply_size - len, "]}");
    return 0;
  }

  if (!strncmp(cmd, "QUIT", 4)) {
    pthread_mutex_lock(&s_lock);
    all_off_locked();
    pthread_mutex_unlock(&s_lock);
    snprintf(reply, reply_size, "{\"ok\":true,\"msg\":\"%s\"}",
             PSVH_T("Đã tắt dịch vụ cheat", "Cheat service stopped"));
    return 1;
  }

  pthread_mutex_lock(&s_lock);

  if (!strncmp(cmd, "STATE", 5)) {
    refresh_game_locked();
    build_state_json(reply, reply_size);
    pthread_mutex_unlock(&s_lock);
    return 0;
  }

  /* Phai kiem tra LIST truoc khi den cac lenh khac vi menu goi no lien tuc. */
  if (!strncmp(cmd, "LIST", 4)) {
    refresh_game_locked();
    build_list_text(reply, reply_size);
    pthread_mutex_unlock(&s_lock);
    return 0;
  }

  if (!strncmp(cmd, "LTOGGLE", 7)) {
    int index = -1;
    if (sscanf(cmd + 7, "%d", &index) != 1) index = -1;

    if (index < 0 || !s_state.cf || (uint32_t)index >= s_state.cf->cheat_count) {
      snprintf(reply, reply_size, "M|0|%s\n",
               PSVH_T("Số thứ tự cheat không hợp lệ", "Invalid cheat index"));
      pthread_mutex_unlock(&s_lock);
      return 0;
    }

    saved_flush_pending_locked();
    psvh_cheat_t *c = &s_state.cf->cheats[index];
    int on = !c->enabled;

    if (on && !c->is_mastercode) {
      for (uint32_t i = 0; i < s_state.cf->cheat_count; i++) {
        psvh_cheat_t *m = &s_state.cf->cheats[i];
        if (!m->is_mastercode || m->enabled) continue;
        char mmsg[256];
        apply_cheat(m, 1, mmsg, sizeof(mmsg));
      }
    }

    int rc = apply_cheat(c, on, msg, sizeof(msg));
    if (rc == 0) saved_store_locked(); /* nho lua chon cho lan sau */
    char safe[256];
    sanitize_field(msg, safe, sizeof(safe));
    snprintf(reply, reply_size, "M|%d|%s\n", rc == 0 ? 1 : 0, safe);
    pthread_mutex_unlock(&s_lock);
    return 0;
  }

  if (!strncmp(cmd, "RELOAD", 6)) {
    all_off_locked();
    load_cheats_locked();
    /* Doc lai file thi tat het de ap dung file moi cho sach, roi bat lai
     * nhung cai nguoi dung da chon — tai lai danh sach khong phai bo chon. */
    {
      char note[256];
      saved_apply_locked(note, sizeof(note));
    }
    build_state_json(reply, reply_size);
    pthread_mutex_unlock(&s_lock);
    return 0;
  }

  if (!strncmp(cmd, "ALLOFF", 6)) {
    /* Nguoi dung bam "tat het" -> bo chon het, lan sau khong tu bat nua. */
    saved_flush_pending_locked();
    all_off_locked();
    saved_store_locked();
    snprintf(reply, reply_size, "{\"ok\":true,\"msg\":\"%s\"}",
             PSVH_T("Đã tắt hết cheat", "All cheats disabled"));
    pthread_mutex_unlock(&s_lock);
    return 0;
  }

  if (!strncmp(cmd, "SET", 3) || !strncmp(cmd, "TOGGLE", 6)) {
    int is_set = cmd[0] == 'S';
    int index = -1, want = -1;

    if (is_set) {
      if (sscanf(cmd + 3, "%d %d", &index, &want) != 2) index = -1;
    } else {
      if (sscanf(cmd + 6, "%d", &index) != 1) index = -1;
    }

    if (index < 0 || !s_state.cf ||
        (uint32_t)index >= s_state.cf->cheat_count) {
      snprintf(reply, reply_size,
               "{\"ok\":false,\"msg\":\"%s\"}",
               PSVH_T("Số thứ tự cheat không hợp lệ", "Invalid cheat index"));
      pthread_mutex_unlock(&s_lock);
      return 0;
    }

    saved_flush_pending_locked();
    psvh_cheat_t *c = &s_state.cf->cheats[index];
    int on = is_set ? (want ? 1 : 0) : !c->enabled;

    /* Mastercode: nhieu bo cheat yeu cau bat no truoc, khong thi game sap.
     * Bat ho luon, va noi ra trong tra loi. */
    char extra[160] = "";
    if (on && !c->is_mastercode) {
      for (uint32_t i = 0; i < s_state.cf->cheat_count; i++) {
        psvh_cheat_t *m = &s_state.cf->cheats[i];
        if (!m->is_mastercode || m->enabled) continue;
        char mmsg[256];
        if (apply_cheat(m, 1, mmsg, sizeof(mmsg)) == 0)
          snprintf(extra, sizeof(extra),
                   PSVH_T(" (đã bật hộ mastercode \"%.60s\")",
                          " (also enabled mastercode \"%.60s\")"),
                   m->name);
      }
    }

    int rc = apply_cheat(c, on, msg, sizeof(msg));
    if (rc == 0) saved_store_locked(); /* nho lua chon cho lan sau */
    char esc[520];
    json_escape(msg, esc, sizeof(esc));
    char esc2[200];
    json_escape(extra, esc2, sizeof(esc2));
    snprintf(reply, reply_size, "{\"ok\":%s,\"on\":%s,\"msg\":\"%s%s\"}",
             rc == 0 ? "true" : "false", c->enabled ? "true" : "false", esc,
             esc2);
    pthread_mutex_unlock(&s_lock);
    return 0;
  }

  pthread_mutex_unlock(&s_lock);
  snprintf(reply, reply_size, "{\"ok\":false,\"msg\":\"%s\"}",
           PSVH_T("Lệnh lạ", "Unknown command"));
  return 0;
}

/* ------------------------------------------------------------- socket ----- */

static int s_server_fd = -1;

/* PSVIETHOA: CHTPUT <ten> <so byte>\n<noi dung> — luu mot file cheat tai tu
 * kho online vao thu muc cheat. Noi dung co the toi vai MB (file lon nhat
 * trong kho ~2.5 MB) nen doc theo dong chay thang ra file, khong gom vao bo
 * nho. Ghi ra .tmp roi rename: dut giua chung thi file cu van nguyen. */
#define PSVH_CHTPUT_MAX (4 * 1024 * 1024)

static void ensure_cheat_dir(void);

static int cheat_upload_name_ok(const char *name) {
  size_t n = strlen(name);
  if (n < 6 || n > 120 || name[0] == '.') return 0;
  for (const char *p = name; *p; p++) {
    char ch = *p;
    if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
          (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-'))
      return 0;
  }
  if (strstr(name, "..")) return 0;
  return is_cheat_name(name);
}

static void handle_cheat_put(int fd, const char *buf, size_t n, char *reply,
                             size_t reply_size) {
  char name[128] = {0};
  long want = 0;
  const char *nl = memchr(buf, '\n', n);

  if (!nl || sscanf(buf + 6, " %127s %ld", name, &want) != 2 || want <= 0 ||
      want > PSVH_CHTPUT_MAX || !cheat_upload_name_ok(name)) {
    snprintf(reply, reply_size, "{\"ok\":false,\"msg\":\"%s\"}",
             PSVH_T("Tên file hoặc kích thước không hợp lệ",
                    "Invalid file name or size"));
    return;
  }

  ensure_cheat_dir();
  char path[320], tmp[330];
  snprintf(path, sizeof(path), "%s/%s", PSVH_CHEAT_DIR, name);
  snprintf(tmp, sizeof(tmp), "%s.tmp", path);
  int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (out < 0) {
    snprintf(reply, reply_size, "{\"ok\":false,\"msg\":\"%s\"}",
             PSVH_T("Không ghi được vào thư mục cheat",
                    "Cannot write to the cheat folder"));
    return;
  }

  size_t head = (size_t)(nl - buf) + 1;
  size_t got = 0;
  int ok = 1;
  if (n > head) {
    size_t first = n - head;
    if (first > (size_t)want) first = (size_t)want;
    if (write(out, buf + head, first) != (ssize_t)first) ok = 0;
    got = first;
  }
  static char chunk[16384];
  while (ok && got < (size_t)want) {
    size_t ask = (size_t)want - got;
    if (ask > sizeof(chunk)) ask = sizeof(chunk);
    ssize_t r = read(fd, chunk, ask);
    if (r <= 0) { ok = 0; break; }
    if (write(out, chunk, (size_t)r) != r) { ok = 0; break; }
    got += (size_t)r;
  }
  if (ok) fsync(out);
  close(out);

  if (!ok || got != (size_t)want || rename(tmp, path) != 0) {
    unlink(tmp);
    snprintf(reply, reply_size, "{\"ok\":false,\"msg\":\"%s (%zu/%ld)\"}",
             PSVH_T("Nhận file không trọn vẹn", "File transfer incomplete"),
             got, want);
    return;
  }
  LOG_INFO("psvh_cheat: da luu file cheat tai ve %s (%ld byte)", path, want);
  snprintf(reply, reply_size, "{\"ok\":true,\"name\":\"%s\",\"bytes\":%ld}",
           name, want);
}

static void *control_thread(void *arg) {
  (void)arg;

  /* Tra loi co the to: 256 cheat x ~200 byte. Cap tren stack cua luong thi
   * tran, nen lay tu heap. */
  const size_t reply_cap = 96 * 1024;
  char *reply = malloc(reply_cap);
  if (!reply) {
    LOG_ERROR("psvh_cheat: het bo nho cho bo dem tra loi");
    return NULL;
  }

  while (s_running) {
    struct sockaddr_in peer;
    socklen_t peer_len = sizeof(peer);
    int fd = accept(s_server_fd, (struct sockaddr *)&peer, &peer_len);
    if (fd < 0) {
      if (errno == EINTR) continue;
      break;
    }

    /* Thoi gian cho tren ket noi da nhan: mot client im lang khong duoc phep
     * treo ca luong dieu khien. */
    struct timeval ctv;
    ctv.tv_sec = 3;
    ctv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &ctv, sizeof(ctv));

    /* Du cho ca CFGPUT (file cau hinh ~2 KB), khong chi mot dong lenh. */
    static char cmd[PSVH_CFG_MAX + 256];
    memset(cmd, 0, sizeof(cmd));
    ssize_t n = read(fd, cmd, sizeof(cmd) - 1);
    if (n > 0 && !strncmp(cmd, "CHTPUT", 6)) {
      /* Cho them toi khi co du dong dau (ten + so byte). */
      while (!memchr(cmd, '\n', (size_t)n) && (size_t)n < 512) {
        ssize_t more = read(fd, cmd + n, sizeof(cmd) - 1 - (size_t)n);
        if (more <= 0) break;
        n += more;
      }
      struct timeval ltv;
      ltv.tv_sec = 15;  /* file lon qua wifi: cho lau hon lenh thuong */
      ltv.tv_usec = 0;
      setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &ltv, sizeof(ltv));
      reply[0] = '\0';
      handle_cheat_put(fd, cmd, (size_t)n, reply, reply_cap);
      size_t len = strlen(reply), sent = 0;
      while (sent < len) {
        ssize_t w = write(fd, reply + sent, len - sent);
        if (w <= 0) break;
        sent += (size_t)w;
      }
      close(fd);
      continue;
    }
    if (n > 0) {
      cmd[n] = '\0';

      /* CFGPUT <so byte>\n<noi dung> — phai doc cho du so byte da bao, vi
       * noi dung co the den lam nhieu goi. Cac lenh khac ket thuc o dau
       * xuong dong dau tien nhu cu. */
      if (!strncmp(cmd, "CFGPUT", 6) || !strncmp(cmd, "DNSPUT", 6)) {
        int want = 0;
        const char *nl = strchr(cmd, '\n');
        if (nl && sscanf(cmd + 6, "%d", &want) == 1 && want > 0 &&
            want < PSVH_CFG_MAX) {
          size_t head = (size_t)(nl - cmd) + 1;
          while ((size_t)n < head + (size_t)want &&
                 (size_t)n < sizeof(cmd) - 1) {
            ssize_t more = read(fd, cmd + n, sizeof(cmd) - 1 - (size_t)n);
            if (more <= 0) break;
            n += more;
          }
          cmd[n] = '\0';
        }
      } else {
        for (char *p = cmd; *p; p++)
          if (*p == '\r' || *p == '\n') {
            *p = '\0';
            break;
          }
      }

      reply[0] = '\0';
      int quit = handle_command(cmd, reply, reply_cap);

      size_t len = strlen(reply);
      size_t sent = 0;
      while (sent < len) {
        ssize_t w = write(fd, reply + sent, len - sent);
        if (w <= 0) break;
        sent += (size_t)w;
      }
      close(fd);

      if (quit) {
        pthread_mutex_lock(&s_lock);
        release_held_game_locked();
        pthread_mutex_unlock(&s_lock);
        s_running = 0;
        break;
      }
      continue;
    }
    close(fd);
  }

  free(reply);
  if (s_server_fd >= 0) {
    close(s_server_fd);
    s_server_fd = -1;
  }
  LOG_INFO("psvh_cheat: dich vu dieu khien da dung");
  return NULL;
}

/* Theo doi game vao/ra, de menu va web luon thay dung tinh hinh ma khong phai
 * cho den luc co ai hoi. */
static void *monitor_thread(void *arg) {
  (void)arg;
  while (s_running) {
    char note[256] = "";
    pthread_mutex_lock(&s_lock);
    refresh_game_locked();
    /* Vao game (hoac vua khoi dong lai may roi nap ELF khi game dang chay):
     * dem nguoc vai nhip roi tu bat lai cac cheat da nho. */
    if (s_state.autoload_wait > 0)
      s_state.autoload_wait--;
    else if (s_state.autoload_wait == 0)
      saved_apply_locked(note, sizeof(note));
    pthread_mutex_unlock(&s_lock);

    /* Bao ngoai khoa: notify da tung treo o main(), khong duoc keo ca dich vu
     * dung theo. */
    if (note[0]) notify_send("%s\n© PSVIETHOA.COM", note);
    for (int i = 0; i < 20 && s_running; i++) usleep(100000); /* ~2 giay */
  }
  return NULL;
}

int psvh_cheat_daemon_alive(void) { return s_running && s_server_fd >= 0; }

void psvh_cheat_daemon_ask_old_to_quit(void) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return;

  /* THOI GIAN CHO LA BAT BUOC o day.
   *
   * Ban dau khong dat, va mot lan nap da treo cung o day: tien trinh loader
   * cu bi dung nhung van giu cong 8387, nen connect() noi duoc ma read() thi
   * cho mai mot cau tra loi khong bao gio toi. Ca lan nap do mat trang.
   * Tren FreeBSD SO_SNDTIMEO chan luon ca connect(). */
  struct timeval tv;
  tv.tv_sec = 1;
  tv.tv_usec = 0;
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(PSVH_CHEAT_PORT);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

  if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
    const char *q = "QUIT\n";
    (void)!write(fd, q, strlen(q));
    char buf[64];
    (void)!read(fd, buf, sizeof(buf));
    LOG_INFO("psvh_cheat: da yeu cau dich vu cu tu tat");
  } else {
    LOG_INFO("psvh_cheat: khong co dich vu cu nao dang chay");
  }
  close(fd);

  /* Cho nhan SO_REUSEADDR nha cong ra. */
  usleep(400000);
}

/* Tao san thu muc cheat de nguoi dung co cho ma chep file vao — khong ai
 * doan ra duong dan neu no khong hien ra trong FTP. Da co san thi mkdir tra
 * EEXIST, khong sao. */
static void ensure_cheat_dir(void) {
  struct stat st;

  if (mkdir(PSVH_CHEAT_DIR_PARENT, 0777) != 0 && errno != EEXIST)
    LOG_WARN("psvh_cheat: khong tao duoc %s (%d)", PSVH_CHEAT_DIR_PARENT,
             errno);

  if (mkdir(PSVH_CHEAT_DIR, 0777) != 0 && errno != EEXIST)
    LOG_WARN("psvh_cheat: khong tao duoc %s (%d)", PSVH_CHEAT_DIR, errno);

  if (stat(PSVH_CHEAT_DIR, &st) == 0 && S_ISDIR(st.st_mode))
    LOG_INFO("psvh_cheat: thu muc cheat %s da san sang", PSVH_CHEAT_DIR);
  else
    LOG_WARN("psvh_cheat: %s van chua co — van doc duoc cac thu muc khac",
             PSVH_CHEAT_DIR);
}

int psvh_cheat_daemon_start(void) {
  snprintf(s_state.file_note, sizeof(s_state.file_note),
           "%s", PSVH_T("Chưa có game nào đang chạy", "No game is running yet"));

  ensure_cheat_dir();

  s_server_fd = socket(AF_INET, SOCK_STREAM, 0);
  if (s_server_fd < 0) {
    LOG_ERROR("psvh_cheat: khong tao duoc socket");
    return -1;
  }

  int opt = 1;
  setsockopt(s_server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(PSVH_CHEAT_PORT);
  /* Nghe tren MOI dia chi, khong rieng 127.0.0.1.
   *
   * Luc dau de INADDR_LOOPBACK cho kin, nhung payload nam trong SceShellUI —
   * mot tien trinh bi nhot sandbox rieng — goi toi 127.0.0.1 cua loader thi
   * khong toi: loopback cua hai ben khong phai mot. Bang chung: loader bao
   * "DANG CHAY (cong 8387)" ma /api/cheat/state van tra ve khong goi duoc.
   *
   * Mo ra INADDR_ANY thi ca payload lan may khac trong nha deu goi duoc.
   * Khong phai cong bi mat: no chi nhan vai lenh bat/tat cheat cho game dang
   * chay tren chinh may nay. */
  addr.sin_addr.s_addr = htonl(INADDR_ANY);

  if (bind(s_server_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
      listen(s_server_fd, 8) != 0) {
    LOG_ERROR("psvh_cheat: khong nghe duoc tren cong %d", PSVH_CHEAT_PORT);
    close(s_server_fd);
    s_server_fd = -1;
    return -1;
  }

  s_state.listening = 1;
  s_running = 1;

  pthread_t t;
  if (pthread_create(&t, NULL, control_thread, NULL) != 0) {
    LOG_ERROR("psvh_cheat: khong tao duoc luong dieu khien");
    close(s_server_fd);
    s_server_fd = -1;
    return -1;
  }
  pthread_detach(t);

  if (pthread_create(&t, NULL, monitor_thread, NULL) == 0) pthread_detach(t);

  LOG_INFO("psvh_cheat: dich vu cheat nghe tren 127.0.0.1:%d",
           PSVH_CHEAT_PORT);
  return 0;
}
