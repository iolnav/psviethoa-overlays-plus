/* PSVIETHOA: doc tay cam tu trong SceShellUI de mo menu cheat.
 *
 * KHONG HOOK GI CA. Chi scePadOpen roi poll scePadReadState trong luong rieng.
 * Day la cach PHU Games Tools lam (chuoi log cua no: "[phu/combo] scePadOpen
 * ok uid=%d handle=%d toggle=0x%x menu=0x%x") va combo cua no chay duoc trong
 * game tren may nay, nen duong nay la duong da co bang chung.
 *
 * CheatRunner thi di loi khac: hook mot ham Mono de lay buttons_down. Phuc tap
 * hon va phai va byte vao SceShellUI — khong can thiet.
 *
 * CAI BAY DA TRANH DUOC: bang mat na nut trong cr_hotkey_buttons.h cua
 * CheatRunner (Left=0x1, Up=0x2, Square=0x10...) la enum cua MONO, khong phai
 * cua scePad. Lay bang do ma dung voi scePadReadState thi bam khong bao gio
 * an. Bang duoi day la hang so SCE_PAD_BUTTON_* that, va trung khop voi chu
 * thich trong phu_overlay.cfg ("L1=0x400, R1=0x800, TOUCHPAD=0x100000").
 */
#pragma once

#include <cstdint>

/* Hang so SCE_PAD_BUTTON_*. */
#define PSVH_PAD_L3       0x00000002u
#define PSVH_PAD_R3       0x00000004u
#define PSVH_PAD_OPTIONS  0x00000008u
#define PSVH_PAD_UP       0x00000010u
#define PSVH_PAD_RIGHT    0x00000020u
#define PSVH_PAD_DOWN     0x00000040u
#define PSVH_PAD_LEFT     0x00000080u
#define PSVH_PAD_L2       0x00000100u
#define PSVH_PAD_R2       0x00000200u
#define PSVH_PAD_L1       0x00000400u
#define PSVH_PAD_R1       0x00000800u
#define PSVH_PAD_TRIANGLE 0x00001000u
#define PSVH_PAD_CIRCLE   0x00002000u
#define PSVH_PAD_CROSS    0x00004000u
#define PSVH_PAD_SQUARE   0x00008000u
#define PSVH_PAD_TOUCHPAD 0x00100000u

struct PsvhPadState {
    uint32_t held;    /* dang giu */
    uint32_t pressed; /* vua bam xuong trong nhip nay */
    bool     ok;      /* doc duoc tay cam */
};

/* Mo tay cam. Tra ve false neu thieu symbol hoac scePadOpen tu choi — luc do
 * phan menu bang tay cam tat han, con overlay va web van chay. */
bool psvh_pad_init();

/* Dong tay cam. PHAI goi khi go payload — de lai handle mo la payload sau
 * scePadOpen bi tu choi (0x80920004) va menu cheat chet. */
void psvh_pad_shutdown();

/* Doc mot nhip. Goi deu tay (~16 ms) tu luong cua minh. */
bool psvh_pad_poll(PsvhPadState* out);

/* True DUNG MOT LAN khi combo da duoc giu du hold_ms. Phai nha combo ra moi
 * tinh lan sau. hold_ms = 0 thi an ngay khi du nut.
 *
 * Can co thoi gian giu vi L1+R1 tran la to hop ma game ban sung / dua xe bam
 * lien tuc — khong co nguong giu thi menu tu bung giua luc dang choi. PHU
 * tranh chuyen nay bang cach doi mac dinh thanh L1+R1+TouchPad. */
bool psvh_pad_combo_fired(uint32_t combo, int hold_ms);

/* Doc mat na tu chuoi kieu "L1+R1" hoac "L1+R1+TOUCHPAD". 0 neu khong hieu. */
uint32_t psvh_pad_parse_combo(const char* text);

/* Chiem/tra focus tay cam trong SceShellUI de khi mo menu/chinh vung tren TV
 * thi D-pad, X, O khong di chuyen nhan vat trong game. */
void psvh_pad_set_game_block(bool block);
