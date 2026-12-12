/* Thuyet Minh: read the live game picture (luma) from SceAvCapture.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TM_W      1920
#define TM_H      1080
#define TM_PITCH  2048   /* row pitch of tm_cap_luma() */

/* Lock around every grab + read of the luma buffer. */
void tm_cap_lock(void);
void tm_cap_unlock(void);

/* Refresh rows [y0, y1) of the newest frame into the luma buffer
 * (whole 16-row strips are read).  Caller holds the lock.
 * Returns 0, or -1 (see tm_cap_status()). */
int tm_cap_grab_rows(int y0, int y1);

/* Grab crop (x,y,w,h) downscaled by s into RGB24 buffer (ow*oh*3 bytes,
 * where ow=max(1,w/s), oh=max(1,h/s)).  Caller holds the lock. */
int tm_cap_grab_rgb(int x, int y, int w, int h, int s, uint8_t *rgb_out);

/* Same, whole frame. */
int tm_cap_grab(void);

/* Linear 8-bit luma, TM_PITCH x 1088, valid while locked. */
const uint8_t *tm_cap_luma(void);

/* Human readable state of the capture path. */
const char *tm_cap_status(void);

/* 1 while the last grab worked. */
int tm_cap_ok(void);

/* Monotonic counter bumped when a new encoder frame shows up. */
uint64_t tm_cap_frame_seq(void);

/* Debug helpers (served on /debug/maps and /debug/raw). */
int tm_cap_debug_maps(char *out, size_t out_size);
int tm_cap_debug_read(uint64_t addr, void *buf, size_t len);

#ifdef __cplusplus
}
#endif
