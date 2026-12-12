/* PSVIETHOA: menu cheat ve bang PUI, mo bang tay cam, ngay tren game.
 *
 * Phan nay chi la MAT TIEN. Moi viec nang — doc file cheat, ghi byte vao bo
 * nho game — nam o dich vu trong tien trinh loader, vi no moi co kernel R/W.
 * O day chi hoi "co nhung cheat nao" va bao "bat/tat cai thu i" qua
 * 127.0.0.1:8387.
 *
 * Phai goi tu DUNG luong da mono_thread_attach (luong payload_thread_main),
 * vi no tao doi tuong Mono.
 */
#pragma once

#include "mono_runtime.hpp"

/* Cong cua dich vu cheat trong loader. Phai trung psvh_cheat_daemon.h. */
#define PSVH_CHEAT_MENU_PORT 8387

/* Cho chua con tro widget cua menu. PHAI la bien cuc bo tren stack cua luong
 * payload (giong hud_ctx), roi dua vao psvh_cheat_menu_bind_roots().
 *
 * Ly do: GC cua Mono (SGen) chi quet stack cua luong da attach va tu do GHIM
 * cac doi tuong duoc tro toi. Con tro nam trong bien static cua payload thi no
 * khong thay — khi don nursery no DOI CHO nhan/khung di noi khac, con tro cu
 * tro vao rac, va lan gan chu tiep theo la SIGSEGV, SceShellUI sap (CE-108).
 * Da xay ra that: menu chay duoc vai buoc roi sap dung o redraw(). */
struct PsvhCheatMenuRoots {
    void* slot[96];
};
void psvh_cheat_menu_bind_roots(PsvhCheatMenuRoots* roots);

/* Goi moi nhip cua vong lap payload (~50 ms).
 *
 * `root_widget` la RootWidget cua scene Game — cung cho HUD gan vao. Truyen
 * nullptr khi khong co game: menu se tu dong va don sach.
 *
 * Tra ve true neu menu dang hien (de nguoi goi biet ma khong lam gi khac). */
bool psvh_cheat_menu_tick(MonoDomain* domain, MonoClass* widget_class,
                          MonoClass* panel_class, MonoClass* label_class,
                          MonoObject* root_widget);

/* Don sach widget. Goi truoc khi nha root_widget (game thoat, hoac unload). */
void psvh_cheat_menu_destroy(MonoObject* root_widget, MonoClass* widget_class);

/* Goi mot lenh sang dich vu cheat trong loader, nhan tra loi.
 *
 * Mo ra dung chung vi may chu web cung phai goi: trang cau hinh chuyen tiep
 * /api/cheat/... sang day, de nguoi dung chi phai mo mot cong (8386) chu khong
 * phai hai. Tra ve so byte doc duoc, hoac -1.
 *
 * Co thoi gian cho 1 giay; dich vu chet thi tra -1 chu khong treo. */
long psvh_cheat_call(const char* cmd, char* out, unsigned out_size);

/* Da mo duoc tay cam chua. Trang web hien cai nay ra, vi neu scePadOpen bi
 * tu choi thi cong tac bat menu van bat duoc nhung bam nut se khong an —
 * phai noi ro ly do thay vi de nguoi dung ngoi bam. */
bool psvh_cheat_menu_pad_ok();
