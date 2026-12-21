#ifndef XIAOZHI_KWS_TFLM_H
#define XIAOZHI_KWS_TFLM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct KwsEngine KwsEngine;

/*
 * Create a streaming microWakeWord engine.
 * model_path: TFLite model file (e.g. /tmp/model/kws.tflite)
 * wake_word:  text sent to the cloud after detection
 * cutoff:     probability cutoff 0..1 (0.97 recommended by the model manifest)
 * window:     sliding average window (5 recommended)
 * Returns NULL on failure; use kws_engine_last_error() for details.
 */
KwsEngine *kws_engine_create(const char *model_path, const char *wake_word,
                             float cutoff, int window);

void kws_engine_destroy(KwsEngine *engine);

/*
 * Feed 16 kHz mono signed 16-bit PCM.
 * Returns 1 when the wake word is detected, 0 when no detection,
 * -1 on inference error.
 */
int kws_engine_process(KwsEngine *engine, const int16_t *samples, size_t count);

/* Allow alternate classifier frames during sustained quiet playback. */
void kws_engine_set_economy(KwsEngine *engine, int enabled);

/* Clear streaming window/probability state (preserves ambient noise floor). */
void kws_engine_reset(KwsEngine *engine);

/* Dynamically update probability cutoff (0..1) and sliding average window. */
void kws_engine_set_sensitivity(KwsEngine *engine, float cutoff, int window);

const char *kws_engine_wake_word(KwsEngine *engine);
const char *kws_engine_last_error(KwsEngine *engine);
int kws_engine_last_prob(KwsEngine *engine);
int kws_engine_take_max_prob(KwsEngine *engine);

#ifdef __cplusplus
}
#endif

#endif  // XIAOZHI_KWS_TFLM_H
