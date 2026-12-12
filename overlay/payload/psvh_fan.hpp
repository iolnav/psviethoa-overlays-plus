#pragma once

/* PSVIETHOA: ghi de nhiet do muc tieu cua quat PS5.
 *
 * PS5 KHONG cho dat thang toc do quat. Ioctl `/dev/icc_fan` dat NHIET DO
 * MUC TIEU cho bo dieu khien tu dong (autoservo) — chinh bo do moi la thu
 * chay quat theo nhiet. Ta chi doi muc tieu cua no:
 *
 *     muc tieu THAP  ->  may phai giu mat hon  ->  quat QUAY MANH hon
 *     muc tieu CAO   ->  cho phep nong hon     ->  quat EM hon
 *
 * Nen chi can MOT gia tri, khong can duong cong nhieu diem: dat muc tieu
 * roi de phan cung tu lo phan con lai.
 *
 * Dai hop le 50..91 C, lay tu src/sm_fan.c cua ShadowMount+ (da chay that).
 */

#include <stdint.h>

#define PSVH_FAN_TARGET_MIN 50
#define PSVH_FAN_TARGET_MAX 91

/* Goi dinh ky. `enabled` = false thi tra muc tieu goc ve cho he thong.
 * Tu lo gian cach giua hai lan ghi, goi day cung khong sao. */
/* `target_c` la nhiet CPU nguoi dung muon (so hien tren HUD). Quat that ra
 * giu nhiet theo cam bien SoC, nen ham tu bu chenh lech CPU - SoC. */
void psvh_fan_tick(bool enabled, int target_c, int cpu_c, int soc_c);

/* Muc tieu SoC dang that su duoc dat, 0 neu chua dat gi (dang de he thong lo). */
int psvh_fan_current_target(void);

/* Muc tieu goc cua he thong, doc duoc o lan cham dau tien; 0 neu chua biet. */
int psvh_fan_system_target(void);

/* Go overlay: tra muc tieu goc cho he thong de ban nap sau doc dung muc goc. */
void psvh_fan_shutdown(void);
