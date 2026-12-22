#pragma once
#include <cstdint>
#include <mutex>

// State changes are serialized. No audio, IPC or network calls under this lock.
class Dialogue {
public:
    enum class Phase {
        Idle, AwaitGreeting, Greeting, GreetingDrain, Ready, Listening,
        AwaitTranscript, Thinking, Speaking, Draining, FollowUp
    };
    struct Snapshot {
        Phase phase;
        unsigned turn;
        uint64_t since;
        bool speaking() const {
            return phase == Phase::Greeting || phase == Phase::Speaking || draining();
        }
        bool draining() const {
            return phase == Phase::GreetingDrain || phase == Phase::Draining;
        }
        bool interruptible() const {
            return phase == Phase::Speaking || phase == Phase::Draining;
        }
        bool expired(uint64_t now, uint64_t duration) const {
            return now >= since && now - since >= duration;
        }
    };

    Snapshot snapshot() const {
        std::lock_guard lock(mutex_);
        return state_;
    }
    void reset() {
        std::lock_guard lock(mutex_);
        enter(Phase::Idle, 0);
    }
    bool wake(uint64_t now) {
        std::lock_guard lock(mutex_);
        if (state_.phase != Phase::Idle) return false;
        enter(Phase::AwaitGreeting, now);
        return true;
    }
    bool greetingTimeout(uint64_t now) {
        std::lock_guard lock(mutex_);
        if (state_.phase != Phase::AwaitGreeting || !state_.expired(now, 2000)) return false;
        enter(Phase::Ready, now);
        return true;
    }
    bool listen(Phase from, uint64_t now) {
        std::lock_guard lock(mutex_);
        if ((from != Phase::Ready && from != Phase::FollowUp) || state_.phase != from)
            return false;
        enter(Phase::Listening, now);
        return true;
    }
    bool endpoint(uint64_t now) {
        std::lock_guard lock(mutex_);
        if (state_.phase != Phase::Listening) return false;
        enter(Phase::AwaitTranscript, now);
        return true;
    }
    bool transcript(uint64_t now) {
        std::lock_guard lock(mutex_);
        if (state_.phase != Phase::Listening && state_.phase != Phase::AwaitTranscript)
            return false;
        enter(Phase::Thinking, now);
        return true;
    }
    bool startTts(uint64_t now, bool sentence) {
        std::lock_guard lock(mutex_);
        if (state_.draining() && sentence) return false;
        if (state_.speaking() && !state_.draining()) return true;
        if (sentence && state_.phase != Phase::Thinking &&
            state_.phase != Phase::AwaitTranscript && state_.phase != Phase::AwaitGreeting) return false;
        ++state_.turn;
        enter(state_.phase == Phase::AwaitGreeting ? Phase::Greeting : Phase::Speaking, now);
        return true;
    }
    bool stopTts(unsigned turn) {
        std::lock_guard lock(mutex_);
        if (turn != state_.turn || !state_.speaking() || state_.draining()) return false;
        state_.phase = state_.phase == Phase::Greeting ? Phase::GreetingDrain : Phase::Draining;
        return true;
    }
    bool drained(unsigned turn, bool finish, uint64_t now) {
        std::lock_guard lock(mutex_);
        if (turn != state_.turn || !state_.draining()) return false;
        if (state_.phase == Phase::GreetingDrain) enter(Phase::Ready, now);
        else enter(finish ? Phase::Idle : Phase::FollowUp, now);
        return true;
    }
    bool interrupt(unsigned turn, uint64_t now) {
        std::lock_guard lock(mutex_);
        if (turn != state_.turn || !state_.interruptible()) return false;
        enter(Phase::Listening, now);
        return true;
    }
    bool retryTranscript(uint64_t now) {
        std::lock_guard lock(mutex_);
        if (state_.phase != Phase::AwaitTranscript || !state_.expired(now, 5000)) return false;
        enter(Phase::FollowUp, now);
        return true;
    }
    bool expireFollowUp(uint64_t now, uint64_t duration) {
        std::lock_guard lock(mutex_);
        if (state_.phase != Phase::FollowUp || !state_.expired(now, duration)) return false;
        enter(Phase::Idle, now);
        return true;
    }
private:
    void enter(Phase phase, uint64_t now) {
        state_.phase = phase;
        state_.since = now;
    }
    mutable std::mutex mutex_;
    Snapshot state_{Phase::Idle, 0, 0};
};
