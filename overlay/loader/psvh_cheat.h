/* PSVIETHOA: mo hinh chung cho file cheat, va trinh doc 3 dinh dang.
 *
 * Ca ba dinh dang deu quy ve MOT thu: mot danh sach cheat, moi cheat la mot
 * nhom mieng va byte. Nen parser chi lam viec dich ve day, con phan ap dung
 * chi nhin thay mo hinh nay.
 *
 *   .json  — schema etaHEN: mods[].memory[]{offset,on,off}
 *   .shn   — XML <Trainer> <Cheat Text=> <Cheatline> <Offset|ValueOn|ValueOff>
 *   .mc4   — Base64 + AES-256-CBC, giai ra chinh la XML .shn
 *
 * NHAN DANG THEO NOI DUNG, KHONG THEO PHAN MO RONG. Trong thu muc cheat cua
 * may co file PPSA21567_01.018.000.mc4 that ra la XML thuan — day dung la cai
 * lam Kylin bo tay ("plaintext mc4 fails"). Doc theo noi dung thi no chay.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Mot cheat co the dai (code cave), nhung 4 KB cho mot mieng la qua du —
 * mieng dai nhat trong toan bo 156 file cua may chi vai tram byte. */
#define PSVH_PATCH_MAX_BYTES 4096

enum {
  PSVH_FMT_UNKNOWN = 0,
  PSVH_FMT_JSON = 1,
  PSVH_FMT_SHN = 2,
  PSVH_FMT_MC4 = 3
};

typedef struct {
  uint64_t offset;   /* so trong file cheat, thuong la do lech so voi eboot */
  int section;       /* -1 = khong khai bao */
  int absolute;      /* 1 = offset la dia chi tuyet doi, khong cong base */
  uint32_t len;      /* so byte cua on (va off, neu co) */
  uint8_t *on;       /* malloc, len byte */
  uint8_t *off;      /* malloc, len byte; NULL neu file khong cho byte tat */

  /* Hien truong THAT doc tu game ngay truoc lan ghi dau tien. Parser de NULL,
   * phan ap dung moi dien. Tat cheat thi phuc hoi tu day chu khong tu `off`:
   * nhieu file cheat ghi `off` toan 00 cho vung code cave, tin vao do la dap
   * mat byte goc. */
  uint8_t *orig;
} psvh_patch_t;

typedef struct {
  char name[192];
  char description[256];
  psvh_patch_t *patches;
  uint32_t patch_count;
  int is_mastercode; /* ten co chua "mastercode" — phai bat truoc cac cheat khac */
  int enabled;       /* trang thai hien tai, do phan ap dung quan ly */
} psvh_cheat_t;

typedef struct {
  char title_id[16];
  char version[32];
  char game_name[160];
  char process[64]; /* thuong "eboot.bin" */
  char path[256];
  int format;
  psvh_cheat_t *cheats;
  uint32_t cheat_count;
} psvh_cheatfile_t;

/* Doc va phan tich mot file cheat. Tra ve NULL khi that bai va ghi ly do vao
 * err (tieng Viet, de hien thang len web). Nguoi goi phai psvh_cheat_free(). */
psvh_cheatfile_t *psvh_cheat_load(const char *path, char *err, size_t err_size);

/* Phan tich tu bo nho — dung cho test tren PC va cho duong .mc4 noi bo. */
psvh_cheatfile_t *psvh_cheat_parse(const char *data, size_t len,
                                   const char *path_for_label, char *err,
                                   size_t err_size);

void psvh_cheat_free(psvh_cheatfile_t *cf);

/* Doc chuoi hex thanh byte. Chap nhan "AABB", "AA-BB", "AA BB", "aabb" va
 * "0xAA". Tra ve so byte, hoac -1 neu co ky tu la / so chu so le. */
long psvh_hex_to_bytes(const char *text, size_t text_len, uint8_t *out,
                       size_t out_cap);

#ifdef __cplusplus
}
#endif
