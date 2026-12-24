// Fixed-capacity, allocation-free FIFO with drop-oldest overflow policy.
// Used as the store-and-forward buffer while MQTT/WAN is down. Not thread-safe by itself:
// on the ESP32 it is owned exclusively by the comms task.
#pragma once
#include <cstddef>
#include <cstdint>

namespace cc {

template <typename T, size_t N>
class RingBuffer {
    static_assert(N > 0, "capacity must be > 0");
public:
    // Returns false if an old element had to be dropped to make room.
    bool push(const T& v) {
        bool dropped = false;
        if (count_ == N) { tail_ = (tail_ + 1) % N; --count_; ++dropped_; dropped = true; }
        buf_[head_] = v;
        head_ = (head_ + 1) % N;
        ++count_;
        return !dropped;
    }
    bool pop(T& out) {
        if (count_ == 0) return false;
        out = buf_[tail_];
        tail_ = (tail_ + 1) % N;
        --count_;
        return true;
    }
    // Remove the oldest element without copying it (used after a successful peek+send).
    bool drop() {
        if (count_ == 0) return false;
        tail_ = (tail_ + 1) % N;
        --count_;
        return true;
    }
    const T* peek() const { return count_ ? &buf_[tail_] : nullptr; }
    size_t size() const { return count_; }
    bool empty() const { return count_ == 0; }
    bool full() const { return count_ == N; }
    static constexpr size_t capacity() { return N; }
    uint32_t dropped() const { return dropped_; }
    void clear() { head_ = tail_ = count_ = 0; }

private:
    T buf_[N]{};
    size_t head_ = 0, tail_ = 0, count_ = 0;
    uint32_t dropped_ = 0;
};

}  // namespace cc
