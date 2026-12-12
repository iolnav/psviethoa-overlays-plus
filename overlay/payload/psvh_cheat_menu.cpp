/* PSVIETHOA: xem psvh_cheat_menu.hpp. */
#include "psvh_cheat_menu.hpp"
#include "psvh_lang.h"

#include "config.hpp"
#include "psvh_pad.hpp"
#include "psvh_tm_overlay.hpp"
#include "../common/log.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" long __syscall(long num, ...);

#define SYS_read       3
#define SYS_write      4
#define SYS_close      6
#define SYS_socket     97
#define SYS_connect    98
#define SYS_setsockopt 105

#define AF_INET     2
#define SOCK_STREAM 1
#define SOL_SOCKET  0xffff
#define SO_RCVTIMEO 0x1006
#define SO_SNDTIMEO 0x1005

struct bsd_sockaddr_in {
    uint8_t  sin_len;
    uint8_t  sin_family;
    uint16_t sin_port;
    uint32_t sin_addr;
    uint8_t  sin_zero[8];
};

/* ----------------------------------------------------------- noi voi dich vu */

/* Goi mot lenh sang dich vu cheat, nhan tra loi. Tra ve so byte, hoac -1.
 *
 * Co thoi gian cho ro rang: dich vu nam cung may nhung neu no chet thi menu
 * khong duoc treo theo — nguoi dung dang o trong game. */
long psvh_cheat_call(const char* cmd, char* out, unsigned out_size) {
    long fd = __syscall(SYS_socket, AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    struct { long tv_sec; long tv_usec; } tv = {1, 0};
    __syscall(SYS_setsockopt, fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    __syscall(SYS_setsockopt, fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct bsd_sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_len = sizeof(addr);
    addr.sin_family = AF_INET;
    addr.sin_port = (uint16_t)(((PSVH_CHEAT_MENU_PORT & 0xFF) << 8) |
                               ((PSVH_CHEAT_MENU_PORT >> 8) & 0xFF));
    addr.sin_addr = 0x0100007F; /* 127.0.0.1, da o dang big-endian cua mang */

    if (__syscall(SYS_connect, fd, &addr, sizeof(addr)) < 0) {
        __syscall(SYS_close, fd);
        return -1;
    }

    unsigned clen = (unsigned)strlen(cmd);
    if (__syscall(SYS_write, fd, cmd, clen) != (long)clen) {
        __syscall(SYS_close, fd);
        return -1;
    }

    unsigned total = 0;
    while (total + 1 < out_size) {
        long n = __syscall(SYS_read, fd, out + total, out_size - 1 - total);
        if (n <= 0) break;
        total += (unsigned)n;
    }
    out[total] = '\0';
    __syscall(SYS_close, fd);
    return (long)total;
}

/* PSVIETHOA: gui mot lenh co than DAI sang dich vu: `head`, roi `first` (phan
 * than da nam san trong bo dem), roi doc tiep `remaining` byte tu socket
 * `src_fd` (trinh duyet) chuyen thang sang — khong gom ca file vao bo nho. */
long psvh_cheat_stream(const char* head, const char* first, unsigned first_len,
                       long src_fd, unsigned remaining, char* out,
                       unsigned out_size) {
    long fd = __syscall(SYS_socket, AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    struct { long tv_sec; long tv_usec; } tv = {20, 0};
    __syscall(SYS_setsockopt, fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    __syscall(SYS_setsockopt, fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct bsd_sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_len = sizeof(addr);
    addr.sin_family = AF_INET;
    addr.sin_port = (uint16_t)(((PSVH_CHEAT_MENU_PORT & 0xFF) << 8) |
                               ((PSVH_CHEAT_MENU_PORT >> 8) & 0xFF));
    addr.sin_addr = 0x0100007F;
    if (__syscall(SYS_connect, fd, &addr, sizeof(addr)) < 0) {
        __syscall(SYS_close, fd);
        return -1;
    }

    auto send_all = [&](const char* p, unsigned n) -> bool {
        while (n) {
            long w = __syscall(SYS_write, fd, p, n);
            if (w <= 0) return false;
            p += w;
            n -= (unsigned)w;
        }
        return true;
    };

    bool ok = send_all(head, (unsigned)strlen(head));
    if (ok && first_len) ok = send_all(first, first_len);
    static char chunk[16384];
    while (ok && remaining) {
        unsigned ask = remaining < sizeof(chunk) ? remaining : (unsigned)sizeof(chunk);
        long r = __syscall(SYS_read, src_fd, chunk, ask);
        if (r <= 0) { ok = false; break; }
        ok = send_all(chunk, (unsigned)r);
        remaining -= (unsigned)r;
    }

    unsigned total = 0;
    while (total + 1 < out_size) {
        long n = __syscall(SYS_read, fd, out + total, out_size - 1 - total);
        if (n <= 0) break;
        total += (unsigned)n;
    }
    out[total] = '\0';
    __syscall(SYS_close, fd);
    return (long)total;
}

/* ------------------------------------------------------------ trang thai --- */

#define PSVH_MENU_MAX_ITEMS 128
#define PSVH_MENU_ROWS 11 /* so dong nhin thay cung luc */

struct MenuItem {
    char name[96];
    bool on;
    bool master;
};

static struct {
    bool visible;
    int  cursor;
    int  scroll;
    int  count;
    MenuItem items[PSVH_MENU_MAX_ITEMS];

    char game[128];
    char title_id[16];
    char version[32];
    char note[200];
    bool mismatch;

    char status[200];
    int  status_ticks; /* con bao nhieu nhip nua thi xoa dong trang thai */

    bool pad_ready;
    int  pad_retry;    /* dem nguoc toi lan thu mo tay cam ke tiep */
    int  refresh_countdown;

    uint32_t repeat_mask; /* huong dang giu */
    int      repeat_wait; /* con bao nhieu nhip nua thi lap lai */

    /* PSVIETHOA:
     * TAB_HUB   = Tong quan (chon nhanh)
     * TAB_TR    = Dich Game (Viet Hoa Offline & AI Online)
     * TAB_TM    = Thuyet Minh (Giong doc AI & Che do Game san Tieng Viet)
     * TAB_CHEAT = Cheat cua game dang chay
     * TAB_FG    = Tao khung hinh (GTA VI mvfg) */
    int  tab;
    int  fg_cursor;
    int  fg_scroll;
    int  hub_cursor;
    int  tr_cursor;
    int  tr_scroll;
    int  tm_cursor;
    int  tm_scroll;
} s_menu;

enum { TAB_CHEAT = 0, TAB_FG = 1, TAB_HUB = 2, TAB_TM = 3, TAB_TR = 4 };

/* ------------------------------------------- Tab Dich Game (TAB_TR) ------- */
enum {
    TR_ROW_MODE = 0,
    TR_ROW_PROVIDER,
    TR_ROW_SUB_ON,
    TR_ROW_SUB_COVER,
    TR_ROW_SUB_SRC,
    TR_ROW_SUB_SIZE,
    TR_ROW_DEBUG,
    TR_ROW_EDIT_BOX,
    TR_ROW_SHOW_QR,
    TR_ROWS
};

/* ------------------------------------------- Tab Thuyet Minh (TAB_TM) ----- */
enum {
    TM_ROW_SERVICE = 0,
    TM_ROW_VI_GAME,
    TM_ROW_ENABLED,
    TM_ROW_TTS_ON,
    TM_ROW_SKIP_SPK,
    TM_ROW_SPEED,
    TM_ROW_DEBUG,
    TM_ROW_EDIT_BOX,
    TM_ROWS
};

static const char* const k_tr_providers[5] = {"auto", "gemini", "groq", "custom", "google_free"};
static const char* const k_tr_prov_vi[5] = {
    "Tự động (AI → Free)", "Gemini AI", "Groq AI", "API riêng", "Google Free"
};
static const char* const k_tr_prov_en[5] = {
    "Auto (AI -> Free)", "Gemini AI", "Groq AI", "Custom API", "Google Free"
};
static const int k_sub_sizes[6] = {24, 28, 32, 36, 40, 44};

static struct {
    bool svc_mode;
    bool svc_running;
    bool enabled;
    int  tr_mode;
    int  prov_idx;
    bool sub_enabled;
    bool sub_cover;
    bool sub_show_src;
    int  sub_size_idx;
    bool tts_enabled;
    bool debug_frames;
    bool skip_speaker;
    int  speed_idx;
} s_tm = {true, false, false, 2, 0, true, false, false, 2, true, false, true, 0};

static const float k_tm_speeds[5] = {1.00f, 1.25f, 1.50f, 1.75f, 2.00f};
static const char* k_tm_speed_lbl[5] = {"100%", "125%", "150%", "175%", "200%"};

static long tm_http_call(const char* method, const char* path, const char* body,
                         char* out, unsigned out_size) {
    long fd = __syscall(SYS_socket, AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct { long tv_sec; long tv_usec; } tv = {0, 120000};
    __syscall(SYS_setsockopt, fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    __syscall(SYS_setsockopt, fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct bsd_sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_len = sizeof(addr);
    addr.sin_family = AF_INET;
    addr.sin_port = (uint16_t)(((8390 & 0xFF) << 8) | ((8390 >> 8) & 0xFF));
    addr.sin_addr = 0x0100007F;
    if (__syscall(SYS_connect, fd, &addr, sizeof(addr)) < 0) {
        __syscall(SYS_close, fd);
        return -1;
    }
    char req[768];
    unsigned blen = body ? (unsigned)strlen(body) : 0;
    int n = snprintf(req, sizeof(req),
                     "%s %s HTTP/1.0\r\nContent-Type: application/json\r\nContent-Length: %u\r\n\r\n%s",
                     method, path, blen, body ? body : "");
    if (n <= 0 || __syscall(SYS_write, fd, req, (unsigned)n) != n) {
        __syscall(SYS_close, fd);
        return -1;
    }
    static char raw[8192];
    unsigned total = 0;
    while (total + 1 < sizeof(raw)) {
        long r = __syscall(SYS_read, fd, raw + total, sizeof(raw) - 1 - total);
        if (r <= 0) break;
        total += (unsigned)r;
    }
    raw[total] = '\0';
    __syscall(SYS_close, fd);
    const char* b = strstr(raw, "\r\n\r\n");
    if (!b) return -1;
    b += 4;
    if (out && out_size) {
        unsigned l = (unsigned)strlen(b);
        if (l + 1 > out_size) l = out_size - 1;
        memcpy(out, b, l);
        out[l] = '\0';
        return (long)l;
    }
    return 0;
}

static bool tm_tv_refresh() {
    auto prev = s_tm;
    char buf[512];
    if (psvh_cheat_call("TMSTAT\n", buf, sizeof(buf)) > 0) {
        s_tm.svc_mode = strstr(buf, "\"mode\":true") != nullptr;
        s_tm.svc_running = strstr(buf, "\"running\":true") != nullptr;
    }
    static char st[8192];
    if (tm_http_call("GET", "/api/tm/state", nullptr, st, sizeof(st)) > 0) {
        s_tm.svc_running = true;
        s_tm.enabled = strstr(st, "\"enabled\": true") != nullptr || strstr(st, "\"enabled\":true") != nullptr;
        s_tm.debug_frames = strstr(st, "\"debug_frames\": true") != nullptr || strstr(st, "\"debug_frames\":true") != nullptr;
        s_tm.skip_speaker = strstr(st, "\"skip_speaker\": true") != nullptr || strstr(st, "\"skip_speaker\":true") != nullptr;
        if (strstr(st, "\"sub_enabled\":false") || strstr(st, "\"sub_enabled\": false")) s_tm.sub_enabled = false;
        else if (strstr(st, "\"sub_enabled\":true") || strstr(st, "\"sub_enabled\": true")) s_tm.sub_enabled = true;
        if (strstr(st, "\"sub_cover\":true") || strstr(st, "\"sub_cover\": true")) s_tm.sub_cover = true;
        else if (strstr(st, "\"sub_cover\":false") || strstr(st, "\"sub_cover\": false")) s_tm.sub_cover = false;
        if (strstr(st, "\"sub_show_src\":true") || strstr(st, "\"sub_show_src\": true")) s_tm.sub_show_src = true;
        else if (strstr(st, "\"sub_show_src\":false") || strstr(st, "\"sub_show_src\": false")) s_tm.sub_show_src = false;
        if (strstr(st, "\"tts_enabled\":false") || strstr(st, "\"tts_enabled\": false")) s_tm.tts_enabled = false;
        else if (strstr(st, "\"tts_enabled\":true") || strstr(st, "\"tts_enabled\": true")) s_tm.tts_enabled = true;
        const char* md = strstr(st, "\"mode\":");
        if (md) {
            int mv = atoi(md + 7);
            if (mv >= 0 && mv <= 2) s_tm.tr_mode = mv;
        }
        const char* pv = strstr(st, "\"provider\":\"");
        if (pv) {
            pv += 12;
            for (int i = 0; i < 5; i++) {
                size_t pl = strlen(k_tr_providers[i]);
                if (strncmp(pv, k_tr_providers[i], pl) == 0 && pv[pl] == '"') {
                    s_tm.prov_idx = i;
                    break;
                }
            }
        }
        const char* ssz = strstr(st, "\"sub_size\":");
        if (ssz) {
            int sv = atoi(ssz + 11);
            int best = 2, bd = 999;
            for (int i = 0; i < 6; i++) {
                int d = sv - k_sub_sizes[i];
                if (d < 0) d = -d;
                if (d < bd) { bd = d; best = i; }
            }
            s_tm.sub_size_idx = best;
        }
        const char* sp = strstr(st, "\"speed\":");
        if (sp) {
            float v = (float)atof(sp + 8);
            int best = 0;
            float bd = 99.0f;
            for (int i = 0; i < 5; i++) {
                float d = v - k_tm_speeds[i];
                if (d < 0) d = -d;
                if (d < bd) { bd = d; best = i; }
            }
            s_tm.speed_idx = best;
        }
    }
    return memcmp(&prev, &s_tm, sizeof(s_tm)) != 0;
}

static void tm_tv_apply_cfg() {
    char body[480];
    snprintf(body, sizeof(body),
             "{\"enabled\":%s,\"tr_mode\":%d,\"tr_provider\":\"%s\","
             "\"sub_enabled\":%s,\"sub_cover\":%s,\"sub_show_src\":%s,\"sub_size\":%d,"
             "\"tts_enabled\":%s,\"debug_frames\":%s,\"skip_speaker\":%s,\"speed\":%.2f}",
             s_tm.enabled ? "true" : "false",
             s_tm.tr_mode,
             k_tr_providers[s_tm.prov_idx],
             s_tm.sub_enabled ? "true" : "false",
             s_tm.sub_cover ? "true" : "false",
             s_tm.sub_show_src ? "true" : "false",
             k_sub_sizes[s_tm.sub_size_idx],
             s_tm.tts_enabled ? "true" : "false",
             s_tm.debug_frames ? "true" : "false",
             s_tm.skip_speaker ? "true" : "false",
             k_tm_speeds[s_tm.speed_idx]);
    char tmp[128];
    tm_http_call("POST", "/api/tm/config", body, tmp, sizeof(tmp));
}

bool psvh_cheat_menu_pad_ok() { return s_menu.pad_ready; }

/* ------------------------------------------------- tab tao khung hinh ----- */

/* ps5-mvfg (github.com/Swordpdf/ps5-mvfg): tao khung hinh cho GTA VI. No la
 * payload rieng; moi tuy chon la cong tac /data/ps5-fg-<ten>, loader doc/ghi
 * ho (FGSTAT / FGSET, psvh_mvfg.c). Bang duoi la menu cua chinh mvfg
 * (native/m3b3/menu_draw.h), cung cong tac, ghi tieng Viet.
 *
 * Ma GTA VI: PPSA38500 (Ultimate, ban mvfg viet cho), PPSA01547 (ban thuong),
 * PPSA29660 (Nhat). ELF mvfg hien chi nhan PPSA38500 — hai ma kia van hien
 * tab nhung ghi ro la chua ho tro. */
static bool is_gta6(const char* id) {
    return !strcmp(id, "PPSA38500") || !strcmp(id, "PPSA01547") ||
           !strcmp(id, "PPSA29660");
}

enum FgKind {
    FG_RUN, FG_AUTOSTART, FG_GEN, FG_ENGINE, FG_RCAS, FG_PROFILE, FG_HUDBOX,
    FG_STALE, FG_CUT, FG_HUDEDGE, FG_LSFGHDR, FG_FLOW, FG_STATS, FG_COLOR,
    FG_FPS, FG_120HZ, FG_BLUR, FG_FPSCOUNTER, FG_GPUMEM, FG_SKIPINTRO,
    FG_CLOSEFIX, FG_ROWS
};

struct FgRow {
    const char* vi;
    const char* en;
    int nvals;
    const char* vvi[4];
    const char* ven[4];
    const char* hvi;
    const char* hen;
};

static const FgRow k_fg[FG_ROWS] = {
    {"Chạy mvfg", "Run mvfg", 0, {}, {},
     "×  chạy / dừng mvfg  ·  file auto-mvfg120.elf để trong thư mục backport GTA VI",
     "×  start / stop mvfg  ·  put auto-mvfg120.elf in the GTA VI backport folder"},
    {"Tự Chạy Cùng Overlay", "Start With The Overlay", 2,
     {"TẮT", "BẬT"}, {"OFF", "ON"},
     "Overlay nạp lên lúc bật máy là chạy luôn mvfg, khỏi gửi tay",
     "Starts mvfg whenever the overlay loads, no manual send"},
    {"Tạo Khung Hình", "Frame Generation", 3,
     {"TỰ ĐỘNG", "1×", "TẮT"}, {"AUTO", "1×", "OFF"},
     "Tự động: 2 khung tạo thêm ở 120 Hz, 1 ở 60 Hz  ·  Tắt: chỉ khung thật",
     "Auto: 2 generated frames at 120 Hz, 1 at 60 Hz  ·  Off: real frames only"},
    {"Bộ Tạo", "Generator", 3,
     {"VECTOR", "LSFG", "FSR3"}, {"MOTION", "LSFG", "FSR3"},
     "Vector: vector chuyển động của game  ·  LSFG: Lossless Scaling  ·  FSR3: AMD FSR 3.1, nhanh",
     "Motion: the game's motion vectors  ·  LSFG: Lossless Scaling  ·  FSR3: AMD FSR 3.1, fast"},
    {"Độ Nét RCAS", "RCAS Sharpness", 4,
     {"TẮT", "THẤP", "VỪA", "CAO"}, {"OFF", "LOW", "MED", "HIGH"},
     "Làm nét FidelityFX cho cả khung thật lẫn khung tạo thêm  ·  áp dụng ngay",
     "FidelityFX sharpening on real and generated frames  ·  at once"},
    {"Độ Phân Giải Render", "Render Profile", 4,
     {"CHẤT LƯỢNG", "CÂN BẰNG", "NHANH", "HIỆU NĂNG"}, {"QUALITY", "BALANCED", "FAST", "PERF"},
     "Game render 67% / 60% / 55% / 50% rồi đưa lên 4K  ·  áp dụng lần mở game sau",
     "Game renders at 67% / 60% / 55% / 50% of 4K  ·  next launch"},
    {"Ô HUD", "HUD Boxes", 2,
     {"LUÔN", "DÒ"}, {"ALWAYS", "DETECT"},
     "Luôn: lấy bản đồ nhỏ, ô HUD từ khung thật  ·  Dò: chỉ khi chúng đang hiện",
     "Always: minimap and HUD boxes from the real frame  ·  Detect: only when seen"},
    {"Menu & Tạm Dừng", "Menus & Pauses", 2,
     {"THẬT", "TRỘN"}, {"REAL", "BLEND"},
     "Thật: menu và lúc tạm dừng lặp lại khung thật  ·  Trộn: vẫn tạo khung",
     "Real: menus and pauses repeat the real frame  ·  Blend: generate anyway"},
    {"Chuyển Cảnh", "Camera Cuts", 2,
     {"THẬT", "TRỘN"}, {"REAL", "BLEND"},
     "Thật: lúc chuyển cảnh hiện khung thật, không trộn hai cảnh khác nhau",
     "Real: show the real frame on a cut instead of blending two shots"},
    {"Viền HUD", "HUD Edges", 2,
     {"SẮC NÉT", "TRỘN"}, {"SHARP", "BLEND"},
     "Sắc nét: giữ ô HUD từ khung thật  ·  Trộn: tạo cùng phần còn lại",
     "Sharp: HUD rectangles from the real frame  ·  Blend: generate them too"},
    {"LSFG Khi HDR", "LSFG In HDR", 2,
     {"TẮT", "BẬT"}, {"OFF", "ON"},
     "Cho LSFG chạy khi xuất HDR  ·  thử nghiệm, mới thử trên PS5 thường",
     "Lets LSFG run with HDR output  ·  experimental, base PS5 only"},
    {"Độ Phân Giải Luồng LSFG", "LSFG Flow Scale", 4,
     {"TỰ ĐỘNG", "50%", "75%", "100%"}, {"AUTO", "50%", "75%", "100%"},
     "Độ phân giải optical flow của LSFG: thấp hơn thì nhanh hơn  ·  áp dụng lần mở game sau",
     "LSFG optical-flow resolution: lower is faster  ·  next launch"},
    {"Bảng Thông Số", "Stats Overlay", 2,
     {"TẮT", "BẬT"}, {"OFF", "ON"},
     "Góc trên trái: FPS thật / tổng, nhiệt CPU / GPU, quạt  ·  áp dụng ngay",
     "Top left: real / total fps, CPU / GPU temperature, fan  ·  at once"},
    {"Màu Sắc & Tương Phản", "Color & Contrast", 4,
     {"GỐC", "NHẸ", "RỰC", "ĐIỆN ẢNH"}, {"OFF", "SUBTLE", "VIVID", "CINEMA"},
     "Tăng độ rực và tương phản mà không làm cháy vùng sáng  ·  áp dụng ngay",
     "Vibrance and highlight-safe contrast  ·  at once"},
    {"Khung Hình/Giây", "Frame Rate", 4,
     {"TẮT", "MỞ KHOÁ", "KHOÁ 40", "TỐI ĐA"}, {"OFF", "UNLOCKED", "40 LOCK", "FULL"},
     "Mở khoá: bỏ giới hạn 30  ·  Khoá 40 cần màn 120 Hz  ·  áp dụng lần mở game sau",
     "Unlocked lifts the 30 cap  ·  40 lock needs 120 Hz  ·  next launch"},
    {"Xuất 120 Hz", "120 Hz Output", 2,
     {"TỰ ĐỘNG", "ÉP 120"}, {"AUTO", "FORCED"},
     "Ép 120: yêu cầu xuất 120 Hz ngay và mỗi lần mở game (cần màn 120 Hz)",
     "Forced asks for 120 Hz output now and every launch (120 Hz screen)"},
    {"Làm Mờ Chuyển Động", "Motion Blur", 2,
     {"BẬT", "TẮT"}, {"ON", "OFF"},
     "Tắt: khung tạo thêm không bị nhoè  ·  áp dụng lần mở game sau",
     "Off: no blur smearing generated frames  ·  next launch"},
    {"Bộ Đếm FPS Của Game", "Game FPS Counter", 2,
     {"TẮT", "BẬT"}, {"OFF", "ON"},
     "Bộ đếm FPS / CPU / GPU sẵn có trong game  ·  áp dụng lần mở game sau",
     "The game's own FPS / CPU / GPU counter  ·  next launch"},
    {"Bộ Nhớ GPU", "GPU Memory", 2,
     {"GỐC", "-1 GIB"}, {"STOCK", "-1 GIB"},
     "PS5 thường tự áp dụng (bớt 1 GiB cho game)  ·  không dùng trên PS5 Pro",
     "Base PS5 applies it by itself (1 GiB less for the game)  ·  not on Pro"},
    {"Bỏ Logo Mở Đầu", "Skip Intro Logos", 2,
     {"TẮT", "BẬT"}, {"OFF", "ON"},
     "Bỏ đoạn logo lúc mở game  ·  áp dụng lần mở game sau",
     "Skips the logo movie at startup  ·  next launch"},
    {"Sửa Lỗi Thoát Game", "Close Game Fix", 2,
     {"TẮT", "BẬT"}, {"OFF", "ON"},
     "Không treo / lỗi CE-108255-1 khi thoát game sau khi tải save  ·  lần mở sau",
     "No hang / CE-108255-1 when closing after loading a save  ·  next launch"},
};

static const char* const k_fg_flags[] = {
    "gens0", "gens1", "lsfg", "mvfg", "hudalways", "huddetect", "nostale",
    "nocut", "nohudmask", "lsfg-hdr", "flow50", "flow75", "flow100", "stats",
    "patch-fps-unlock", "patch-fps-40", "patch-fps-full", "patch-120hz",
    "patch-noblur", "patch-fpscounter", "patch-gpumem", "patch-skipintro",
    "patch-closefix",
    /* mvfg V0.6 (ban FSR3) */
    "fsr3", "rcas-low", "rcas-med", "rcas-high", "color-subtle", "color-vivid", "color-cinema", "profile-balanced", "profile-fast", "profile-perf",
};
#define K_FG_FLAGS (int)(sizeof(k_fg_flags) / sizeof(k_fg_flags[0]))

static struct {
    bool loaded;    /* FGSTAT tra loi duoc */
    bool running;   /* launcher mvfg dang chay */
    bool elf;       /* co file ELF tren may */
    bool autostart;
    bool flag[K_FG_FLAGS];
} s_fg;

static bool fgf(const char* name) {
    for (int i = 0; i < K_FG_FLAGS; i++)
        if (!strcmp(k_fg_flags[i], name)) return s_fg.flag[i];
    return false;
}

static void fg_refresh() {
    static char buf[2048];
    buf[0] = '\0';
    if (psvh_cheat_call("FGSTAT\n", buf, sizeof(buf)) <= 0 || buf[0] != 'S') {
        s_fg.loaded = false;
        return;
    }
    s_fg.loaded = true;
    s_fg.running = buf[2] == '1';
    s_fg.elf = buf[4] == '1';
    s_fg.autostart = buf[6] == '1';
    for (int i = 0; i < K_FG_FLAGS; i++) {
        char key[40];
        snprintf(key, sizeof(key), "\nF|%s|", k_fg_flags[i]);
        const char* p = strstr(buf, key);
        s_fg.flag[i] = p && p[strlen(key)] == '1';
    }
}

/* Gia tri hien tai cua mot dong — cung cach doc cong tac nhu menu.inc cua
 * mvfg. "O HUD": ban mvfg cua nguoi dung dung huddetect (bat = DO), ban moi
 * dung hudalways (bat = LUON); ghi ca hai cho khop moi ban. */
static int fg_value(int row) {
    switch (row) {
    case FG_AUTOSTART:  return s_fg.autostart ? 1 : 0;
    case FG_GEN:        return fgf("gens0") ? 2 : fgf("gens1") ? 1 : 0;
    case FG_ENGINE:     return fgf("fsr3") ? 2 : fgf("lsfg") ? 1 : 0;
    case FG_RCAS:       return fgf("rcas-high") ? 3 : fgf("rcas-med") ? 2 : fgf("rcas-low") ? 1 : 0;
    case FG_PROFILE:    return fgf("profile-perf") ? 3 : fgf("profile-fast") ? 2
                             : fgf("profile-balanced") ? 1 : 0;
    case FG_COLOR:      return fgf("color-cinema") ? 3 : fgf("color-vivid") ? 2
                             : fgf("color-subtle") ? 1 : 0;
    case FG_HUDBOX:     return (fgf("huddetect") && !fgf("hudalways")) ? 1 : 0;
    case FG_STALE:      return fgf("nostale") ? 1 : 0;
    case FG_CUT:        return fgf("nocut") ? 1 : 0;
    case FG_HUDEDGE:    return fgf("nohudmask") ? 1 : 0;
    case FG_LSFGHDR:    return fgf("lsfg-hdr") ? 1 : 0;
    case FG_FLOW:       return fgf("flow100") ? 3 : fgf("flow75") ? 2 : fgf("flow50") ? 1 : 0;
    case FG_STATS:      return fgf("stats") ? 1 : 0;
    case FG_FPS:        return fgf("patch-fps-unlock") ? 1 : fgf("patch-fps-40") ? 2
                             : fgf("patch-fps-full") ? 3 : 0;
    case FG_120HZ:      return fgf("patch-120hz") ? 1 : 0;
    case FG_BLUR:       return fgf("patch-noblur") ? 1 : 0;
    case FG_FPSCOUNTER: return fgf("patch-fpscounter") ? 1 : 0;
    case FG_GPUMEM:     return fgf("patch-gpumem") ? 1 : 0;
    case FG_SKIPINTRO:  return fgf("patch-skipintro") ? 1 : 0;
    case FG_CLOSEFIX:   return fgf("patch-closefix") ? 1 : 0;
    }
    return 0;
}

static bool fg_set(const char* name, bool on) {
    char cmd[64], reply[128];
    snprintf(cmd, sizeof(cmd), "FGSET %s %d\n", name, on ? 1 : 0);
    return psvh_cheat_call(cmd, reply, sizeof(reply)) > 0 && !strncmp(reply, "OK", 2);
}

/* Ghi gia tri moi cua mot dong — cung cong tac nhu flag_set cua mvfg. */
static bool fg_apply(int row, int v) {
    bool ok = true;
    switch (row) {
    case FG_AUTOSTART: ok = fg_set("psvh-autostart", v == 1); break;
    case FG_GEN:
        ok = fg_set("gens0", v == 2) && fg_set("gens1", v == 1); break;
    case FG_ENGINE:
        ok = fg_set("fsr3", v == 2) && fg_set("lsfg", v == 1) &&
             fg_set("mvfg", v == 0);
        break;
    case FG_RCAS:
        ok = fg_set("rcas-low", v == 1) && fg_set("rcas-med", v == 2) &&
             fg_set("rcas-high", v == 3);
        break;
    case FG_PROFILE:
        ok = fg_set("profile-balanced", v == 1) && fg_set("profile-fast", v == 2) &&
             fg_set("profile-perf", v == 3);
        break;
    case FG_COLOR:
        ok = fg_set("color-subtle", v == 1) && fg_set("color-vivid", v == 2) &&
             fg_set("color-cinema", v == 3);
        break;
    case FG_HUDBOX:
        ok = fg_set("hudalways", v == 0) && fg_set("huddetect", v == 1); break;
    case FG_STALE:   ok = fg_set("nostale", v == 1); break;
    case FG_CUT:     ok = fg_set("nocut", v == 1); break;
    case FG_HUDEDGE: ok = fg_set("nohudmask", v == 1); break;
    case FG_LSFGHDR: ok = fg_set("lsfg-hdr", v == 1); break;
    case FG_FLOW:
        ok = fg_set("flow50", v == 1) && fg_set("flow75", v == 2) &&
             fg_set("flow100", v == 3);
        break;
    case FG_STATS: ok = fg_set("stats", v == 1); break;
    case FG_FPS:
        ok = fg_set("patch-fps-unlock", v == 1) && fg_set("patch-fps-40", v == 2) &&
             fg_set("patch-fps-full", v == 3);
        break;
    case FG_120HZ:      ok = fg_set("patch-120hz", v == 1); break;
    case FG_BLUR:       ok = fg_set("patch-noblur", v == 1); break;
    case FG_FPSCOUNTER: ok = fg_set("patch-fpscounter", v == 1); break;
    case FG_GPUMEM:     ok = fg_set("patch-gpumem", v == 1); break;
    case FG_SKIPINTRO:  ok = fg_set("patch-skipintro", v == 1); break;
    case FG_CLOSEFIX:   ok = fg_set("patch-closefix", v == 1); break;
    }
    return ok;
}

/* ------------------------------------------------------------- widget ------ */

/* Moi DONG chu la mot Panel rieng dat tuyet doi bang X/Y, ben trong chua mot
 * Label. Day la khuon ma HUD dung va chay dung.
 *
 * Lan dau tao nhet het Label vao chung mot Panel roi xep bang MarginTop —
 * ket qua tren TV la moi dong de chong len nhau o cung mot cho. MarginTop
 * trong PUI khong phai toa do tuyet doi; chi X/Y cua Panel moi la. */

#define IDX_TITLE     0
#define IDX_SUB       1
#define IDX_STATUS    2
#define IDX_HINT1     3  /* viec lam duoc  */
#define IDX_HINT2     4  /* cach di chuyen */
#define IDX_TELEM     5  /* CPU/GPU/Fan/IP badge o goc phai header */
#define IDX_TABBAR    6  /* Thanh tab truc quan L2 [Tong quan | Dich Game | Thuyet Minh | Cheat] R2 */
#define IDX_NAME0     7
#define IDX_STATE0    (IDX_NAME0 + PSVH_MENU_ROWS)
#define PSVH_MENU_LINES (IDX_STATE0 + PSVH_MENU_ROWS)

struct MenuUi {
    MonoObject* menu_root;                 /* Container goc 1920x1080 (an/hien 0.02ms bang X=-4000) */
    MonoObject* backdrop;                  /* Lam mo man hinh phia sau */
    MonoObject* card_border;               /* Vien anh sang phia ngoai card */
    MonoObject* card;                      /* Than menu Obsidian Dark */
    MonoObject* header;                    /* Dai dau trang cao cap */
    MonoObject* rule;                      /* Vach vang Gold PSVIETHOA duoi header */
    MonoObject* tabstrip;                  /* Dai nen cho thanh Tab L2/R2 */
    MonoObject* hintbar;                   /* Dai nen cua thanh phim tat */
    MonoObject* selrow;                    /* Khoi sang cua dong dang chon */
    MonoObject* selbar;                    /* Vach vang Gold ben trai dong dang chon */
    MonoObject* cells[PSVH_MENU_LINES];
    MonoObject* labels[PSVH_MENU_LINES];
    bool built;
};

static_assert(sizeof(MenuUi) <= sizeof(PsvhCheatMenuRoots),
              "PsvhCheatMenuRoots qua nho cho MenuUi");
static MenuUi* s_ui_p = nullptr;
#define s_ui (*s_ui_p)

void psvh_cheat_menu_bind_roots(PsvhCheatMenuRoots* roots) {
    if (!roots) return;
    memset(roots, 0, sizeof(*roots));
    s_ui_p = reinterpret_cast<MenuUi*>(roots);
}

/* Bang mau unslop Dark Graphite + Cinema Amber — quiet chrome, hairline border,
 * high readability over HDR gameplay without neon glow. */
struct Rgb { float r, g, b; };
static const Rgb C_CARD     = {0.078f, 0.078f, 0.082f}; /* #141415 Graphite page/card */
static const Rgb C_BORDER   = {0.929f, 0.929f, 0.929f}; /* #EDEDED hairline at low alpha */
static const Rgb C_HEADER   = {0.059f, 0.059f, 0.063f}; /* #0F0F10 Deepest surface */
static const Rgb C_TABSTRIP = {0.071f, 0.071f, 0.075f}; /* #121213 Quiet tab strip */
static const Rgb C_ACCENT   = {0.898f, 0.722f, 0.294f}; /* #E5B84B Cinema Amber */
static const Rgb C_SEL      = {0.137f, 0.137f, 0.145f}; /* #232325 Graphite raised */
static const Rgb C_TEXT     = {0.929f, 0.929f, 0.929f}; /* #EDEDED Primary text */
static const Rgb C_MUTED    = {0.522f, 0.522f, 0.545f}; /* #85858B Muted text */
static const Rgb C_ON       = {0.298f, 0.765f, 0.541f}; /* #4CC38A Toned positive */
static const Rgb C_MASTER   = {0.898f, 0.722f, 0.294f}; /* #E5B84B Amber badge */

static const float ROW_H      = 44.0f;
static const float MENU_W     = 1280.0f;
static const float PAD        = 36.0f;
static const float HEADER_H   = 96.0f;
static const float RULE_H     = 1.0f;
static const float TABBAR_H   = 40.0f;
static const float STATUS_H   = 36.0f;
static const float HINT_H     = 32.0f;
static const float FOOTER_H   = HINT_H * 2.0f + 16.0f;
static const float GAP        = 12.0f;
static const float STATE_W    = 264.0f;

static float menu_height(int rows) {
    return HEADER_H + RULE_H + TABBAR_H + GAP + (float)rows * ROW_H + GAP + STATUS_H +
           FOOTER_H + 16.0f;
}

static const float MENU_H = menu_height(PSVH_MENU_ROWS);
static const float MENU_X = (1920.0f - MENU_W) / 2.0f;
static const float MENU_Y = (1080.0f - MENU_H) / 2.0f;

/* Y cua dong thu i trong danh sach. */
static float row_y(int i) {
    return MENU_Y + HEADER_H + RULE_H + TABBAR_H + GAP + (float)i * ROW_H;
}

/* Tao mot KHUNG dat tuyet doi tai (x, y) — giong create_hud_cell cua HUD. */
static MonoObject* make_cell(MonoDomain* domain, MonoClass* panel_class,
                             MonoObject* root, const char* name, float x,
                             float y, float w, float h) {
    MonoObject* cell = mono_object_new(domain, panel_class);
    if (!cell) return nullptr;
    mono_runtime_object_init(cell);

    Set_Property(panel_class, cell, "Name", mono_string_new(domain, name));
    Set_Property(panel_class, cell, "X", x);
    Set_Property(panel_class, cell, "Y", y);
    Set_Property(panel_class, cell, "Width", w < 200.0f ? 200.0f : w);
    Set_Property(panel_class, cell, "Height", h);
    Set_Property(panel_class, cell, "BackgroundVisibility", false);

    Widget_Append_Child(root, cell);
    return cell;
}

static MonoObject* make_label(MonoDomain* domain, MonoClass* label_class,
                              MonoObject* parent, const char* name, float x,
                              float y, float w, float h, int font_size,
                              float r, float g, float b) {
    MonoObject* label = mono_object_new(domain, label_class);
    if (!label) return nullptr;
    mono_runtime_object_init(label);

    Set_Property(label_class, label, "Name", mono_string_new(domain, name));
    Set_Property(label_class, label, "PositionType", 1);
    Set_Property(label_class, label, "MarginLeft", x);
    Set_Property(label_class, label, "MarginTop", y);
    Set_Property(label_class, label, "Width", w < 200.0f ? 200.0f : w);
    Set_Property(label_class, label, "Height", h);
    Set_Property(label_class, label, "Text", mono_string_new(domain, ""));

    MonoObject* font = CreateUIFont(font_size, 0, 0);
    if (font) Set_Property_Invoke(label_class, label, "Font", font);

    Set_Property(label_class, label, "HorizontalAlignment", 0);
    Set_Property(label_class, label, "VerticalAlignment", 0);
    Set_Property(label_class, label, "FitWidthToText", false);
    Set_Property(label_class, label, "FitHeightToText", true);
    Set_Property(label_class, label, "NumberOfLines", 1);
    Set_Property(label_class, label, "EnableThemedTextShadow", true);

    MonoObject* color = CreateUIColor(r, g, b, 1.0f);
    if (color) Set_Property_Invoke(label_class, label, "TextColor", color);

    Widget_Append_Child(parent, label);
    return label;
}

/* Nho mau dang dat cua tung nhan, de khong tao UIColor moi khi mau khong
 * doi. UIColor la doi tuong Mono; tao thua la nem rac cho bo don rac trong
 * SceShellUI — dung thu da tung lam no sap. */
static int s_name_tone[PSVH_MENU_ROWS];
static int s_state_tone[PSVH_MENU_ROWS];
static int s_sel_tone = -1;

static void set_text(MonoClass* label_class, MonoObject* label,
                     MonoDomain* domain, const char* text) {
    if (!label) return;
    Set_Property(label_class, label, "Text", mono_string_new(domain, text));
}

/* Doi mau chu cua mot dong. Tao UIColor moi moi lan: da tung thu giu lai va
 * dung lai bon doi tuong mau, ket qua la chu bien mat sau vai phut vi khong
 * co cach ghim chung lai truoc GC cua Mono. */
static void set_color(MonoClass* label_class, MonoObject* label, float r,
                      float g, float b) {
    if (!label) return;
    MonoObject* color = CreateUIColor(r, g, b, 1.0f);
    if (color) Set_Property_Invoke(label_class, label, "TextColor", color);
}

/* Mot tam mau dac. Day la vien gach duy nhat ma PUI cho — ca giao dien duoc
 * dung tu no: nen, dai dau trang, vach mau, khoi sang dong dang chon. */
static MonoObject* make_rect(MonoDomain* domain, MonoClass* panel_class,
                             MonoObject* root, const char* name, float x,
                             float y, float w, float h, Rgb c, float alpha) {
    MonoObject* p = mono_object_new(domain, panel_class);
    if (!p) return nullptr;
    mono_runtime_object_init(p);

    Set_Property(panel_class, p, "Name", mono_string_new(domain, name));
    Set_Property(panel_class, p, "X", x);
    Set_Property(panel_class, p, "Y", y);
    Set_Property(panel_class, p, "Width", w);
    Set_Property(panel_class, p, "Height", h);
    Set_Property(panel_class, p, "BackgroundVisibility", true);

    MonoObject* col = CreateUIColor(c.r, c.g, c.b, alpha);
    if (col) Set_Property_Invoke(panel_class, p, "BackgroundColor", col);

    Widget_Append_Child(root, p);
    return p;
}

static void build_ui(MonoDomain* domain, MonoClass* panel_class,
                     MonoClass* label_class, MonoObject* root) {
    memset(&s_ui, 0, sizeof(s_ui));

    /* Build detached container (parent = nullptr) first so SceShellUI's 60Hz render
     * thread NEVER touches a partially constructed Children list, then attach ONCE! */
    MonoObject* mroot = mono_object_new(domain, panel_class);
    if (!mroot) return;
    s_ui.menu_root = mroot;
    mono_runtime_object_init(mroot);
    Set_Property(panel_class, mroot, "Name", mono_string_new(domain, "psvhMenuRoot"));
    Set_Property(panel_class, mroot, "X", 0.0f);
    Set_Property(panel_class, mroot, "Y", 0.0f);
    Set_Property(panel_class, mroot, "Width", 1920.0f);
    Set_Property(panel_class, mroot, "Height", 1080.0f);
    Set_Property(panel_class, mroot, "BackgroundVisibility", false);

    s_ui.backdrop = make_rect(domain, panel_class, mroot, "psvhCheatDim", 0.0f,
                              0.0f, 1920.0f, 1080.0f, {0.0f, 0.0f, 0.0f}, 0.56f);

    s_ui.card_border = make_rect(domain, panel_class, mroot, "psvhCheatBrd", MENU_X - 1.0f,
                                 MENU_Y - 1.0f, MENU_W + 2.0f, MENU_H + 2.0f, C_BORDER, 0.14f);
    s_ui.card = make_rect(domain, panel_class, mroot, "psvhCheatCard", MENU_X,
                          MENU_Y, MENU_W, MENU_H, C_CARD, 0.98f);
    s_ui.header = make_rect(domain, panel_class, mroot, "psvhCheatHead", MENU_X,
                            MENU_Y, MENU_W, HEADER_H, C_HEADER, 1.0f);
    s_ui.rule = make_rect(domain, panel_class, mroot, "psvhCheatRule", MENU_X,
                          MENU_Y + HEADER_H, MENU_W, RULE_H, C_BORDER, 0.12f);
    s_ui.tabstrip = make_rect(domain, panel_class, mroot, "psvhCheatTabs", MENU_X,
                              MENU_Y + HEADER_H + RULE_H, MENU_W, TABBAR_H, C_TABSTRIP, 1.0f);

    s_ui.selrow = make_rect(domain, panel_class, mroot, "psvhCheatSel", MENU_X + 12.0f,
                            row_y(0), MENU_W - 24.0f, ROW_H - 4.0f, C_SEL, 0.0f);
    s_ui.selbar = make_rect(domain, panel_class, mroot, "psvhCheatSelBar",
                            MENU_X + 12.0f, row_y(0), 4.0f, ROW_H - 4.0f, C_ACCENT, 0.0f);

    s_ui.hintbar = make_rect(domain, panel_class, mroot, "psvhCheatHintBar",
                             MENU_X, MENU_Y + MENU_H - FOOTER_H, MENU_W,
                             FOOTER_H, C_HEADER, 1.0f);

    const float text_x = MENU_X + PAD;
    const float text_w = MENU_W - PAD * 2.0f;
    const float state_x = MENU_X + MENU_W - PAD - STATE_W;

    struct Spec { float x, y, w, h; int size; Rgb c; int halign; bool bold; const char* name; };
    Spec spec[PSVH_MENU_LINES];

    spec[IDX_TITLE] = {text_x, MENU_Y + 16.0f, text_w - 372.0f, 36.0f, 29, C_TEXT, 0, true, "psvhCheatTitle"};
    spec[IDX_TELEM] = {MENU_X + MENU_W - PAD - 360.0f, MENU_Y + 20.0f, 360.0f, 28.0f, 19, C_MUTED, 2, false, "psvhCheatTelem"};
    spec[IDX_SUB]   = {text_x, MENU_Y + 56.0f, text_w, 28.0f, 20, C_MUTED, 0, false, "psvhCheatSub"};
    spec[IDX_TABBAR]= {text_x, MENU_Y + HEADER_H + RULE_H + 6.0f, text_w, 28.0f, 20, C_TEXT, 1, false, "psvhCheatTabLbl"};

    float below = MENU_Y + HEADER_H + RULE_H + TABBAR_H + GAP +
                  (float)PSVH_MENU_ROWS * ROW_H + GAP;
    spec[IDX_STATUS] = {text_x, below, text_w, STATUS_H, 21, C_ACCENT, 0, false, "psvhCheatStatus"};
    spec[IDX_HINT1]  = {text_x, below + STATUS_H + 8.0f, text_w, HINT_H, 21, C_TEXT, 0, false, "psvhCheatHint1"};
    spec[IDX_HINT2]  = {text_x, below + STATUS_H + 8.0f + HINT_H, text_w, HINT_H, 20, C_MUTED, 0, false, "psvhCheatHint2"};

    for (int i = 0; i < PSVH_MENU_ROWS; i++) {
        float y = row_y(i) + 8.0f;
        spec[IDX_NAME0 + i] = {text_x + 12.0f, y, text_w - STATE_W - 24.0f,
                               30.0f, 25, C_TEXT, 0, false, "psvhCheatName"};
        spec[IDX_STATE0 + i] = {state_x, y, STATE_W, 30.0f, 23, C_MUTED, 2, true,
                                "psvhCheatState"};
    }

    for (int i = 0; i < PSVH_MENU_LINES; i++) {
        s_ui.cells[i] = make_cell(domain, panel_class, mroot, spec[i].name,
                                  spec[i].x, spec[i].y, spec[i].w, spec[i].h);
        if (!s_ui.cells[i]) continue;
        s_ui.labels[i] = make_label(domain, label_class, s_ui.cells[i],
                                    spec[i].name, 0.0f, 0.0f, spec[i].w,
                                    spec[i].h, spec[i].size, spec[i].c.r,
                                    spec[i].c.g, spec[i].c.b);
        if (s_ui.labels[i]) {
            if (spec[i].halign != 0)
                Set_Property(label_class, s_ui.labels[i], "HorizontalAlignment", spec[i].halign);
            if (spec[i].bold) {
                MonoObject* bf = CreateUIFont(spec[i].size, 0, 2);
                if (bf) Set_Property_Invoke(label_class, s_ui.labels[i], "Font", bf);
            }
        }
    }

    /* Single atomic attach to live Game RootWidget! */
    Widget_Append_Child(root, mroot);

    for (int i = 0; i < PSVH_MENU_ROWS; i++) {
        s_name_tone[i] = -1;
        s_state_tone[i] = -1;
    }
    s_sel_tone = -1;

    s_ui.built = true;
    LOG_INFO("psvh_cheat_menu: built persistent Cinema Obsidian menu (%d lines)", PSVH_MENU_LINES);
}

static void hide_menu_fast(MonoClass* panel_class) {
    if (s_ui_p && s_ui.built && s_ui.menu_root) {
        Set_Property(panel_class, s_ui.menu_root, "X", -4000.0f);
    }
    s_menu.visible = false;
}

void psvh_cheat_menu_destroy(MonoObject* root_widget, MonoClass* widget_class) {
    (void)root_widget;
    if (!s_ui_p || !s_ui.built) return;

    MonoMethod* remove_from_parent =
        widget_class ? mono_class_get_method_from_name(widget_class, "RemoveFromParent", 0)
                     : nullptr;
    if (remove_from_parent && s_ui.menu_root) {
        MonoObject* exc = nullptr;
        mono_runtime_invoke(remove_from_parent, s_ui.menu_root, nullptr, &exc);
    }

    memset(&s_ui, 0, sizeof(s_ui));
    s_menu.visible = false;
}

/* --------------------------------------------------------- doc danh sach --- */

/* Doc dang pipe tu dich vu. Mot dong mot ban ghi; xem build_list_text(). */
static void parse_list(const char* text) {
    s_menu.count = 0;

    const char* p = text;
    while (*p) {
        const char* eol = strchr(p, '\n');
        unsigned len = eol ? (unsigned)(eol - p) : (unsigned)strlen(p);

        if (len > 2 && p[1] == '|') {
            char line[320];
            unsigned n = len < sizeof(line) - 1 ? len : sizeof(line) - 1;
            memcpy(line, p, n);
            line[n] = '\0';

            /* Tach theo '|' tai cho. */
            char* f[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
            int nf = 0;
            char* cur = line;
            f[nf++] = cur;
            for (char* q = line; *q && nf < 6; q++) {
                if (*q != '|') continue;
                *q = '\0';
                f[nf++] = q + 1;
            }

            if (line[0] == 'G' && nf >= 6) {
                snprintf(s_menu.game, sizeof(s_menu.game), "%s", f[1]);
                snprintf(s_menu.title_id, sizeof(s_menu.title_id), "%s", f[2]);
                snprintf(s_menu.version, sizeof(s_menu.version), "%s", f[3]);
                s_menu.mismatch = (f[4][0] == '1');
                snprintf(s_menu.note, sizeof(s_menu.note), "%s", f[5]);
            } else if (line[0] == 'C' && nf >= 5 &&
                       s_menu.count < PSVH_MENU_MAX_ITEMS) {
                MenuItem* it = &s_menu.items[s_menu.count++];
                snprintf(it->name, sizeof(it->name), "%s", f[4]);
                it->on = (f[2][0] == '1');
                it->master = (f[3][0] == '1');
            }
        }

        if (!eol) break;
        p = eol + 1;
    }

    if (s_menu.cursor >= s_menu.count) s_menu.cursor = s_menu.count - 1;
    if (s_menu.cursor < 0) s_menu.cursor = 0;
    if (!is_gta6(s_menu.title_id) && s_menu.tab == TAB_FG) s_menu.tab = TAB_CHEAT;
}

static void refresh_list() {
    /* 128 cheat x ~110 byte, cong dong G. */
    static char buf[20 * 1024];
    buf[0] = '\0';

    if (psvh_cheat_call("LIST\n", buf, sizeof(buf)) <= 0) {
        s_menu.count = 0;
        snprintf(s_menu.note, sizeof(s_menu.note),
                 PSVH_T("Không gọi được dịch vụ cheat (cổng %d). Nạp lại file ELF.",
                        "Cannot reach the cheat service (port %d). Run the ELF again."),
                 PSVH_CHEAT_MENU_PORT);
        s_menu.game[0] = '\0';
        return;
    }
    parse_list(buf);
}

/* ------------------------------------------------------------- ve lai ------ */

/* ---- chu tu cuon cho dong qua dai -------------------------------------
 * PUI khong do duoc be rong chu, nen uoc theo so ky tu (UTF-8): cot ten
 * ~930 px chu 27 -> 56 ky tu; dong trang thai ~1160 px chu 23 -> 88 ky tu.
 * Dong DANG CHON va dong trang thai qua dai thi cuon 1 ky tu moi ~200 ms
 * (dung yen 1,5 s luc dau); dong khac qua dai thi cat va them "...".
 * Moi buoc cuon chi set_text MOT nhan, khong redraw ca menu — redraw day
 * nhieu doi tuong Mono tung lam SceShellUI sap (CE-108). */
#define MQ_NAME_MAX   56
#define MQ_STATUS_MAX 88
#define MQ_GAP        "        "

static struct {
    char name[400];
    int  name_row;
    char status[400];
    int  off;
    int  wait;
} s_mq = {{0}, -1, {0}, 0, 0};

static int u8_len(const char* s) {
    int n = 0;
    for (; *s; s++)
        if (((unsigned char)*s & 0xC0) != 0x80) n++;
    return n;
}

static const char* u8_skip(const char* s, int n) {
    while (*s && n > 0) {
        s++;
        while (*s && ((unsigned char)*s & 0xC0) == 0x80) s++;
        n--;
    }
    return s;
}

static void u8_take(const char* s, int n, char* out, size_t cap) {
    size_t len = (size_t)(u8_skip(s, n) - s);
    if (len >= cap) len = cap - 1;
    memcpy(out, s, len);
    out[len] = '\0';
}

/* Cua so `max` ky tu cua `text` da cuon toi `off` (vong lai sau MQ_GAP). */
static void mq_window(const char* text, int max, int off, char* out, size_t cap) {
    int n = u8_len(text);
    if (n <= max) {
        snprintf(out, cap, "%s", text);
        return;
    }
    static char loop[900];
    snprintf(loop, sizeof(loop), "%s" MQ_GAP "%s", text, text);
    off %= n + (int)(sizeof(MQ_GAP) - 1);
    u8_take(u8_skip(loop, off), max, out, cap);
}

static void mq_cut(const char* text, int max, char* out, size_t cap) {
    if (u8_len(text) <= max) {
        snprintf(out, cap, "%s", text);
        return;
    }
    char tmp[400];
    u8_take(text, max - 3, tmp, sizeof(tmp));
    snprintf(out, cap, "%s...", tmp);
}

static void put_name(MonoClass* lc, MonoDomain* d, int r, const char* text,
                     bool sel) {
    char out[400];
    if (sel && u8_len(text) > MQ_NAME_MAX) {
        if (s_mq.name_row != r || strcmp(s_mq.name, text)) {
            snprintf(s_mq.name, sizeof(s_mq.name), "%s", text);
            s_mq.name_row = r;
            s_mq.off = 0;
            s_mq.wait = 30;
        }
        mq_window(text, MQ_NAME_MAX, s_mq.off, out, sizeof(out));
    } else {
        if (sel) {
            s_mq.name[0] = '\0';
            s_mq.name_row = -1;
        }
        mq_cut(text, MQ_NAME_MAX, out, sizeof(out));
    }
    set_text(lc, s_ui.labels[IDX_NAME0 + r], d, out);
}

static void put_status(MonoClass* lc, MonoDomain* d, const char* text) {
    char out[400];
    if (u8_len(text) > MQ_STATUS_MAX) {
        if (strcmp(s_mq.status, text)) {
            snprintf(s_mq.status, sizeof(s_mq.status), "%s", text);
            s_mq.off = 0;
            s_mq.wait = 30;
        }
        mq_window(text, MQ_STATUS_MAX, s_mq.off, out, sizeof(out));
    } else {
        s_mq.status[0] = '\0';
        snprintf(out, sizeof(out), "%s", text);
    }
    set_text(lc, s_ui.labels[IDX_STATUS], d, out);
}

/* Moi nhip khi menu dang mo: buoc cuon ke tiep, chi doi nhan dang cuon. */
static void mq_tick(MonoClass* lc, MonoDomain* d) {
    if (!s_mq.name[0] && !s_mq.status[0]) return;
    if (--s_mq.wait > 0) return;
    s_mq.wait = 4;
    s_mq.off++;
    char out[400];
    if (s_mq.name[0] && s_mq.name_row >= 0) {
        mq_window(s_mq.name, MQ_NAME_MAX, s_mq.off, out, sizeof(out));
        set_text(lc, s_ui.labels[IDX_NAME0 + s_mq.name_row], d, out);
    }
    if (s_mq.status[0]) {
        mq_window(s_mq.status, MQ_STATUS_MAX, s_mq.off, out, sizeof(out));
        set_text(lc, s_ui.labels[IDX_STATUS], d, out);
    }
}

/* Tieu de, dong phu va gia tri tung dong — theo tab dang mo. */
static int tab_count() {
    if (s_menu.tab == TAB_HUB) return 5;
    if (s_menu.tab == TAB_TR) return TR_ROWS;
    if (s_menu.tab == TAB_TM) return TM_ROWS;
    return s_menu.tab == TAB_FG ? FG_ROWS : s_menu.count;
}

static void cycle_top_tab(int dir) {
    const bool gta = is_gta6(s_menu.title_id);
    int order[5] = {TAB_HUB, TAB_TR, TAB_TM, TAB_CHEAT, TAB_FG};
    int n = gta ? 5 : 4;
    int idx = 0;
    for (int i = 0; i < n; i++) {
        if (order[i] == s_menu.tab) { idx = i; break; }
    }
    int next = order[(idx + dir + n) % n];
    s_menu.tab = next;
    s_menu.status_ticks = 0;
    if (next == TAB_FG) fg_refresh();
    else if (next == TAB_TR || next == TAB_TM) tm_tv_refresh();
    else if (next == TAB_CHEAT) refresh_list();
}

static void redraw(MonoDomain* domain, MonoClass* panel_class,
                   MonoClass* label_class) {
    extern volatile int g_psvh_cpu_temp;
    extern volatile int g_psvh_soc_temp;
    extern volatile int g_psvh_fan_pct;
    extern char g_psvh_live_ip[24];

    char buf[320];
    const bool hub = s_menu.tab == TAB_HUB;
    const bool tr  = s_menu.tab == TAB_TR;
    const bool tm  = s_menu.tab == TAB_TM;
    const bool fg  = s_menu.tab == TAB_FG;
    const bool gta = is_gta6(s_menu.title_id);
    int zero_scroll = 0;
    int* cursor = hub ? &s_menu.hub_cursor : tr ? &s_menu.tr_cursor : tm ? &s_menu.tm_cursor
                : fg  ? &s_menu.fg_cursor  : &s_menu.cursor;
    int* scroll = hub ? &zero_scroll       : tr ? &s_menu.tr_scroll : tm ? &s_menu.tm_scroll
                : fg  ? &s_menu.fg_scroll  : &s_menu.scroll;
    const int count = tab_count();

    const char* head = hub ? "PSVietHoa Overlays"
                     : tr  ? PSVH_T("Dịch game", "Game translator")
                     : tm  ? PSVH_T("Thuyết minh", "Voice narration")
                     : fg  ? PSVH_T("Tạo khung hình 120Hz", "Frame generation")
                           : PSVH_T("Cheat trong game", "In-game cheats");
    char gshort[96];
    mq_cut(s_menu.game[0] ? s_menu.game : PSVH_T("PS5 đang chạy", "PS5 active"), 28, gshort, sizeof(gshort));
    snprintf(buf, sizeof(buf), "%s  ·  %s", head, gshort);
    char tcut[128];
    mq_cut(buf, 48, tcut, sizeof(tcut));
    set_text(label_class, s_ui.labels[IDX_TITLE], domain, tcut);

    /* Live Console Telemetry badge in header top-right */
    if (s_ui.labels[IDX_TELEM]) {
        char tmbuf[128];
        int fp = g_psvh_fan_pct >= 0 ? g_psvh_fan_pct : 0;
        snprintf(tmbuf, sizeof(tmbuf), "CPU %d°C · GPU %d°C · Quạt %d%% · %s",
                 (int)g_psvh_cpu_temp, (int)g_psvh_soc_temp, fp, g_psvh_live_ip);
        set_text(label_class, s_ui.labels[IDX_TELEM], domain, tmbuf);
    }

    /* Visual Interactive L2 / R2 Tab Bar (clean unslop sentence case, no fullwidth brackets) */
    if (s_ui.labels[IDX_TABBAR]) {
        char tabline[256];
        snprintf(tabline, sizeof(tabline),
                 "L2     %s     %s     %s     %s%s     R2",
                 hub ? "● Tổng quan" : "Tổng quan",
                 tr  ? "● Dịch game" : "Dịch game",
                 tm  ? "● Thuyết minh" : "Thuyết minh",
                 (!hub && !tr && !tm && !fg) ? "● Cheat" : "Cheat",
                 gta ? (fg ? "     ● 120Hz FG" : "     120Hz FG") : "");
        set_text(label_class, s_ui.labels[IDX_TABBAR], domain, tabline);
    }

    if (hub) {
        snprintf(buf, sizeof(buf), "%s",
                 PSVH_T("Trung tâm điều khiển trong game  ·  Bấm L2 hoặc R2 để chuyển tab",
                        "In-game quick controls  ·  Press L2 or R2 to switch tabs"));
    } else if (tr) {
        snprintf(buf, sizeof(buf), "%s  ·  %s: %s",
                 s_tm.tr_mode == 2 ? PSVH_T("Việt hóa offline + AI online", "Offline + online AI")
                 : s_tm.tr_mode == 1 ? PSVH_T("Chỉ Việt hóa offline", "Offline VietHoa only")
                                     : PSVH_T("Tắt dịch (Game sẵn tiếng Việt)", "Translation off (VN game)"),
                 PSVH_T("Nguồn", "Provider"),
                 PSVH_T(k_tr_prov_vi[s_tm.prov_idx], k_tr_prov_en[s_tm.prov_idx]));
    } else if (tm) {
        snprintf(buf, sizeof(buf), "%s  ·  %s",
                 s_tm.svc_running ? PSVH_T("Engine đang chạy", "Engine running")
                                  : PSVH_T("Engine đã tắt (0% CPU/RAM)", "Engine stopped (0% CPU)"),
                 s_tm.tr_mode == 0 ? PSVH_T("Đọc thẳng game sẵn tiếng Việt · 0ms", "Direct VN game voiceover · 0ms")
                                   : PSVH_T("Đọc giọng tiếng Việt sau khi dịch", "Reading translated Vietnamese"));
    } else if (fg) {
        snprintf(buf, sizeof(buf), "%s  ·  %s",
                 s_menu.title_id,
                 !strcmp(s_menu.title_id, "PPSA38500")
                     ? PSVH_T("ps5-mvfg  40→120 / 30→60", "ps5-mvfg  40→120 / 30→60")
                     : PSVH_T("mvfg chỉ hỗ trợ mã PPSA38500", "mvfg supports PPSA38500 only"));
    } else if (s_menu.title_id[0]) {
        snprintf(buf, sizeof(buf),
                 PSVH_T("Mã đĩa: %s  ·  Phiên bản %s  ·  Tìm thấy %d mã Cheat", "Title: %s  ·  Ver %s  ·  %d Cheats"),
                 s_menu.title_id,
                 s_menu.version[0] ? s_menu.version : PSVH_T("không rõ", "unknown"),
                 s_menu.count);
    } else {
        snprintf(buf, sizeof(buf), "%s", s_menu.note);
    }
    set_text(label_class, s_ui.labels[IDX_SUB], domain, buf);

    /* Cuon sao cho con tro luon nam trong khung nhin. */
    if (*cursor < *scroll) *scroll = *cursor;
    if (*cursor >= *scroll + PSVH_MENU_ROWS)
        *scroll = *cursor - PSVH_MENU_ROWS + 1;
    if (*scroll < 0) *scroll = 0;

    for (int r = 0; r < PSVH_MENU_ROWS; r++) {
        int i = *scroll + r;

        if (i >= count) {
            set_text(label_class, s_ui.labels[IDX_NAME0 + r], domain, "");
            set_text(label_class, s_ui.labels[IDX_STATE0 + r], domain, "");
            continue;
        }

        bool sel = (i == *cursor);
        int tone = 0, stone = 0;
        const char* state = "";

        if (hub) {
            if (i == 0) {
                put_name(label_class, domain, r,
                         PSVH_T("Dịch game  ·  223 hồ sơ Việt hóa & dịch AI online", "Game translator  ·  223 VietHoa profiles & online AI"), sel);
                state = !s_tm.svc_running ? PSVH_T("Engine tắt", "Engine off")
                      : s_tm.tr_mode == 2 ? PSVH_T("Việt hóa + AI", "Hybrid AI")
                      : s_tm.tr_mode == 1 ? PSVH_T("Việt hóa offline", "Offline")
                                          : PSVH_T("Tắt · Game Việt", "VN game");
                stone = (s_tm.svc_running && s_tm.tr_mode > 0) ? 1 : (s_tm.svc_running ? 2 : 0);
            } else if (i == 1) {
                put_name(label_class, domain, r,
                         PSVH_T("Thuyết minh  ·  Giọng đọc AI & chế độ game sẵn tiếng Việt", "Voice narration  ·  AI voices & VN-ready game mode"), sel);
                state = !s_tm.svc_running ? PSVH_T("Engine tắt", "Engine off")
                      : (s_tm.tr_mode == 0 && s_tm.tts_enabled) ? PSVH_T("Game Việt · 0ms", "VN ready · 0ms")
                      : s_tm.tts_enabled ? PSVH_T("Đang bật", "Voice on")
                                         : PSVH_T("Tắt giọng", "Muted");
                stone = (s_tm.svc_running && s_tm.tts_enabled) ? 1 : 0;
            } else if (i == 2) {
                put_name(label_class, domain, r,
                         PSVH_T("Cheat  ·  Mã gian lận & bản vá của game đang chạy", "Cheats  ·  In-game cheats & patches"), sel);
                snprintf(buf, sizeof(buf), PSVH_T("%d mã cheat", "%d cheats"), s_menu.count);
                state = buf;
                stone = s_menu.count > 0 ? 1 : 0;
            } else if (i == 3) {
                put_name(label_class, domain, r,
                         PSVH_T("Chỉnh vùng đọc chữ trực tiếp trên màn hình TV", "Edit subtitle read region on TV"), sel);
                state = PSVH_T("Mở khung ›", "Edit ›");
                stone = 2;
            } else {
                put_name(label_class, domain, r,
                         PSVH_T("Hiện mã QR điện thoại  ·  Chọn game & nhập API key", "Show phone QR code  ·  Games & API keys"), sel);
                state = PSVH_T("Hiện mã QR ›", "Show QR ›");
                stone = 2;
            }
        } else if (tr) {
            if (i == TR_ROW_MODE) {
                put_name(label_class, domain, r,
                         PSVH_T("Chế độ dịch game", "Translation mode"), sel);
                state = s_tm.tr_mode == 2 ? PSVH_T("‹ Việt hóa + AI ›", "‹ Hybrid AI ›")
                      : s_tm.tr_mode == 1 ? PSVH_T("‹ Chỉ offline ›", "‹ Offline ›")
                                          : PSVH_T("‹ Tắt · Game Việt ›", "‹ Off · VN ›");
                stone = s_tm.tr_mode > 0 ? 1 : 2;
            } else if (i == TR_ROW_PROVIDER) {
                put_name(label_class, domain, r,
                         PSVH_T("Nguồn dịch online (HTTPS trực tiếp trên PS5)", "Online AI provider (native PS5 HTTPS)"), sel);
                snprintf(buf, sizeof(buf), "‹ %s ›", PSVH_T(k_tr_prov_vi[s_tm.prov_idx], k_tr_prov_en[s_tm.prov_idx]));
                state = buf;
                stone = 1;
            } else if (i == TR_ROW_SUB_ON) {
                put_name(label_class, domain, r,
                         PSVH_T("Hiện phụ đề tiếng Việt trên màn hình TV", "Show Vietnamese subtitles on TV"), sel);
                state = s_tm.sub_enabled ? PSVH_T("Bật", "On") : PSVH_T("Tắt", "Off");
                stone = s_tm.sub_enabled ? 1 : 0;
            } else if (i == TR_ROW_SUB_COVER) {
                put_name(label_class, domain, r,
                         PSVH_T("Vị trí phụ đề trên màn hình TV", "TV subtitle placement"), sel);
                state = s_tm.sub_cover ? PSVH_T("Đè hộp chữ gốc", "Cover game box")
                                       : PSVH_T("Thanh đáy màn hình", "Bottom bar");
                stone = 1;
            } else if (i == TR_ROW_SUB_SRC) {
                put_name(label_class, domain, r,
                         PSVH_T("Hiện kèm câu gốc phía trên", "Also show original source line"), sel);
                state = s_tm.sub_show_src ? PSVH_T("Bật", "On") : PSVH_T("Tắt", "Off");
                stone = s_tm.sub_show_src ? 1 : 0;
            } else if (i == TR_ROW_SUB_SIZE) {
                put_name(label_class, domain, r,
                         PSVH_T("Cỡ chữ phụ đề trên TV", "TV subtitle font size"), sel);
                snprintf(buf, sizeof(buf), "‹ %d px ›", k_sub_sizes[s_tm.sub_size_idx]);
                state = buf;
                stone = 1;
            } else if (i == TR_ROW_DEBUG) {
                put_name(label_class, domain, r,
                         PSVH_T("Hiện viền khung vùng đọc trên màn hình TV", "Show read region outlines on TV"), sel);
                state = s_tm.debug_frames ? PSVH_T("Bật", "On") : PSVH_T("Tắt", "Off");
                stone = s_tm.debug_frames ? 1 : 0;
            } else if (i == TR_ROW_EDIT_BOX) {
                put_name(label_class, domain, r,
                         PSVH_T("Chỉnh khung vùng đọc chữ bằng tay cầm trên TV", "Edit read region box on TV"), sel);
                state = PSVH_T("Mở khung ›", "Edit ›");
                stone = 2;
            } else {
                put_name(label_class, domain, r,
                         PSVH_T("Hiện mã QR điện thoại  ·  Đặt API key & chọn 224 game", "Show phone config QR code"), sel);
                state = PSVH_T("Hiện mã QR ›", "Show QR ›");
                stone = 2;
            }
        } else if (tm) {
            if (i == TM_ROW_SERVICE) {
                put_name(label_class, domain, r,
                         PSVH_T("Tiến trình engine (tắt = giải phóng 100% CPU/RAM)", "Background engine process (off = 0% CPU/RAM)"), sel);
                state = s_tm.svc_mode ? PSVH_T("Đang bật", "Running") : PSVH_T("Đã tắt", "Stopped");
                stone = s_tm.svc_mode ? 1 : 0;
            } else if (i == TM_ROW_VI_GAME) {
                put_name(label_class, domain, r,
                         PSVH_T("Chế độ game đã sẵn tiếng Việt (đọc thẳng 0ms, không dịch)", "Vietnamese-ready game mode (direct TTS, 0ms)"), sel);
                bool vi_mode = (s_tm.tr_mode == 0 && s_tm.tts_enabled);
                state = vi_mode ? PSVH_T("Đang bật · 0ms", "Active · 0ms") : PSVH_T("Tắt · Kèm dịch", "Off · Translate");
                stone = vi_mode ? 2 : 0;
            } else if (i == TM_ROW_ENABLED) {
                put_name(label_class, domain, r,
                         PSVH_T("Quét & nhận dạng chữ trên màn hình tự động", "Auto-scan screen subtitles"), sel);
                state = s_tm.enabled ? PSVH_T("Bật", "On") : PSVH_T("Tắt", "Off");
                stone = s_tm.enabled ? 1 : 0;
            } else if (i == TM_ROW_TTS_ON) {
                put_name(label_class, domain, r,
                         PSVH_T("Phát giọng đọc thuyết minh qua TV / tai nghe", "Play Vietnamese voiceover (HDMI / headset)"), sel);
                state = s_tm.tts_enabled ? PSVH_T("Bật", "On") : PSVH_T("Tắt", "Off");
                stone = s_tm.tts_enabled ? 1 : 0;
            } else if (i == TM_ROW_SKIP_SPK) {
                put_name(label_class, domain, r,
                         PSVH_T("Không đọc tên nhân vật ở đầu câu", "Skip character speaker prefix"), sel);
                state = s_tm.skip_speaker ? PSVH_T("Bật", "On") : PSVH_T("Tắt", "Off");
                stone = s_tm.skip_speaker ? 1 : 0;
            } else if (i == TM_ROW_SPEED) {
                put_name(label_class, domain, r,
                         PSVH_T("Tốc độ giọng đọc AI", "AI voice reading speed"), sel);
                snprintf(buf, sizeof(buf), "‹ %s ›", k_tm_speed_lbl[s_tm.speed_idx]);
                state = buf;
                stone = 1;
            } else if (i == TM_ROW_DEBUG) {
                put_name(label_class, domain, r,
                         PSVH_T("Hiện viền khung vùng đọc trên màn hình TV", "Show read region outlines on TV"), sel);
                state = s_tm.debug_frames ? PSVH_T("Bật", "On") : PSVH_T("Tắt", "Off");
                stone = s_tm.debug_frames ? 1 : 0;
            } else {
                put_name(label_class, domain, r,
                         PSVH_T("Chỉnh khung vùng đọc chữ bằng tay cầm trên TV", "Edit read region box on TV"), sel);
                state = PSVH_T("Mở khung ›", "Edit ›");
                stone = 2;
            }
        } else if (fg) {
            const FgRow* row = &k_fg[i];
            /* Tieng Viet kem ten goc tieng Anh trong ngoac — khop voi menu
             * cua chinh mvfg va tai lieu cua no. */
            if (g_psvh_lang == PSVH_LANG_VI)
                snprintf(buf, sizeof(buf), "%s (%s)", row->vi, row->en);
            else
                snprintf(buf, sizeof(buf), "%s", row->en);
            put_name(label_class, domain, r, buf, sel);
            if (i == FG_RUN) {
                if (!s_fg.loaded) {
                    state = "--";
                } else if (s_fg.running) {
                    state = PSVH_T("ĐANG CHẠY", "RUNNING");
                    stone = 1;
                } else if (!s_fg.elf) {
                    state = PSVH_T("THIẾU FILE", "NO FILE");
                    stone = 2;
                } else {
                    state = PSVH_T("ĐANG DỪNG", "STOPPED");
                }
            } else {
                int v = fg_value(i);
                state = PSVH_T(row->vvi[v], row->ven[v]);
                stone = v != 0 ? 1 : 0;
            }
        } else {
            const MenuItem* it = &s_menu.items[i];
            if (it->master) {
                snprintf(buf, sizeof(buf),
                         PSVH_T("%s   ·  cần bật trước", "%s   ·  turn on first"), it->name);
                put_name(label_class, domain, r, buf, sel);
            } else {
                put_name(label_class, domain, r, it->name, sel);
            }
            /* Dong dang chon luon chu trang: mau ho phach cua mastercode nam
             * tren khoi xanh thi duc, ma dau hieu mastercode da co chu "cần
             * bật trước" gánh roi. Dang chon thi uu tien de doc. */
            tone = (it->master && !sel) ? 1 : 0;
            state = it->on ? PSVH_T("Bật", "On") : PSVH_T("Tắt", "Off");
            stone = it->on ? 1 : 0;
        }

        if (s_name_tone[r] != tone) {
            s_name_tone[r] = tone;
            Rgb nc = tone ? C_MASTER : C_TEXT;
            set_color(label_class, s_ui.labels[IDX_NAME0 + r], nc.r, nc.g, nc.b);
        }

        set_text(label_class, s_ui.labels[IDX_STATE0 + r], domain, state);
        if (s_state_tone[r] != stone) {
            s_state_tone[r] = stone;
            Rgb sc2 = stone == 1 ? C_ON : stone == 2 ? C_MASTER : C_MUTED;
            set_color(label_class, s_ui.labels[IDX_STATE0 + r], sc2.r, sc2.g,
                      sc2.b);
        }
    }

    /* Khoi sang chay theo con tro. Khong co dong nao thi an di bang cach ha
     * do duc ve 0 — PUI khong co thuoc tinh an/hien tien loi. */
    {
        int srow = *cursor - *scroll;
        bool show = count > 0 && srow >= 0 && srow < PSVH_MENU_ROWS;

        float y = row_y(show ? srow : 0);
        if (s_ui.selrow) Set_Property(panel_class, s_ui.selrow, "Y", y);
        if (s_ui.selbar) Set_Property(panel_class, s_ui.selbar, "Y", y);

        /* Doi Y thi re; doi MAU moi phai tao doi tuong Mono — chi lam khi
         * that su chuyen giua an va hien. */
        int tone = show ? 1 : 0;
        if (s_sel_tone != tone) {
            s_sel_tone = tone;
            if (s_ui.selrow) {
                MonoObject* c = CreateUIColor(C_SEL.r, C_SEL.g, C_SEL.b,
                                              show ? 0.85f : 0.0f);
                if (c) Set_Property_Invoke(panel_class, s_ui.selrow,
                                           "BackgroundColor", c);
            }
            if (s_ui.selbar) {
                MonoObject* c = CreateUIColor(C_ACCENT.r, C_ACCENT.g,
                                              C_ACCENT.b, show ? 1.0f : 0.0f);
                if (c) Set_Property_Invoke(panel_class, s_ui.selbar,
                                           "BackgroundColor", c);
            }
        }
    }

    /* Co khung cho vua so dong that: khung chua 11 dong ma phan lon file chi
     * co 5-7, de nguyen thi duoi menu ho mot mang den to tuong. */
    {
        int used = count < PSVH_MENU_ROWS ? count : PSVH_MENU_ROWS;
        if (used < 1) used = 1;

        float status_y = MENU_Y + HEADER_H + RULE_H + TABBAR_H + GAP +
                         (float)used * ROW_H + GAP;
        float footer_y = status_y + STATUS_H;
        float card_h = (footer_y + FOOTER_H + 16.0f) - MENU_Y;

        if (s_ui.cells[IDX_STATUS])
            Set_Property(panel_class, s_ui.cells[IDX_STATUS], "Y", status_y);
        if (s_ui.cells[IDX_HINT1])
            Set_Property(panel_class, s_ui.cells[IDX_HINT1], "Y",
                         footer_y + 8.0f);
        if (s_ui.cells[IDX_HINT2])
            Set_Property(panel_class, s_ui.cells[IDX_HINT2], "Y",
                         footer_y + 8.0f + HINT_H);
        if (s_ui.hintbar) {
            Set_Property(panel_class, s_ui.hintbar, "Y", footer_y);
            Set_Property(panel_class, s_ui.hintbar, "Height", FOOTER_H);
        }
        if (s_ui.card)
            Set_Property(panel_class, s_ui.card, "Height", card_h);
        if (s_ui.card_border)
            Set_Property(panel_class, s_ui.card_border, "Height", card_h + 2.0f);
    }

    if (s_menu.status_ticks > 0) {
        put_status(label_class, domain, s_menu.status);
    } else if (hub) {
        put_status(label_class, domain,
                   PSVH_T("Tay cầm đang khoá an toàn vào menu — bấm D-pad hoặc × không ảnh hưởng nhân vật trong game",
                          "Controller focus locked to menu — D-pad and × won't move your character"));
    } else if (tr) {
        put_status(label_class, domain,
                   PSVH_T("Quét mã QR bằng điện thoại để chọn trong 223 hồ sơ game ps5tiengviet và lưu API key",
                          "Scan the QR code on your phone to pick from 223 ps5tiengviet game profiles & API keys"));
    } else if (tm) {
        put_status(label_class, domain,
                   PSVH_T("Game đã có tiếng Việt sẵn: bật chế độ game đã sẵn tiếng Việt để đọc thẳng 0ms không dịch",
                          "For Vietnamese-ready games: enable Vietnamese-ready mode for direct 0ms voiceover"));
    } else if (fg) {
        const FgRow* row = &k_fg[*cursor];
        put_status(label_class, domain,
                 !s_fg.loaded ? PSVH_T("Không gọi được dịch vụ trong loader", "Cannot reach the loader service")
                              : PSVH_T(row->hvi, row->hen));
    } else if (s_menu.mismatch) {
        put_status(label_class, domain,
                 PSVH_T("File cheat khác phiên bản game — bật sẽ bị từ chối nếu byte không khớp",
                        "Cheat file is for another game version — enabling is refused if bytes don't match"));
    } else if (s_menu.count == 0) {
        put_status(label_class, domain, s_menu.note);
    } else {
        put_status(label_class, domain, "");
    }

    if (hub) {
        set_text(label_class, s_ui.labels[IDX_HINT1], domain,
                 PSVH_T("×  Mở mục chọn          L2 / R2  Chuyển tab          ○  Đóng menu",
                        "×  Open selected          L2 / R2  Switch tab          ○  Close menu"));
        set_text(label_class, s_ui.labels[IDX_HINT2], domain,
                 PSVH_T("↑↓  Di chuyển          L3+R3 (giữ 1s)  Chỉnh vùng đọc trên TV", "↑↓  Move          L3+R3 (1s)  Region editor"));
    } else if (tr || tm) {
        set_text(label_class, s_ui.labels[IDX_HINT1], domain,
                 PSVH_T("×  Bật / Tắt          ◀ ▶  Đổi giá trị          ○  Về tổng quan",
                        "×  Toggle          ◀ ▶  Change value          ○  Back to hub"));
        set_text(label_class, s_ui.labels[IDX_HINT2], domain,
                 PSVH_T("↑↓  Di chuyển          L2 / R2  Chuyển tab          △  Làm mới",
                        "↑↓  Move          L2 / R2  Switch tab          △  Refresh"));
    } else if (fg) {
        set_text(label_class, s_ui.labels[IDX_HINT1], domain,
                 PSVH_T("×  Đổi / Chạy          ◀ ▶  Đổi giá trị          ○  Về tổng quan",
                        "×  Change / Run          ◀ ▶  Change value          ○  Back to hub"));
        set_text(label_class, s_ui.labels[IDX_HINT2], domain,
                 PSVH_T("↑↓  Di chuyển          L2 / R2  Chuyển tab          △  Đọc lại",
                        "↑↓  Move          L2 / R2  Switch tab          △  Refresh"));
    } else {
        set_text(label_class, s_ui.labels[IDX_HINT1], domain,
                 PSVH_T("×  Bật / Tắt cheat          △  Tải lại danh sách          ○  Về tổng quan",
                        "×  Toggle cheat          △  Reload list          ○  Back to hub"));
        set_text(label_class, s_ui.labels[IDX_HINT2], domain,
                 PSVH_T("↑↓  Di chuyển          L1 / R1  Chuyển trang          L2 / R2  Chuyển tab",
                        "↑↓  Move          L1 / R1  Page          L2 / R2  Switch tab"));
    }
}

static void set_status(const char* text) {
    snprintf(s_menu.status, sizeof(s_menu.status), "%s", text);
    s_menu.status_ticks = 80; /* ~4 giay o nhip 50 ms */
}

/* ------------------------------------------------------------- moi nhip ---- */

bool psvh_cheat_menu_tick(MonoDomain* domain, MonoClass* widget_class,
                          MonoClass* panel_class, MonoClass* label_class,
                          MonoObject* root_widget) {
    /* Chua co cho chua tren stack thi tuyet doi khong dung widget nao. */
    if (!s_ui_p) return false;

    if (!g_config.cheat_menu_enabled) {
        if (s_menu.visible) psvh_cheat_menu_destroy(root_widget, widget_class);
        return false;
    }

    if (!s_menu.pad_ready) {
        /* KHONG duoc dung vao g_config o day.
         *
         * Ban dau cho that bai thi dat g_config.cheat_menu_enabled = false,
         * va thanh ra nguoi dung bat cong tac tren web bao nhieu lan cung vo
         * ich: nhip sau payload lai tat di, nhin nhu "bam khong luu duoc".
         * Cau hinh la cua nguoi dung; mot truc trac luc chay khong duoc phep
         * sua no. Trang thai tay cam giu rieng o day.
         *
         * Va phai THU LAI dinh ky chu khong bo han: o man hinh chinh
         * scePadOpen co the bi tu choi, nhung vao game lai mo duoc. */
        if (s_menu.pad_retry > 0) {
            s_menu.pad_retry--;
            return false;
        }
        s_menu.pad_retry = 60; /* ~3 giay o nhip 50 ms */
        s_menu.pad_ready = psvh_pad_init();
        if (!s_menu.pad_ready) return false;
    }

    PsvhPadState pad;
    if (!psvh_pad_poll(&pad)) return s_menu.visible;

    uint32_t combo = psvh_pad_parse_combo(g_config.cheat_combo);
    if (!combo) combo = PSVH_PAD_L1 | PSVH_PAD_R1;

    /* Khong co game thi khong co cho ma ve. */
    if (!root_widget) {
        if (s_ui.built) psvh_cheat_menu_destroy(root_widget, widget_class);
        return false;
    }

    if (!s_menu.visible) {
        if (psvh_tm_overlay_is_open()) return false;
        if (!psvh_pad_combo_fired(combo, g_config.cheat_hold_ms)) return false;

        if (!s_ui.built) build_ui(domain, panel_class, label_class, root_widget);
        if (!s_ui.built) return false;
        if (s_ui.menu_root) Set_Property(panel_class, s_ui.menu_root, "X", 0.0f);

        s_menu.visible = true;
        s_menu.tab = TAB_HUB;
        s_menu.status_ticks = 0;
        s_mq.name[0] = '\0';
        s_mq.status[0] = '\0';
        s_mq.name_row = -1;
        refresh_list();
        tm_tv_refresh();
        redraw(domain, panel_class, label_class);
        LOG_INFO("psvh_cheat_menu: mo Hub menu 0ms (%d cheat)", s_menu.count);
        return true;
    }

    /* --- menu dang mo: xu ly dieu huong --- */
    bool dirty = false;

    if (pad.pressed & PSVH_PAD_CIRCLE) {
        if (s_menu.tab != TAB_HUB) {
            s_menu.tab = TAB_HUB;
            s_menu.status_ticks = 0;
            redraw(domain, panel_class, label_class);
            return true;
        }
        hide_menu_fast(panel_class);
        LOG_INFO("psvh_cheat_menu: an menu 0ms");
        return false;
    }

    uint32_t dir = pad.held & (PSVH_PAD_UP | PSVH_PAD_DOWN);
    int step = 0;

    if (dir && (dir == PSVH_PAD_UP || dir == PSVH_PAD_DOWN)) {
        if (dir != s_menu.repeat_mask) {
            s_menu.repeat_mask = dir;
            s_menu.repeat_wait = 10; /* ~330 ms truoc khi bat dau lap (nhip 33ms) */
            step = (dir == PSVH_PAD_DOWN) ? 1 : -1;
        } else if (--s_menu.repeat_wait <= 0) {
            s_menu.repeat_wait = 3; /* ~100 ms moi buoc sau do */
            step = (dir == PSVH_PAD_DOWN) ? 1 : -1;
        }
    } else {
        s_menu.repeat_mask = 0;
        s_menu.repeat_wait = 0;
    }

    /* L2 / R2: chuyen nhanh qua tat ca cac Tab o moi luc! */
    if (pad.pressed & (PSVH_PAD_L2 | PSVH_PAD_R2)) {
        cycle_top_tab((pad.pressed & PSVH_PAD_R2) ? 1 : -1);
        redraw(domain, panel_class, label_class);
        return true;
    }

    const bool hub = s_menu.tab == TAB_HUB;
    const bool tr  = s_menu.tab == TAB_TR;
    const bool tm  = s_menu.tab == TAB_TM;
    const bool fg  = s_menu.tab == TAB_FG;
    int* cursor = hub ? &s_menu.hub_cursor : tr ? &s_menu.tr_cursor : tm ? &s_menu.tm_cursor
                : fg  ? &s_menu.fg_cursor  : &s_menu.cursor;
    const int count = tab_count();

    if (step && count > 0) {
        *cursor = (*cursor + step + count) % count;
        dirty = true;
    }

    if (hub) {
        if (pad.pressed & PSVH_PAD_CROSS) {
            if (s_menu.hub_cursor == 0) {
                s_menu.tab = TAB_TR;
                tm_tv_refresh();
                dirty = true;
            } else if (s_menu.hub_cursor == 1) {
                s_menu.tab = TAB_TM;
                tm_tv_refresh();
                dirty = true;
            } else if (s_menu.hub_cursor == 2) {
                s_menu.tab = TAB_CHEAT;
                refresh_list();
                dirty = true;
            } else if (s_menu.hub_cursor == 3) {
                hide_menu_fast(panel_class);
                psvh_tm_overlay_request_editor();
                return false;
            } else {
                hide_menu_fast(panel_class);
                psvh_tm_overlay_request_qr(30);
                return false;
            }
        }
        if (dirty) redraw(domain, panel_class, label_class);
        mq_tick(label_class, domain);
        return true;
    }

    if (tr) {
        if (pad.pressed & PSVH_PAD_TRIANGLE) {
            tm_tv_refresh();
            dirty = true;
        }
        int delta = 0;
        if (pad.pressed & (PSVH_PAD_CROSS | PSVH_PAD_RIGHT)) delta = 1;
        else if (pad.pressed & PSVH_PAD_LEFT) delta = -1;
        if (delta) {
            if (*cursor == TR_ROW_MODE) {
                s_tm.tr_mode = (s_tm.tr_mode + delta + 3) % 3;
                if (s_tm.tr_mode > 0 && !s_tm.sub_enabled && !s_tm.tts_enabled) s_tm.sub_enabled = true;
                tm_tv_apply_cfg();
                set_status(s_tm.tr_mode == 2 ? "Đã bật Dịch Việt Hóa Offline + AI Online"
                         : s_tm.tr_mode == 1 ? "Đã chuyển sang Chỉ Việt Hóa Offline"
                                             : "Đã tắt Dịch (Chế độ đọc thẳng Game sẵn Tiếng Việt)");
                dirty = true;
            } else if (*cursor == TR_ROW_PROVIDER) {
                s_tm.prov_idx = (s_tm.prov_idx + delta + 5) % 5;
                tm_tv_apply_cfg();
                dirty = true;
            } else if (*cursor == TR_ROW_SUB_ON) {
                s_tm.sub_enabled = !s_tm.sub_enabled;
                tm_tv_apply_cfg();
                dirty = true;
            } else if (*cursor == TR_ROW_SUB_COVER) {
                s_tm.sub_cover = !s_tm.sub_cover;
                tm_tv_apply_cfg();
                dirty = true;
            } else if (*cursor == TR_ROW_SUB_SRC) {
                s_tm.sub_show_src = !s_tm.sub_show_src;
                tm_tv_apply_cfg();
                dirty = true;
            } else if (*cursor == TR_ROW_SUB_SIZE) {
                s_tm.sub_size_idx = (s_tm.sub_size_idx + delta + 6) % 6;
                tm_tv_apply_cfg();
                dirty = true;
            } else if (*cursor == TR_ROW_DEBUG) {
                s_tm.debug_frames = !s_tm.debug_frames;
                tm_tv_apply_cfg();
                dirty = true;
            } else if (*cursor == TR_ROW_EDIT_BOX && (pad.pressed & PSVH_PAD_CROSS)) {
                hide_menu_fast(panel_class);
                psvh_tm_overlay_request_editor();
                return false;
            } else if (*cursor == TR_ROW_SHOW_QR && (pad.pressed & PSVH_PAD_CROSS)) {
                hide_menu_fast(panel_class);
                psvh_tm_overlay_request_qr(30);
                return false;
            }
        }
        if (--s_menu.refresh_countdown <= 0) {
            s_menu.refresh_countdown = 60;
            if (tm_tv_refresh()) dirty = true;
        }
        if (s_menu.status_ticks > 0 && --s_menu.status_ticks == 0) dirty = true;
        if (dirty) redraw(domain, panel_class, label_class);
        mq_tick(label_class, domain);
        return true;
    }

    if (tm) {
        if (pad.pressed & PSVH_PAD_TRIANGLE) {
            tm_tv_refresh();
            dirty = true;
        }
        int delta = 0;
        if (pad.pressed & (PSVH_PAD_CROSS | PSVH_PAD_RIGHT)) delta = 1;
        else if (pad.pressed & PSVH_PAD_LEFT) delta = -1;
        if (delta) {
            if (*cursor == TM_ROW_SERVICE) {
                char reply[256];
                if (s_tm.svc_mode) {
                    psvh_cheat_call("TMSTOP\n", reply, sizeof(reply));
                    s_tm.svc_mode = false;
                    s_tm.svc_running = false;
                    set_status(PSVH_T("Đã tắt Engine (giải phóng 100% CPU/RAM)", "Engine stopped (0% CPU/RAM)"));
                } else {
                    psvh_cheat_call("TMSTART\n", reply, sizeof(reply));
                    s_tm.svc_mode = true;
                    set_status(PSVH_T("Đang khởi động Engine (~2 giây)...", "Starting engine (~2s)..."));
                }
                dirty = true;
            } else if (*cursor == TM_ROW_VI_GAME) {
                bool now_vi = !(s_tm.tr_mode == 0 && s_tm.tts_enabled);
                if (now_vi) {
                    s_tm.tr_mode = 0;
                    s_tm.tts_enabled = true;
                    s_tm.sub_enabled = false;
                    s_tm.enabled = true;
                    set_status(PSVH_T("Đã bật Chế độ Game Sẵn Tiếng Việt (Đọc thẳng 0ms, ẩn phụ đề đè)",
                                      "Enabled Vietnamese-Ready Game Mode (0ms direct voiceover)"));
                } else {
                    s_tm.tr_mode = 2;
                    s_tm.sub_enabled = true;
                    set_status(PSVH_T("Đã chuyển sang Chế độ Dịch Game + Phụ đề Tiếng Việt",
                                      "Switched to Game Translation + TV Subtitles"));
                }
                tm_tv_apply_cfg();
                dirty = true;
            } else if (*cursor == TM_ROW_ENABLED) {
                s_tm.enabled = !s_tm.enabled;
                tm_tv_apply_cfg();
                dirty = true;
            } else if (*cursor == TM_ROW_TTS_ON) {
                s_tm.tts_enabled = !s_tm.tts_enabled;
                tm_tv_apply_cfg();
                dirty = true;
            } else if (*cursor == TM_ROW_SKIP_SPK) {
                s_tm.skip_speaker = !s_tm.skip_speaker;
                tm_tv_apply_cfg();
                dirty = true;
            } else if (*cursor == TM_ROW_SPEED) {
                s_tm.speed_idx = (s_tm.speed_idx + delta + 5) % 5;
                tm_tv_apply_cfg();
                dirty = true;
            } else if (*cursor == TM_ROW_DEBUG) {
                s_tm.debug_frames = !s_tm.debug_frames;
                tm_tv_apply_cfg();
                dirty = true;
            } else if (*cursor == TM_ROW_EDIT_BOX && (pad.pressed & PSVH_PAD_CROSS)) {
                hide_menu_fast(panel_class);
                psvh_tm_overlay_request_editor();
                return false;
            }
        }
        if (--s_menu.refresh_countdown <= 0) {
            s_menu.refresh_countdown = 60;
            if (tm_tv_refresh()) dirty = true;
        }
        if (s_menu.status_ticks > 0 && --s_menu.status_ticks == 0) dirty = true;
        if (dirty) redraw(domain, panel_class, label_class);
        mq_tick(label_class, domain);
        return true;
    }

    if ((pad.pressed & PSVH_PAD_R1) && count > 0) {
        *cursor += PSVH_MENU_ROWS;
        if (*cursor >= count) *cursor = count - 1;
        dirty = true;
    }
    if ((pad.pressed & PSVH_PAD_L1) && count > 0) {
        *cursor -= PSVH_MENU_ROWS;
        if (*cursor < 0) *cursor = 0;
        dirty = true;
    }

    if (fg) {
        if (pad.pressed & PSVH_PAD_TRIANGLE) {
            fg_refresh();
            dirty = true;
        }

        int delta = 0;
        if (pad.pressed & (PSVH_PAD_CROSS | PSVH_PAD_RIGHT)) delta = 1;
        else if (pad.pressed & PSVH_PAD_LEFT) delta = -1;

        if (delta && *cursor == FG_RUN) {
            /* Chi × moi chay/dung — khong de ◀ ▶ vo tinh dung launcher. */
            if (pad.pressed & PSVH_PAD_CROSS) {
                char reply[256];
                const char* cmd = s_fg.running ? "FGSTOP\n" : "FGRUN\n";
                if (psvh_cheat_call(cmd, reply, sizeof(reply)) > 0) {
                    const char* msg = strchr(reply, '|');
                    char clean[200];
                    snprintf(clean, sizeof(clean), "%s", msg ? msg + 1 : reply);
                    for (char* q = clean; *q; q++)
                        if (*q == '\n' || *q == '\r') { *q = '\0'; break; }
                    set_status(clean);
                } else {
                    set_status(PSVH_T("Không gọi được dịch vụ trong loader",
                                      "Cannot reach the loader service"));
                }
                fg_refresh();
                dirty = true;
            }
        } else if (delta && s_fg.loaded) {
            const FgRow* row = &k_fg[*cursor];
            int v = (fg_value(*cursor) + delta + row->nvals) % row->nvals;
            if (!fg_apply(*cursor, v))
                set_status(PSVH_T("Không ghi được cài đặt mvfg", "Cannot save the mvfg setting"));
            fg_refresh();
            dirty = true;
        }

        if (--s_menu.refresh_countdown <= 0) {
            s_menu.refresh_countdown = 40;
            fg_refresh();
            dirty = true;
        }
        if (s_menu.status_ticks > 0) {
            s_menu.status_ticks--;
            if (s_menu.status_ticks == 0) dirty = true;
        }
        if (dirty) redraw(domain, panel_class, label_class);
        mq_tick(label_class, domain);
        return true;
    }

    if (pad.pressed & PSVH_PAD_TRIANGLE) {
        char reply[256];
        if (psvh_cheat_call("RELOAD\n", reply, sizeof(reply)) > 0)
            set_status(PSVH_T("Đã đọc lại file cheat từ đĩa", "Cheat file reloaded from disk"));
        else
            set_status(PSVH_T("Không gọi được dịch vụ cheat", "Cannot reach the cheat service"));
        refresh_list();
        dirty = true;
    }

    if ((pad.pressed & PSVH_PAD_CROSS) && s_menu.count > 0) {
        char cmd[48];
        char reply[320];
        snprintf(cmd, sizeof(cmd), "LTOGGLE %d\n", s_menu.cursor);

        if (psvh_cheat_call(cmd, reply, sizeof(reply)) > 0) {
            /* Dang tra ve: M|<0|1>|<loi nhan> */
            const char* msg = reply;
            int bars = 0;
            for (const char* q = reply; *q; q++) {
                if (*q != '|') continue;
                if (++bars == 2) {
                    msg = q + 1;
                    break;
                }
            }
            char clean[200];
            snprintf(clean, sizeof(clean), "%s", msg);
            for (char* q = clean; *q; q++)
                if (*q == '\n' || *q == '\r') {
                    *q = '\0';
                    break;
                }
            set_status(clean);
        } else {
            set_status(PSVH_T("Không gọi được dịch vụ cheat", "Cannot reach the cheat service"));
        }

        refresh_list();
        dirty = true;
    }

    if (s_menu.status_ticks > 0) {
        s_menu.status_ticks--;
        if (s_menu.status_ticks == 0) dirty = true;
    }

    /* Lam moi dinh ky de trang thai cheat khop voi web, neu nguoi dung vua
     * bam tren trinh duyet o may khac. 2 giay mot lan la du. */
    if (--s_menu.refresh_countdown <= 0) {
        s_menu.refresh_countdown = 40;
        refresh_list();
        dirty = true;
    }

    if (dirty) redraw(domain, panel_class, label_class);
    mq_tick(label_class, domain);
    return true;
}
