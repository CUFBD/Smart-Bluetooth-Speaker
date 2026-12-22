// g++ -std=c++17 -Wall -Wextra tools/test_ws_buffers.cpp -o /tmp/test_ws
#include "../app_ai/xiaozhi/ws_buffers.hpp"
#include <cassert>
#include <cstdio>
#include <string>

int main() {
    using namespace speaker;
    Outbox<4, 16> queue;
    auto send = [&](Kind k, char c) { return queue.push(k, &c, 1); };
    auto expect = [&](char c) {
        auto f = queue.pop();
        assert(f.bytes && f.length == 1 && f.bytes[16] == c);
    };
    assert(send(Kind::Text, 'A') && send(Kind::Audio, 'B') && send(Kind::Audio, 'C'));
    assert(!send(Kind::Audio, 'D') && send(Kind::Text, 'E') && send(Kind::Text, 'F'));
    expect('A'); expect('C'); expect('E'); expect('F');
    assert(queue.empty() && !queue.pop().bytes);
    for (char c : std::string("abcd")) assert(send(Kind::Text, c));
    assert(!send(Kind::Text, 'e'));
    expect('a');
    assert(send(Kind::Text, 'f'));
    queue.clear();
    assert(queue.push(Kind::Ping, nullptr, 0));
    assert(queue.pop().kind == Kind::Ping && queue.empty());
    assert(!queue.push(Kind::Audio, "x", 65537));

    // Compact a wrapped queue without losing hello, MCP or ping.
    assert(send(Kind::Text, 'H') && send(Kind::Audio, 'a') &&
           send(Kind::Ping, 'P') && send(Kind::Text, 'M'));
    queue.discardAudio();
    expect('H'); expect('P'); expect('M');
    assert(queue.empty() && send(Kind::Audio, 'b'));
    const auto audio = queue.pop();
    assert(!audio.stale(audio.queued + std::chrono::milliseconds(999)));
    assert(audio.stale(audio.queued + std::chrono::seconds(1)));

    Incoming rx;
    unsigned calls = 0;
    std::string result;
    bool binary = false;
    auto receive = [&](bool audio, const uint8_t *data, size_t len) {
        ++calls;
        result.assign(reinterpret_cast<const char *>(data), len);
        binary = audio;
    };
    rx.receive(false, false, "hel", 3, receive);
    rx.receive(false, false, "l", 1, receive);
    rx.receive(false, true, "o", 1, receive);
    assert(calls == 1 && result == "hello" && !binary);
    rx.receive(true, false, "x\0", 2, receive);
    rx.receive(false, true, "y", 1, receive);
    assert(calls == 2 && binary && result == std::string("x\0y", 3));
    std::string block(65536, 'b');
    rx.receive(false, false, block.data(), block.size(), receive);
    rx.receive(false, false, "!", 1, receive);
    rx.receive(false, true, "tail", 4, receive);
    assert(calls == 2);
    rx.receive(true, false, "old", 3, receive);
    rx.reset();
    rx.receive(false, true, "new", 3, receive);
    assert(calls == 3 && result == "new" && !binary);
    assert(retryDelay(1) == 300 && retryDelay(2) == 1000 && retryDelay(3) == 1000 &&
           retryDelay(4) == 3000 && retryDelay(100) == 3000);
    puts("PASS WebSocket queue, control priority, fragments, overflow, reset, backoff");
}
