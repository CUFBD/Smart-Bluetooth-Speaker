#include "vad_wrapper.h"
#include "common_audio/vad/include/webrtc_vad.h"
#include <cstdlib>
#include <cstdio>
#include "sherpa-ncnn/csrc/voice-activity-detector.h"
#include "sherpa-ncnn/csrc/silero-vad-model-config.h"

#include <iostream>
#include <vector>
#include <string>

using namespace sherpa_ncnn;

struct VadEngine {
    VadInst *rtc = nullptr;
    int16_t frame[320]{};
    unsigned used = 0, run = 0, hold = 0;
    ~VadEngine() { if (rtc) WebRtcVad_Free(rtc); }
    std::unique_ptr<VoiceActivityDetector> vad;
};

extern "C" {

void* vad_engine_create(const char* model_dir, int sample_rate) {
    if (!model_dir) return nullptr;

    VadEngine* engine = new VadEngine();

    if (sample_rate == 16000 && !std::getenv("XZ_USE_SILERO")) {
        engine->rtc = WebRtcVad_Create();
        if (engine->rtc && WebRtcVad_Init(engine->rtc) == 0 &&
            WebRtcVad_set_mode(engine->rtc, 3) == 0) {
            std::puts("[VAD] WebRTC mode=3 frame=20ms");
            return engine;
        }
        delete engine;
        engine = new VadEngine();
    }
    SileroVadModelConfig config;
    config.model_dir = model_dir;
    config.sample_rate = sample_rate;
    config.window_size = 512; // Typical window size for 16kHz
    config.threshold = 0.50f;
    config.min_silence_duration = 0.30f;
    config.min_speech_duration = 0.20f;
    config.use_vulkan_compute = false;
    config.num_threads = 1;

    // We pass a 15.0s buffer size to pre-allocate enough memory upfront (approx 960KB).
    // This prevents the internal ring buffer from dynamically expanding (which causes "Overflow!"
    // logs and std::bad_alloc OOM crashes on the memory-constrained T113 board).
    // The audio thread also resets it after a long idle period, rather than at every dialogue turn.
    engine->vad = std::make_unique<VoiceActivityDetector>(config, 15.0f);

    return engine;
}

void vad_process_audio(void* engine_ptr, const int16_t* pcm_data, size_t samples) {
    VadEngine* engine = static_cast<VadEngine*>(engine_ptr);
    if (!engine || !pcm_data || samples > 4096) return;
    if (engine->rtc) {
        for (size_t i = 0; i < samples; ++i) {
            engine->frame[engine->used++] = pcm_data[i];
            if (engine->used < 320) continue;
            engine->used = 0;
            int result = WebRtcVad_Process(engine->rtc, 16000, engine->frame, 320);
            if (result == 1) {
                if (engine->run < 5) ++engine->run;
            } else engine->run = 0;
            if (engine->run >= 5) engine->hold = 6;
            else if (engine->hold) --engine->hold;
        }
        return;
    }
    if (!engine->vad) return;
    if (samples == 0 || samples > 4096) return;  // 安全上限

    // 使用栈上固定大小缓冲区，避免每帧 heap 分配 (T113 内存紧张)
    float float_samples[4096];
    for (size_t i = 0; i < samples; ++i) {
        float_samples[i] = pcm_data[i] / 32768.0f;
    }

    engine->vad->AcceptWaveform(float_samples, samples);
}

int vad_is_speech_detected(void* engine_ptr) {
    VadEngine* engine = static_cast<VadEngine*>(engine_ptr);
    if (engine && engine->rtc) return engine->hold != 0;
    if (!engine || !engine->vad) return 0;

    return engine->vad->IsSpeechDetected() ? 1 : 0;
}

void vad_clear(void* engine_ptr) {
    VadEngine* engine = static_cast<VadEngine*>(engine_ptr);
    if (engine && engine->rtc) {
        engine->used = engine->run = engine->hold = 0;
        WebRtcVad_Init(engine->rtc);
        WebRtcVad_set_mode(engine->rtc, 3);
        return;
    }
    if (!engine || !engine->vad) return;
    
    engine->vad->Reset();
}

void vad_pop(void* engine_ptr) {
    VadEngine* engine = static_cast<VadEngine*>(engine_ptr);
    if (!engine || !engine->vad) return;
    if (!engine->vad->Empty()) {
        engine->vad->Pop();
    }
}


void vad_engine_destroy(void* engine_ptr) {
    VadEngine* engine = static_cast<VadEngine*>(engine_ptr);
    if (engine) {
        delete engine;
    }
}

}
