/* Thuyet Minh: speech output (VieNeu v3 Nano on ONNX Runtime + sceAudioOut).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Load models/voices from `dir` (e.g. /data/thuyetminh/models/tts). */
int tm_tts_init(const char *dir, int threads);
int tm_tts_ready(void);
const char *tm_tts_status(void);

int tm_tts_voice_count(void);
const char *tm_tts_voice_id(int i);
const char *tm_tts_voice_name(int i);
const char *tm_tts_voice_gender(int i);
const char *tm_tts_voice_desc(int i);

/* Queue `text` (UTF-8).
 *   interrupt=0: append to queue
 *   interrupt=1: stop current audio + clear queue (for manual test/preview)
 *   interrupt=2: smart live-subtitle mode (replace stale queued/unsent jobs)
 * Returns 0 when queued. */
int tm_tts_say(const char *text, const char *voice, float speed, int volume, int interrupt);

/* Stop current speech and clear the queue. */
void tm_tts_stop(void);

/* 1 while audio is playing or queued. */
int tm_tts_busy(void);

/* 1 while neural synthesis is actively running on ORT (so OCR yields CPU). */
int tm_tts_synthesizing(void);

/* Run hardware/ORT microbenchmark and return JSON summary in `out`. */
int tm_tts_bench(char *out, int out_sz);

#ifdef __cplusplus
}
#endif
