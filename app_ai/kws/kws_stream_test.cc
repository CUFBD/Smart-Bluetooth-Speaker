// T113 microWakeWord end-to-end streaming test: raw 16k mono s16le + tflite model.
#include <cstdint>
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
constexpr int kTensorArenaSize = 64 * 1024;
alignas(16) uint8_t tensor_arena[kTensorArenaSize];
constexpr int kFeatureSize = 40;
constexpr int kWindowSize = 5;
constexpr uint8_t kCutoff = 247;  // 0.97 * 255

bool LoadFile(const char* path, uint8_t** data, long* size) {
  FILE* f = fopen(path, "rb");
  if (!f) return false;
  fseek(f, 0, SEEK_END);
  *size = ftell(f);
  fseek(f, 0, SEEK_SET);
  *data = (uint8_t*)malloc(*size);
  if (!*data || fread(*data, 1, *size, f) != (size_t)*size) {
    fclose(f);
    return false;
  }
  fclose(f);
  return true;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    printf("usage: %s raw16k.pcm model.tflite [stride_hint]\n", argv[0]);
    return 2;
  }
  uint8_t* model_data = nullptr;
  long model_size = 0;
  if (!LoadFile(argv[2], &model_data, &model_size)) {
    printf("ERROR model file\n");
    return 1;
  }
  FILE* pcm = fopen(argv[1], "rb");
  if (!pcm) {
    printf("ERROR pcm file\n");
    return 1;
  }

  const tflite::Model* model = tflite::GetModel(model_data);
  static tflite::MicroMutableOpResolver<13> resolver;
  resolver.AddAssignVariable();
  resolver.AddCallOnce();
  resolver.AddConcatenation();
  resolver.AddConv2D();
  resolver.AddDepthwiseConv2D();
  resolver.AddFullyConnected();
  resolver.AddLogistic();
  resolver.AddQuantize();
  resolver.AddReadVariable();
  resolver.AddReshape();
  resolver.AddSplitV();
  resolver.AddStridedSlice();
  resolver.AddVarHandle();

  tflite::MicroAllocator* allocator =
      tflite::MicroAllocator::Create(tensor_arena, kTensorArenaSize);
  tflite::MicroResourceVariables* vars =
      tflite::MicroResourceVariables::Create(allocator, 8);
  tflite::MicroInterpreter interpreter(model, resolver, allocator, vars);
  if (interpreter.AllocateTensors() != kTfLiteOk) {
    printf("ERROR AllocateTensors\n");
    return 1;
  }
  TfLiteTensor* input = interpreter.input(0);
  TfLiteTensor* output = interpreter.output(0);
  const int stride = input->dims->data[1];
  printf("model=%s bytes=%ld arena_used=%zu stride=%d\n", argv[2], model_size,
         allocator->used_bytes(), stride);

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

  FrontendState frontend;
  memset(&frontend, 0, sizeof(frontend));
  if (!FrontendPopulateState(&config, &frontend, 16000)) {
    printf("ERROR FrontendPopulateState\n");
    return 1;
  }

  int8_t* input_data = input->data.int8;
  int stride_step = 0;
  uint8_t probs[kWindowSize] = {0};
  int prob_index = 0;
  int ignore_windows = -100;
  int frame = 0;
  int detections = 0;
  int16_t samples[160];
  int8_t features[kFeatureSize];

  while (fread(samples, sizeof(int16_t), 160, pcm) == 160) {
    size_t processed = 0;
    FrontendOutput out =
        FrontendProcessSamples(&frontend, samples, 160, &processed);
    if (out.size == 0) continue;

    for (size_t i = 0; i < out.size && i < kFeatureSize; ++i) {
      int32_t value = ((out.values[i] * 256) + 333) / 666;
      value += INT8_MIN;
      if (value < INT8_MIN) value = INT8_MIN;
      if (value > INT8_MAX) value = INT8_MAX;
      features[i] = (int8_t)value;
    }

    memcpy(input_data + kFeatureSize * stride_step, features, kFeatureSize);
    stride_step++;
    if (stride_step < stride) continue;
    stride_step = 0;

    if (interpreter.Invoke() != kTfLiteOk) {
      printf("ERROR Invoke at frame %d\n", frame);
      return 1;
    }
    uint8_t p = output->data.uint8[0];
    prob_index = (prob_index + 1) % kWindowSize;
    probs[prob_index] = p;
    if (p < kCutoff) {
      if (ignore_windows < 0) ignore_windows++;
    }

    int sum = 0, maxp = 0;
    for (int i = 0; i < kWindowSize; ++i) {
      sum += probs[i];
      if (probs[i] > maxp) maxp = probs[i];
    }
    int avg = sum / kWindowSize;
    bool detected = (ignore_windows >= 0) && (sum > kCutoff * kWindowSize);
    if (detected) detections++;

    if (frame % 10 == 0 || p > 200 || detected) {
      printf("f=%3d p=%3u avg=%3d max=%3d det=%d\n", frame, p, avg, maxp,
             detected ? 1 : 0);
    }
    frame++;
  }

  printf("done frames=%d detections=%d\n", frame, detections);
  FrontendFreeStateContents(&frontend);
  fclose(pcm);
  return 0;
}
