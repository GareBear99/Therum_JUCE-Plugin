#pragma once
// Single-producer / single-consumer lock-free ring.
//
// One producer thread pushes, one consumer thread pops; neither side
// locks, allocates or waits. A full ring makes tryPush() return
// false (the producer decides what dropping means for its event
// type) instead of blocking the audio or editor thread. Capacity is
// a power of two; one slot is kept empty to distinguish full from
// empty, so usable capacity is Capacity - 1.
//
// This is the transport for discrete control events (editor keyboard
// / UI gestures -> audio): events are drained by the audio thread at
// the start of rendering, so a stalled editor can neither block nor
// tear audio, and an editor that never opens simply never pushes.
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace therum::transport
{

template <typename T, std::size_t Capacity>
class SpscRing
{
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "Capacity must be a power of two >= 2");

public:
    SpscRing() = default;
    SpscRing(const SpscRing&) = delete;
    SpscRing& operator=(const SpscRing&) = delete;

    // Producer thread only. False when full (event not queued).
    bool tryPush(const T& value)
    {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t next = (tail + 1) & kMask;
        if (next == head_.load(std::memory_order_acquire))
            return false;
        slots[tail] = value;
        tail_.store(next, std::memory_order_release);
        return true;
    }

    // Consumer thread only. False when empty.
    bool tryPop(T& value)
    {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        if (head == tail_.load(std::memory_order_acquire))
            return false;
        value = slots[head];
        head_.store((head + 1) & kMask, std::memory_order_release);
        return true;
    }

    bool empty() const
    {
        return head_.load(std::memory_order_acquire)
            == tail_.load(std::memory_order_acquire);
    }

    std::size_t sizeApprox() const
    {
        const std::size_t head = head_.load(std::memory_order_acquire);
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        return (tail - head) & kMask;
    }

    static constexpr std::size_t capacity() { return Capacity - 1; }

private:
    static constexpr std::size_t kMask = Capacity - 1;

    T slots[Capacity];
    // Head (consumer) and tail (producer) on separate cache lines so
    // the two threads do not false-share on every event.
    alignas(64) std::atomic<std::size_t> head_ { 0 };
    alignas(64) std::atomic<std::size_t> tail_ { 0 };
};

// Discrete control event carried by the ring. Plain data, trivially
// copyable, no pointers into editor-owned memory.
struct ControlEvent
{
    enum class Type : std::uint8_t
    {
        NoteOn,
        NoteOff,
        AllNotesOff,
        SustainPedal
    };

    Type type = Type::NoteOn;
    std::uint8_t note = 60;
    float velocity = 0.0f; // NoteOn velocity 0..1; SustainPedal: >0.5 = down

    static ControlEvent noteOn(int n, float v)
    {
        ControlEvent e;
        e.type = Type::NoteOn;
        e.note = (std::uint8_t)(n < 0 ? 0 : (n > 127 ? 127 : n));
        e.velocity = v;
        return e;
    }
    static ControlEvent noteOff(int n)
    {
        ControlEvent e;
        e.type = Type::NoteOff;
        e.note = (std::uint8_t)(n < 0 ? 0 : (n > 127 ? 127 : n));
        return e;
    }
    static ControlEvent allNotesOff()
    {
        ControlEvent e;
        e.type = Type::AllNotesOff;
        return e;
    }
    static ControlEvent sustainPedal(bool down)
    {
        ControlEvent e;
        e.type = Type::SustainPedal;
        e.velocity = down ? 1.0f : 0.0f;
        return e;
    }
};

} // namespace therum::transport
