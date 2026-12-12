/* PSVIETHOA Thuyet Minh PS5: Universal SceAvCapture + SceSysAvControl frame reader.
 *
 * Supports ALL PS5 & PS4 backwards-compatibility game capture modes:
 *   - 1080p HDR 10-bit (12-bit packed 8x8 Y / 8x16 UV tiles, BT.2020 PQ, SceAvCapture)
 *   - 1080p SDR 8-bit  (16x16 Y & UV tiles, pitch 2048, BT.709, SceAvCapture)
 *   - 720p  SDR 8-bit  (16x16 Y & UV tiles, pitch 1280, hy 720/736, upscaled to 1080p luma)
 *   - 1080p P010 10-bit linear ring buffer in SceSysAvControl.elf (PS4 CUSA* games & blocked scenes)
 *
 * READ-ONLY: nothing is ever written into another process.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "tm_capture.h"

#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <ps5/kernel.h>
#include <ps5/mdbg.h>

#define V_HY       1088
#define V_HUV      544
#define V_YSIZE    (TM_PITCH * V_HY)
#define V_FRAME    (TM_PITCH * (V_HY + V_HUV))
#define V_STRIP    (TM_PITCH * 16)

/* 10-bit HDR packed in 12-bit (2 px / 3 bytes), 8x8 Y tiles, 8x16 UV tiles */
#define V12_TILES_X    (TM_W / 8)
#define V12_TILE_B     96
#define V12_STRIP      (V12_TILES_X * V12_TILE_B)
#define V12_YSIZE      ((V_HY / 8) * V12_STRIP)
#define V12_UV_OFF     0x440000u
#define V12_UV_TILES_X (TM_W / 16)
#define V12_UV_TILE_B  192
#define V12_UV_STRIP   (V12_UV_TILES_X * V12_UV_TILE_B)
#define V12_UV_SIZE    ((V_HUV / 8) * V12_UV_STRIP)
#define V12_FRAME      (V_FRAME * 2)

/* Universal 1080p linear P010 ring buffer in SceSysAvControl.elf (PS4 CUSA* & blocked scenes) */
#define P010_ROW_B     (TM_W * 2)
#define P010_YSIZE     (P010_ROW_B * TM_H)
#define P010_UVSIZE    (P010_ROW_B * (TM_H / 2))
#define P010_FRAME     (P010_YSIZE + P010_UVSIZE)

#define V_MAXSLOT      16
#define PS5_PAGE_SHIFT 14u
#define PS5_PAGE_SIZE  (1ul << PS5_PAGE_SHIFT)
#define PS5_PAGE_MASK  (PS5_PAGE_SIZE - 1ul)

enum {
    FMT_NONE         = 0,
    FMT_NV12_8       = 1,
    FMT_NV12_12P     = 2,
    FMT_NV12_8_720A  = 3,
    FMT_NV12_8_720B  = 4,
    FMT_P010_LINEAR  = 5
};

#define TM_PG_FRAME      (0x000ffffffffff000ul)
#define TM_PG_V          0x001ul
#define TM_PG_PS         0x080ul
#define PMAP_OFF_PM_PML4 32

typedef struct {
    uint32_t app_id;
    uint64_t unknown1;
    char     title_id[14];
    char     padding[0x60];
} cap_app_info_t;

extern int sceKernelGetAppInfo(pid_t pid, cap_app_info_t *info);

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned long s_dmap_base;
static unsigned long s_cached_cr3;
static pid_t         s_cached_cr3_pid = -1;

static uint64_t *s_phys_pages;
static size_t    s_phys_page_count;
static uint64_t  s_region_size;
static uint64_t  s_map_base;
static uint64_t  s_mapped_size;
static int       s_mdbg_mode;
static uint64_t  s_last_verify_ms;

static pid_t     s_pid = -1;
static uint64_t  s_region;
static int       s_fmt;
static int       s_cap_w = TM_W;
static int       s_cap_h = TM_H;
static int       s_cap_pitch = TM_PITCH;
static int       s_cap_hy = V_HY;
static uint64_t  s_frame_stride;
static int       s_slots;
static uint32_t  s_sig[V_MAXSLOT];
static int       s_newest;
static uint64_t  s_seq;
static int       s_ok;
static char      s_status[256] = "chưa bắt đầu";
static uint8_t  *s_tiled;
static uint8_t  *s_uvtiled;
static uint8_t  *s_luma;
static uint8_t   s_pq_lut[1024];
static uint8_t   s_pq_y_lut[1024];
static int       s_pq_ready;

static uint64_t cap_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000l);
}

static void reset_page_cache(void) {
    free(s_phys_pages);
    s_phys_pages = NULL;
    s_phys_page_count = 0;
    s_region_size = 0;
    s_cached_cr3 = 0;
    s_cached_cr3_pid = -1;
    s_mdbg_mode = 0;
}

static void invalidate_capture(const char *msg) {
    s_region = 0;
    s_map_base = 0;
    s_mapped_size = 0;
    s_fmt = FMT_NONE;
    s_pid = -1;
    s_ok = 0;
    reset_page_cache();
    if (msg) snprintf(s_status, sizeof s_status, "%s", msg);
}

static void init_pq_lut(void) {
    if (s_pq_ready) return;
    const float m1 = 0.1593017578125f, m2 = 78.84375f;
    const float c1 = 0.8359375f, c2 = 18.8515625f, c3 = 18.6875f;
    for (int i = 0; i < 1024; i++) {
        float v = (float)i / 1023.0f;
        if (v < 1e-6f) v = 1e-6f;
        float p = powf(v, 1.0f / m2);
        float num = p - c1;
        if (num < 0.0f) num = 0.0f;
        float den = c2 - c3 * p;
        if (den < 1e-6f) den = 1e-6f;
        float nits = powf(num / den, 1.0f / m1) * 10000.0f;
        float tm;
        if (nits <= 203.0f) {
            tm = (nits / 203.0f) * 0.84f;
        } else {
            float ex = nits - 203.0f;
            tm = 0.84f + 0.16f * (ex / (ex + 220.0f));
        }
        float sr = (tm <= 0.0031308f) ? (tm * 12.92f) : (1.055f * powf(tm, 1.0f / 2.4f) - 0.055f);
        int b = (int)(sr * 255.0f + 0.5f);
        s_pq_lut[i] = (uint8_t)(b < 0 ? 0 : (b > 255 ? 255 : b));
    }
    for (int i = 0; i < 1024; i++) {
        int full = (int)((float)(i - 64) * (1023.0f / 876.0f));
        if (full < 0) full = 0;
        if (full > 1023) full = 1023;
        float v = (float)full / 1023.0f;
        if (v < 1e-6f) v = 1e-6f;
        float p = powf(v, 1.0f / m2);
        float num = p - c1;
        if (num < 0.0f) num = 0.0f;
        float den = c2 - c3 * p;
        if (den < 1e-6f) den = 1e-6f;
        float nits = powf(num / den, 1.0f / m1) * 10000.0f;
        float lin = nits / 280.0f;
        if (lin > 1.0f) lin = 1.0f;
        float sr = (lin <= 0.0031308f) ? (lin * 12.92f) : (1.055f * powf(lin, 1.0f / 2.4f) - 0.055f);
        int b = (int)(sr * 255.0f + 0.5f);
        s_pq_y_lut[i] = (uint8_t)(b < 0 ? 0 : (b > 255 ? 255 : b));
    }
    s_pq_ready = 1;
}

void tm_cap_lock(void)            { pthread_mutex_lock(&s_lock); }
void tm_cap_unlock(void)          { pthread_mutex_unlock(&s_lock); }
const uint8_t *tm_cap_luma(void)  { return s_luma; }
const char *tm_cap_status(void)   { return s_status; }
int tm_cap_ok(void)               { return s_ok; }
uint64_t tm_cap_frame_seq(void)   { return s_seq; }

static unsigned long get_proc_cr3_cached(pid_t pid) {
    if (pid == s_cached_cr3_pid && s_cached_cr3 && s_dmap_base)
        return s_cached_cr3;
    intptr_t proc = kernel_get_proc(pid);
    if (!proc) return 0;
    unsigned long vmspace = (unsigned long)kernel_getlong(proc + KERNEL_OFFSET_PROC_P_VMSPACE);
    unsigned long pmap_off = (unsigned long)KERNEL_OFFSET_VMSPACE_VM_PMAP;
    if (!vmspace || !pmap_off) return 0;
    unsigned long data[2] = {0, 0};
    if (kernel_copyout((intptr_t)(vmspace + pmap_off + PMAP_OFF_PM_PML4), data, sizeof data))
        return 0;
    if (!data[0] || !data[1]) return 0;
    s_dmap_base = data[0] - data[1];
    s_cached_cr3 = data[1];
    s_cached_cr3_pid = pid;
    return s_cached_cr3;
}

static unsigned long virt2phys(unsigned long cr3, unsigned long va, unsigned long *limit) {
    cr3 &= TM_PG_FRAME;
    for (int shift = 39; shift >= 12; shift -= 9) {
        unsigned long index = (va >> shift) & 0x1fful;
        cr3 = (unsigned long)kernel_getlong(
            (intptr_t)(s_dmap_base + cr3 + index * sizeof(unsigned long)));
        if (!(cr3 & TM_PG_V)) return (unsigned long)-1;
        if ((cr3 & TM_PG_PS) || shift == 12) {
            cr3 &= (1ul << 52) - (1ul << shift);
            cr3 |= va & ((1ul << shift) - 1);
            if (limit) *limit = (cr3 | ((1ul << shift) - 1)) + 1;
            return cr3;
        }
        cr3 &= TM_PG_FRAME;
    }
    return (unsigned long)-1;
}

static uint64_t resolve_page_phys(unsigned long cr3, uint64_t va_page) {
    if (s_phys_pages && va_page >= s_region && va_page < s_region + s_region_size) {
        size_t idx = (size_t)((va_page - s_region) >> PS5_PAGE_SHIFT);
        if (idx < s_phys_page_count && s_phys_pages[idx] != 0)
            return s_phys_pages[idx];
        unsigned long limit = 0;
        unsigned long phys = virt2phys(cr3, (unsigned long)va_page, &limit);
        if (phys == (unsigned long)-1) return (uint64_t)-1;
        uint64_t cur_va = va_page;
        uint64_t cur_pa = (uint64_t)phys;
        while (cur_pa < (uint64_t)limit && cur_va < s_region + s_region_size) {
            size_t i2 = (size_t)((cur_va - s_region) >> PS5_PAGE_SHIFT);
            if (i2 < s_phys_page_count) s_phys_pages[i2] = cur_pa;
            cur_va += PS5_PAGE_SIZE;
            cur_pa += PS5_PAGE_SIZE;
        }
        return (uint64_t)phys;
    }
    unsigned long limit = 0;
    unsigned long phys = virt2phys(cr3, (unsigned long)va_page, &limit);
    return phys == (unsigned long)-1 ? (uint64_t)-1 : (uint64_t)phys;
}

static int dmap_read_fast(pid_t pid, uintptr_t va, void *buf, size_t len) {
    unsigned long cr3 = get_proc_cr3_cached(pid);
    if (!cr3 || !s_dmap_base) return -1;
    uint8_t *dst = (uint8_t *)buf;
    uint64_t addr = (uint64_t)va;

    while (len > 0) {
        uint64_t page_va = addr & ~PS5_PAGE_MASK;
        uint64_t page_off = addr & PS5_PAGE_MASK;
        uint64_t page_pa = resolve_page_phys(cr3, page_va);
        if (page_pa == (uint64_t)-1) return -1;

        uint64_t run_pa_start = page_pa + page_off;
        size_t run_bytes = (size_t)(PS5_PAGE_SIZE - page_off);
        if (run_bytes > len) run_bytes = len;

        uint64_t next_va = page_va + PS5_PAGE_SIZE;
        uint64_t expected_pa = page_pa + PS5_PAGE_SIZE;
        while (run_bytes < len) {
            uint64_t npa = resolve_page_phys(cr3, next_va);
            if (npa != expected_pa) break;
            size_t add = (len - run_bytes) < PS5_PAGE_SIZE ? (len - run_bytes) : (size_t)PS5_PAGE_SIZE;
            run_bytes += add;
            next_va += PS5_PAGE_SIZE;
            expected_pa += PS5_PAGE_SIZE;
        }

        if (kernel_copyout((intptr_t)(s_dmap_base + run_pa_start), dst, run_bytes))
            return -1;

        addr += run_bytes;
        dst += run_bytes;
        len -= run_bytes;
    }
    return 0;
}

static int proc_read(pid_t pid, uintptr_t va, void *buf, size_t len) {
    if (pid == s_pid && s_region != 0) {
        if (s_mdbg_mode == 1) {
            return mdbg_copyout(pid, (intptr_t)va, buf, len) == 0 ? 0 : -1;
        } else if (s_mdbg_mode == 0) {
            if (mdbg_copyout(pid, (intptr_t)va, buf, len) == 0) {
                s_mdbg_mode = 1;
                return 0;
            }
            s_mdbg_mode = -1;
        }
        return dmap_read_fast(pid, va, buf, len);
    }
    if (mdbg_copyout(pid, (intptr_t)va, buf, len) == 0) return 0;
    return dmap_read_fast(pid, va, buf, len);
}

static void *sysctl_alloc(int *mib, unsigned n, size_t *out_size) {
    for (int attempt = 0; attempt < 4; attempt++) {
        size_t size = 0;
        if (sysctl(mib, n, NULL, &size, NULL, 0) != 0 || size == 0) return NULL;
        size += size / 4 + 4096;
        void *buf = malloc(size);
        if (!buf) return NULL;
        if (sysctl(mib, n, buf, &size, NULL, 0) == 0) {
            *out_size = size;
            return buf;
        }
        free(buf);
        if (errno != ENOMEM) return NULL;
    }
    return NULL;
}

static pid_t find_pid(const char *name) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t size = 0;
    char *buf = sysctl_alloc(mib, 4, &size);
    pid_t pid = -1;
    if (!buf) return -1;
    for (char *ptr = buf; ptr < buf + size;) {
        struct kinfo_proc *ki = (struct kinfo_proc *)ptr;
        if (ki->ki_structsize <= 0) break;
        ptr += ki->ki_structsize;
        if (strcmp(ki->ki_comm, name) == 0) {
            pid = ki->ki_pid;
            break;
        }
    }
    free(buf);
    return pid;
}

static inline uint16_t unpack12_at(const uint8_t *base, int idx) {
    const uint8_t *p = base + (idx >> 1) * 3;
    return (idx & 1) ? (uint16_t)((p[1] >> 4) | ((uint16_t)p[2] << 4))
                     : (uint16_t)(p[0] | ((uint16_t)(p[1] & 0x0Fu) << 8));
}

static inline int clamp_i(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static int looks_like_nv12_8_geom(uint64_t addr, int pitch, int hy, int huv) {
    size_t strip_b = (size_t)pitch * 16;
    uint64_t ysize = (uint64_t)pitch * (uint64_t)hy;
    int y_strips = hy / 16;
    int uv_strips = huv / 16;
    int tiles_x = pitch / 16;

    const int ys_probe[3] = { y_strips / 4, y_strips / 2, (y_strips * 3) / 4 };
    unsigned long h_acc = 0, v_acc = 0, y_cnt = 0, zero_y = 0, tot_y = 0;

    for (int si = 0; si < 3; si++) {
        if (proc_read(s_pid, addr + (uint64_t)ys_probe[si] * strip_b, s_tiled, strip_b))
            return 0;
        for (int bx = 0; bx < tiles_x; bx += 2) {
            const uint8_t *blk = s_tiled + (size_t)bx * 256;
            for (int r = 0; r < 15; r += 2) {
                const uint8_t *row = blk + r * 16;
                const uint8_t *nxt = row + 16;
                for (int c = 0; c < 15; c += 2) {
                    int a = row[c], right = row[c + 1], down = nxt[c];
                    if (a < 8) zero_y++;
                    tot_y++;
                    int dh = a - right; if (dh < 0) dh = -dh;
                    int dv = a - down;  if (dv < 0) dv = -dv;
                    h_acc += (unsigned long)dh;
                    v_acc += (unsigned long)dv;
                    y_cnt++;
                }
            }
        }
    }
    if (!y_cnt || (zero_y * 20 > tot_y)) return 0;
    if ((h_acc / y_cnt) > 22 || (v_acc / y_cnt) > 22) return 0;

    const int uvs_probe[2] = { uv_strips / 3, (uv_strips * 2) / 3 };
    unsigned long u_sum = 0, v_sum = 0, uv_diff = 0, uv_cnt = 0, bad_uv = 0;
    for (int si = 0; si < 2; si++) {
        if (proc_read(s_pid, addr + ysize + (uint64_t)uvs_probe[si] * strip_b, s_tiled, strip_b))
            return 0;
        for (int bx = 0; bx < tiles_x; bx += 2) {
            const uint8_t *blk = s_tiled + (size_t)bx * 256;
            for (int r = 0; r < 16; r += 4) {
                const uint8_t *row = blk + r * 16;
                for (int c = 0; c < 12; c += 4) {
                    int u0 = row[c], v0 = row[c + 1], u1 = row[c + 2], v1 = row[c + 3];
                    if (u0 < 14 || u0 > 242 || v0 < 14 || v0 > 242) bad_uv++;
                    int du = u0 - u1; if (du < 0) du = -du;
                    int dv = v0 - v1; if (dv < 0) dv = -dv;
                    u_sum += (unsigned long)u0;
                    v_sum += (unsigned long)v0;
                    uv_diff += (unsigned long)(du + dv);
                    uv_cnt++;
                }
            }
        }
    }
    if (!uv_cnt || (bad_uv * 20 > uv_cnt)) return 0;
    unsigned long u_mean = u_sum / uv_cnt;
    unsigned long v_mean = v_sum / uv_cnt;
    if (u_mean < 72 || u_mean > 184 || v_mean < 72 || v_mean > 184) return 0;
    if ((uv_diff / (uv_cnt * 2)) > 20) return 0;
    return 1;
}

static int looks_like_luma_8(uint64_t addr) {
    return looks_like_nv12_8_geom(addr, TM_PITCH, V_HY, V_HUV);
}

static int looks_like_luma_12(uint64_t addr) {
    const int ys_probe[3] = { 32, 68, 104 };
    unsigned long h_acc = 0, v_acc = 0, cnt = 0, over = 0, under = 0, total = 0;
    uint16_t tile[64];

    for (int si = 0; si < 3; si++) {
        if (proc_read(s_pid, addr + (uint64_t)V12_STRIP * (uint64_t)ys_probe[si], s_tiled, V12_STRIP))
            return 0;
        for (int bx = 0; bx < V12_TILES_X; bx += 3) {
            const uint8_t *blk = s_tiled + (size_t)bx * V12_TILE_B;
            for (int k = 0; k < 32; k++) {
                const uint8_t *p = blk + k * 3;
                uint16_t v0 = p[0] | ((uint16_t)(p[1] & 0x0Fu) << 8);
                uint16_t v1 = (p[1] >> 4) | ((uint16_t)p[2] << 4);
                if (v0 > 1023) over++;
                if (v1 > 1023) over++;
                if (v0 < 36) under++;
                if (v1 < 36) under++;
                total += 2;
                tile[k * 2]     = v0 > 1023 ? 1023 : v0;
                tile[k * 2 + 1] = v1 > 1023 ? 1023 : v1;
                int dh = (int)tile[k * 2] - (int)tile[k * 2 + 1];
                if (dh < 0) dh = -dh;
                h_acc += (unsigned long)dh;
            }
            for (int i = 0; i < 56; i++) {
                int dv = (int)tile[i] - (int)tile[i + 8];
                if (dv < 0) dv = -dv;
                v_acc += (unsigned long)dv;
                cnt++;
            }
        }
    }
    if (!cnt || !total) return 0;
    if ((over * 100 > total) || (under * 25 > total)) return 0;
    if ((h_acc / (total / 2)) > 68 || (v_acc / cnt) > 68) return 0;

    const int uvs_probe[2] = { 18, 44 };
    unsigned long u_sum = 0, v_sum = 0, uv_diff = 0, uv_cnt = 0, uv_bad = 0;
    for (int si = 0; si < 2; si++) {
        if (proc_read(s_pid, addr + V12_UV_OFF + (uint64_t)V12_UV_STRIP * (uint64_t)uvs_probe[si],
                      s_tiled, V12_UV_STRIP))
            return 0;
        for (int bx = 0; bx < V12_UV_TILES_X; bx += 3) {
            const uint8_t *blk = s_tiled + (size_t)bx * V12_UV_TILE_B;
            for (int r = 0; r < 8; r += 2) {
                int base_idx = r * 16;
                for (int c = 0; c < 12; c += 4) {
                    int u0 = (int)unpack12_at(blk, base_idx + c);
                    int v0 = (int)unpack12_at(blk, base_idx + c + 1);
                    int u1 = (int)unpack12_at(blk, base_idx + c + 2);
                    int v1 = (int)unpack12_at(blk, base_idx + c + 3);
                    if (u0 < 56 || u0 > 1023 || v0 < 56 || v0 > 1023) uv_bad++;
                    int du = u0 - u1; if (du < 0) du = -du;
                    int dv = v0 - v1; if (dv < 0) dv = -dv;
                    u_sum += (unsigned long)u0;
                    v_sum += (unsigned long)v0;
                    uv_diff += (unsigned long)(du + dv);
                    uv_cnt++;
                }
            }
        }
    }
    if (!uv_cnt || (uv_bad * 20 > uv_cnt)) return 0;
    unsigned long u_mean = u_sum / uv_cnt;
    unsigned long v_mean = v_sum / uv_cnt;
    if (u_mean < 300 || u_mean > 724 || v_mean < 300 || v_mean > 724) return 0;
    if ((uv_diff / (uv_cnt * 2)) > 64) return 0;
    return 1;
}

static int has_active_game_proc(void) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t size = 0;
    char *buf = sysctl_alloc(mib, 4, &size);
    if (!buf) return 0;
    int found = 0;
    for (char *ptr = buf; ptr < buf + size;) {
        struct kinfo_proc *ki = (struct kinfo_proc *)ptr;
        if (ki->ki_structsize <= 0) break;
        ptr += ki->ki_structsize;
        if (ki->ki_pid <= 1) continue;
        cap_app_info_t ai;
        memset(&ai, 0, sizeof(ai));
        if (sceKernelGetAppInfo(ki->ki_pid, &ai) == 0) {
            ai.title_id[13] = '\0';
            if (ai.title_id[0] != '\0' &&
                strncmp(ai.title_id, "NPXS", 4) != 0 &&
                strncmp(ai.title_id, "FAKE", 4) != 0) {
                found = 1;
                break;
            }
        }
    }
    free(buf);
    return found;
}

static int looks_like_p010_linear(pid_t pid, uint64_t addr) {
    uint16_t row0[TM_W], row1[TM_W];
    const int y_rows[3] = { 270, 540, 810 };
    unsigned long h_acc = 0, v_acc = 0, cnt = 0, low6_ok = 0, under = 0, tot = 0;

    for (int ri = 0; ri < 3; ri++) {
        uint64_t ra = addr + (uint64_t)y_rows[ri] * P010_ROW_B;
        if (proc_read(pid, ra, row0, sizeof(row0)) ||
            proc_read(pid, ra + P010_ROW_B, row1, sizeof(row1)))
            return 0;
        for (int x = 0; x < TM_W - 2; x += 4) {
            uint16_t w0 = row0[x], w1 = row0[x + 1], wd = row1[x];
            if ((w0 & 0x3Fu) == 0) low6_ok++;
            int y0 = (int)(w0 >> 6), y1 = (int)(w1 >> 6), yd = (int)(wd >> 6);
            if (y0 < 36) under++;
            tot++;
            int dh = y0 - y1; if (dh < 0) dh = -dh;
            int dv = y0 - yd; if (dv < 0) dv = -dv;
            h_acc += (unsigned long)dh;
            v_acc += (unsigned long)dv;
            cnt++;
        }
    }
    if (!cnt || !tot) return 0;
    if (low6_ok * 10 < tot * 9) return 0;
    if (under * 20 > tot) return 0;
    if ((h_acc / cnt) > 56 || (v_acc / cnt) > 56) return 0;

    const int uv_rows[2] = { 180, 360 };
    unsigned long u_sum = 0, v_sum = 0, uv_diff = 0, uv_cnt = 0, uv_bad = 0, uv_p010 = 0;
    for (int ri = 0; ri < 2; ri++) {
        uint64_t ua = addr + P010_YSIZE + (uint64_t)uv_rows[ri] * P010_ROW_B;
        if (proc_read(pid, ua, row0, sizeof(row0)))
            return 0;
        for (int x = 0; x < TM_W - 4; x += 8) {
            uint16_t uw0 = row0[x], vw0 = row0[x + 1], uw1 = row0[x + 2], vw1 = row0[x + 3];
            if ((uw0 & 0x3Fu) == 0 && (vw0 & 0x3Fu) == 0) uv_p010++;
            int u0 = (int)(uw0 >> 6), v0 = (int)(vw0 >> 6);
            int u1 = (int)(uw1 >> 6), v1 = (int)(vw1 >> 6);
            if (u0 < 56 || v0 < 56) uv_bad++;
            int du = u0 - u1; if (du < 0) du = -du;
            int dv = v0 - v1; if (dv < 0) dv = -dv;
            u_sum += (unsigned long)u0;
            v_sum += (unsigned long)v0;
            uv_diff += (unsigned long)(du + dv);
            uv_cnt++;
        }
    }
    if (!uv_cnt || (uv_p010 * 10 < uv_cnt * 9) || (uv_bad * 20 > uv_cnt)) return 0;
    unsigned long u_mean = u_sum / uv_cnt, v_mean = v_sum / uv_cnt;
    if (u_mean < 300 || u_mean > 724 || v_mean < 300 || v_mean > 724) return 0;
    if ((uv_diff / (uv_cnt * 2)) > 56) return 0;
    return 1;
}

static uint32_t slot_signature(int slot);

static int locate_avcontrol_p010(void) {
    if (!has_active_game_proc()) return -1;
    pid_t avpid = find_pid("SceSysAvControl.elf");
    if (avpid < 0) return -1;

    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, avpid};
    size_t size = 0;
    char *buf = sysctl_alloc(mib, 4, &size);
    if (!buf) return -1;

    uint64_t found_ring = 0, found_map_base = 0, found_map_sz = 0;
    int found_slots = 0;

    reset_page_cache();
    for (char *ptr = buf; ptr < buf + size;) {
        struct kinfo_vmentry *kve = (struct kinfo_vmentry *)ptr;
        if (kve->kve_structsize <= 0) break;
        ptr += kve->kve_structsize;
        uint64_t sz = kve->kve_end - kve->kve_start;
        if (!(kve->kve_protection & 1) || sz < 32000000ull) continue;

        uint64_t first_nz = (uint64_t)-1;
        for (uint64_t off = 0; off + P010_FRAME <= sz; off += 0x10000ull) {
            uint64_t probe[4] = {0, 0, 0, 0};
            if (dmap_read_fast(avpid, (uintptr_t)(kve->kve_start + off), probe, sizeof(probe)) == 0) {
                if (probe[0] | probe[1] | probe[2] | probe[3]) {
                    first_nz = off;
                    break;
                }
            }
        }
        if (first_nz == (uint64_t)-1) continue;

        uint64_t start_4k = (first_nz >= 0x10000ull) ? (first_nz - 0x10000ull) : 0;
        uint64_t ring_off = first_nz;
        for (uint64_t off = start_4k; off <= first_nz; off += 0x1000ull) {
            uint64_t probe[4] = {0, 0, 0, 0};
            if (dmap_read_fast(avpid, (uintptr_t)(kve->kve_start + off), probe, sizeof(probe)) == 0) {
                if (probe[0] | probe[1] | probe[2] | probe[3]) {
                    ring_off = off;
                    break;
                }
            }
        }

        uint64_t ring_va = kve->kve_start + ring_off;
        if (ring_off + P010_FRAME <= sz && looks_like_p010_linear(avpid, ring_va)) {
            int slots = 0;
            while (slots < V_MAXSLOT &&
                   ring_off + (uint64_t)(slots + 1) * P010_FRAME <= sz &&
                   looks_like_p010_linear(avpid, ring_va + (uint64_t)slots * P010_FRAME)) {
                slots++;
            }
            if (slots >= 1) {
                found_ring = ring_va;
                found_map_base = kve->kve_start;
                found_map_sz = sz;
                found_slots = slots;
                break;
            }
        }
    }
    free(buf);
    if (!found_ring || found_slots < 1) {
        reset_page_cache();
        return -1;
    }

    reset_page_cache();
    s_pid = avpid;
    s_region = found_ring;
    s_map_base = found_map_base;
    s_mapped_size = found_map_sz;
    s_fmt = FMT_P010_LINEAR;
    s_cap_w = TM_W;
    s_cap_h = TM_H;
    s_cap_pitch = TM_W;
    s_cap_hy = TM_H;
    s_frame_stride = P010_FRAME;
    s_slots = found_slots;
    s_region_size = (uint64_t)s_slots * s_frame_stride;
    s_phys_page_count = (size_t)((s_region_size + PS5_PAGE_MASK) >> PS5_PAGE_SHIFT);
    s_phys_pages = (uint64_t *)calloc(s_phys_page_count, sizeof(uint64_t));
    s_mdbg_mode = -1;
    s_last_verify_ms = cap_now_ms();

    s_newest = 0;
    for (int i = 0; i < s_slots; i++) s_sig[i] = slot_signature(i);
    struct timespec ts = { 0, 22000000L };
    nanosleep(&ts, NULL);
    for (int i = 0; i < s_slots; i++) {
        uint32_t h = slot_signature(i);
        if (h != s_sig[i]) {
            s_sig[i] = h;
            s_newest = i;
        }
    }

    snprintf(s_status, sizeof s_status,
             "SceSysAvControl pid %d, vùng 0x%lx, %d khung 1920x1080 (PS4/P010 10-bit)",
             (int)s_pid, (unsigned long)s_region, s_slots);
    return 0;
}

static int live_buffers_match_fmt(size_t y_bytes, size_t uv_bytes) {
    if (s_fmt == FMT_P010_LINEAR) {
        if (y_bytes < P010_ROW_B || uv_bytes < P010_ROW_B) return 1;
        const uint16_t *ub = (const uint16_t *)(s_uvtiled + (uv_bytes / 2));
        int bad = 0;
        for (int i = 0; i < 64; i++) {
            uint16_t w = ub[i];
            if ((w & 0x3Fu) != 0 || (w >> 6) < 40) bad++;
        }
        return bad <= 10;
    } else if (s_fmt == FMT_NV12_12P) {
        if (y_bytes < V12_STRIP || uv_bytes < V12_UV_STRIP) return 1;
        int bad_uv = 0, h_saw = 0;
        const uint8_t *yb = s_tiled + (y_bytes / 2);
        for (int k = 0; k < 32; k++) {
            int v0 = (int)unpack12_at(yb, k * 2);
            int v1 = (int)unpack12_at(yb, k * 2 + 1);
            int d = v0 - v1; if (d < 0) d = -d;
            h_saw += d;
        }
        const uint8_t *ub = s_uvtiled + (uv_bytes / 2);
        for (int k = 0; k < 32; k++) {
            int u = (int)unpack12_at(ub, k * 2);
            int v = (int)unpack12_at(ub, k * 2 + 1);
            if (u < 48 || u > 1023 || v < 48 || v > 1023) bad_uv++;
        }
        if (bad_uv > 6 || (h_saw / 32) > 110) return 0;
        return 1;
    } else {
        size_t strip_b = (size_t)s_cap_pitch * 16;
        if (y_bytes < strip_b || uv_bytes < strip_b) return 1;
        int bad_uv = 0;
        const uint8_t *ub = s_uvtiled + (uv_bytes / 2);
        for (int i = 0; i < 64; i++) {
            if (ub[i * 4] < 12 || ub[i * 4] > 246) bad_uv++;
        }
        if (bad_uv > 12) return 0;
        return 1;
    }
}

static int verify_region_still_mapped(void) {
    uint64_t now = cap_now_ms();
    if (now - s_last_verify_ms < 1200ull) return 1;
    s_last_verify_ms = now;
    if (s_pid < 0 || !s_region || !s_map_base) return 0;
    if (s_fmt == FMT_P010_LINEAR && !has_active_game_proc()) return 0;

    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, s_pid};
    size_t size = 0;
    char *buf = sysctl_alloc(mib, 4, &size);
    if (!buf) return 0;
    int valid = 0;
    for (char *ptr = buf; ptr < buf + size;) {
        struct kinfo_vmentry *kve = (struct kinfo_vmentry *)ptr;
        if (kve->kve_structsize <= 0) break;
        ptr += kve->kve_structsize;
        if (kve->kve_start == s_map_base) {
            uint64_t sz = kve->kve_end - kve->kve_start;
            if ((kve->kve_protection & 1) && sz == s_mapped_size) valid = 1;
            break;
        }
    }
    free(buf);
    return valid;
}

static int locate(void) {
    reset_page_cache();
    s_region = 0;
    s_map_base = 0;
    s_mapped_size = 0;
    s_fmt = FMT_NONE;
    s_frame_stride = 0;
    s_pid = find_pid("SceAvCapture");
    if (s_pid < 0) {
        if (locate_avcontrol_p010() == 0) return 0;
        snprintf(s_status, sizeof s_status, "không thấy tiến trình SceAvCapture");
        return -1;
    }
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, s_pid};
    size_t size = 0;
    char *buf = sysctl_alloc(mib, 4, &size);
    if (!buf) {
        if (locate_avcontrol_p010() == 0) return 0;
        snprintf(s_status, sizeof s_status, "không đọc được vmmap của SceAvCapture (errno %d)", errno);
        return -1;
    }
    uint64_t best = 0, best_size = 0;
    int best_fmt = FMT_NONE;
    int best_prio = -1;
    int n = 0;

    for (char *ptr = buf; ptr < buf + size;) {
        struct kinfo_vmentry *kve = (struct kinfo_vmentry *)ptr;
        if (kve->kve_structsize <= 0) break;
        ptr += kve->kve_structsize;
        n++;
        if (!(kve->kve_protection & 1)) continue;
        uint64_t sz = kve->kve_end - kve->kve_start;
        if (sz < 5500000ull) continue;

        int fmt = FMT_NONE;
        int prio = 0;
        if (kve->kve_path[0] && (strstr(kve->kve_path, "venc") || strstr(kve->kve_path, "physhm")))
            prio += 10;

        if (sz >= (uint64_t)V_FRAME * 2 && looks_like_luma_8(kve->kve_start)) {
            fmt = FMT_NV12_8;
            prio += (sz % V_FRAME == 0) ? 4 : 2;
        } else if (sz >= (uint64_t)V12_FRAME * 2 && looks_like_luma_12(kve->kve_start)) {
            fmt = FMT_NV12_12P;
            prio += (sz % V12_FRAME == 0) ? 4 : 2;
        } else if (sz >= 1382400ull * 4 && looks_like_nv12_8_geom(kve->kve_start, 1280, 720, 360)) {
            fmt = FMT_NV12_8_720A;
            prio += 1;
        } else if (sz >= 1413120ull * 4 && looks_like_nv12_8_geom(kve->kve_start, 1280, 736, 368)) {
            fmt = FMT_NV12_8_720B;
            prio += 1;
        }

        if (fmt != FMT_NONE && (prio > best_prio || (prio == best_prio && sz > best_size))) {
            best = kve->kve_start;
            best_size = sz;
            best_fmt = fmt;
            best_prio = prio;
        }
    }
    free(buf);
    if (!best) {
        if (locate_avcontrol_p010() == 0) return 0;
        snprintf(s_status, sizeof s_status,
                 "không thấy bộ đệm khung hình (hãy mở game trên PS5)");
        return -1;
    }

    s_region = best;
    s_map_base = best;
    s_mapped_size = best_size;
    s_fmt = best_fmt;
    if (best_fmt == FMT_NV12_8_720A) {
        s_cap_w = 1280; s_cap_h = 720; s_cap_pitch = 1280; s_cap_hy = 720;
        s_frame_stride = 1280ull * (720 + 360);
    } else if (best_fmt == FMT_NV12_8_720B) {
        s_cap_w = 1280; s_cap_h = 720; s_cap_pitch = 1280; s_cap_hy = 736;
        s_frame_stride = 1280ull * (736 + 368);
    } else {
        s_cap_w = TM_W; s_cap_h = TM_H; s_cap_pitch = TM_PITCH; s_cap_hy = V_HY;
        s_frame_stride = (best_fmt == FMT_NV12_12P) ? (uint64_t)V12_FRAME : (uint64_t)V_FRAME;
    }

    s_slots = (int)(best_size / s_frame_stride);
    if (s_slots > V_MAXSLOT) s_slots = V_MAXSLOT;
    if (s_slots < 1) s_slots = 1;

    s_region_size = (uint64_t)s_slots * s_frame_stride;
    s_phys_page_count = (size_t)((s_region_size + PS5_PAGE_MASK) >> PS5_PAGE_SHIFT);
    s_phys_pages = (uint64_t *)calloc(s_phys_page_count, sizeof(uint64_t));
    s_mdbg_mode = 0;
    s_last_verify_ms = cap_now_ms();

    s_newest = 0;
    memset(s_sig, 0, sizeof s_sig);
    snprintf(s_status, sizeof s_status,
             "SceAvCapture pid %d, vùng 0x%lx, %d khung %dx%d (%s)", s_pid,
             (unsigned long)s_region, s_slots, s_cap_w, s_cap_h,
             s_fmt == FMT_NV12_12P ? "HDR 10-bit" : "SDR 8-bit");
    return 0;
}

static uint32_t slot_signature(int slot) {
    uint8_t probe[512];
    uint64_t ybytes = (s_fmt == FMT_P010_LINEAR) ? P010_YSIZE :
                      (s_fmt == FMT_NV12_12P)    ? V12_YSIZE  :
                      ((uint64_t)s_cap_pitch * (uint64_t)s_cap_hy);
    const uint64_t offs[5] = {
        (ybytes * 12) / 100, (ybytes * 32) / 100, (ybytes * 52) / 100,
        (ybytes * 72) / 100, (ybytes * 88) / 100
    };
    uint32_t h = 2166136261u;
    uint64_t base = s_region + (uint64_t)slot * s_frame_stride;
    for (int b = 0; b < 5; b++) {
        if (proc_read(s_pid, base + (offs[b] & ~63ul), probe, sizeof probe) != 0)
            continue;
        for (size_t i = 0; i < sizeof probe; i += 2)
            h = (h ^ probe[i]) * 16777619u;
    }
    return h;
}

static void track_newest(void) {
    int changed[V_MAXSLOT] = {0};
    int any = 0;
    for (int s = 0; s < s_slots; s++) {
        uint32_t h = slot_signature(s);
        if (h != s_sig[s]) {
            changed[s] = 1;
            any = 1;
            s_sig[s] = h;
        }
    }
    if (!any) return;
    for (int step = 0; step < s_slots; step++) {
        int s = (s_newest + step) % s_slots;
        if (changed[s] && !changed[(s + 1) % s_slots]) {
            if (s != s_newest) s_seq++;
            s_newest = s;
            return;
        }
    }
    s_newest = (s_newest + 1) % s_slots;
    s_seq++;
}

static int ensure_buffers(void) {
    size_t need_y = P010_YSIZE;
    if (V12_YSIZE > need_y) need_y = V12_YSIZE;
    if (V_YSIZE > need_y) need_y = V_YSIZE;
    size_t need_uv = P010_UVSIZE;
    if (V12_UV_SIZE > need_uv) need_uv = V12_UV_SIZE;
    if ((size_t)(TM_PITCH * V_HUV) > need_uv) need_uv = (size_t)(TM_PITCH * V_HUV);
    if (!s_tiled) s_tiled = (uint8_t *)malloc(need_y);
    if (!s_uvtiled) s_uvtiled = (uint8_t *)malloc(need_uv);
    if (!s_luma) s_luma = (uint8_t *)calloc(1, V_YSIZE);
    return (s_tiled && s_uvtiled && s_luma) ? 0 : -1;
}

static int ensure_ready_and_verified(void) {
    if (s_pid >= 0 && s_region != 0 && s_fmt != FMT_NONE) {
        if (!verify_region_still_mapped()) {
            invalidate_capture("vùng đệm khung hình đã đổi, đang dò lại");
        }
    }
    if (s_pid < 0 || !s_region || s_fmt == FMT_NONE) {
        if (locate() != 0) {
            s_ok = 0;
            return -1;
        }
    }
    return 0;
}

int tm_cap_grab_rows(int y0, int y1) {
    if (ensure_buffers()) {
        snprintf(s_status, sizeof s_status, "thiếu bộ nhớ");
        return -1;
    }
    if (y0 < 0) y0 = 0;
    if (y1 > V_HY) y1 = V_HY;
    if (y1 <= y0) return 0;
    if (ensure_ready_and_verified() != 0) return -1;
    track_newest();

    if (s_fmt == FMT_P010_LINEAR) {
        init_pq_lut();
        if (y1 > TM_H) y1 = TM_H;
        if (y1 <= y0) return 0;
        uint64_t a = s_region + (uint64_t)s_newest * P010_FRAME + (uint64_t)y0 * P010_ROW_B;
        size_t len = (size_t)(y1 - y0) * P010_ROW_B;
        if (proc_read(s_pid, a, s_tiled, len)) {
            invalidate_capture("đọc khung hình P010 lỗi, sẽ dò lại");
            return -1;
        }
        for (int r = y0; r < y1; r++) {
            const uint16_t *src = (const uint16_t *)(s_tiled + (size_t)(r - y0) * P010_ROW_B);
            uint8_t *dst = s_luma + (size_t)r * TM_PITCH;
            for (int x = 0; x < TM_W; x++)
                dst[x] = s_pq_y_lut[(src[x] >> 6) & 1023u];
        }
    } else if (s_fmt == FMT_NV12_12P) {
        init_pq_lut();
        int s0 = y0 / 8, s1 = (y1 + 7) / 8;
        uint64_t a = s_region + (uint64_t)s_newest * V12_FRAME + (uint64_t)s0 * V12_STRIP;
        size_t len = (size_t)(s1 - s0) * V12_STRIP;
        if (proc_read(s_pid, a, s_tiled, len)) {
            invalidate_capture("đọc khung hình lỗi, sẽ dò lại");
            return -1;
        }
        for (int strip = s0; strip < s1; strip++) {
            const uint8_t *src = s_tiled + (size_t)(strip - s0) * V12_STRIP;
            for (int bx = 0; bx < V12_TILES_X; bx++) {
                const uint8_t *blk = src + (size_t)bx * V12_TILE_B;
                uint8_t *dst = s_luma + (size_t)strip * 8 * TM_PITCH + bx * 8;
                for (int r = 0; r < 8; r++) {
                    uint8_t *row = dst + (size_t)r * TM_PITCH;
                    const uint8_t *rp = blk + r * 12;
                    for (int k = 0; k < 4; k++) {
                        const uint8_t *p = rp + k * 3;
                        uint16_t v0 = p[0] | ((uint16_t)(p[1] & 0x0Fu) << 8);
                        uint16_t v1 = (p[1] >> 4) | ((uint16_t)p[2] << 4);
                        row[k * 2]     = s_pq_y_lut[v0 & 1023u];
                        row[k * 2 + 1] = s_pq_y_lut[v1 & 1023u];
                    }
                }
            }
        }
    } else if (s_cap_w == 1280) {
        /* 720p SDR 8-bit -> upscale requested [y0, y1) rows into 1920x1080 s_luma coordinates */
        if (y1 > TM_H) y1 = TM_H;
        int cy0 = (y0 * s_cap_h) / TM_H;
        int cy1 = ((y1 * s_cap_h) + TM_H - 1) / TM_H;
        if (cy1 > s_cap_hy) cy1 = s_cap_hy;
        size_t strip_b = (size_t)s_cap_pitch * 16;
        int tiles_x = s_cap_pitch / 16;
        int s0 = cy0 / 16, s1 = (cy1 + 15) / 16;
        uint64_t a = s_region + (uint64_t)s_newest * s_frame_stride + (uint64_t)s0 * strip_b;
        size_t len = (size_t)(s1 - s0) * strip_b;
        if (proc_read(s_pid, a, s_tiled, len)) {
            invalidate_capture("đọc khung hình 720p lỗi, sẽ dò lại");
            return -1;
        }
        for (int ry = y0; ry < y1; ry++) {
            int py = (ry * s_cap_h) / TM_H;
            if (py >= s_cap_h) py = s_cap_h - 1;
            int strip_idx = (py >> 4) - s0;
            if (strip_idx < 0) strip_idx = 0;
            const uint8_t *ystrip = s_tiled + (size_t)strip_idx * strip_b;
            int yr = py & 15;
            uint8_t *dst = s_luma + (size_t)ry * TM_PITCH;
            for (int rx = 0; rx < TM_W; rx++) {
                int px = (rx * 1280) / TM_W;
                int bx = px >> 4;
                if (bx >= tiles_x) bx = tiles_x - 1;
                dst[rx] = ystrip[(size_t)bx * 256 + yr * 16 + (px & 15)];
            }
        }
    } else {
        int s0 = y0 / 16, s1 = (y1 + 15) / 16;
        uint64_t a = s_region + (uint64_t)s_newest * s_frame_stride + (uint64_t)s0 * V_STRIP;
        size_t len = (size_t)(s1 - s0) * V_STRIP;
        if (proc_read(s_pid, a, s_tiled, len)) {
            invalidate_capture("đọc khung hình lỗi, sẽ dò lại");
            return -1;
        }
        for (int strip = s0; strip < s1; strip++) {
            const uint8_t *src = s_tiled + (size_t)(strip - s0) * V_STRIP;
            for (int bx = 0; bx < TM_PITCH / 16; bx++) {
                const uint8_t *blk = src + (size_t)bx * 256;
                uint8_t *dst = s_luma + (size_t)strip * 16 * TM_PITCH + bx * 16;
                for (int r = 0; r < 16; r++)
                    memcpy(dst + (size_t)r * TM_PITCH, blk + r * 16, 16);
            }
        }
    }
    s_ok = 1;
    return 0;
}

int tm_cap_grab(void) { return tm_cap_grab_rows(0, TM_H); }

static int tm_cap_grab_rgb_wh(int ow, int oh, uint8_t *rgb_out) {
    if (ow <= 0 || oh <= 0 || !rgb_out) return -1;
    if (ensure_buffers()) {
        snprintf(s_status, sizeof s_status, "thiếu bộ nhớ");
        return -1;
    }

    for (int attempt = 0; attempt < 2; attempt++) {
        if (ensure_ready_and_verified() != 0) return -1;
        track_newest();

        if (s_fmt == FMT_P010_LINEAR) {
            init_pq_lut();
            uint64_t fbase = s_region + (uint64_t)s_newest * P010_FRAME;
            if (proc_read(s_pid, fbase, s_tiled, P010_YSIZE) ||
                proc_read(s_pid, fbase + P010_YSIZE, s_uvtiled, P010_UVSIZE)) {
                invalidate_capture("đọc khung hình P010 lỗi, sẽ dò lại");
                continue;
            }
            if (!live_buffers_match_fmt(P010_YSIZE, P010_UVSIZE)) {
                invalidate_capture("vùng P010 đã đổi, đang dò lại");
                continue;
            }
            for (int oy = 0; oy < oh; oy++) {
                int py = (oy * TM_H) / oh;
                int py2 = (oh < TM_H && py + 1 < TM_H) ? (py + 1) : py;
                const uint16_t *yrow  = (const uint16_t *)(s_tiled + (size_t)py  * P010_ROW_B);
                const uint16_t *yrow2 = (const uint16_t *)(s_tiled + (size_t)py2 * P010_ROW_B);
                const uint16_t *uvrow = (const uint16_t *)(s_uvtiled + (size_t)(py >> 1) * P010_ROW_B);
                uint8_t *dst = rgb_out + (size_t)oy * (size_t)ow * 3;
                for (int ox = 0; ox < ow; ox++) {
                    int px = (ox * TM_W) / ow;
                    int px2 = (ow < TM_W && px + 1 < TM_W) ? (px + 1) : px;
                    int y00   = (int)(yrow [px]  >> 6);
                    int y10_b = (int)(yrow [px2] >> 6);
                    int y01   = (int)(yrow2[px]  >> 6);
                    int y11   = (int)(yrow2[px2] >> 6);
                    int yavg = (y00 + y10_b + y01 + y11 + 2) >> 2;
                    int ymax = y00 > y10_b ? y00 : y10_b;
                    if (y01 > ymax) ymax = y01;
                    if (y11 > ymax) ymax = y11;
                    int y10 = (ymax - yavg > 96) ? ((yavg + ymax) >> 1) : yavg;
                    int uvx = px & ~1;
                    int du = (int)(uvrow[uvx]     >> 6) - 512;
                    int dv = (int)(uvrow[uvx + 1] >> 6) - 512;
                    int yv = ((y10 - 64) * 299) >> 8;
                    dst[ox * 3 + 0] = s_pq_lut[clamp_i(yv + ((431 * dv) >> 8), 0, 1023)];
                    dst[ox * 3 + 1] = s_pq_lut[clamp_i(yv - ((48 * du + 167 * dv) >> 8), 0, 1023)];
                    dst[ox * 3 + 2] = s_pq_lut[clamp_i(yv + ((550 * du) >> 8), 0, 1023)];
                }
            }
            s_ok = 1;
            return 0;
        } else if (s_fmt == FMT_NV12_12P) {
            init_pq_lut();
            int sy1 = (TM_H + 7) / 8;
            int uy1 = (TM_H / 2 + 7) / 8;
            size_t y_bytes = (size_t)sy1 * V12_STRIP;
            size_t uv_bytes = (size_t)uy1 * V12_UV_STRIP;
            uint64_t fbase = s_region + (uint64_t)s_newest * V12_FRAME;
            if (proc_read(s_pid, fbase, s_tiled, y_bytes) ||
                proc_read(s_pid, fbase + V12_UV_OFF, s_uvtiled, uv_bytes)) {
                invalidate_capture("đọc khung hình lỗi, sẽ dò lại");
                continue;
            }
            if (!live_buffers_match_fmt(y_bytes, uv_bytes)) {
                invalidate_capture("định dạng HDR/SDR đã chuyển, đang dò lại");
                continue;
            }
            for (int oy = 0; oy < oh; oy++) {
                int py = (oy * TM_H) / oh;
                int py2 = (oh < TM_H && py + 1 < TM_H) ? (py + 1) : py;
                int ys = py >> 3, yr = py & 7;
                int ys2 = py2 >> 3, yr2 = py2 & 7;
                const uint8_t *ystrip = s_tiled + (size_t)ys * V12_STRIP;
                const uint8_t *ystrip2 = s_tiled + (size_t)ys2 * V12_STRIP;
                int uvy = py >> 1;
                const uint8_t *uvstrip = s_uvtiled + (size_t)(uvy >> 3) * V12_UV_STRIP;
                int uvr = uvy & 7;
                uint8_t *dst = rgb_out + (size_t)oy * (size_t)ow * 3;
                for (int ox = 0; ox < ow; ox++) {
                    int px = (ox * TM_W) / ow;
                    int px2 = (ow < TM_W && px + 1 < TM_W) ? (px + 1) : px;
                    int y00   = (int)unpack12_at(ystrip  + (size_t)(px  >> 3) * V12_TILE_B, yr  * 8 + (px  & 7));
                    int y10_b = (int)unpack12_at(ystrip  + (size_t)(px2 >> 3) * V12_TILE_B, yr  * 8 + (px2 & 7));
                    int y01   = (int)unpack12_at(ystrip2 + (size_t)(px  >> 3) * V12_TILE_B, yr2 * 8 + (px  & 7));
                    int y11   = (int)unpack12_at(ystrip2 + (size_t)(px2 >> 3) * V12_TILE_B, yr2 * 8 + (px2 & 7));
                    int yavg = (y00 + y10_b + y01 + y11 + 2) >> 2;
                    int ymax = y00 > y10_b ? y00 : y10_b;
                    if (y01 > ymax) ymax = y01;
                    if (y11 > ymax) ymax = y11;
                    int y10 = (ymax - yavg > 96) ? ((yavg + ymax) >> 1) : yavg;
                    const uint8_t *uvblk = uvstrip + (size_t)(px >> 4) * V12_UV_TILE_B;
                    int uv_c = (px & 15) & ~1;
                    int du = (int)unpack12_at(uvblk, uvr * 16 + uv_c) - 512;
                    int dv = (int)unpack12_at(uvblk, uvr * 16 + uv_c + 1) - 512;
                    int yv = ((y10 - 64) * 299) >> 8;
                    dst[ox * 3 + 0] = s_pq_lut[clamp_i(yv + ((431 * dv) >> 8), 0, 1023)];
                    dst[ox * 3 + 1] = s_pq_lut[clamp_i(yv - ((48 * du + 167 * dv) >> 8), 0, 1023)];
                    dst[ox * 3 + 2] = s_pq_lut[clamp_i(yv + ((550 * du) >> 8), 0, 1023)];
                }
            }
            s_ok = 1;
            return 0;
        } else {
            int cw = s_cap_w, ch = s_cap_h;
            size_t strip_b = (size_t)s_cap_pitch * 16;
            uint64_t y_off_uv = (uint64_t)s_cap_pitch * (uint64_t)s_cap_hy;
            int sy1 = (ch + 15) / 16;
            int uy1 = (ch / 2 + 15) / 16;
            size_t y_bytes = (size_t)sy1 * strip_b;
            size_t uv_bytes = (size_t)uy1 * strip_b;
            uint64_t fbase = s_region + (uint64_t)s_newest * s_frame_stride;
            if (proc_read(s_pid, fbase, s_tiled, y_bytes) ||
                proc_read(s_pid, fbase + y_off_uv, s_uvtiled, uv_bytes)) {
                invalidate_capture("đọc khung hình lỗi, sẽ dò lại");
                continue;
            }
            if (!live_buffers_match_fmt(y_bytes, uv_bytes)) {
                invalidate_capture("định dạng SDR/HDR đã chuyển, đang dò lại");
                continue;
            }
            for (int oy = 0; oy < oh; oy++) {
                int py = (oy * ch) / oh;
                int py2 = (oh < ch && py + 1 < ch) ? (py + 1) : py;
                const uint8_t *ystrip = s_tiled + (size_t)(py >> 4) * strip_b;
                const uint8_t *ystrip2 = s_tiled + (size_t)(py2 >> 4) * strip_b;
                int yr = py & 15, yr2 = py2 & 15;
                int uvy = py >> 1;
                const uint8_t *uvstrip = s_uvtiled + (size_t)(uvy >> 4) * strip_b;
                int uvr = uvy & 15;
                uint8_t *dst = rgb_out + (size_t)oy * (size_t)ow * 3;
                for (int ox = 0; ox < ow; ox++) {
                    int px = (ox * cw) / ow;
                    int px2 = (ow < cw && px + 1 < cw) ? (px + 1) : px;
                    int y00   = ystrip [(size_t)(px  >> 4) * 256 + yr  * 16 + (px  & 15)];
                    int y10_b = ystrip [(size_t)(px2 >> 4) * 256 + yr  * 16 + (px2 & 15)];
                    int y01   = ystrip2[(size_t)(px  >> 4) * 256 + yr2 * 16 + (px  & 15)];
                    int y11   = ystrip2[(size_t)(px2 >> 4) * 256 + yr2 * 16 + (px2 & 15)];
                    int yavg = (y00 + y10_b + y01 + y11 + 2) >> 2;
                    int ymax = y00 > y10_b ? y00 : y10_b;
                    if (y01 > ymax) ymax = y01;
                    if (y11 > ymax) ymax = y11;
                    int yv = (ymax - yavg > 24) ? ((yavg + ymax) >> 1) : yavg;
                    int uvx = px & ~1;
                    const uint8_t *uvblk = uvstrip + (size_t)(uvx >> 4) * 256 + uvr * 16 + (uvx & 15);
                    int yc = ((yv - 16) * 298) >> 8;
                    int du = (int)uvblk[0] - 128;
                    int dv = (int)uvblk[1] - 128;
                    dst[ox * 3 + 0] = (uint8_t)clamp_i(yc + ((459 * dv) >> 8), 0, 255);
                    dst[ox * 3 + 1] = (uint8_t)clamp_i(yc - ((55 * du + 136 * dv) >> 8), 0, 255);
                    dst[ox * 3 + 2] = (uint8_t)clamp_i(yc + ((541 * du) >> 8), 0, 255);
                }
            }
            s_ok = 1;
            return 0;
        }
    }
    return -1;
}

int tm_cap_grab_rgb(int x, int y, int w, int h, int s, uint8_t *rgb_out) {
    if (s < 1) s = 1;
    if (x == 0 && y == 0 && w == TM_W && h == TM_H) {
        return tm_cap_grab_rgb_wh(TM_W / s, TM_H / s, rgb_out);
    }
    int ow = w / s, oh = h / s;
    if (ow < 1 || oh < 1 || !rgb_out) return -1;
    uint8_t *full = (uint8_t *)malloc((size_t)TM_W * (size_t)TM_H * 3);
    if (!full) return -1;
    if (tm_cap_grab_rgb_wh(TM_W, TM_H, full) != 0) {
        free(full);
        return -1;
    }
    for (int oy = 0; oy < oh; oy++) {
        int py = clamp_i(y + oy * s, 0, TM_H - 1);
        uint8_t *dst = rgb_out + (size_t)oy * (size_t)ow * 3;
        for (int ox = 0; ox < ow; ox++) {
            int px = clamp_i(x + ox * s, 0, TM_W - 1);
            memcpy(dst + ox * 3, full + ((size_t)py * TM_W + (size_t)px) * 3, 3);
        }
    }
    free(full);
    return 0;
}

int tm_cap_debug_maps(char *out, size_t out_size) {
    size_t n = 0;
#define DPUT(...) do { int w_ = snprintf(out + n, out_size > n ? out_size - n : 0, __VA_ARGS__); \
                       if (w_ > 0) n += (size_t)w_; if (n >= out_size) n = out_size - 1; } while (0)
    pthread_mutex_lock(&s_lock);
    DPUT("s_pid %d region 0x%lx map_base 0x%lx fmt %d slots %d newest %d mdbg %d status %s\n",
         (int)s_pid, (unsigned long)s_region, (unsigned long)s_map_base,
         s_fmt, s_slots, s_newest, s_mdbg_mode, s_status);
    pid_t qpid = (s_pid > 0) ? s_pid : find_pid("SceAvCapture");
    if (qpid > 0) {
        int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, qpid};
        size_t size = 0;
        char *buf = sysctl_alloc(mib, 4, &size);
        if (buf) {
            for (char *ptr = buf; ptr < buf + size;) {
                struct kinfo_vmentry *kve = (struct kinfo_vmentry *)ptr;
                if (kve->kve_structsize <= 0) break;
                ptr += kve->kve_structsize;
                uint64_t sz = kve->kve_end - kve->kve_start;
                if (sz < 2000000ull) continue;
                DPUT("0x%lx..0x%lx sz=%10lu prot=%x tp=%d %s\n",
                     (unsigned long)kve->kve_start, (unsigned long)kve->kve_end,
                     (unsigned long)sz, kve->kve_protection, kve->kve_type, kve->kve_path);
            }
            free(buf);
        }
    }
    pthread_mutex_unlock(&s_lock);
#undef DPUT
    return (int)n;
}

int tm_cap_debug_read(uint64_t addr, void *buf, size_t len) {
    pid_t pid = (s_pid > 0) ? s_pid : find_pid("SceAvCapture");
    if (pid < 0) return -1;
    return proc_read(pid, (uintptr_t)addr, buf, len);
}
