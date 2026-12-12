/* PSVIETHOA Thuyet Minh: tile + resource check + engine start, in the loader.
 *
 * The overlay ELF stays light: the heavy narration engine (OCR + voice) is
 * /data/thuyetminh/tm_engine.elf, copied there by the user together with the
 * models.  At start the loader
 *   1. registers the "PSVIETHOA Thuyet Minh" tile (Media), deep-linking to
 *      http://127.0.0.1:8386/#tm
 *   2. checks the files under /data/thuyetminh and tells the user what is
 *      missing
 *   3. if all is there and the engine is not already listening on 8390,
 *      hands tm_engine.elf to elfldr (127.0.0.1:9021)
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PSVH_TM_ROOT   "/data/thuyetminh"
#define PSVH_TM_PORT   8390

/* Writes a JSON object {"ok":bool,"running":bool,"mode":bool,"missing":[...]} into out. */
int psvh_tm_check_json(char *out, size_t out_size);

/* Persisted master narration service mode (1 = enabled, 0 = off to save CPU/RAM). */
int psvh_tm_get_mode(void);
void psvh_tm_set_mode(int on);

/* Start the engine now (if resources are complete and it is not running).
 * Returns 0 when it is running or was handed to elfldr. */
int psvh_tm_start_engine(char *msg, size_t msg_size);

/* Stop the running engine immediately (frees 100% CPU/RAM). */
int psvh_tm_stop_engine(char *msg, size_t msg_size);

/* Register the "PSVIETHOA Thuyet Minh" tile (needs the raised authid, so the
 * loader calls it from its tile thread). */
int psvh_tm_install_tile(void);

/* Check + start, in its own thread; never blocks the caller. */
void psvh_tm_autostart(void);

#ifdef __cplusplus
}
#endif
