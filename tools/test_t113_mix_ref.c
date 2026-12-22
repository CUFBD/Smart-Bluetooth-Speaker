#include <assert.h>
#include "../app_ai/xiaozhi/t113_mix_ref.h"

int main(void)
{
    assert(mix_start(960, 0) == 0);
    assert(mix_start(0, 512) == MIX_FRAMES - 960 - 1536);
    assert(mix_start(0, 2559) == MIX_FRAMES - 957);
    assert(mix_start(2 * MIX_FRAMES + 960, 512) == MIX_FRAMES - 1536);
    const char *sum = "b4430000-b443f000 rw-s 00000000 00:01 22 /SYSV00000458 (deleted)";
    assert(mix_mapping(sum, MIX_KEY, 22));
    assert(!mix_mapping(sum, MIX_KEY, 23));
    assert(!mix_mapping(sum, MIX_KEY - 1, 22));
    assert(!mix_mapping("0-1 r--s 00000000 00:01 22 /SYSV00000458", MIX_KEY, 22));
    assert(!mix_mapping("0-1 rw-s 00000000 00:01 22 /tmp/file", MIX_KEY, 22));
    FILE *maps = tmpfile();
    assert(maps);
    char path[64];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", fileno(maps));
    fprintf(maps, "%s\n", sum);
    fflush(maps);
    assert(!mix_pair_in(path, 21, 22));
    fprintf(maps, "0-1 rw-s 00000000 00:01 21 /SYSV00000457 (deleted)\n");
    fflush(maps);
    assert(mix_pair_in(path, 21, 22));
    assert(!mix_pair_in(path, 23, 22));
    fclose(maps);
    int32_t buf[MIX_FRAMES * 2] = {0};
    int16_t out[160];
    mix_ref_t m = {.sum = buf, .cursor = MIX_FRAMES - 1};
    buf[2*MIX_FRAMES-2] = 1200;
    buf[1] = 600;
    buf[2] = -300;
    for (int i = 4; i < 10; ++i) buf[i] = 45000;
    for (int i = 10; i < 16; ++i) buf[i] = -45000;
    mix_frame(&m, out);
    assert(out[0] == 250 && out[1] == 32767 && out[2] == -32768);
    assert(m.cursor == 479 && m.peak == 32768);
    for (int i = 1; i < 16; ++i) mix_frame(&m, out);
    assert(m.cursor == MIX_FRAMES - 1);
    mix_frame(&m, out);
    assert(m.stale == 1 && out[0] == 0 && out[1] == 0);
    mix_ref_t clock = {.cursor = -1};
    mix_track(&clock, 7670);
    mix_track(&clock, 10);
    assert(clock.cursor == 7670 && clock.syncs == 1);
    mix_track(&clock, 3100);
    mix_track(&clock, 3100);
    mix_track(&clock, 7670);
    assert(clock.syncs == 1);
    for (int i = 0; i < 3; i++) mix_track(&clock, 3100);
    assert(clock.syncs == 2 && clock.cursor == 3100);
    for (int i = 0; i < 30; i++) mix_track(&clock, 3500);
    assert(clock.adjustments > 0 && clock.cursor < 3131 && clock.syncs == 2);
    mix_ref_t empty = {0};
    assert(!mix_align(&empty, 512));
    mix_close(&empty);
    puts("PASS: stereo downmix, saturation, ring wrap, missing device");
}
