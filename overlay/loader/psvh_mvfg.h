/* PSVIETHOA: dieu khien ps5-mvfg (tao khung hinh cho GTA VI) tu menu cheat.
 *
 * mvfg (github.com/Swordpdf/ps5-mvfg, GPL-3.0) chay nhu mot payload rieng:
 * auto-launcher o lai tren may va tu "gai" tao khung hinh moi lan mo game.
 * Moi tuy chon cua no la mot cong tac /data/ps5-fg-<ten> (co thu muc/file la
 * BAT). Payload overlay nam trong sandbox SceShellUI, khong ghi duoc /data,
 * nen viec doc/ghi cong tac va khoi chay launcher nam o day.
 *
 * Lenh (qua dich vu cheat cong 8387):
 *   FGSTAT            -> S|<dang chay 0/1>|<co file elf 0/1>|<tu chay 0/1>\n
 *                        F|<ten>|<0/1>\n ... (moi cong tac biet ten)
 *   FGSET <ten> <0|1> -> OK / ERR ...
 *   FGRUN             -> OK|<loi nhan>  (gui ELF sang elfldr o luong rieng)
 *   FGSTOP            -> OK|<loi nhan>
 */
#pragma once

#include <stddef.h>

int psvh_mvfg_status(char *out, size_t cap);
int psvh_mvfg_set(const char *name, int on, char *reply, size_t cap);
int psvh_mvfg_run(char *reply, size_t cap);
int psvh_mvfg_stop(char *reply, size_t cap);

/* Goi mot lan luc loader khoi dong: bat "tu chay cung overlay" thi chay
 * launcher neu no chua chay. */
void psvh_mvfg_autostart(void);
