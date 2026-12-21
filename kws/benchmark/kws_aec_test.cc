// Run on T113 with model path followed by positive and negative mono 16k PCM files.
#include "kws_tflm.h"
#include "aec_wrapper.h"
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <vector>

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    int failures = 0;
    for (int a = 2; a < argc; ++a) {
        FILE *f = fopen(argv[a], "rb");
        if (!f) return 3;
        std::vector<int16_t> v;
        int16_t x;
        int peak = 0;
        while (fread(&x, sizeof x, 1, f)) {
            peak = std::max(peak, abs((int)x));
            v.push_back(x);
        }
        fclose(f);
        if (!peak) return 4;
        for (int level : {2400, 800, 400}) {
            if ((a != 2 || getenv("SHORT")) && level != 2400) continue;
            auto *k = kws_engine_create(argv[1], "hello computer", 0.67f, 4);
            void *aec = aec_engine_create(16000, 1);
            if (!k || !aec) return 5;
            kws_engine_set_economy(k, !getenv("XZ_KWS_FULL_RATE"));
            int16_t mic[160], ref[160], clean[960], delayed[320] = {};
            int hit = 0, outpeak = 0;
            bool raw = getenv("RAW") != nullptr;
            bool quiet = getenv("QUIET") != nullptr;
            unsigned seed = 113;
            for (int n = 0; n < 24000 + (int)v.size() + 9600; n += 160) {
                for (int i = 0; i < 160; ++i) {
                    int j = n + i - 24000;
                    int voice = j >= 0 && j < (int)v.size() ? v[j] * level / peak : 0;
                    seed = seed * 1664525u + 1013904223u;
                    ref[i] = quiet ? 0 : (int)(seed >> 18) - 8192;
                    mic[i] = voice + delayed[(n+i)%320] / 6;
                    delayed[(n+i)%320] = ref[i];
                }
                if (raw) std::copy_n(mic, 160, clean+n%960);
                else {
                aec_process_far_end(aec, ref, 160);
                if (aec_process_near_end(aec, mic, clean + n%960, 160, 20)) return 6;
                }
                if (n >= 24000)
                    for(int i=0;i<160;++i) outpeak=std::max(outpeak,abs((int)clean[n%960+i]));
                if (n%960 == 800) {
                    int r = kws_engine_process(k, clean, 960);
                    if (r < 0) return 7;
                    if (r) { ++hit; kws_engine_reset(k); }
                }
            }
            printf("case=%d level=%d hit=%d outpeak=%d peak_score=%d\n", a, level, hit, outpeak, kws_engine_take_max_prob(k));
            if (hit != (a == 2)) ++failures;
            kws_engine_destroy(k);
            aec_engine_destroy(aec);
        }
    }
    return failures;
}
