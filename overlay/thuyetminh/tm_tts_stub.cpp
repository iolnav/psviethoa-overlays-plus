/* Placeholder until the VieNeu port lands: reports "no voice".
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "tm_tts.h"

extern "C" {
int tm_tts_init(const char*, int) { return -1; }
int tm_tts_ready(void) { return 0; }
const char* tm_tts_status(void) { return "chưa có bộ giọng đọc (đang làm VieNeu)"; }
int tm_tts_voice_count(void) { return 0; }
const char* tm_tts_voice_id(int) { return ""; }
const char* tm_tts_voice_name(int) { return ""; }
int tm_tts_say(const char*, const char*, float, int, int) { return -1; }
int tm_tts_busy(void) { return 0; }
}
