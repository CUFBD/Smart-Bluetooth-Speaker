// T113 generic TFLite-Micro KWS benchmark: load model from argv[1].
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/resource.h>

#include "tensorflow/lite/micro/micro_allocator.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/micro/micro_resource_variable.h"
#include "tensorflow/lite/micro/schema/schema_generated.h"

namespace {

constexpr int kTensorArenaSize = 64 * 1024;
alignas(16) uint8_t tensor_arena[kTensorArenaSize];

double NowMs() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1000.0 + ts.tv_nsec / 1000000.0;
}

long VmRssKb() {
  FILE* f = fopen("/proc/self/status", "r");
  if (!f) return -1;
  char line[256];
  long kb = -1;
  while (fgets(line, sizeof(line), f)) {
    if (strncmp(line, "VmRSS:", 6) == 0) {
      sscanf(line + 6, "%ld", &kb);
      break;
    }
  }
  fclose(f);
  return kb;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    printf("usage: %s model.tflite [iters]\n", argv[0]);
    return 2;
  }
  FILE* f = fopen(argv[1], "rb");
  if (!f) {
    printf("ERROR open %s\n", argv[1]);
    return 1;
  }
  fseek(f, 0, SEEK_END);
  long model_size = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t* model_data = (uint8_t*)malloc(model_size);
  if (!model_data || fread(model_data, 1, model_size, f) != (size_t)model_size) {
    printf("ERROR read model\n");
    fclose(f);
    return 1;
  }
  fclose(f);

  printf("model=%s bytes=%ld arena=%d\n", argv[1], model_size, kTensorArenaSize);
  const tflite::Model* model = tflite::GetModel(model_data);
  if (model->version() != TFLITE_SCHEMA_VERSION) {
    printf("ERROR schema=%d expected=%d\n", model->version(),
           TFLITE_SCHEMA_VERSION);
    return 1;
  }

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
  if (!allocator) {
    printf("ERROR allocator\n");
    return 1;
  }
  tflite::MicroResourceVariables* vars =
      tflite::MicroResourceVariables::Create(allocator, 8);
  if (!vars) {
    printf("ERROR resource_variables\n");
    return 1;
  }

  tflite::MicroInterpreter interpreter(model, resolver, allocator, vars);
  const double t0 = NowMs();
  TfLiteStatus status = interpreter.AllocateTensors();
  const double t1 = NowMs();
  printf("AllocateTensors=%d alloc_ms=%.3f arena_used=%zu rss_kb=%ld\n", status,
         t1 - t0, allocator->used_bytes(), VmRssKb());
  if (status != kTfLiteOk) return 1;

  TfLiteTensor* input = interpreter.input(0);
  TfLiteTensor* output = interpreter.output(0);
  printf("input_type=%d dims=", input->type);
  for (int i = 0; i < input->dims->size; ++i)
    printf("%s%d", i ? "x" : "", input->dims->data[i]);
  printf(" output_type=%d dims=", output->type);
  for (int i = 0; i < output->dims->size; ++i)
    printf("%s%d", i ? "x" : "", output->dims->data[i]);
  printf("\n");

  int8_t* in = input->data.int8;
  const int in_count = input->bytes;
  for (int i = 0; i < in_count; ++i) in[i] = (int8_t)((i * 37) & 0x7f);

  status = interpreter.Invoke();
  printf("first_invoke=%d output0=%u\n", status, output->data.uint8[0]);
  if (status != kTfLiteOk) return 1;

  int iters = argc >= 3 ? atoi(argv[2]) : 200;
  if (iters < 1) iters = 1;
  double best = 1e9, worst = 0, total = 0;
  uint8_t max_prob = 0;
  for (int i = 0; i < iters; ++i) {
    for (int j = 0; j < in_count; ++j)
      in[j] = (int8_t)((i * 13 + j * 7) & 0x7f);
    const double a = NowMs();
    status = interpreter.Invoke();
    const double b = NowMs();
    if (status != kTfLiteOk) {
      printf("ERROR invoke_%d=%d\n", i, status);
      return 1;
    }
    const double ms = b - a;
    if (ms < best) best = ms;
    if (ms > worst) worst = ms;
    total += ms;
    if (output->data.uint8[0] > max_prob) max_prob = output->data.uint8[0];
  }
  printf("iters=%d avg_ms=%.3f min_ms=%.3f max_ms=%.3f max_prob=%u rss_kb=%ld\n",
         iters, total / iters, best, worst, max_prob, VmRssKb());
  return 0;
}
