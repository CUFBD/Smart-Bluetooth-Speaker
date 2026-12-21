/**
 * @file kws_tflm.cpp
 * @brief T113 专用 KWS：microWakeWord INT8 TFLite + TFLite-Micro + 40 维 log-mel 前端。
 *
 * 替换原 Sherpa-NCNN 流式 Transducer 热词方案：
 *  - 模型约 60KB，tensor arena 约 19~23KB；
 *  - 实测 T113 Cortex-A7 单次推理约 0.56ms（200 次平均），远低于 10ms 帧长；
 *  - 检测采用 5 帧滑动平均，cutoff 默认 0.97。
 */
#include "kws_tflm.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "tensorflow/lite/micro/micro_allocator.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/micro/micro_resource_variable.h"
#include "tensorflow/lite/micro/schema/schema_generated.h"

extern "C" {
#include "tensorflow/lite/experimental/microfrontend/lib/frontend.h"
#include "tensorflow/lite/experimental/microfrontend/lib/frontend_util.h"
}

namespace {

constexpr int kFeatureSize = 40;
constexpr int kMaxWindow = 8;
constexpr int kArenaSize = 64 * 1024;
constexpr int kInitialWarmupSlices = 40;   // 400ms boot warmup for PCAN noise floor
constexpr int kPostResetGuardSlices = 20;  // 200ms post-turn guard (avoid 2s deafness)
constexpr int kReservedVariables = 8;

bool LoadModelFile(const char* path, uint8_t** data, size_t* size) {
  FILE* f = fopen(path, "rb");
  if (!f) return false;
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return false;
  }
  long n = ftell(f);
  if (n <= 0 || n > 4 * 1024 * 1024) {
    fclose(f);
    return false;
  }
  fseek(f, 0, SEEK_SET);
  *data = static_cast<uint8_t*>(malloc(static_cast<size_t>(n)));
  if (*data == nullptr) {
    fclose(f);
    return false;
  }
  if (fread(*data, 1, static_cast<size_t>(n), f) != static_cast<size_t>(n)) {
    free(*data);
    *data = nullptr;
    fclose(f);
    return false;
  }
  fclose(f);
  *size = static_cast<size_t>(n);
  return true;
}

}  // namespace

struct KwsEngine {
  FrontendState frontend = {};
  tflite::MicroMutableOpResolver<13> resolver;
  tflite::MicroInterpreter* interpreter = nullptr;
  tflite::MicroAllocator* allocator = nullptr;
  tflite::MicroResourceVariables* vars = nullptr;
  uint8_t* model_data = nullptr;
  size_t model_size = 0;
  uint8_t* arena = nullptr;
  TfLiteTensor* input = nullptr;
  TfLiteTensor* output = nullptr;
  int8_t* input_data = nullptr;
  int stride = 1;
  int stride_step = 0;
  bool economy = false;
  unsigned quiet_samples = 0;
  bool skip_next = false;
  uint8_t probs[kMaxWindow] = {0};
  int window = 4;
  int prob_index = 0;
  uint8_t last_prob = 0;
  uint8_t max_prob = 0;
  int ignore_windows = -kInitialWarmupSlices;
  uint8_t cutoff = 199;
  char wake_word[64] = {0};
  char error[128] = {0};
};

namespace {

void SetError(KwsEngine* e, const char* msg) {
  if (e != nullptr) snprintf(e->error, sizeof(e->error), "%s", msg);
}

bool RegisterOps(KwsEngine* e) {
  if (e->resolver.AddAssignVariable() != kTfLiteOk) return false;
  if (e->resolver.AddCallOnce() != kTfLiteOk) return false;
  if (e->resolver.AddConcatenation() != kTfLiteOk) return false;
  if (e->resolver.AddConv2D() != kTfLiteOk) return false;
  if (e->resolver.AddDepthwiseConv2D() != kTfLiteOk) return false;
  if (e->resolver.AddFullyConnected() != kTfLiteOk) return false;
  if (e->resolver.AddLogistic() != kTfLiteOk) return false;
  if (e->resolver.AddQuantize() != kTfLiteOk) return false;
  if (e->resolver.AddReadVariable() != kTfLiteOk) return false;
  if (e->resolver.AddReshape() != kTfLiteOk) return false;
  if (e->resolver.AddSplitV() != kTfLiteOk) return false;
  if (e->resolver.AddStridedSlice() != kTfLiteOk) return false;
  if (e->resolver.AddVarHandle() != kTfLiteOk) return false;
  return true;
}

void ApplySensitivity(KwsEngine* e, float cutoff, int window) {
  if (window < 1) window = 1;
  if (window > kMaxWindow) window = kMaxWindow;
  if (window != e->window) {
    for (int i = 0; i < kMaxWindow; ++i) e->probs[i] = 0;
    e->prob_index = 0;
  }
  e->window = window;

  float c = cutoff;
  if (!(c > 0.0f) || c > 1.0f) c = 0.78f;
  int cutoff_q = static_cast<int>(c * 255.0f + 0.5f);
  if (cutoff_q < 1) cutoff_q = 1;
  if (cutoff_q > 254) cutoff_q = 254;
  e->cutoff = static_cast<uint8_t>(cutoff_q);
}

void ResetProbs(KwsEngine* e, int guard_slices) {
  for (int i = 0; i < kMaxWindow; ++i) e->probs[i] = 0;
  e->prob_index = 0;
  e->ignore_windows = -guard_slices;
  e->quiet_samples = 0;
  e->skip_next = false;
}

}  // namespace

extern "C" KwsEngine* kws_engine_create(const char* model_path,
                                         const char* wake_word, float cutoff,
                                         int window) {
  if (model_path == nullptr) return nullptr;
  KwsEngine* e = new KwsEngine();
  if (e == nullptr) return nullptr;

  snprintf(e->wake_word, sizeof(e->wake_word), "%s",
           wake_word != nullptr ? wake_word : "hello");
  ApplySensitivity(e, cutoff, window);
  ResetProbs(e, kInitialWarmupSlices);

  if (!LoadModelFile(model_path, &e->model_data, &e->model_size)) {
    SetError(e, "cannot read model file");
    kws_engine_destroy(e);
    return nullptr;
  }
  const tflite::Model* model = tflite::GetModel(e->model_data);
  if (model->version() != TFLITE_SCHEMA_VERSION) {
    SetError(e, "model schema version mismatch");
    kws_engine_destroy(e);
    return nullptr;
  }
  if (!RegisterOps(e)) {
    SetError(e, "register TFLM ops failed");
    kws_engine_destroy(e);
    return nullptr;
  }

  if (posix_memalign(reinterpret_cast<void**>(&e->arena), 16, kArenaSize) != 0) {
    SetError(e, "tensor arena alloc failed");
    kws_engine_destroy(e);
    return nullptr;
  }
  memset(e->arena, 0, kArenaSize);
  e->allocator = tflite::MicroAllocator::Create(e->arena, kArenaSize);
  if (e->allocator == nullptr) {
    SetError(e, "MicroAllocator create failed");
    kws_engine_destroy(e);
    return nullptr;
  }
  e->vars = tflite::MicroResourceVariables::Create(e->allocator,
                                                   kReservedVariables);
  if (e->vars == nullptr) {
    SetError(e, "MicroResourceVariables create failed");
    kws_engine_destroy(e);
    return nullptr;
  }
  e->interpreter =
      new tflite::MicroInterpreter(model, e->resolver, e->allocator, e->vars);
  if (e->interpreter == nullptr) {
    SetError(e, "MicroInterpreter create failed");
    kws_engine_destroy(e);
    return nullptr;
  }
  if (e->interpreter->AllocateTensors() != kTfLiteOk) {
    SetError(e, "AllocateTensors failed");
    kws_engine_destroy(e);
    return nullptr;
  }

  e->input = e->interpreter->input(0);
  e->output = e->interpreter->output(0);
  if (e->input->dims->size != 3 || e->input->dims->data[0] != 1 ||
      e->input->dims->data[2] != kFeatureSize ||
      e->input->type != kTfLiteInt8) {
    SetError(e, "unexpected model input tensor");
    kws_engine_destroy(e);
    return nullptr;
  }
  if (e->output->dims->size != 2 || e->output->dims->data[0] != 1 ||
      e->output->dims->data[1] != 1 || e->output->type != kTfLiteUInt8) {
    SetError(e, "unexpected model output tensor");
    kws_engine_destroy(e);
    return nullptr;
  }
  e->stride = e->input->dims->data[1];
  e->input_data = e->input->data.int8;

  FrontendConfig config;
  FrontendFillConfigWithDefaults(&config);
  config.window.size_ms = 30;
  config.window.step_size_ms = 10;
  config.filterbank.num_channels = kFeatureSize;
  config.filterbank.lower_band_limit = 125.0f;
  config.filterbank.upper_band_limit = 7500.0f;
  config.noise_reduction.smoothing_bits = 10;
  config.noise_reduction.even_smoothing = 0.025f;
  config.noise_reduction.odd_smoothing = 0.06f;
  config.noise_reduction.min_signal_remaining = 0.05f;
  config.pcan_gain_control.enable_pcan = true;
  config.pcan_gain_control.strength = 0.95f;
  config.pcan_gain_control.offset = 80.0f;
  config.pcan_gain_control.gain_bits = 21;
  config.log_scale.enable_log = true;
  config.log_scale.scale_shift = 6;
  if (!FrontendPopulateState(&config, &e->frontend, 16000)) {
    SetError(e, "FrontendPopulateState failed");
    kws_engine_destroy(e);
    return nullptr;
  }

  fprintf(stderr,
          "[KWS/TFLM] model=%s bytes=%zu stride=%d arena=%d used=%zu "
          "cutoff=%u window=%d wake=\"%s\"\n",
          model_path, e->model_size, e->stride, kArenaSize,
          e->allocator->used_bytes(), e->cutoff, e->window, e->wake_word);
  return e;
}

extern "C" void kws_engine_destroy(KwsEngine* e) {
  if (e == nullptr) return;
  if (e->interpreter != nullptr) {
    delete e->interpreter;
    e->interpreter = nullptr;
  }
  // The interpreter owns allocations inside the arena; free it before the
  // arena. Frontend state has its own heap buffers.
  FrontendFreeStateContents(&e->frontend);
  free(e->arena);
  e->arena = nullptr;
  free(e->model_data);
  e->model_data = nullptr;
  delete e;
}

extern "C" void kws_engine_set_economy(KwsEngine* e, int enabled) {
  if (!e) return;
  e->economy = enabled != 0;
  e->quiet_samples = 0;
  e->skip_next = false;
}

extern "C" int kws_engine_process(KwsEngine* e, const int16_t* samples,
                                   size_t count) {
  if (e == nullptr || e->interpreter == nullptr) return -1;
  if (samples == nullptr || count == 0) return 0;

  // Keep the frontend and PCAN running on every sample. Only thin out
  // classifier calls after 600 ms of quiet post-AEC audio. Inspect each
  // incoming chunk first so a new onset immediately gets full cadence.
  if (e->economy && count <= 960 && e->ignore_windows >= 0 && e->last_prob < 16) {
    uint64_t energy = 0;
    for (size_t i = 0; i < count; ++i) {
      const int s = samples[i];
      if (s > 280 || s < -280) { energy = UINT64_MAX; break; }
      energy += s * s;
    }
    if (energy < count * 64 * 64) {
      if (e->quiet_samples < 9600) e->quiet_samples += count;
    } else {
      e->quiet_samples = 0;
    }
  } else {
    e->quiet_samples = 0;
  }
  if (e->quiet_samples < 9600) e->skip_next = false;

  size_t offset = 0;
  while (offset < count) {
    size_t processed = 0;
    FrontendOutput out = FrontendProcessSamples(
        &e->frontend, samples + offset, count - offset, &processed);
    offset += processed;
    if (out.size == 0) {
      if (processed == 0) break;
      continue;
    }
    if (out.size < kFeatureSize) {
      SetError(e, "frontend output smaller than 40");
      return -1;
    }

    int8_t features[kFeatureSize];
    for (int i = 0; i < kFeatureSize; ++i) {
      // Match ESPHome micro_wake_word: 16-bit frontend value -> int8 tensor.
      int32_t value = ((out.values[i] * 256) + 333) / 666 + INT8_MIN;
      if (value < INT8_MIN) value = INT8_MIN;
      if (value > INT8_MAX) value = INT8_MAX;
      features[i] = static_cast<int8_t>(value);
    }

    memcpy(e->input_data + kFeatureSize * e->stride_step, features,
           kFeatureSize);
    e->stride_step++;
    if (e->stride_step < e->stride) {
      if (processed == 0) break;
      continue;
    }
    e->stride_step = 0;

    if (e->quiet_samples >= 9600 && e->last_prob < 16) {
      e->skip_next = !e->skip_next;
      if (e->skip_next) {
        e->prob_index = (e->prob_index + 1) % e->window;
        e->probs[e->prob_index] = 0;
        if (!processed) break;
        continue;
      }
    }
    if (e->interpreter->Invoke() != kTfLiteOk) {
      SetError(e, "interpreter Invoke failed");
      return -1;
    }
    uint8_t p = e->output->data.uint8[0];
    e->last_prob = p;
    if (p > e->max_prob) e->max_prob = p;
    e->prob_index = (e->prob_index + 1) % e->window;
    e->probs[e->prob_index] = p;
    if (e->ignore_windows < 0) e->ignore_windows += e->stride;

    int sum = 0;
    for (int i = 0; i < e->window; ++i) sum += e->probs[i];
    if (e->ignore_windows >= 0 &&
        sum > static_cast<int>(e->cutoff) * e->window) {
      fprintf(stderr, "[KWS/TFLM] detected \"%s\" (sum=%d cutoff=%u*%d last=%u)\n",
              e->wake_word, sum, e->cutoff, e->window, p);
      ResetProbs(e, kPostResetGuardSlices);
      return 1;
    }
    if (processed == 0) break;
  }
  return 0;
}

extern "C" void kws_engine_reset(KwsEngine* e) {
  if (e == nullptr) return;
  // Preserve NoiseReduction & PCAN ambient noise floor estimate across turns!
  // Resetting noise_reduction.estimate to 0 blinds PCAN for 1-2s after every turn.
  // Drop the streaming model's history as well as the frontend window.
  // Otherwise the last wake word can still trigger on subsequent silence.
  if (e->interpreter->Reset() != kTfLiteOk) {
    SetError(e, "interpreter reset failed");
    fprintf(stderr, "[KWS/TFLM] interpreter reset failed\n");
  }
  e->last_prob = 0;
  e->max_prob = 0;
  WindowReset(&e->frontend.window);
  if (e->input_data != nullptr && e->input != nullptr) {
    memset(e->input_data, 0, e->input->bytes);
  }
  e->stride_step = 0;
  ResetProbs(e, kPostResetGuardSlices);
}

extern "C" void kws_engine_set_sensitivity(KwsEngine* e, float cutoff,
                                            int window) {
  if (e == nullptr) return;
  ApplySensitivity(e, cutoff, window);
}

extern "C" int kws_engine_last_prob(KwsEngine* e) {
  return e != nullptr ? static_cast<int>(e->last_prob) : 0;
}

extern "C" int kws_engine_take_max_prob(KwsEngine* e) {
  if (e == nullptr) return 0;
  int m = static_cast<int>(e->max_prob);
  e->max_prob = 0;
  return m;
}

extern "C" const char* kws_engine_wake_word(KwsEngine* e) {
  return e != nullptr ? e->wake_word : "";
}

extern "C" const char* kws_engine_last_error(KwsEngine* e) {
  return e != nullptr ? e->error : "null engine";
}
