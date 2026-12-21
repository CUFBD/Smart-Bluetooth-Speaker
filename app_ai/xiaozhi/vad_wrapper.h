#ifndef VAD_WRAPPER_H
#define VAD_WRAPPER_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// WebRTC VAD by default, optional Sherpa-NCNN via XZ_USE_SILERO.
// model_dir: path to the directory containing silero_vad.bin and silero_vad.param
// sample_rate: usually 16000
void* vad_engine_create(const char* model_dir, int sample_rate);

// Process the near-end (microphone) audio for voice activity detection
// engine: the VAD engine instance
// pcm_data: 16-bit PCM audio data
// samples: number of samples (e.g., 160 for 10ms at 16kHz)
void vad_process_audio(void* engine, const int16_t* pcm_data, size_t samples);

// Check if speech was detected in the last processed segment
// Returns 1 if Voice Activity (VAD) is detected, 0 otherwise.
int vad_is_speech_detected(void* engine);

// Clear the VAD buffer and state
void vad_clear(void* engine);

// Pop the detected speech segments to prevent memory leaks
void vad_pop(void* engine);

// Destroy the VAD engine and free resources
void vad_engine_destroy(void* engine);

#ifdef __cplusplus
}
#endif

#endif // VAD_WRAPPER_H
