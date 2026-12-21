#include "aec_wrapper.h"
#include "webrtc/modules/audio_processing/include/audio_processing.h"
#include "webrtc/api/scoped_refptr.h"
#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <pthread.h>

using namespace webrtc;

struct AecEngine {
    rtc::scoped_refptr<webrtc::AudioProcessing> apm;
    StreamConfig stream{16000, 1};
    int16_t reverse[160]{};
    pthread_mutex_t mutex;
};

extern "C" {

void* aec_engine_create(int sample_rate, int num_channels) {
    if (sample_rate != 16000 || num_channels != 1) return nullptr;
    AecEngine* engine = new AecEngine();
    pthread_mutex_init(&engine->mutex, nullptr);

    engine->apm = AudioProcessingBuilder().Create();

    AudioProcessing::Config config = engine->apm->GetConfig();
    config.echo_canceller.enabled = true;
    config.high_pass_filter.enabled = true;
    config.noise_suppression.enabled = true;
    config.noise_suppression.level = AudioProcessing::Config::NoiseSuppression::kLow;
    auto& agc = config.gain_controller2;
    agc.enabled = std::getenv("XZ_DISABLE_AGC") == nullptr;
    agc.adaptive_digital.enabled = agc.enabled;
    agc.adaptive_digital.initial_gain_db = 3.0f;
    agc.adaptive_digital.max_gain_db = 8.0f;
    agc.adaptive_digital.headroom_db = 8.0f;
    agc.adaptive_digital.max_output_noise_level_dbfs = -50.0f;
    engine->apm->ApplyConfig(config);
    if (engine->apm->Initialize() != 0) {
        aec_engine_destroy(engine);
        return nullptr;
    }
    std::printf("[AEC] NS=low AGC2=%d max_gain_db=8\n", agc.enabled);
    return engine;
}

void aec_process_far_end(void* engine_ptr, const int16_t* tts_data, size_t samples) {
    AecEngine* engine = static_cast<AecEngine*>(engine_ptr);
    if (!engine || !engine->apm || !tts_data || samples != 160) return;
    pthread_mutex_lock(&engine->mutex);
    engine->apm->ProcessReverseStream(tts_data, engine->stream, engine->stream, engine->reverse);
    pthread_mutex_unlock(&engine->mutex);
}

int aec_process_near_end(void* engine_ptr, const int16_t* mic_data, int16_t* clean_data, size_t samples, int delay_ms) {
    AecEngine* engine = static_cast<AecEngine*>(engine_ptr);
    if (!mic_data || !clean_data || samples != 160) return -1;
    if (!engine || !engine->apm) {
        std::copy_n(mic_data, samples, clean_data);
        return -1;
    }
    pthread_mutex_lock(&engine->mutex);
    engine->apm->set_stream_delay_ms(delay_ms);
    int err = engine->apm->ProcessStream(mic_data, engine->stream, engine->stream, clean_data);
    pthread_mutex_unlock(&engine->mutex);
    if (err != 0) std::copy_n(mic_data, samples, clean_data);
    return err;
}

void aec_engine_destroy(void* engine_ptr) {
    AecEngine* engine = static_cast<AecEngine*>(engine_ptr);
    if (engine) {
        pthread_mutex_lock(&engine->mutex);
        engine->apm = nullptr;
        pthread_mutex_unlock(&engine->mutex);
        pthread_mutex_destroy(&engine->mutex);
        delete engine;
    }
}

}
