#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <utility>

namespace speaker {
enum class Kind { Text, Audio, Ping };

struct Frame {
    std::unique_ptr<uint8_t[]> bytes;
    size_t length = 0;
    Kind kind = Kind::Text;
    std::chrono::steady_clock::time_point queued{};
    bool stale(std::chrono::steady_clock::time_point now) const {
        return kind == Kind::Audio && now - queued >= std::chrono::seconds(1);
    }
};

// Caller serializes producers and the single libwebsockets consumer.
template<size_t Slots, size_t Prefix>
class Outbox {
    static_assert(Slots > 1);
    std::array<Frame, Slots> frames;
    size_t head = 0, count = 0;
    Frame &at(size_t offset) { return frames[(head + offset) % Slots]; }
public:
    bool empty() const { return !count; }
    bool push(Kind kind, const void *data, size_t len) {
        if ((!data && len) || len > 65536) return false;
        // Reserve the last slot for control. Never evict a control frame.
        if (kind != Kind::Text && count >= Slots - 1) return false;
        size_t victim = 0;
        if (count == Slots) {
            while (victim < count && at(victim).kind == Kind::Text) ++victim;
            if (victim == count) return false;
        }
        std::unique_ptr<uint8_t[]> bytes(new (std::nothrow) uint8_t[Prefix + len + 1]);
        if (!bytes) return false;
        if (len) std::memcpy(bytes.get() + Prefix, data, len);
        if (count == Slots) {
            for (size_t i = victim; i + 1 < count; ++i) at(i) = std::move(at(i + 1));
            --count;
        }
        at(count++) = {std::move(bytes), len, kind, std::chrono::steady_clock::now()};
        return true;
    }
    Frame pop() {
        if (!count) return {};
        auto frame = std::move(frames[head]);
        head = (head + 1) % Slots;
        --count;
        return frame;
    }
    void discardAudio() {
        size_t kept = 0;
        for (size_t i = 0; i < count; ++i) {
            if (at(i).kind == Kind::Audio) continue;
            if (kept != i) at(kept) = std::move(at(i));
            ++kept;
        }
        while (count > kept) at(--count) = {};
    }
    void clear() { while (count) pop(); }
};

class Incoming {
    static constexpr size_t limit = 64 * 1024;
    std::unique_ptr<uint8_t[]> storage;
    size_t used = 0;
    bool binary = false;
    bool active = false;
    bool dropping = false;
public:
    void reset() { used = 0; active = dropping = false; }

    template<class Dispatch>
    void receive(bool audio, bool final, const void *data, size_t len, Dispatch dispatch) {
        if (!active) {
            binary = audio;
            active = true;
        }
        if (len > limit - used) dropping = true;
        if (!dropping && final && !used) {
            if (len) dispatch(binary, static_cast<const uint8_t *>(data), len);
        } else if (!dropping && len) {
            if (!storage) storage.reset(new (std::nothrow) uint8_t[limit]);
            if (!storage) dropping = true;
            else {
                std::memcpy(storage.get() + used, data, len);
                used += len;
            }
        }
        if (final) {
            if (used && !dropping) dispatch(binary, storage.get(), used);
            reset();
        }
    }
};

inline int retryDelay(unsigned failures) {
    return failures <= 1 ? 300 : failures < 4 ? 1000 : 3000;
}
} // namespace speaker
