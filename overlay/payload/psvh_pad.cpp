/* PSVIETHOA: xem psvh_pad.hpp. */
#include "psvh_pad.hpp"
#include "psvh_cheat_menu.hpp"

#include "../common/bootstrap.h"
#include "../common/log.h"

#include <cstdlib>
#include <cstring>

extern PayloadBootstrapArgs g_bargs;

extern "C" long __syscall(long num, ...);

/* FreeBSD: SYS_clock_gettime = 232, CLOCK_MONOTONIC = 4. */
#define PSVH_SYS_CLOCK_GETTIME 232
#define PSVH_CLOCK_MONOTONIC 4

typedef int (*pad_init_t)(void);
typedef int (*pad_open_t)(int user_id, int type, int index, void* param);
typedef int (*pad_close_t)(int handle);
typedef int (*pad_read_state_t)(int handle, void* data);
typedef int (*get_fg_user_t)(int* user_id);
typedef int (*pad_get_handle_t)(int user_id, int type, int index);
typedef int (*pad_set_focus_t)(int32_t pid);
typedef int (*pad_set_priv_t)(int32_t priv);
typedef int (*fn_getpid_t)(void);

/* scePadOpen khi tay cam da duoc mo trong cung tien trinh. */
#define PSVH_PAD_ERR_ALREADY_OPENED 0x80920004u

static int s_handle = -1;
static uint32_t s_prev_held = 0;
static bool s_warned = false;
static int s_fail_streak = 0; /* so lan doc hong lien tiep */

void psvh_pad_set_game_block(bool block) {
    /* KHONG dung SIGSTOP tren PS5: watchdog GPU se bao loi app CE-108255 sau ~10 giay. */
    (void)block;
}

static uint64_t now_ms() {
    struct {
        long tv_sec;
        long tv_nsec;
    } ts = {0, 0};
    if (__syscall(PSVH_SYS_CLOCK_GETTIME, PSVH_CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000);
}

static bool open_pad() {
    pad_init_t pad_init = (pad_init_t)g_bargs.scePadInit;
    pad_open_t pad_open = (pad_open_t)g_bargs.scePadOpen;
    get_fg_user_t get_user = (get_fg_user_t)g_bargs.sceUserServiceGetForegroundUser;

    if (!pad_open || !g_bargs.scePadReadState) {
        if (!s_warned) {
            LOG_WARN("psvh_pad: thieu scePadOpen/scePadReadState — menu cheat bang tay cam tat");
            s_warned = true;
        }
        return false;
    }

    /* Dong handle cu truoc khi mo cai moi — khong thi moi lan mo lai la ro ri
     * mot handle, den luc scePadOpen het cho thi menu dung han. */
    {
        pad_close_t pad_close = (pad_close_t)g_bargs.scePadClose;
        if (pad_close && s_handle >= 0) pad_close(s_handle);
        s_handle = -1;
    }

    /* scePadInit co the da duoc SceShellUI goi roi; goi lai thuong tra ve ma
     * "da khoi tao" chu khong pha gi, nen khong coi la loi. */
    if (pad_init) pad_init();

    int fg_uid = -1;
    if (get_user) {
        int rc = get_user(&fg_uid);
        if (rc != 0 || fg_uid <= 0) fg_uid = -1;
    }

    /* Thu vai to hop thay vi doan mot cai roi bo cuoc.
     *
     * scePadOpen kho tinh: tuy luc, tuy ai dang cam may, no nhan uid that
     * hoac nhan -1 ("nguoi dang ngoi truoc may"), va co ban may co loai cong
     * khac 0. O man hinh chinh co the bi tu choi het ma vao game lai mo duoc
     * — nen ham nay con duoc goi lai dinh ky tu psvh_cheat_menu_tick. */
    /* type hop le cua ScePad: 0 = STANDARD, 2 = SPECIAL, 16 = REMOTE_CONTROL.
     * (1 khong phai gia tri hop le — chinh no tra ve 0x80920001 INVALID_ARG o
     * lan do truoc, va vi chi log rc cuoi cung nen no che mat ket qua that
     * cua type 0.) */
    const int uids[] = {fg_uid, -1, 0xFF /* USER_ID_SYSTEM */};
    /* CHI type 0. Type 2 (SPECIAL) "mo duoc" nhung KHONG tra nut cua tay cam
     * thuong: da xay ra that — payload cu bi go khong dong handle, type 0 bi
     * tu choi 0x80920004, no roi xuong type 2, web bao pad_ok ma bam L1+R1
     * khong an. Tay cam da mo san thi lay lai bang scePadGetHandle ben duoi. */
    const int types[] = {0};
    pad_get_handle_t get_handle = (pad_get_handle_t)g_bargs.scePadGetHandle;

    /* Vai ban scePadOpen doi pParam khac NULL. Dua vao mot vung da xoa trang
     * du rong de thu ca hai kieu. */
    static unsigned char param_buf[64];
    memset(param_buf, 0, sizeof(param_buf));
    void *const params[] = {nullptr, param_buf};

    for (unsigned u = 0; u < sizeof(uids) / sizeof(uids[0]); u++) {
        if (u > 0 && uids[u] == uids[0]) continue; /* trung thi khoi thu lai */
        for (unsigned t = 0; t < sizeof(types) / sizeof(types[0]); t++) {
            for (unsigned q = 0; q < sizeof(params) / sizeof(params[0]); q++) {
                int h = pad_open(uids[u], types[t], 0, params[q]);
                if (h == (int)PSVH_PAD_ERR_ALREADY_OPENED && get_handle) {
                    int old = get_handle(uids[u], types[t], 0);
                    LOG_WARN("psvh_pad: tay cam da mo san (uid=%d) -> lay lai handle cu %d",
                             uids[u], old);
                    if (old >= 0) h = old;
                }
                if (h >= 0) {
                    s_handle = h;
                    LOG_INFO("psvh_pad: MO DUOC (uid=%d type=%d param=%s handle=%d)",
                             uids[u], types[t], q ? "co" : "NULL", h);
                    s_warned = false;
                    return true;
                }
                /* Log TUNG lan, khong chi lan cuoi: chi co nhu vay moi biet
                 * to hop nao hong vi ly do gi. Chi log o lan quet dau tien. */
                if (!s_warned) {
                    LOG_WARN("psvh_pad: thu uid=%d type=%d param=%s -> rc=0x%x",
                             uids[u], types[t], q ? "co" : "NULL", h);
                }
            }
        }
    }

    if (!s_warned) {
        LOG_WARN("psvh_pad: khong to hop nao mo duoc tay cam — se thu lai moi 3 giay");
        s_warned = true; /* giu nguyen qua cac lan sau, khong lam ngap log */
    }
    return false;
}

bool psvh_pad_init() {
    /* KHONG gan s_handle = -1 o day: open_pad() tu dong handle cu truoc khi
     * mo lai; xoa truoc la mat dau handle va ro ri no. */
    /* KHONG xoa s_warned o day: ham nay duoc goi lai moi 3 giay cho den khi
     * mo duoc, xoa co la log ngap canh bao giong het nhau. */
    return open_pad();
}

void psvh_pad_shutdown() {
    psvh_pad_set_game_block(false);
    pad_close_t pad_close = (pad_close_t)g_bargs.scePadClose;
    if (pad_close && s_handle >= 0) {
        pad_close(s_handle);
        LOG_INFO("psvh_pad: da dong tay cam (handle=%d)", s_handle);
    }
    s_handle = -1;
}

bool psvh_pad_poll(PsvhPadState* out) {
    if (!out) return false;
    out->held = 0;
    out->pressed = 0;
    out->ok = false;

    /* PSVIETHOA: menu cheat va trinh chinh vung thuyet minh cung doc tay cam
     * trong MOT nhip. Doc lai lan hai thi `pressed` rong (canh da bi lan dau
     * an mat), nen trong 25 ms tra lai ket qua cu cho ca hai. */
    static uint64_t s_cache_ms = 0;
    static PsvhPadState s_cache = {0, 0, false};
    uint64_t now_poll = now_ms();
    if (s_cache.ok && now_poll - s_cache_ms < 25) {
        *out = s_cache;
        return true;
    }

    if (s_handle < 0 && !open_pad()) return false;

    pad_read_state_t read_state = (pad_read_state_t)g_bargs.scePadReadState;

    /* ScePadData cua PS5 lon hon ban PS4 va khong co header cho no trong SDK.
     * Chi can `buttons` o offset 0; cap du rong de scePadReadState khong ghi
     * tran ra ngoai bat ke phien ban struct. */
    unsigned char buf[512];
    memset(buf, 0, sizeof(buf));

    int rc = read_state(s_handle, buf);

    /* CHI coi so AM la loi.
     *
     * Truoc do viet `if (rc != 0)` roi bo handle ngay — va menu chet cung sau
     * dung mot lan bam: nhieu ham Sce tra ve so DUONG mang nghia khac (so ban
     * ghi doc duoc chang han), khong phai hong. Bo handle oan nhu vay, cong
     * voi viec khong he dong handle cu, lam ro ri handle cho den khi
     * scePadOpen tu choi han va menu dung im. */
    if (rc < 0) {
        if (s_fail_streak == 0) {
            LOG_WARN("psvh_pad: scePadReadState tra ve 0x%x (handle=%d)", rc,
                     s_handle);
        }
        /* Mot vai lan truot roi rac thi bo qua; chi khi hong lien tiep moi
         * mo lai, va PHAI dong cai cu truoc keo ro ri handle. */
        if (++s_fail_streak >= 10) {
            pad_close_t pad_close = (pad_close_t)g_bargs.scePadClose;
            if (pad_close && s_handle >= 0) pad_close(s_handle);
            s_handle = -1;
            s_fail_streak = 0;
            LOG_WARN("psvh_pad: dong va mo lai tay cam sau 10 lan doc hong");
        }
        return false;
    }
    s_fail_streak = 0;

    uint32_t held = 0;
    memcpy(&held, buf, sizeof(held));

    out->held = held;
    out->pressed = held & ~s_prev_held;
    out->ok = true;
    s_prev_held = held;
    s_cache = *out;
    s_cache_ms = now_poll;
    return true;
}

bool psvh_pad_combo_fired(uint32_t combo, int hold_ms) {
    static uint64_t since = 0;
    static bool fired = false;

    if (!combo) return false;

    /* Khong goi psvh_pad_poll o day: menu can edge cua tung nut rieng, nen
     * luong menu moi la noi poll. Ham nay chi doc lai trang thai gan nhat. */
    uint32_t held = s_prev_held;

    if ((held & combo) != combo) {
        since = 0;
        fired = false;
        return false;
    }

    uint64_t now = now_ms();
    if (since == 0) {
        since = now;
        /* Giu 0 ms thi an ngay, nhung van phai nha ra moi tinh lan sau. */
        if (hold_ms <= 0 && !fired) {
            fired = true;
            return true;
        }
        return false;
    }

    if (!fired && hold_ms > 0 && now - since >= (uint64_t)hold_ms) {
        fired = true;
        return true;
    }
    return false;
}

/* ------------------------------------------------------------- ten nut ---- */

struct PadName {
    const char* name;
    uint32_t bit;
};

static const PadName k_names[] = {
    {"L1", PSVH_PAD_L1},             {"R1", PSVH_PAD_R1},
    {"L2", PSVH_PAD_L2},             {"R2", PSVH_PAD_R2},
    {"L3", PSVH_PAD_L3},             {"R3", PSVH_PAD_R3},
    {"TOUCHPAD", PSVH_PAD_TOUCHPAD}, {"OPTIONS", PSVH_PAD_OPTIONS},
    {"UP", PSVH_PAD_UP},             {"DOWN", PSVH_PAD_DOWN},
    {"LEFT", PSVH_PAD_LEFT},         {"RIGHT", PSVH_PAD_RIGHT},
    {"TRIANGLE", PSVH_PAD_TRIANGLE}, {"CIRCLE", PSVH_PAD_CIRCLE},
    {"CROSS", PSVH_PAD_CROSS},       {"SQUARE", PSVH_PAD_SQUARE},
};

static const unsigned k_name_count = sizeof(k_names) / sizeof(k_names[0]);

static bool name_eq_ci(const char* a, const char* b, unsigned len) {
    for (unsigned i = 0; i < len; i++) {
        char x = a[i], y = b[i];
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y) return false;
    }
    return b[len] == '\0';
}

uint32_t psvh_pad_parse_combo(const char* text) {
    if (!text) return 0;

    uint32_t mask = 0;
    const char* p = text;

    while (*p) {
        while (*p == '+' || *p == ' ' || *p == ',') p++;
        if (!*p) break;

        const char* start = p;
        while (*p && *p != '+' && *p != ' ' && *p != ',') p++;
        unsigned len = (unsigned)(p - start);
        if (!len) continue;

        bool found = false;
        for (unsigned i = 0; i < k_name_count; i++) {
            if (name_eq_ci(start, k_names[i].name, len)) {
                mask |= k_names[i].bit;
                found = true;
                break;
            }
        }
        /* Mot ten la lam ca combo thanh vo nghia — tra 0 de nguoi goi giu lai
         * gia tri cu thay vi nhan mot combo thieu nut. */
        if (!found) return 0;
    }
    return mask;
}
