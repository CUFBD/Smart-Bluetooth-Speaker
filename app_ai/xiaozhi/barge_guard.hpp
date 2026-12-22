#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>

// One update per 10 ms, owned by the capture thread. AEC can leave
// speech-like residue. Compare it to the recent speaker signal before
// allowing VAD to interrupt. No PCM is muted or sent by this check.
struct BargeGuard {
    unsigned turn{};
    uint32_t history{}, sustained{}, power[11]{};
    unsigned slot{}, filled{};

    // Match 60 ms of cleaned mic against the speaker at 20..80 ms delay.
    // Render at 8 kHz, mic at 4 kHz. 240 products of 12-bit samples fit int32.
    static constexpr int block = 80, window = 6 * block / 2, span = 14 * block;
    int16_t far_end[span]{}, mic[window]{};
    unsigned ticks{};
    bool confirmed{};

    bool echo() const {
        int energy = 0;
        for (int v : mic) energy += v * v;
        if (!energy) return false;
        // Squared normalized correlation, independent of speaker gain.
        for (int start = 0; start <= 6 * block; ++start) {
            int dot = 0, ref = 0;
            for (int i = 0; i < window; ++i) {
                const int v = far_end[start + i * 2];
                ref += v * v;
                dot += v * mic[i];
            }
            if (ref > window * 10 * 10 && float(dot) * dot > 0.075f * ref * energy)
                return true;
        }
        return false;
    }

    bool update(unsigned id, const int16_t *render, const int16_t *clean) {
        if (id != turn) {
            *this = {};
            turn = id;
        }
        std::memmove(far_end, far_end + block, (span - block) * sizeof(int16_t));
        std::memmove(mic, mic + block / 2, (window - block / 2) * sizeof(int16_t));
        for (int i = 0; i < block; ++i) far_end[span - block + i] = render[i * 2] / 16;
        for (int i = 0; i < block / 2; ++i) mic[window - block / 2 + i] = clean[i * 4] / 16;
        uint64_t far = 0, near = 0;
        for (int i = 0; i < 160; ++i) {
            far += render[i] * render[i];
            near += clean[i] * clean[i];
        }
        power[slot] = far / 160;
        slot = (slot + 1) % 11;
        if (filled < 11) ++filled;
        // Cover the measured ~50 ms delay, DMA jitter and room decay.
        uint32_t peak = 0;
        for (auto p : power) peak = std::max(peak, p);
        // Let a short, clear command through quickly. A quieter voice
        // needs more evidence, but need not overpower the speaker.
        const auto level = near / 160;
        const bool active = filled == 11 && level > 200u * 200u;
        history = ((history << 1) | (active && level > peak / 2)) & 0xffffu;
        sustained = ((sustained << 1) | (active && level > peak / 8)) & 0xffffffu;
        // Score three blocks together. Never count a matching echo towards
        // a later interruption in the first quiet gap between sentences.
        if (++ticks < 3) return confirmed;
        ticks = 0;
        if ((sustained & 7u) && echo()) {
            history &= ~7u;
            sustained &= ~7u;
            confirmed = false;
        } else {
            confirmed = __builtin_popcount(history) >= 5 || __builtin_popcount(sustained) >= 12;
        }
        return confirmed;
    }
};
