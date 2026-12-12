/* PSVIETHOA: ghi de nhiet do muc tieu cua quat PS5. Xem psvh_fan.hpp.
 *
 * Cong thuc ioctl lay tu src/sm_fan.c cua ShadowMount+ (chay that tren may
 * nay nhieu thang):
 *
 *   mo    : open("/dev/icc_fan", O_RDWR)
 *   doc   : ioctl(fd, 0xC01C8F08, cfg)   cfg = 28 byte, cfg[2] = 0 (selector)
 *   ghi   : ioctl(fd, 0xC01C8F07, cfg)   nhiet do muc tieu nam o cfg[5]
 *   kiem  : doc lai, so cfg[5] co dung khong — khong tin lenh ghi suong
 */
#include "psvh_fan.hpp"
#include "../common/log.h"

#include <stdio.h>
#include <string.h>

extern "C" long __syscall(long n, ...);

#define FAN_DEVICE "/dev/icc_fan"
#define FAN_GET_AUTOSERVO 0xC01C8F08UL
#define FAN_SET_AUTOSERVO 0xC01C8F07UL
#define FAN_CONFIG_SIZE 28u
#define FAN_SELECTOR_OFFSET 2u
#define FAN_TARGET_OFFSET 5u

/* Moi lan ghi la mot lenh xuong vi dieu khien phu, dung goi lien tuc.
 * Chi ghi khi doi trang thai ep/nha hoac lech >= 2 C, toi da 3 s mot lan. */

static int s_applied_target = 0;   /* muc tieu ta dang dat, 0 = chua dat */
static int s_system_target = 0;    /* muc tieu goc cua he thong */
static bool s_warned = false;

/* Muc tieu GOC cua he thong phai song qua cac lan nap chong overlay: ban
 * moi nap len doc phan cung se thay muc tieu ban cu de lai (vd 71) va tuong
 * nham do la muc goc (that ra 87). Nen ghi muc goc vao /system_tmp — thu muc
 * nay tu xoa khi khoi dong lai, dung luc phan cung cung ve muc goc. */
#define FAN_SYS_FILE "/system_tmp/psvh_fan_system_target"

static void sys_target_load(void) {
    if (s_system_target != 0) return;
    long fd = __syscall(5 /* SYS_open */, FAN_SYS_FILE, 0 /* O_RDONLY */, 0);
    if (fd < 0) return;
    char buf[8] = {0};
    long n = __syscall(3 /* SYS_read */, fd, buf, sizeof(buf) - 1);
    __syscall(6 /* SYS_close */, fd);
    int v = 0;
    for (long i = 0; i < n && buf[i] >= '0' && buf[i] <= '9'; i++) v = v * 10 + (buf[i] - '0');
    if (v >= 50 && v <= 99) {
        s_system_target = v;
        LOG_INFO("[FAN] muc tieu goc lay tu %s: %d C", FAN_SYS_FILE, v);
    }
}

static void sys_target_store(int v) {
    long fd = __syscall(5, FAN_SYS_FILE, 0x0001 | 0x0200 | 0x0400 /* WRONLY|CREAT|TRUNC */, 0666);
    if (fd < 0) return;
    char buf[8];
    int n = snprintf(buf, sizeof(buf), "%d\n", v);
    __syscall(4 /* SYS_write */, fd, buf, (long)n);
    __syscall(6, fd);
}

static int clamp_target(int value) {
    if (value < PSVH_FAN_TARGET_MIN) return PSVH_FAN_TARGET_MIN;
    if (value > PSVH_FAN_TARGET_MAX) return PSVH_FAN_TARGET_MAX;
    return value;
}

static int fan_read_target(int fd, unsigned char* config_out) {
    memset(config_out, 0, FAN_CONFIG_SIZE);
    config_out[FAN_SELECTOR_OFFSET] = 0;
    if (__syscall(54 /* SYS_ioctl */, fd, FAN_GET_AUTOSERVO, config_out) != 0)
        return -1;
    return (int)config_out[FAN_TARGET_OFFSET];
}

/* Tra ve muc tieu da dat duoc, hoac -1 khi that bai. */
static int fan_write_target(int target_c) {
    long fd = __syscall(5 /* SYS_open */, FAN_DEVICE, 2 /* O_RDWR */, 0);
    if (fd < 0) return -1;

    unsigned char config[FAN_CONFIG_SIZE];
    int current = fan_read_target((int)fd, config);
    if (current < 0) {
        __syscall(6 /* SYS_close */, fd);
        return -1;
    }
    /* Nho muc tieu goc ngay lan dau cham vao, de con tra lai duoc. */
    sys_target_load();
    if (s_system_target == 0) {
        s_system_target = current;
        sys_target_store(current);
    }

    if (current == target_c) {
        __syscall(6, fd);
        return target_c;
    }

    config[FAN_TARGET_OFFSET] = (unsigned char)target_c;
    if (__syscall(54, fd, FAN_SET_AUTOSERVO, config) != 0) {
        __syscall(6, fd);
        return -1;
    }
    unsigned char verify[FAN_CONFIG_SIZE];
    int readback = fan_read_target((int)fd, verify);
    __syscall(6, fd);
    return readback == target_c ? target_c : -1;
}

/* Do tren may that 2026-11-22 (Ghost of Yotei):
 *  - Bo autoservo do cam bien SoC, HUD hien CPU; CPU nong hon SoC 4..16 C tuy
 *    tai, nen tru mot do lech co dinh luon sai luc tai doi.
 *  - Autoservo gan nhu bat/tat: SoC vuot muc tieu -> quat 100% sau ~5 s; SoC
 *    xuong duoi -> van giu 100% them ~10 s roi ve 19-33%.
 *  - Muc tieu 50 bi may phot lo (SoC 70, quat dung 33%); 59-60 thi an.
 * Nen bam thang theo CPU: CPU >= muc tieu -> ep quat (muc tieu SoC = SoC - 3,
 * bam theo SoC de quat khong tu nha giua chung); CPU <= muc tieu - 3 -> tra
 * muc tieu goc ngay de quat nha som. Giua hai nguong thi giu trang thai cu. */
#define FAN_SERVO_FLOOR 58        /* muc tieu SoC thap nhat dam ghi (50 bi bo qua) */
#define FAN_RELEASE_BAND 3        /* CPU xuong duoi muc tieu bay nhieu thi nha */
#define FAN_TRAIL_BELOW 3         /* luc ep: muc tieu SoC = SoC - 3 */
#define FAN_TRAIL_TICKS 3         /* luc ep: chinh lai toi da 3 s mot lan */

static bool s_engaged = false;
static int s_trail_ticks = 0;

static void sys_target_ensure(void) {
    sys_target_load();
    if (s_system_target != 0) return;
    long fd = __syscall(5 /* SYS_open */, FAN_DEVICE, 2 /* O_RDWR */, 0);
    if (fd < 0) return;
    unsigned char config[FAN_CONFIG_SIZE];
    int current = fan_read_target((int)fd, config);
    __syscall(6 /* SYS_close */, fd);
    if (current > 0) {
        s_system_target = current;
        sys_target_store(current);
    }
}

/* Muc tieu SoC duoc phep ghi: [FAN_SERVO_FLOOR, muc tieu goc]. */
static int servo_clamp(int v) {
    int ceiling = s_system_target > 0 ? s_system_target : PSVH_FAN_TARGET_MAX;
    if (v > ceiling) v = ceiling;
    if (v < FAN_SERVO_FLOOR) v = FAN_SERVO_FLOOR;
    return v;
}

static void fan_release(const char* why) {
    if (s_applied_target != 0 && s_system_target > 0) {
        if (fan_write_target(s_system_target) >= 0)
            LOG_INFO("[FAN] %s: tra muc tieu ve he thong %d C", why, s_system_target);
    }
    s_applied_target = 0;
}

void psvh_fan_tick(bool enabled, int target_c, int cpu_c, int soc_c) {
    if (!enabled) {
        fan_release("tat ghi de");
        s_engaged = false;
        return;
    }
    target_c = clamp_target(target_c);
    if (cpu_c <= 0 || soc_c <= 0) return;
    sys_target_ensure();

    bool was = s_engaged;
    if (cpu_c >= target_c) s_engaged = true;
    else if (cpu_c <= target_c - FAN_RELEASE_BAND) s_engaged = false;

    if (!s_engaged) {
        if (was) LOG_INFO("[FAN] CPU %d <= %d: nha quat", cpu_c, target_c - FAN_RELEASE_BAND);
        fan_release("CPU da mat");
        return;
    }

    int want = servo_clamp(soc_c - FAN_TRAIL_BELOW);
    if (was && s_applied_target != 0) {
        if (++s_trail_ticks < FAN_TRAIL_TICKS) return;
        s_trail_ticks = 0;
        int diff = want - s_applied_target;
        if (diff < 0) diff = -diff;
        if (diff < 2) return;          /* du gan, khoi ghi */
    }
    s_trail_ticks = 0;
    if (fan_write_target(want) < 0) {
        if (!s_warned) {
            s_warned = true;
            LOG_WARN("[FAN] khong dat duoc muc tieu %d C", want);
        }
        return;
    }
    if (!was)
        LOG_INFO("[FAN] CPU %d >= %d: ep quat, muc tieu SoC %d C (soc %d)",
                 cpu_c, target_c, want, soc_c);
    s_applied_target = want;
}

void psvh_fan_shutdown(void) {
    fan_release("go overlay");
}

int psvh_fan_current_target(void) { return s_applied_target; }
int psvh_fan_system_target(void) { return s_system_target; }
