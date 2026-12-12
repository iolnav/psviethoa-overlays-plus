/* PSVIETHOA Thuyet Minh & Dich Game PS5 TV Overlay:
 *  - Startup & Menu QR Code Card (http://<ps5_ip>:8386/#tm) right on PS5 TV screen
 *  - Live Translated Vietnamese Subtitle Overlay (Cinema Bottom Bar OR Cover Game Box)
 *  - Debug Region Outlines & On-TV DualSense Region Editor
 *
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "psvh_tm_overlay.hpp"

#include "psvh_lang.h"
#include "psvh_pad.hpp"
#include "psvh_qr.hpp"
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

#define TM_AF_INET     2
#define TM_SOCK_STREAM 1
#define TM_SOL_SOCKET  0xffff
#define TM_SO_RCVTIMEO 0x1006
#define TM_SO_SNDTIMEO 0x1005
#define TM_ENGINE_PORT 8390

namespace {

constexpr float kOffscreen = -4000.0f;

struct bsd_sockaddr_in {
    uint8_t  sin_len;
    uint8_t  sin_family;
    uint16_t sin_port;
    uint32_t sin_addr;
    uint8_t  sin_zero[8];
};

long tm_http(const char* method, const char* path, const char* body, char* out,
             unsigned out_size) {
    long fd = __syscall(SYS_socket, TM_AF_INET, TM_SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct { long tv_sec; long tv_usec; } tv = {0, 80000};
    __syscall(SYS_setsockopt, fd, TM_SOL_SOCKET, TM_SO_RCVTIMEO, &tv, sizeof(tv));
    __syscall(SYS_setsockopt, fd, TM_SOL_SOCKET, TM_SO_SNDTIMEO, &tv, sizeof(tv));

    bsd_sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_len = sizeof(addr);
    addr.sin_family = TM_AF_INET;
    addr.sin_port = (uint16_t)(((TM_ENGINE_PORT & 0xFF) << 8) | ((TM_ENGINE_PORT >> 8) & 0xFF));
    addr.sin_addr = 0x0100007F;
    if (__syscall(SYS_connect, fd, &addr, sizeof(addr)) < 0) {
        __syscall(SYS_close, fd);
        return -1;
    }
    char req[512];
    unsigned blen = body ? (unsigned)strlen(body) : 0;
    int n = snprintf(req, sizeof(req), "%s %s HTTP/1.0\r\nContent-Length: %u\r\n\r\n%s", method,
                     path, blen, body ? body : "");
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
    if (!b || strncmp(raw, "HTTP/1.", 7) != 0 || strncmp(raw + 9, "200", 3) != 0) return -1;
    b += 4;
    unsigned len = (unsigned)strlen(b);
    if (!out || !out_size) return (long)len;
    if (len + 1 > out_size) len = out_size - 1;
    memcpy(out, b, len);
    out[len] = '\0';
    return (long)len;
}

constexpr int kMax = 8;

struct TmRegion {
    int id, on, x, y, w, h;
    char name[64];
};

struct {
    bool engine_ok;
    bool enabled, debug, editing_remote;
    int count;
    TmRegion r[kMax];
    int poll_wait;
    unsigned dbg_sig;
    bool dbg_built;

    /* Live TV Subtitle state from /api/tm/overlay.txt */
    bool sub_built;
    bool sub_cfg_on;
    bool sub_cover;
    bool sub_show_src;
    int  sub_size;
    int  sub_y;
    int  sub_bg;
    char sub_color[16];
    int  sub_bx, sub_by, sub_bw, sub_bh;
    bool sub_active;
    char sub_src_tag[24];
    char sub_vi[640];
    char sub_src[480];

    /* Cached applied subtitle style to avoid unnecessary Mono calls */
    int  applied_sub_size;
    int  applied_sub_bg;
    char applied_sub_color[16];
    char applied_vi[640];
    char applied_src[480];
    bool applied_sub_vis;

    /* Startup & Menu QR Code Card state */
    bool boot_qr_done;
    bool qr_built;
    int  qr_ticks;           /* remaining 50ms ticks to display QR card */
    int  qr_requested_ticks; /* pending request from boot/menu/web */
    int  qr_last_sec;
    char qr_built_url[96];
    unsigned last_qr_seq;
    bool have_qr_seq;

    /* Region editor */
    bool open;
    int sel;
    TmRegion e[kMax];
    int ecount;
    int hold_ticks;
    uint64_t combo_since;
    bool combo_fired;
    bool edit_built;
    int built_sel;
    int built_count;
    bool open_requested;
    bool wait_release;
    int reopen_cooldown;
} s;

PsvhTmRoots* s_roots = nullptr;

enum {
    R_DBG = 0,
    R_OTHERS = 1,
    R_BAR = 2,
    R_BAR_CELL0 = 3, R_BAR_CELL1, R_BAR_CELL2,
    R_BAR_LBL0 = 6, R_BAR_LBL1, R_BAR_LBL2,
    R_FILL = 9,
    R_EDGE0 = 10,   /* 10..13 */
    R_HANDLE0 = 14, /* 14..17 */
    R_CHIP = 18, R_CHIP_CELL = 19, R_CHIP_LBL = 20,

    /* Persistent Subtitle slots */
    R_SUB_ROOT = 24,
    R_SUB_BG = 25,
    R_SUB_BAR = 26,
    R_SUB_MAIN_CELL = 27,
    R_SUB_MAIN_LBL = 28,
    R_SUB_SRC_CELL = 29,
    R_SUB_SRC_LBL = 30,

    /* Startup / Menu QR Card slots */
    R_QR_ROOT = 34,
    R_QR_CNT_CELL = 35,
    R_QR_CNT_LBL = 36,
};

MonoObject*& slot(int i) { return reinterpret_cast<MonoObject*&>(s_roots->slot[i]); }

struct Rgb { float r, g, b; };
const Rgb C_WHITE = {0.929f, 0.929f, 0.929f}; /* #EDEDED unslop graphite primary */
const Rgb C_MUTED = {0.631f, 0.631f, 0.651f}; /* #A1A1A6 unslop graphite secondary */
const Rgb C_GOLD  = {0.898f, 0.722f, 0.294f}; /* #E5B84B restrained cinema amber */
const Rgb C_GREEN = {0.298f, 0.765f, 0.541f}; /* #4CC38A unslop semantic positive */
const Rgb C_CARD  = {0.078f, 0.078f, 0.082f}; /* #141415 unslop dark surface */
const Rgb C_HEAD  = {0.059f, 0.059f, 0.063f}; /* #0F0F10 unslop deepest surface */
const Rgb C_LINE  = {0.929f, 0.929f, 0.929f}; /* hairline at 10% alpha */
const Rgb C_PUREW = {1.000f, 1.000f, 1.000f};
const Rgb C_PUREB = {0.000f, 0.000f, 0.000f};

int hex_nib(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return 15;
}

Rgb parse_hex_rgb(const char* hex) {
    if (!hex || hex[0] != '#' || strlen(hex) < 7) return C_PUREW;
    int r = (hex_nib(hex[1]) << 4) | hex_nib(hex[2]);
    int g = (hex_nib(hex[3]) << 4) | hex_nib(hex[4]);
    int b = (hex_nib(hex[5]) << 4) | hex_nib(hex[6]);
    return Rgb{(float)r / 255.0f, (float)g / 255.0f, (float)b / 255.0f};
}

unsigned next_u8_cp(const char*& p) {
    unsigned char c = (unsigned char)*p++;
    if (c < 0x80) return c;
    int n = (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
    unsigned cp = n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
    for (int k = 1; k < n && *p; k++) {
        if (((unsigned char)*p & 0xC0) != 0x80) break;
        cp = (cp << 6) | ((unsigned char)*p++ & 0x3F);
    }
    return cp;
}

float cp_advance_em(unsigned cp, bool bold) {
    /* Zero-width combining diacritics */
    if (cp >= 0x0300 && cp <= 0x036F) return 0.0f;
    if (cp == ' ' || cp == '\t') return 0.27f;
    float bw = bold ? 1.03f : 0.97f;
    switch (cp) {
        case 'i': case 'l': case 'I': case '!': case '|':
        case '.': case ',': case ':': case ';': case '\'':
        case 0x00EC: case 0x00ED: case 0x0129: case 0x1EC9: case 0x1ECB: /* ì í ĩ ỉ ị */
            return 0.26f * bw;
        case 't': case 'f': case 'r': case 'j':
        case '(': case ')': case '[': case ']': case '-': case '"':
            return 0.36f * bw;
        case 'm': case 'w':
            return 0.78f * bw;
        case 'M': case 'W':
            return 0.86f * bw;
        case '?':
            return 0.48f * bw;
        default:
            break;
    }
    if ((cp >= 'A' && cp <= 'Z') || cp == 0x0110 || cp == 0x0102 || cp == 0x01A0 || cp == 0x01AF ||
        (cp >= 0x00C0 && cp <= 0x00DE) || (cp >= 0x1EA0 && cp <= 0x1EF8 && (cp % 2 == 0))) {
        return 0.63f * bw;
    }
    return 0.53f * bw;
}

/* Measure exact wrapped Vietnamese/English pixel width & line count for tight subtitle pill */
void measure_wrapped_u8(const char* str, int fpx, bool bold, float max_w, float* out_w, int* out_lines) {
    if (!str || !*str) {
        *out_w = 0.0f;
        *out_lines = 1;
        return;
    }
    const float sp_px = 0.27f * (float)fpx;
    float best_w = 0.0f;
    float cur_w = 0.0f;
    int lines = 1;

    const char* p = str;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r') p++;
        if (!*p) break;
        if (*p == '\n') {
            if (cur_w > best_w) best_w = cur_w;
            cur_w = 0.0f;
            if (lines < 4) lines++;
            p++;
            continue;
        }
        float word_w = 0.0f;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
            unsigned cp = next_u8_cp(p);
            word_w += cp_advance_em(cp, bold) * (float)fpx;
        }
        if (cur_w <= 0.01f) {
            cur_w = word_w;
        } else if (cur_w + sp_px + word_w <= max_w || lines >= 4) {
            cur_w += sp_px + word_w;
        } else {
            if (cur_w > best_w) best_w = cur_w;
            lines++;
            cur_w = word_w;
        }
    }
    if (cur_w > best_w) best_w = cur_w;
    if (best_w > max_w) best_w = max_w;
    *out_w = best_w;
    *out_lines = lines;
}

/* Direct CreateUIColor helpers (NO 16-byte RawUIColor truncation -> 100% GC safe!) */
MonoObject* make_rect(MonoDomain* d, MonoClass* pc, MonoObject* parent, float x, float y,
                      float w, float h, Rgb c, float alpha) {
    MonoObject* p = mono_object_new(d, pc);
    if (!p) return nullptr;
    mono_runtime_object_init(p);
    Set_Property(pc, p, "Name", mono_string_new(d, "psvhTm"));
    Set_Property(pc, p, "X", x);
    Set_Property(pc, p, "Y", y);
    Set_Property(pc, p, "Width", w);
    Set_Property(pc, p, "Height", h);
    Set_Property(pc, p, "BackgroundVisibility", true);
    MonoObject* col = CreateUIColor(c.r, c.g, c.b, alpha);
    if (col) Set_Property_Invoke(pc, p, "BackgroundColor", col);
    if (parent) Widget_Append_Child(parent, p);
    return p;
}

MonoObject* make_container(MonoDomain* d, MonoClass* pc, MonoObject* root, float x = 0.0f, float y = 0.0f) {
    MonoObject* p = mono_object_new(d, pc);
    if (!p) return nullptr;
    mono_runtime_object_init(p);
    Set_Property(pc, p, "Name", mono_string_new(d, "psvhTmLayer"));
    Set_Property(pc, p, "X", x);
    Set_Property(pc, p, "Y", y);
    Set_Property(pc, p, "Width", 1920.0f);
    Set_Property(pc, p, "Height", 1080.0f);
    Set_Property(pc, p, "BackgroundVisibility", false);
    if (root) Widget_Append_Child(root, p);
    return p;
}

MonoObject* make_text(MonoDomain* d, MonoClass* pc, MonoClass* lc, MonoObject* parent, float x,
                      float y, float w, float h, int size, Rgb c, float alpha, const char* text,
                      MonoObject** cell_out, int halign = 0, int max_lines = 1, bool bold = false) {
    float sw = w < 200.0f ? 200.0f : w;
    MonoObject* cell = mono_object_new(d, pc);
    if (!cell) return nullptr;
    if (cell_out) *cell_out = cell;
    mono_runtime_object_init(cell);
    Set_Property(pc, cell, "Name", mono_string_new(d, "psvhTm"));
    Set_Property(pc, cell, "X", x);
    Set_Property(pc, cell, "Y", y);
    Set_Property(pc, cell, "Width", sw);
    Set_Property(pc, cell, "Height", h);
    Set_Property(pc, cell, "BackgroundVisibility", false);
    if (parent) Widget_Append_Child(parent, cell);

    MonoObject* label = mono_object_new(d, lc);
    if (!label) return nullptr;
    mono_runtime_object_init(label);
    Set_Property(lc, label, "Name", mono_string_new(d, "psvhTm"));
    Set_Property(lc, label, "PositionType", 1);
    Set_Property(lc, label, "MarginLeft", 0.0f);
    Set_Property(lc, label, "MarginTop", 0.0f);
    Set_Property(lc, label, "Width", sw);
    Set_Property(lc, label, "Height", h);
    Set_Property(lc, label, "Text", mono_string_new(d, text ? text : ""));
    MonoObject* font = CreateUIFont(size, 0, bold ? 2 : 0);
    if (font) Set_Property_Invoke(lc, label, "Font", font);
    Set_Property(lc, label, "HorizontalAlignment", halign);
    Set_Property(lc, label, "VerticalAlignment", 1);
    Set_Property(lc, label, "FitWidthToText", false);
    Set_Property(lc, label, "FitHeightToText", true);
    Set_Property(lc, label, "NumberOfLines", max_lines);
    Set_Property(lc, label, "EnableThemedTextShadow", true);
    MonoObject* col = CreateUIColor(c.r, c.g, c.b, alpha);
    if (col) Set_Property_Invoke(lc, label, "TextColor", col);
    Widget_Append_Child(cell, label);
    return label;
}

void place(MonoClass* pc, MonoObject* w, float x, float y, float ww, float hh) {
    if (!w) return;
    Set_Property(pc, w, "X", x);
    Set_Property(pc, w, "Y", y);
    Set_Property(pc, w, "Width", ww);
    Set_Property(pc, w, "Height", hh);
}

void place_cell_lbl(MonoClass* pc, MonoClass* lc, MonoObject* cell, MonoObject* lbl,
                    float x, float y, float w, float h, int max_lines) {
    float sw = w < 200.0f ? 200.0f : w;
    if (cell) {
        Set_Property(pc, cell, "X", x);
        Set_Property(pc, cell, "Y", y);
        Set_Property(pc, cell, "Width", sw);
        Set_Property(pc, cell, "Height", h);
    }
    if (lbl) {
        Set_Property(lc, lbl, "Width", sw);
        Set_Property(lc, lbl, "Height", h);
        Set_Property(lc, lbl, "NumberOfLines", max_lines);
    }
}

void remove_widget(MonoClass* wc, MonoObject*& w) {
    if (!w) return;
    static MonoMethod* rm = nullptr;
    if (!rm && wc) rm = mono_class_get_method_from_name(wc, "RemoveFromParent", 0);
    if (rm) {
        MonoObject* exc = nullptr;
        mono_runtime_invoke(rm, w, nullptr, &exc);
    }
    w = nullptr;
}

/* ------------------------------------------------------------- engine sync */

void parse_overlay(const char* t) {
    s.count = 0;
    s.enabled = s.debug = s.editing_remote = false;
    s.sub_active = false;
    for (const char* line = t; line && *line;) {
        const char* nl = strchr(line, '\n');
        size_t len = nl ? (size_t)(nl - line) : strlen(line);
        char buf[1200];
        if (len >= sizeof(buf)) len = sizeof(buf) - 1;
        memcpy(buf, line, len);
        buf[len] = '\0';
        if (!strncmp(buf, "enabled=", 8)) s.enabled = atoi(buf + 8) != 0;
        else if (!strncmp(buf, "debug=", 6)) s.debug = atoi(buf + 6) != 0;
        else if (!strncmp(buf, "editing=", 8)) s.editing_remote = atoi(buf + 8) != 0;
        else if (!strncmp(buf, "qr_seq=", 7)) {
            unsigned seq = (unsigned)strtoul(buf + 7, nullptr, 10);
            if (!s.have_qr_seq) {
                s.last_qr_seq = seq;
                s.have_qr_seq = true;
            } else if (seq != s.last_qr_seq) {
                s.last_qr_seq = seq;
                s.qr_requested_ticks = 325; /* ~25 seconds at 80ms cadence */
            }
        } else if (!strncmp(buf, "sub_cfg=", 8)) {
            char* f[8] = {0};
            int nf = 0;
            char* p = buf + 8;
            f[nf++] = p;
            while (*p && nf < 8) {
                if (*p == '|') { *p = '\0'; f[nf++] = p + 1; }
                p++;
            }
            if (nf >= 7) {
                s.sub_cfg_on = atoi(f[0]) != 0;
                s.sub_cover = atoi(f[1]) != 0;
                s.sub_size = atoi(f[2]);
                if (s.sub_size < 18) s.sub_size = 32;
                s.sub_y = atoi(f[3]);
                s.sub_bg = atoi(f[4]);
                snprintf(s.sub_color, sizeof(s.sub_color), "%s", f[5][0] == '#' ? f[5] : "#FFFFFF");
                s.sub_show_src = atoi(f[6]) != 0;
            }
        } else if (!strncmp(buf, "sub_box=", 8)) {
            sscanf(buf + 8, "%d|%d|%d|%d", &s.sub_bx, &s.sub_by, &s.sub_bw, &s.sub_bh);
        } else if (!strncmp(buf, "sub_text=", 9)) {
            char* f[5] = {0};
            int nf = 0;
            char* p = buf + 9;
            f[nf++] = p;
            while (*p && nf < 4) {
                if (*p == '|') { *p = '\0'; f[nf++] = p + 1; }
                p++;
            }
            if (nf >= 4) {
                s.sub_active = atoi(f[0]) != 0 && f[2][0] != '\0';
                snprintf(s.sub_src_tag, sizeof(s.sub_src_tag), "%s", f[1]);
                snprintf(s.sub_vi, sizeof(s.sub_vi), "%s", f[2]);
                snprintf(s.sub_src, sizeof(s.sub_src), "%s", f[3]);
            }
        } else if (!strncmp(buf, "region=", 7) && s.count < kMax) {
            TmRegion& r = s.r[s.count];
            char* f[8] = {0};
            int nf = 0;
            char* p = buf + 7;
            f[nf++] = p;
            while (*p && nf < 8) {
                if (*p == '|') { *p = '\0'; f[nf++] = p + 1; }
                p++;
            }
            if (nf >= 7) {
                r.id = atoi(f[0]); r.on = atoi(f[1]);
                r.x = atoi(f[2]); r.y = atoi(f[3]); r.w = atoi(f[4]); r.h = atoi(f[5]);
                snprintf(r.name, sizeof(r.name), "%s", f[6]);
                s.count++;
            }
        }
        line = nl ? nl + 1 : nullptr;
    }
}

bool poll_engine() {
    static char body[8192];
    long n = tm_http("GET", "/api/tm/overlay.txt", nullptr, body, sizeof(body));
    s.engine_ok = n > 0 && !strncmp(body, "v1", 2);
    if (s.engine_ok) parse_overlay(body);
    return s.engine_ok;
}

/* ------------------------------------------- Startup & Menu QR Code Card */

void destroy_qr(MonoClass* wc) {
    remove_widget(wc, slot(R_QR_ROOT));
    slot(R_QR_CNT_CELL) = nullptr;
    slot(R_QR_CNT_LBL) = nullptr;
    s.qr_built = false;
    s.qr_built_url[0] = '\0';
    s.qr_last_sec = -1;
}

void build_qr_card(MonoDomain* d, MonoClass* wc, MonoClass* pc, MonoClass* lc,
                   MonoObject* root, const char* url, int secs_left) {
    destroy_qr(wc);
    struct QrBuildTmp {
        PsvhQrMatrix qr;
        uint8_t used[PsvhQrMatrix::SIZE][PsvhQrMatrix::SIZE];
    };
    QrBuildTmp* tmp = (QrBuildTmp*)malloc(sizeof(QrBuildTmp));
    if (!tmp) return;
    memset(tmp, 0, sizeof(QrBuildTmp));
    if (!psvh_qr_encode(url, &tmp->qr)) {
        free(tmp);
        return;
    }

    /* CRITICAL: Build qroot DETACHED (parent = nullptr) first and pin it in slot(R_QR_ROOT)
     * immediately, then attach to live SceShellUI RootWidget in ONE single atomic call at the end! */
    MonoObject* qroot = make_container(d, pc, nullptr, 0.0f, 0.0f);
    if (!qroot) {
        free(tmp);
        return;
    }
    slot(R_QR_ROOT) = qroot;

    const float cw = 464.0f, ch = 504.0f;
    const float cx = 1920.0f - cw - 36.0f;
    const float cy = 36.0f;

    /* Quiet graphite card + 1px hairline border + header */
    make_rect(d, pc, qroot, cx - 1.0f, cy - 1.0f, cw + 2.0f, ch + 2.0f, C_LINE, 0.12f);
    make_rect(d, pc, qroot, cx, cy, cw, ch, C_CARD, 0.97f);
    make_rect(d, pc, qroot, cx, cy, cw, 80.0f, C_HEAD, 1.0f);
    make_rect(d, pc, qroot, cx, cy + 80.0f, cw, 1.0f, C_LINE, 0.10f);

    make_text(d, pc, lc, qroot, cx + 20.0f, cy + 14.0f, cw - 40.0f, 28.0f, 22,
              C_WHITE, 1.0f, "PSVietHoa · Cấu hình trên điện thoại", nullptr, 1, 1, true);
    make_text(d, pc, lc, qroot, cx + 20.0f, cy + 44.0f, cw - 40.0f, 24.0f, 17,
              C_MUTED, 1.0f, "Quét mã QR để chọn 223 game Việt hóa và nhập API key", nullptr, 1, 1, false);

    /* Crisp white quiet-zone square + 2D merged dark QR rectangles (~175 rects vs ~440) */
    const float mod_px = 6.5f;
    const float grid_px = (float)PsvhQrMatrix::SIZE * mod_px; /* 240.5 px */
    const float pad_px = 18.0f;
    const float box_px = grid_px + pad_px * 2.0f;
    const float bx = cx + (cw - box_px) * 0.5f;
    const float by = cy + 100.0f;

    make_rect(d, pc, qroot, bx, by, box_px, box_px, C_PUREW, 1.0f);
    const float gx0 = bx + pad_px;
    const float gy0 = by + pad_px;
    for (int r = 0; r < PsvhQrMatrix::SIZE; r++) {
        for (int c = 0; c < PsvhQrMatrix::SIZE; c++) {
            if (tmp->used[r][c] || !tmp->qr.get(r, c)) continue;
            int c1 = c + 1;
            while (c1 < PsvhQrMatrix::SIZE && !tmp->used[r][c1] && tmp->qr.get(r, c1)) c1++;
            int r1 = r + 1;
            while (r1 < PsvhQrMatrix::SIZE) {
                bool full_row = true;
                for (int cc = c; cc < c1; cc++) {
                    if (tmp->used[r1][cc] || !tmp->qr.get(r1, cc)) { full_row = false; break; }
                }
                if (!full_row) break;
                r1++;
            }
            for (int rr = r; rr < r1; rr++)
                for (int cc = c; cc < c1; cc++)
                    tmp->used[rr][cc] = 1;
            make_rect(d, pc, qroot,
                      gx0 + (float)c * mod_px,
                      gy0 + (float)r * mod_px,
                      (float)(c1 - c) * mod_px + 0.25f,
                      (float)(r1 - r) * mod_px + 0.25f,
                      C_PUREB, 1.0f);
        }
    }
    free(tmp);

    const float uy = by + box_px + 16.0f;
    make_text(d, pc, lc, qroot, cx + 16.0f, uy, cw - 32.0f, 32.0f, 22,
              C_GOLD, 1.0f, url, nullptr, 1, 1, true);

    char cnt[128];
    snprintf(cnt, sizeof(cnt), "Tự ẩn sau %ds  ·  ○ Đóng  ·  L1+R1 Mở menu", secs_left);
    slot(R_QR_CNT_LBL) = make_text(d, pc, lc, qroot, cx + 16.0f, uy + 36.0f, cw - 32.0f, 28.0f, 17,
                                   C_MUTED, 1.0f, cnt, &slot(R_QR_CNT_CELL), 1, 1, false);

    /* Single atomic append to live RootWidget after all children are ready */
    Widget_Append_Child(root, qroot);

    snprintf(s.qr_built_url, sizeof(s.qr_built_url), "%s", url);
    s.qr_last_sec = secs_left;
    s.qr_built = true;
    LOG_INFO("psvh_tm: built QR card (%s)", url);
}

/* ------------------------------------------- Persistent TV Subtitle Layer */

void destroy_sub(MonoClass* wc) {
    remove_widget(wc, slot(R_SUB_ROOT));
    slot(R_SUB_BG) = nullptr;
    slot(R_SUB_BAR) = nullptr;
    slot(R_SUB_MAIN_CELL) = nullptr;
    slot(R_SUB_MAIN_LBL) = nullptr;
    slot(R_SUB_SRC_CELL) = nullptr;
    slot(R_SUB_SRC_LBL) = nullptr;
    s.sub_built = false;
    s.applied_sub_vis = false;
    s.applied_vi[0] = '\0';
    s.applied_src[0] = '\0';
    s.applied_sub_size = 0;
    s.applied_sub_bg = -1;
    s.applied_sub_color[0] = '\0';
}

void ensure_sub_built(MonoDomain* d, MonoClass* pc, MonoClass* lc, MonoObject* root) {
    if (s.sub_built && slot(R_SUB_ROOT)) return;
    MonoObject* sroot = make_container(d, pc, nullptr, kOffscreen, 0.0f);
    if (!sroot) return;
    slot(R_SUB_ROOT) = sroot;
    slot(R_SUB_BG) = make_rect(d, pc, sroot, 240.0f, 890.0f, 1440.0f, 96.0f, C_CARD, 0.78f);
    slot(R_SUB_BAR) = make_rect(d, pc, sroot, 240.0f, 890.0f, 4.0f, 96.0f, C_GOLD, 0.95f);
    slot(R_SUB_SRC_LBL) = make_text(d, pc, lc, sroot, kOffscreen, 0.0f, 1360.0f, 34.0f, 22,
                                    C_MUTED, 0.90f, "", &slot(R_SUB_SRC_CELL), 1, 2, false);
    slot(R_SUB_MAIN_LBL) = make_text(d, pc, lc, sroot, 260.0f, 900.0f, 1400.0f, 80.0f, 32,
                                     C_PUREW, 1.0f, "", &slot(R_SUB_MAIN_CELL), 1, 4, true);
    Widget_Append_Child(root, sroot);
    s.applied_sub_size = 32;
    s.applied_sub_bg = 78;
    snprintf(s.applied_sub_color, sizeof(s.applied_sub_color), "#FFFFFF");
    s.applied_sub_vis = false;
    s.sub_built = true;
}

void update_sub_ui(MonoDomain* d, MonoClass* pc, MonoClass* lc, MonoObject* root, bool hide_for_overlay) {
    bool want = !hide_for_overlay && s.engine_ok && s.enabled && s.sub_cfg_on && s.sub_active && s.sub_vi[0];
    if (!want) {
        if (s.sub_built && s.applied_sub_vis && slot(R_SUB_ROOT)) {
            Set_Property(pc, slot(R_SUB_ROOT), "X", kOffscreen);
            s.applied_sub_vis = false;
        }
        return;
    }

    ensure_sub_built(d, pc, lc, root);
    if (!s.sub_built) return;

    int fpx = s.sub_size >= 18 ? s.sub_size : 32;
    if (fpx > 56) fpx = 56;
    if (fpx != s.applied_sub_size) {
        MonoObject* f_main = CreateUIFont(fpx, 0, 2);
        if (f_main && slot(R_SUB_MAIN_LBL)) Set_Property_Invoke(lc, slot(R_SUB_MAIN_LBL), "Font", f_main);
        int spx = fpx * 70 / 100;
        if (spx < 16) spx = 16;
        MonoObject* f_src = CreateUIFont(spx, 0, 0);
        if (f_src && slot(R_SUB_SRC_LBL)) Set_Property_Invoke(lc, slot(R_SUB_SRC_LBL), "Font", f_src);
        s.applied_sub_size = fpx;
    }

    int bg_pct = s.sub_bg < 0 ? 0 : (s.sub_bg > 100 ? 100 : s.sub_bg);
    if (bg_pct != s.applied_sub_bg && slot(R_SUB_BG)) {
        MonoObject* bc = CreateUIColor(C_CARD.r, C_CARD.g, C_CARD.b, (float)bg_pct / 100.0f);
        if (bc) Set_Property_Invoke(pc, slot(R_SUB_BG), "BackgroundColor", bc);
        s.applied_sub_bg = bg_pct;
    }

    if (strcmp(s.sub_color, s.applied_sub_color) != 0 && slot(R_SUB_MAIN_LBL)) {
        Rgb tc = parse_hex_rgb(s.sub_color);
        MonoObject* col = CreateUIColor(tc.r, tc.g, tc.b, 1.0f);
        if (col) Set_Property_Invoke(lc, slot(R_SUB_MAIN_LBL), "TextColor", col);
        snprintf(s.applied_sub_color, sizeof(s.applied_sub_color), "%s", s.sub_color);
    }

    bool has_src = s.sub_show_src && s.sub_src[0] != '\0' && strcmp(s.sub_src, s.sub_vi) != 0;
    const char* src_txt = has_src ? s.sub_src : "";

    if (strcmp(s.sub_vi, s.applied_vi) != 0 && slot(R_SUB_MAIN_LBL)) {
        Set_Property(lc, slot(R_SUB_MAIN_LBL), "Text", mono_string_new(d, s.sub_vi));
        snprintf(s.applied_vi, sizeof(s.applied_vi), "%s", s.sub_vi);
    }
    if (strcmp(src_txt, s.applied_src) != 0 && slot(R_SUB_SRC_LBL)) {
        Set_Property(lc, slot(R_SUB_SRC_LBL), "Text", mono_string_new(d, src_txt));
        snprintf(s.applied_src, sizeof(s.applied_src), "%s", src_txt);
    }

    /* Tight text-hugging layout: background box ONLY wraps the translated Vietnamese text
     * ("viền chỉ cần to bằng chữ việt hóa thôi") in BOTH cover mode and cinema bar mode! */
    int spx = fpx * 70 / 100;
    if (spx < 16) spx = 16;

    float max_wrap_w = 1360.0f;
    if (s.sub_cover && s.sub_bw >= 260) {
        /* Allow natural wrapping near region width, but never stretch background wider than the text */
        float cw = (float)s.sub_bw + 80.0f;
        if (cw < 520.0f) cw = 520.0f;
        if (cw > 1380.0f) cw = 1380.0f;
        max_wrap_w = cw;
    }

    float vi_w = 0.0f;
    int nlines = 1;
    measure_wrapped_u8(s.sub_vi, fpx, true, max_wrap_w, &vi_w, &nlines);

    float src_w = 0.0f;
    int src_lines = 1;
    if (has_src) {
        measure_wrapped_u8(src_txt, spx, false, max_wrap_w, &src_w, &src_lines);
        if (src_lines > 2) src_lines = 2;
    }

    float content_w = (has_src && src_w > vi_w) ? src_w : vi_w;
    if (content_w < 28.0f) content_w = 28.0f;

    const float pad_x = (float)fpx * 0.36f < 10.0f ? 10.0f : (float)fpx * 0.36f;
    const float pad_y = (float)fpx * 0.16f < 4.0f ? 4.0f : (float)fpx * 0.16f;
    const float line_h = (float)fpx * 1.18f;
    const float main_h = (float)nlines * line_h;
    const float src_h = has_src ? ((float)src_lines * ((float)spx * 1.18f) + 3.0f) : 0.0f;

    float box_w = content_w + pad_x * 2.0f;
    if (box_w > 1760.0f) box_w = 1760.0f;
    float box_h = main_h + src_h + pad_y * 2.0f;

    float box_cx = 960.0f;
    float box_y = 900.0f;
    if (s.sub_cover && s.sub_bw >= 24) {
        box_cx = (float)s.sub_bx + (float)s.sub_bw * 0.5f;
        float det_cy = (float)s.sub_by + (float)(s.sub_bh > 12 ? s.sub_bh : 40) * 0.5f;
        box_y = det_cy - box_h * 0.5f;
    } else {
        float target_bottom = (float)(s.sub_y > 150 ? s.sub_y : 928) + 42.0f;
        if (target_bottom > 1054.0f) target_bottom = 1054.0f;
        box_y = target_bottom - box_h;
    }

    float box_x = box_cx - box_w * 0.5f;
    if (box_x < 24.0f) { box_x = 24.0f; box_cx = box_x + box_w * 0.5f; }
    if (box_x + box_w > 1896.0f) { box_x = 1896.0f - box_w; box_cx = box_x + box_w * 0.5f; }
    if (box_y < 24.0f) box_y = 24.0f;
    if (box_y + box_h > 1060.0f) box_y = 1060.0f - box_h;

    place(pc, slot(R_SUB_BG), box_x, box_y, box_w, box_h);
    /* Hide accent side bar for a clean, tight native subtitle box & zero per-tick UIColor alloc */
    place(pc, slot(R_SUB_BAR), kOffscreen, 0.0f, 2.0f, 10.0f);

    /* Center label cells on box_cx with +36px slack so short words (<200px) stay dead-center
     * inside their tight pill and 1-line strings never wrap prematurely */
    float lbl_w = content_w + 36.0f;
    if (lbl_w < 220.0f) lbl_w = 220.0f;
    if (lbl_w > max_wrap_w + 36.0f) lbl_w = max_wrap_w + 36.0f;
    float lbl_x = box_cx - lbl_w * 0.5f;

    if (has_src) {
        place_cell_lbl(pc, lc, slot(R_SUB_SRC_CELL), slot(R_SUB_SRC_LBL),
                       lbl_x, box_y + pad_y - 1.0f, lbl_w, src_h + 4.0f, src_lines + 1);
    } else {
        place_cell_lbl(pc, lc, slot(R_SUB_SRC_CELL), slot(R_SUB_SRC_LBL),
                       kOffscreen, 0.0f, 220.0f, 28.0f, 1);
    }
    place_cell_lbl(pc, lc, slot(R_SUB_MAIN_CELL), slot(R_SUB_MAIN_LBL),
                   lbl_x, box_y + pad_y + src_h - 1.0f, lbl_w, main_h + 6.0f, nlines + 1);

    if (!s.applied_sub_vis) {
        Set_Property(pc, slot(R_SUB_ROOT), "X", 0.0f);
        s.applied_sub_vis = true;
    }
}

/* ------------------------------------------------------- debug frames */

unsigned dbg_signature() {
    unsigned h = 2166136261u;
    auto mix = [&](int v) { h = (h ^ (unsigned)v) * 16777619u; };
    mix(s.enabled); mix(s.debug); mix(s.count);
    for (int i = 0; i < s.count; i++) {
        mix(s.r[i].on); mix(s.r[i].x); mix(s.r[i].y); mix(s.r[i].w); mix(s.r[i].h);
        for (const char* c = s.r[i].name; *c; c++) mix(*c);
    }
    return h;
}

void add_dashes(MonoDomain* d, MonoClass* pc, MonoObject* parent, const TmRegion& r,
                Rgb c, float dash, float gap, float th) {
    const float x0 = (float)r.x, y0 = (float)r.y, x1 = (float)(r.x + r.w), y1 = (float)(r.y + r.h);
    for (float x = x0; x < x1; x += dash + gap) {
        float w = (x + dash > x1) ? x1 - x : dash;
        make_rect(d, pc, parent, x, y0, w, th, c, 0.9f);
        make_rect(d, pc, parent, x, y1 - th, w, th, c, 0.9f);
    }
    for (float y = y0 + th; y < y1 - th; y += dash + gap) {
        float h = (y + dash > y1 - th) ? (y1 - th) - y : dash;
        make_rect(d, pc, parent, x0, y, th, h, c, 0.9f);
        make_rect(d, pc, parent, x1 - th, y, th, h, c, 0.9f);
    }
}

void build_debug(MonoDomain* d, MonoClass* pc, MonoClass* lc, MonoObject* root) {
    MonoObject* droot = make_container(d, pc, nullptr);
    if (!droot) return;
    slot(R_DBG) = droot;
    for (int i = 0; i < s.count; i++) {
        const TmRegion& r = s.r[i];
        if (!r.on) continue;
        float perim = 2.0f * (float)(r.w + r.h);
        float dash = perim > 2000.0f ? 48.0f : 30.0f, gap = dash * 0.55f;
        add_dashes(d, pc, droot, r, C_WHITE, dash, gap, 3.0f);
        float ly = r.y >= 34 ? (float)r.y - 32.0f : (float)(r.y + r.h + 4);
        make_text(d, pc, lc, droot, (float)r.x, ly, 600.0f, 30.0f, 22, C_WHITE, 1.0f, r.name, nullptr);
    }
    Widget_Append_Child(root, droot);
}

/* ------------------------------------------------------------ editor */

void clamp(TmRegion& r) {
    if (r.w < 24) r.w = 24;
    if (r.h < 24) r.h = 24;
    if (r.w > 1920) r.w = 1920;
    if (r.h > 1080) r.h = 1080;
    if (r.x < 0) r.x = 0;
    if (r.y < 0) r.y = 0;
    if (r.x + r.w > 1920) r.x = 1920 - r.w;
    if (r.y + r.h > 1080) r.y = 1080 - r.h;
}

void place_selected(MonoClass* pc) {
    if (s.sel < 0 || s.sel >= s.ecount) return;
    const TmRegion& r = s.e[s.sel];
    const float x = (float)r.x, y = (float)r.y, w = (float)r.w, h = (float)r.h, t = 4.0f;
    place(pc, slot(R_FILL), x, y, w, h);
    place(pc, slot(R_EDGE0 + 0), x, y, w, t);
    place(pc, slot(R_EDGE0 + 1), x, y + h - t, w, t);
    place(pc, slot(R_EDGE0 + 2), x, y, t, h);
    place(pc, slot(R_EDGE0 + 3), x + w - t, y, t, h);
    const float hs = 16.0f, o = hs / 2.0f;
    place(pc, slot(R_HANDLE0 + 0), x - o, y - o, hs, hs);
    place(pc, slot(R_HANDLE0 + 1), x + w - o, y - o, hs, hs);
    place(pc, slot(R_HANDLE0 + 2), x - o, y + h - o, hs, hs);
    place(pc, slot(R_HANDLE0 + 3), x + w - o, y + h - o, hs, hs);
    float cy = y >= 40 ? y - 38.0f : y + h + 4.0f;
    place(pc, slot(R_CHIP), x, cy, 300.0f, 34.0f);
    place(pc, slot(R_CHIP_CELL), x + 10.0f, cy + 3.0f, 280.0f, 30.0f);
}

void destroy_editor(MonoClass* wc) {
    /* Single atomic RemoveFromParent on the editor container slot(R_OTHERS) */
    remove_widget(wc, slot(R_OTHERS));
    static const int kClear[] = {
        R_BAR, R_BAR_CELL0, R_BAR_CELL1, R_BAR_CELL2,
        R_BAR_LBL0, R_BAR_LBL1, R_BAR_LBL2,
        R_FILL, R_EDGE0, R_EDGE0 + 1, R_EDGE0 + 2, R_EDGE0 + 3,
        R_HANDLE0, R_HANDLE0 + 1, R_HANDLE0 + 2, R_HANDLE0 + 3,
        R_CHIP, R_CHIP_CELL, R_CHIP_LBL
    };
    for (unsigned i = 0; i < sizeof(kClear) / sizeof(kClear[0]); i++)
        slot(kClear[i]) = nullptr;
    s.edit_built = false;
}

void build_editor(MonoDomain* d, MonoClass* wc, MonoClass* pc, MonoClass* lc, MonoObject* root) {
    destroy_editor(wc);
    /* Build ALL editor widgets inside detached container eroot first, then attach in 1 atomic call! */
    MonoObject* eroot = make_container(d, pc, nullptr);
    if (!eroot) return;
    slot(R_OTHERS) = eroot;
    for (int i = 0; i < s.ecount; i++) {
        if (i == s.sel) continue;
        const TmRegion& r = s.e[i];
        make_rect(d, pc, eroot, (float)r.x, (float)r.y, (float)r.w, 2.0f, C_WHITE, 0.8f);
        make_rect(d, pc, eroot, (float)r.x, (float)(r.y + r.h - 2), (float)r.w, 2.0f, C_WHITE, 0.8f);
        make_rect(d, pc, eroot, (float)r.x, (float)r.y, 2.0f, (float)r.h, C_WHITE, 0.8f);
        make_rect(d, pc, eroot, (float)(r.x + r.w - 2), (float)r.y, 2.0f, (float)r.h, C_WHITE, 0.8f);
        make_text(d, pc, lc, eroot, (float)r.x, (float)(r.y + 4), 400.0f, 28.0f, 20,
                  C_WHITE, 1.0f, r.name, nullptr);
    }
    const float bx = 330.0f, by = 16.0f, bw = 1260.0f, bh = 118.0f;
    slot(R_BAR) = make_rect(d, pc, eroot, bx, by, bw, bh, C_CARD, 0.94f);
    if (s.sel < 0 || s.sel >= s.ecount) s.sel = 0;
    char title[160];
    if (s.ecount > 0)
        snprintf(title, sizeof(title), "%s — %s (%d/%d)",
                 PSVH_T("Chỉnh vùng đọc chữ", "Edit read region"), s.e[s.sel].name, s.sel + 1, s.ecount);
    else
        snprintf(title, sizeof(title), "%s", PSVH_T("Chưa có vùng — bấm △ để thêm", "No region — press △ to add one"));
    slot(R_BAR_LBL0) = make_text(d, pc, lc, eroot, bx + 24.0f, by + 10.0f, bw - 48.0f, 36.0f, 28,
                                 C_GOLD, 1.0f, title, &slot(R_BAR_CELL0));
    slot(R_BAR_LBL1) = make_text(
        d, pc, lc, eroot, bx + 24.0f, by + 48.0f, bw - 48.0f, 30.0f, 22, C_WHITE, 1.0f,
        PSVH_T("D-pad: di chuyển   ·   Giữ R2 + D-pad: đổi cỡ   ·   L1 / R1: đổi vùng",
               "D-pad: move   ·   Hold R2 + D-pad: resize   ·   L1 / R1: switch region"),
        &slot(R_BAR_CELL1));
    slot(R_BAR_LBL2) = make_text(
        d, pc, lc, eroot, bx + 24.0f, by + 80.0f, bw - 48.0f, 30.0f, 22, C_WHITE, 1.0f,
        PSVH_T("△ Thêm vùng   ·   □ Xoá vùng   ·   × Lưu (Xong)   ·   ○ Huỷ",
               "△ Add   ·   □ Delete   ·   × Save (Done)   ·   ○ Cancel"),
        &slot(R_BAR_CELL2));

    if (s.ecount > 0) {
        slot(R_FILL) = make_rect(d, pc, eroot, 0, 0, 10, 10, C_GREEN, 0.14f);
        for (int i = 0; i < 4; i++) slot(R_EDGE0 + i) = make_rect(d, pc, eroot, 0, 0, 10, 10, C_GREEN, 1.0f);
        for (int i = 0; i < 4; i++) slot(R_HANDLE0 + i) = make_rect(d, pc, eroot, 0, 0, 10, 10, C_GREEN, 1.0f);
        slot(R_CHIP) = make_rect(d, pc, eroot, 0, 0, 300, 34, C_GREEN, 1.0f);
        slot(R_CHIP_LBL) = make_text(d, pc, lc, eroot, 0, 0, 280.0f, 30.0f, 22, C_WHITE, 1.0f,
                                     s.e[s.sel].name, &slot(R_CHIP_CELL));
        place_selected(pc);
    }
    Widget_Append_Child(root, eroot);
    s.edit_built = true;
    s.built_sel = s.sel;
    s.built_count = s.ecount;
}

void editor_load_from_engine() {
    s.ecount = s.count;
    memcpy(s.e, s.r, sizeof(s.e));
    if (s.sel >= s.ecount) s.sel = s.ecount - 1;
    if (s.sel < 0) s.sel = 0;
}

void open_editor(const char* src) {
    if (!poll_engine()) return;
    s.open = true;
    s.open_requested = false;
    s.wait_release = true;
    s.sel = 0;
    s.hold_ticks = 0;
    editor_load_from_engine();
    tm_http("POST", "/api/tm/overlay/edit", "1", nullptr, 0);
    LOG_INFO("psvh_tm: mo trinh chinh vung (%d vung, tu %s)", s.ecount, src ? src : "?");
}

void close_editor(MonoClass* wc, bool save) {
    char tmp[64];
    if (save) {
        for (int i = 0; i < s.ecount; i++) {
            char b[96];
            snprintf(b, sizeof(b), "%d|%d|%d|%d|%d", s.e[i].id, s.e[i].x, s.e[i].y, s.e[i].w, s.e[i].h);
            tm_http("POST", "/api/tm/overlay/region", b, tmp, sizeof(tmp));
        }
    }
    if (tm_http("POST", "/api/tm/overlay/edit", "0", tmp, sizeof(tmp)) < 0)
        tm_http("POST", "/api/tm/overlay/edit", "0", tmp, sizeof(tmp));
    destroy_editor(wc);
    s.open = false;
    s.open_requested = false;
    s.editing_remote = false;
    s.dbg_sig = 0;
    s.poll_wait = 4;
    s.reopen_cooldown = 15;
    LOG_INFO("psvh_tm: dong trinh chinh vung (%s)", save ? "luu" : "huy");
}

}  // namespace

void psvh_tm_overlay_bind_roots(PsvhTmRoots* roots) {
    if (!roots) return;
    memset(roots, 0, sizeof(*roots));
    s_roots = roots;
    if (!s.boot_qr_done) {
        s.boot_qr_done = true;
        s.qr_requested_ticks = 312; /* Show startup QR card for ~24 seconds on boot */
    }
}

void psvh_tm_overlay_request_editor() { s.open_requested = true; }

void psvh_tm_overlay_request_qr(int seconds) {
    if (seconds < 5) seconds = 5;
    if (seconds > 120) seconds = 120;
    s.qr_requested_ticks = seconds * 13;
}

bool psvh_tm_overlay_is_open() { return s.open; }

bool psvh_tm_overlay_wants_home_root() {
    return (s.qr_ticks > 0 || s.qr_requested_ticks > 0);
}

void psvh_tm_overlay_destroy(MonoClass* widget_class) {
    if (!s_roots) return;
    remove_widget(widget_class, slot(R_DBG));
    s.dbg_built = false;
    s.dbg_sig = 0;
    destroy_sub(widget_class);
    destroy_qr(widget_class);
    destroy_editor(widget_class);
}

bool psvh_tm_overlay_tick(MonoDomain* domain, MonoClass* widget_class, MonoClass* panel_class,
                          MonoClass* label_class, MonoObject* root_widget, bool menu_open,
                          const char* ps5_ip, int web_port, bool in_game) {
    if (!s_roots) return false;

    if (s.qr_requested_ticks > 0) {
        s.qr_ticks = s.qr_requested_ticks;
        s.qr_requested_ticks = 0;
    }

    if (!root_widget) {
        if (s.dbg_built || s.edit_built || s.sub_built || s.qr_built)
            psvh_tm_overlay_destroy(widget_class);
        s.open = false;
        return false;
    }

    PsvhPadState pad;
    bool pad_ok = psvh_pad_poll(&pad);

    /* --- 1. Startup & Menu QR Code Card (works on BOTH PS5 Home Screen & In-Game!) --- */
    if (s.qr_ticks > 0) {
        if (pad_ok && !menu_open && !s.open && (pad.pressed & PSVH_PAD_CIRCLE)) {
            s.qr_ticks = 0;
            destroy_qr(widget_class);
        } else {
            s.qr_ticks--;
            const char* ip = (ps5_ip && ps5_ip[0] && strcmp(ps5_ip, "Offline") != 0) ? ps5_ip : "127.0.0.1";
            int port = (web_port > 0) ? web_port : 8386;
            char url[96];
            snprintf(url, sizeof(url), "http://%s:%d/#translate", ip, port);
            int secs = (s.qr_ticks + 12) / 13;
            if (!s.qr_built || strcmp(url, s.qr_built_url) != 0) {
                build_qr_card(domain, widget_class, panel_class, label_class, root_widget, url, secs);
            } else if (secs != s.qr_last_sec && slot(R_QR_CNT_LBL)) {
                char cnt[128];
                snprintf(cnt, sizeof(cnt), "Tự ẩn sau %ds  ·  ○ Đóng  ·  L1+R1 Mở menu", secs);
                Set_Property(label_class, slot(R_QR_CNT_LBL), "Text", mono_string_new(domain, cnt));
                s.qr_last_sec = secs;
            }
            if (s.qr_ticks == 0) destroy_qr(widget_class);
        }
    } else if (s.qr_built) {
        destroy_qr(widget_class);
    }

    /* On Home Screen (not in-game), only the QR card runs */
    if (!in_game) {
        if (s.dbg_built) { remove_widget(widget_class, slot(R_DBG)); s.dbg_built = false; }
        if (s.sub_built) destroy_sub(widget_class);
        if (s.edit_built) destroy_editor(widget_class);
        s.open = false;
        return false;
    }

    if (s.reopen_cooldown > 0) s.reopen_cooldown--;

    if (s.open_requested && !s.open && !menu_open) {
        s.open_requested = false;
        open_editor("menu");
    }

    /* Poll engine ~3-4 times/sec when active (<300ms subtitle latency), and back off
     * to ~1.6s when engine is stopped so normal gameplay has zero stall. */
    if (!s.open && --s.poll_wait <= 0) {
        poll_engine();
        s.poll_wait = !s.engine_ok ? 20 : ((s.enabled && s.sub_cfg_on) ? 4 : 10);
        if (s.engine_ok && s.editing_remote && !menu_open && s.reopen_cooldown <= 0)
            open_editor("web");
    } else if (s.open && --s.poll_wait <= 0) {
        s.poll_wait = 20;
        static char body[8192];
        if (tm_http("GET", "/api/tm/overlay.txt", nullptr, body, sizeof(body)) > 0 &&
            strstr(body, "editing=0")) {
            destroy_editor(widget_class);
            s.open = false;
            s.dbg_sig = 0;
        }
    }

    /* --- 2. Update On-TV Vietnamese Subtitle Overlay --- */
    update_sub_ui(domain, panel_class, label_class, root_widget, menu_open || s.open);

    /* --- 3. Region Editor Shortcut (L3+R3 1s) & Controls --- */
    if (pad_ok && !s.open && !menu_open && s.engine_ok && s.reopen_cooldown <= 0) {
        const uint32_t combo = PSVH_PAD_L3 | PSVH_PAD_R3;
        if ((pad.held & combo) == combo) {
            s.combo_since++;
            if (!s.combo_fired && s.combo_since >= 20) {
                s.combo_fired = true;
                open_editor("L3+R3");
            }
        } else {
            s.combo_since = 0;
            s.combo_fired = false;
        }
    }

    if (s.open) {
        if (s.dbg_built) {
            remove_widget(widget_class, slot(R_DBG));
            s.dbg_built = false;
        }
        if (!s.edit_built) build_editor(domain, widget_class, panel_class, label_class, root_widget);
        if (!pad_ok || menu_open) return true;
        if (s.wait_release) {
            if ((pad.held & (PSVH_PAD_CROSS | PSVH_PAD_CIRCLE)) == 0) s.wait_release = false;
            return true;
        }

        if (pad.pressed & PSVH_PAD_CROSS) { close_editor(widget_class, true); return false; }
        if (pad.pressed & PSVH_PAD_CIRCLE) { close_editor(widget_class, false); return false; }

        bool rebuild = false;
        if (s.ecount > 0 && (pad.pressed & PSVH_PAD_R1)) { s.sel = (s.sel + 1) % s.ecount; rebuild = true; }
        if (s.ecount > 0 && (pad.pressed & PSVH_PAD_L1)) { s.sel = (s.sel + s.ecount - 1) % s.ecount; rebuild = true; }
        if (pad.pressed & PSVH_PAD_TRIANGLE) {
            if (s.ecount < kMax) {
                char b[96], tmp[32];
                int y = 860 - 60 * s.ecount;
                if (y < 40) y = 40;
                snprintf(b, sizeof(b), "320|%d|1280|150|%s %d", y, PSVH_T("Vùng", "Region"), s.ecount + 1);
                TmRegion keep[kMax];
                int kc = s.ecount;
                memcpy(keep, s.e, sizeof(keep));
                tm_http("POST", "/api/tm/overlay/add", b, tmp, sizeof(tmp));
                poll_engine();
                editor_load_from_engine();
                for (int i = 0; i < kc && i < s.ecount; i++) s.e[i] = keep[i];
                s.sel = s.ecount - 1;
                rebuild = true;
            }
        }
        if ((pad.pressed & PSVH_PAD_SQUARE) && s.ecount > 0) {
            char b[16], tmp[32];
            snprintf(b, sizeof(b), "%d", s.e[s.sel].id);
            TmRegion keep[kMax];
            int kc = 0;
            for (int i = 0; i < s.ecount; i++) if (i != s.sel) keep[kc++] = s.e[i];
            tm_http("POST", "/api/tm/overlay/del", b, tmp, sizeof(tmp));
            poll_engine();
            editor_load_from_engine();
            for (int i = 0; i < kc && i < s.ecount; i++) s.e[i] = keep[i];
            rebuild = true;
        }
        if (rebuild || s.built_sel != s.sel || s.built_count != s.ecount) {
            build_editor(domain, widget_class, panel_class, label_class, root_widget);
            return true;
        }

        const uint32_t dpad = pad.held & (PSVH_PAD_UP | PSVH_PAD_DOWN | PSVH_PAD_LEFT | PSVH_PAD_RIGHT);
        if (dpad && s.ecount > 0) {
            s.hold_ticks++;
            int step = s.hold_ticks > 30 ? 18 : s.hold_ticks > 10 ? 8 : 3;
            int dx = ((dpad & PSVH_PAD_RIGHT) ? step : 0) - ((dpad & PSVH_PAD_LEFT) ? step : 0);
            int dy = ((dpad & PSVH_PAD_DOWN) ? step : 0) - ((dpad & PSVH_PAD_UP) ? step : 0);
            TmRegion& r = s.e[s.sel];
            if (pad.held & PSVH_PAD_R2) { r.w += dx; r.h += dy; }
            else { r.x += dx; r.y += dy; }
            clamp(r);
            place_selected(panel_class);
        } else {
            s.hold_ticks = 0;
        }
        return true;
    }

    /* --- 4. Debug Region Outlines --- */
    bool want_dbg = s.engine_ok && s.debug && !menu_open;
    unsigned sig = want_dbg ? dbg_signature() : 0;
    if (!want_dbg) {
        if (s.dbg_built) {
            remove_widget(widget_class, slot(R_DBG));
            s.dbg_built = false;
            s.dbg_sig = 0;
        }
    } else if (!s.dbg_built || sig != s.dbg_sig) {
        remove_widget(widget_class, slot(R_DBG));
        build_debug(domain, panel_class, label_class, root_widget);
        s.dbg_built = slot(R_DBG) != nullptr;
        s.dbg_sig = sig;
    }
    return false;
}
