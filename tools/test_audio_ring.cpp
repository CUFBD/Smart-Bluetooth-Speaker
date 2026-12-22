// g++ -std=c++17 -pthread tools/test_audio_ring.cpp -o /tmp/test_audio_ring
#include "../app_ai/xiaozhi/audio_ring.hpp"
#include <cassert>
#include <thread>

int main() {
    AudioRing<8> q;
    uint8_t data[] = {0,1,2,3,4,5,6,7,8,9}, out[8]{};
    q.write(data, 6);
    assert(q.read(out, 7, 1) == 0 && q.size() == 6);
    assert(q.read(out, 4, 0) == 4 && !std::memcmp(out, data, 4));
    q.write(data, 7);
    assert(q.read(out, 8, 0) == 8 && out[0] == 5 && !std::memcmp(out+1, data, 7));
    q.write(data, 10);
    assert(q.readSome(out, 8, 0) == 8 && !std::memcmp(out, data+2, 8));
    q.write(data, 3);
    assert(q.readSome(out, 8, 0) == 3);
    q.write(data, 5);
    q.clear();
    assert(q.size() == 0);
    std::thread producer([&] { q.write(data, 4); });
    assert(q.read(out, 4, 500) == 4 && !std::memcmp(out, data, 4));
    producer.join();
    auto start = std::chrono::steady_clock::now();
    std::thread stop([&] { q.wake(); });
    assert(q.read(out, 1, 2000) == 0);
    stop.join();
    assert(std::chrono::steady_clock::now() - start < std::chrono::seconds(1));
    puts("PASS audio ring: wrap, overflow, partial, timeout, wake");
}
