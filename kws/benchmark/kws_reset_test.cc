// Link with the same KWS objects and TFLM library as app_ai.
// Usage: kws_reset_test model.tflite hello_computer.pcm
#include "kws_tflm.h"
#include <cstdio>
#include <memory>

int main(int argc, char** argv) {
  if (argc != 3) return 2;
  std::unique_ptr<KwsEngine, decltype(&kws_engine_destroy)> engine(
      kws_engine_create(argv[1], "hello computer", 0.78f, 4), kws_engine_destroy);
  std::unique_ptr<FILE, decltype(&fclose)> input(fopen(argv[2], "rb"), fclose);
  if (!engine || !input) return 2;

  int16_t samples[960], quiet[960] = {};
  int failures = 0;
  for (int round = 1; round <= 3; ++round) {
    for (int j = 0; j < 30; ++j)
      if (kws_engine_process(engine.get(), quiet, 960) != 0) return 3;
    rewind(input.get());
    int hit = 0;
    while (!hit) {
      size_t count = fread(samples, sizeof(*samples), 960, input.get());
      if (!count) break;
      hit = kws_engine_process(engine.get(), samples, count);
    }
    if (hit != 1) return 4;

    // Stop feeding the recording at the first detection, just like app_ai.
    kws_engine_reset(engine.get());
    kws_engine_take_max_prob(engine.get());
    int repeats = 0;
    for (int j = 0; j < 50; ++j) {
      int rc = kws_engine_process(engine.get(), quiet, 960);
      if (rc < 0) return 5;
      repeats += rc;
    }
    printf("round=%d hit=%d repeats=%d peak=%d\n", round, hit, repeats,
           kws_engine_take_max_prob(engine.get()));
    failures += repeats;
  }
  return failures ? 1 : 0;
}
