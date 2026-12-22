#include "../app_ai/xiaozhi/barge_guard.hpp"
#include <cassert>
#include <cstdio>

int main() {
    BargeGuard gate;
    int16_t silence[160]{}, speaker[160], residue[160], person[160], quiet[160];
    // Keep near speech independent of the speaker waveform.
    for (int i = 0; i < 160; ++i) speaker[i] = (i / 8) % 2 ? 1800 : -1800;
    std::fill_n(residue, 160, 450);
    std::fill_n(quiet, 160, 800);
    std::fill_n(person, 160, 2700);
    // A delayed echo and occasional reference holes are not near speech.
    for (int i = 0; i < 100; ++i)
        assert(!gate.update(1, i % 7 ? speaker : silence, residue));
    for (int i = 0; i < 4; ++i) assert(!gate.update(1, speaker, person));
    assert(gate.update(1, speaker, person));
    assert(!gate.update(2, speaker, person));
    for (int i = 0; i < 41; ++i) assert(!gate.update(2, silence, silence));
    for (int i = 0; i < 5; ++i) gate.update(2, silence, residue);
    assert(gate.update(2, silence, residue));
    for (int i = 0; i < 24; ++i) gate.update(2, silence, silence);
    assert(!gate.update(2, silence, silence));
    for (int i = 0; i < 11; ++i) assert(!gate.update(2, speaker, quiet));
    bool detected = false;
    for (int i = 0; i < 3; ++i) detected |= gate.update(2, speaker, quiet);
    assert(detected);
    assert(!gate.update(3, speaker, quiet));
    // An unsuppressed, delayed copy of the speaker must not trigger even
    // when AGC makes it stronger than the original render.
    int16_t delayed[5][160]{};
    uint32_t seed = 7;
    for (int frame = 0; frame < 150; ++frame) {
        auto &echo = delayed[frame % 5];
        for (int i = 0; i < 160; ++i) {
            seed = seed * 1664525u + 1013904223u;
            speaker[i] = static_cast<int>(seed >> 20) - 2048;
        }
        assert(!gate.update(4, speaker, echo));
        for (int i = 0; i < 160; ++i) echo[i] = 2 * speaker[i];
    }
    // Continue the same reply. A new voice mixed with a weaker echo must
    // still get through without a pause, reset or a new wake word.
    detected = false;
    for (int frame = 0; frame < 24; ++frame) {
        auto &echo = delayed[frame % 5];
        for (int i = 0; i < 160; ++i) {
            seed = seed * 1664525u + 1013904223u;
            speaker[i] = static_cast<int>(seed >> 20) - 2048;
            seed = seed * 1664525u + 1013904223u;
            person[i] = echo[i] / 8 + static_cast<int>(seed >> 19) - 4096;
            echo[i] = 2 * speaker[i];
        }
        detected |= gate.update(4, speaker, person);
    }
    assert(detected);
    puts("PASS amplified echo, double talk, reference holes, silence and turn reset");
}
