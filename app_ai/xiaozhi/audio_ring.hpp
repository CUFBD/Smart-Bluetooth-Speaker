#pragma once
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>

// One reader per queue. Keep the newest PCM when the consumer falls behind.
template<size_t Capacity>
class AudioRing {
    static_assert(Capacity && !(Capacity & (Capacity - 1)));
    uint8_t bytes[Capacity];
    size_t tail = 0, used = 0;
    uint64_t dropped = 0;
    bool trace, interrupted = false;
    std::mutex mutex;
    std::condition_variable ready;

    int take(uint8_t *dst, size_t len, int ms, size_t minimum) {
        std::unique_lock lock(mutex);
        ready.wait_for(lock, std::chrono::milliseconds(ms),
                       [&] { return used >= minimum || interrupted; });
        interrupted = false;
        if (used < minimum) return 0;
        len = std::min(used, len);
        const auto first = std::min(len, Capacity - tail);
        std::memcpy(dst, bytes + tail, first);
        std::memcpy(dst + first, bytes, len - first);
        tail = (tail + len) & (Capacity - 1);
        used -= len;
        return static_cast<int>(len);
    }

public:
    explicit AudioRing(bool logOverflow = false) : trace(logOverflow) {}
    size_t size() {
        std::lock_guard lock(mutex);
        return used;
    }
    void clear() {
        std::lock_guard lock(mutex);
        tail = used = 0;
    }
    void wake() {
        std::lock_guard lock(mutex);
        interrupted = true;
        ready.notify_one();
    }
    void write(const uint8_t *src, size_t len) {
        if (!len) return;
        std::lock_guard lock(mutex);
        if (len > Capacity) {
            src += len - Capacity;
            len = Capacity;
        }
        const auto head = (tail + used) & (Capacity - 1);
        const auto first = std::min(len, Capacity - head);
        std::memcpy(bytes + head, src, first);
        std::memcpy(bytes, src + first, len - first);
        used += len;
        if (used > Capacity) {
            const auto overflow = used - Capacity;
            tail = (tail + overflow) & (Capacity - 1);
            used = Capacity;
            dropped += overflow;
            if (trace && dropped / 65536 != (dropped - overflow) / 65536)
                std::fprintf(stderr, "[Audio/Record] dropped %llu KB\n",
                             static_cast<unsigned long long>(dropped / 1024));
        }
        ready.notify_one();
    }
    int read(uint8_t *dst, size_t len, int ms) { return take(dst, len, ms, len); }
    int readSome(uint8_t *dst, size_t len, int ms) { return take(dst, len, ms, 1); }
};
