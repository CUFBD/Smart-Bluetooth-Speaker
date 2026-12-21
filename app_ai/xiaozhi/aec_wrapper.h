#ifndef AEC_WRAPPER_H
#define AEC_WRAPPER_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Create and configure the WebRTC APM engine
void* aec_engine_create(int sample_rate, int num_channels);

// Feed the far-end (speaker/TTS) audio to the APM reference buffer
// This allows the engine to know what audio is being played out of the speaker.
void aec_process_far_end(void* engine, const int16_t* tts_data, size_t samples);

// Process the near-end (microphone) audio to remove echo and noise.
// 160 mono samples at 16 kHz. Returns 0 on success, nonzero on failure.
// Speech detection is handled separately by Silero.
// `delay_ms` is the estimated delay between far-end playback and near-end capture.
int aec_process_near_end(void* engine, const int16_t* mic_data, int16_t* clean_data, size_t samples, int delay_ms);

// Destroy the APM engine and free resources
void aec_engine_destroy(void* engine);

#ifdef __cplusplus
}
#endif

#endif // AEC_WRAPPER_H
