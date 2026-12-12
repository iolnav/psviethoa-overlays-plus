/* PSVIETHOA: dich vu cheat — chay thuong tru trong tien trinh LOADER.
 *
 * Vi sao o loader chu khong o payload: ghi bo nho game can kernel R/W, ma
 * payload bi tiem vao SceShellUI chi nhan duoc PayloadBootstrapArgs (mot mo
 * dia chi symbol), khong co kernel R/W. Loader thi co san.
 *
 * Nen phan chia nhu sau:
 *   loader  (day) — do game dang chay, doc file cheat, ghi byte vao game
 *   payload (SceShellUI) — doc tay cam, ve menu, va goi sang day qua socket
 *
 * Giao thuc: TCP tren 127.0.0.1, moi dong mot lenh, tra ve mot dong JSON.
 *   STATE            -> tinh hinh hien tai + danh sach cheat
 *   SET <i> <0|1>    -> bat/tat cheat thu i
 *   TOGGLE <i>       -> dao trang thai cheat thu i
 *   ALLOFF           -> tat het (phuc hoi hien truong)
 *   RELOAD           -> doc lai file cheat tu dia
 *   PING             -> {"ok":true}
 *   QUIT             -> tat dich vu (dung luc nap lai ELF)
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Cong dieu khien. Web cua payload (8386) se chuyen tiep sang day; khong mo
 * ra ngoai mang, chi nghe tren loopback. */
#define PSVH_CHEAT_PORT 8387

/* Bat dich vu. Tra ve 0 neu da nghe duoc tren cong. Khong chan luong goi. */
int psvh_cheat_daemon_start(void);

/* 1 khi dich vu con chay. main() phai chan lai cho den khi ham nay tra ve 0 —
 * cac luong o day la detached, main() thoat la ca tien trinh chet theo. */
int psvh_cheat_daemon_alive(void);

/* Yeu cau mot dich vu dang chay san (cua lan nap truoc) tu tat. Goi TRUOC
 * khi bind, vi nap lai ELF ma khong goi thi cong bi chiem. */
void psvh_cheat_daemon_ask_old_to_quit(void);

#ifdef __cplusplus
}
#endif
