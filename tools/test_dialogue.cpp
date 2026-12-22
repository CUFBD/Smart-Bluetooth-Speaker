// g++ -std=c++17 -pthread tools/test_dialogue.cpp -o /tmp/dialogue
#include "../app_ai/xiaozhi/dialogue.hpp"
#include <cassert>
#include <cstdio>
#include <thread>

int main() {
    using P = Dialogue::Phase;
    Dialogue d;
    assert(d.wake(10) && !d.wake(11));
    assert(!d.greetingTimeout(2009) && d.greetingTimeout(2010));
    d.reset();
    assert(!d.listen(P::Ready, 2500));
    assert(d.wake(3000) && d.startTts(3100, false));
    const auto greeting = d.snapshot().turn;
    assert(!d.interrupt(greeting, 3200));
    assert(d.stopTts(greeting) && !d.stopTts(greeting));
    assert(d.snapshot().speaking() && d.snapshot().draining());
    assert(d.drained(greeting, true, 3300));
    assert(d.listen(P::Ready, 3420));
    assert(d.endpoint(3500) && !d.endpoint(3600));
    assert(!d.snapshot().expired(8499, 5000) && d.snapshot().expired(8500, 5000));
    assert(d.transcript(4000) && !d.transcript(4100));
    assert(d.startTts(4500, false));
    const auto first = d.snapshot().turn;
    assert(d.startTts(4600, true) && d.snapshot().turn == first);
    assert(d.stopTts(first) && d.interrupt(first, 5000));
    assert(!d.startTts(5010, true) && !d.stopTts(first));
    assert(d.transcript(5100) && d.startTts(5200, false));
    const auto second = d.snapshot().turn;
    assert(!d.stopTts(first) && !d.interrupt(first, 5300));
    assert(d.stopTts(second) && !d.drained(first, false, 5400));
    assert(d.drained(second, false, 5500));
    assert(!d.expireFollowUp(9649, 4150) && d.expireFollowUp(9650, 4150));
    assert(d.snapshot().phase == P::Idle);
    assert(d.startTts(10000, false));
    auto third = d.snapshot().turn;
    assert(d.stopTts(third) && d.drained(third, true, 11000));
    assert(d.snapshot().phase == P::Idle);
    assert(d.startTts(12000, false));
    auto fourth = d.snapshot().turn;
    assert(d.stopTts(fourth));
    std::thread drain([&] { d.drained(fourth, false, 13000); });
    const bool won = d.interrupt(fourth, 13000);
    drain.join();
    assert(d.snapshot().phase == (won ? P::Listening : P::FollowUp));
    if (!won) assert(d.listen(P::FollowUp, 13100));
    d.reset();
    assert(!d.endpoint(14000) && !d.drained(fourth, false, 14000));
    // No dead zone at the start, during a long reply, or in its tail.
    for (unsigned offset : {0u, 60000u, 120000u}) {
        assert(d.startTts(1000, false));
        auto t = d.snapshot().turn;
        if (offset == 120000) assert(d.stopTts(t));
        assert(d.interrupt(t, 1000 + offset));
        assert(!d.drained(t, false, 1001 + offset));
        assert(d.endpoint(2000 + offset));
        assert(!d.retryTranscript(6999 + offset));
        assert(d.retryTranscript(7000 + offset));
        assert(!d.expireFollowUp(16999 + offset, 10000));
        assert(d.listen(P::FollowUp, 16999 + offset));
        assert(d.transcript(17000 + offset));
        assert(!d.retryTranscript(23000 + offset));
    }
    assert(d.startTts(30000, false));
    auto longTurn = d.snapshot().turn;
    assert(d.stopTts(longTurn) && d.drained(longTurn, false, 150000));
    assert(d.listen(P::FollowUp, 158000));
    puts("PASS dialogue: greeting, STT, timeout, stale drain, barge-in, music, follow-up, reset");
}
