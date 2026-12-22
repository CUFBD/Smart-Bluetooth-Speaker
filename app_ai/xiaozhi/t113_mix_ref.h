#pragma once
#include <sys/shm.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* T113 PlaybackDmix only. The ALSA accumulator is a private ABI.
 * Fail closed on a different PCM geometry or a replaced segment. */
#define DMIX_PCM "/proc/asound/card0/pcm0p/sub0/"
enum { MIX_FRAMES = 7680, MIX_KEY = 1112 };
typedef struct {
    const volatile int32_t *sum;
    int id, cursor, syncs;
    int filtered, outliers;
    unsigned adjustments;
    unsigned blocks, peak;
    uint64_t raw, clean;
    unsigned slot, stale;
    uint32_t previous[16];
} mix_ref_t;

static void mix_close(mix_ref_t *m)
{
    if (m->sum) shmdt((const void *)m->sum);
    memset(m, 0, sizeof(*m));
}

static int mix_read_info(const char *path, char *buf)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t n = fread(buf, 1, 511, f);
    fclose(f);
    buf[n] = 0;
    return n > 0;
}

/* Compare the two hardware clocks in 48 kHz frames. A single delayed
 * /proc read must not jump the render stream. For slow drift, move just
 * one sample per block. Rebase after persistent discontinuities only. */
static void mix_track(mix_ref_t *m, int start)
{
    int error = (start - m->cursor + MIX_FRAMES + MIX_FRAMES/2) % MIX_FRAMES - MIX_FRAMES/2;
    int sign = (error > 0) - (error < 0);
    int magnitude = error * sign;
    if (m->cursor < 0) goto rebase;
    if (magnitude > 1920) {
        m->outliers = m->outliers * sign > 0 ? m->outliers + sign : sign;
        if (m->outliers * sign >= 3) goto rebase;
        return;
    }
    m->outliers = 0;
    m->filtered += (error - m->filtered) / 8;
    if (m->filtered > 720 || m->filtered < -720) goto rebase;
    if (m->filtered > 240 || m->filtered < -240) {
        int step = m->filtered > 0 ? 1 : -1;
        m->cursor = (m->cursor + step + MIX_FRAMES) % MIX_FRAMES;
        m->filtered -= step;
        m->adjustments++;
    }
    return;
rebase:
    m->cursor = start;
    m->filtered = m->outliers = 0;
    memset(m->previous, 0, sizeof(m->previous));
    m->syncs++;
}

/* dmix can keep its sum segment across a PCM reopen with a new control
 * segment. In that case require both writable ALSA mappings in this process.
 * Our own read-only AEC attachment must never qualify. */
static int mix_mapping(const char *line, int key, int id)
{
    unsigned mapped_key;
    int mapped_id;
    return sscanf(line, "%*s rw-s %*s %*s %d /SYSV%x", &mapped_id, &mapped_key) == 2 &&
           mapped_id == id && mapped_key == (unsigned)key;
}

static int mix_local_pair(int ctl, int id)
{
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps) return 0;
    char line[256];
    int control = 0, sum = 0;
    while (fgets(line, sizeof(line), maps)) {
        if (!strstr(line, "/SYSV")) continue;
        control |= mix_mapping(line, MIX_KEY - 1, ctl);
        sum |= mix_mapping(line, MIX_KEY, id);
        if (control && sum) break;
    }
    fclose(maps);
    return control && sum;
}

static int mix_align(mix_ref_t *m, size_t pending)
{
    char buf[512];
    int start;
    char *hw;
    int id = shmget(MIX_KEY, 1, 0400);
    if (id < 0) goto fail;
    if (!m->sum || m->id != id) {
        struct shmid_ds ds, control;
        int ctl = shmget(MIX_KEY - 1, 1, 0400);
        mix_close(m);
        if (ctl < 0 || shmctl(ctl, IPC_STAT, &control) || control.shm_segsz != 488 ||
            shmctl(id, IPC_STAT, &ds) || ds.shm_perm.cuid != geteuid() ||
            control.shm_perm.cuid != geteuid() ||
            (ds.shm_cpid != control.shm_cpid && !mix_local_pair(ctl, id)) ||
            ds.shm_segsz != MIX_FRAMES * 2 * sizeof(int32_t) ||
            !mix_read_info(DMIX_PCM "hw_params", buf) ||
            !strstr(buf, "format: S16_LE\n") || !strstr(buf, "channels: 2\n") ||
            !strstr(buf, "rate: 48000 ") || !strstr(buf, "buffer_size: 7680\n") ||
            !strstr(buf, "access: MMAP_INTERLEAVED\n")) goto fail;
        void *p = shmat(id, NULL, SHM_RDONLY);
        if (p == (void *)-1) goto fail;
        m->sum = (const volatile int32_t *)p;
        m->id = id;
        m->cursor = -1;
    }
    if (!mix_read_info(DMIX_PCM "status", buf) || !strstr(buf, "state: RUNNING")) goto fail;
    hw = strstr(buf, "hw_ptr");
    unsigned long long pos;
    if (!hw || sscanf(hw, "hw_ptr : %llu", &pos) != 1) goto fail;
    /* Keep a continuous sample clock across 512-sample reads. Leave 20 ms
     * lead for the adaptive filter and tolerate two DMA periods of jitter. */
    start = ((int)(pos % MIX_FRAMES) + MIX_FRAMES + 960 -
                 (int)(pending * 3 % MIX_FRAMES)) % MIX_FRAMES;
    mix_track(m, start);
    return 1;
fail:
    mix_close(m);
    return 0;
}

static void mix_frame(mix_ref_t *m, int16_t *dst)
{
    uint32_t signature = 2166136261u;
    unsigned peak = 0;
    for (int i = 0; i < 160; ++i) {
        int total = 0;
        for (int j = 0; j < 3; ++j) {
            for (int ch = 0; ch < 2; ++ch) {
                int v = m->sum[2*m->cursor + ch];
                total += v > 32767 ? 32767 : v < -32768 ? -32768 : v;
            }
            if (++m->cursor == MIX_FRAMES) m->cursor = 0;
        }
        dst[i] = total / 6;
        unsigned a = dst[i] < 0 ? -dst[i] : dst[i];
        if (a > peak) peak = a;
        signature = (signature ^ (uint16_t)dst[i]) * 16777619u;
    }
    /* dmix retains old sums on idle slots. Never replay that ring as
     * new far-end audio. Only store a fingerprint per 10 ms slot. */
    if (signature == m->previous[m->slot] && peak) {
        memset(dst, 0, 160 * sizeof(*dst));
        ++m->stale;
    } else if (peak > m->peak) {
        m->peak = peak;
    }
    m->previous[m->slot] = signature;
    m->slot = (m->slot + 1) % 16;
}
