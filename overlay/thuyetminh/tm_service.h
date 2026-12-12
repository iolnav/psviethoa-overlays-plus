/* Thuyet Minh engine: HTTP API on 8390 + the region watch loop.
 * See API.md.  SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define TM_ROOT      "/data/thuyetminh"
#define TM_PORT      8390
#define TM_VERSION   "0.3.0"

/* Ask an engine that is already running to exit (frees the port). */
void tm_service_ask_old_to_quit(void);

/* Start the HTTP server and the watch loop.  0 when listening. */
int tm_service_start(void);

/* 1 until /api/tm/quit (or a newer engine) stops it. */
int tm_service_alive(void);

void tm_log(const char *fmt, ...);

#ifdef __cplusplus
}
#endif
