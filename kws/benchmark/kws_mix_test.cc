// Run on T113: kws_mix_test model.tflite hello_computer.pcm interference.pcm
// Input: mono signed 16-bit PCM, 16 kHz. SNR 99 = clean, -99 = interference only.
// Whole-clip RMS scaling, one alignment per pair. This measures first detection only.
#include "kws_tflm.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <algorithm>
static std::vector<short> read_pcm(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return {};
    std::vector<short> v;
    short x;
    while (fread(&x, sizeof(x), 1, f)) v.push_back(x);
    fclose(f);
    return v;
}
static double rms(const std::vector<short>& v) {
    double sum=0;
    for (double x : v) sum += x*x;
    return sqrt(sum/v.size());
}
int main(int argc, char **argv) {
    if (argc < 4) return 2;
    const auto voice=read_pcm(argv[2]);
    const auto noise=read_pcm(argv[3]);
    if (voice.empty() || noise.empty() || !rms(noise) || !rms(voice)) return 3;
    for (int snr : {99,12,9,6,3,0,-3,-6,-99}) {
        for (float threshold : {0.90f,0.67f}) {
            auto e=kws_engine_create(argv[1],"hello computer",threshold,4);
            if (!e) return 4;
            short buf[960]={};
            int hit=0;
            double gain=snr==99 ? 0 : rms(voice)/rms(noise)*pow(10.,-snr/20.);
            if (snr==-99) gain=1;
            for (int j=0;j<30;j++) kws_engine_process(e,buf,960);
            kws_engine_take_max_prob(e);
            for(size_t i=0;i<voice.size() && !hit;i+=960) {
                size_t count=std::min<size_t>(960,voice.size()-i);
                for(size_t k=0;k<count;k++) {
                    double mix=((snr==-99?0:voice[i+k])+gain*noise[(i+k)%noise.size()])/(1+gain);
                    buf[k]=static_cast<short>(mix);
                }
                hit=kws_engine_process(e,buf,count);
            }
            if (hit<0) return 5;
            printf("snr=%d threshold=%.2f hit=%d peak=%d\n",snr,threshold,hit,kws_engine_take_max_prob(e));
            kws_engine_destroy(e);
        }
    }
}