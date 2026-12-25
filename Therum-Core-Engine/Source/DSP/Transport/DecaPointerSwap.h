#pragma once
// Deca pointer swap: ten-slot publication for state that is written
// in place by one thread and read by another without copying.
//
// The writer fills a slot that is neither published nor pinned, then
// publishes it with one atomic store (the "pointer swap": readers
// see the old slot or the new slot, never a half-written one). The
// reader pins the published slot while it reads; the writer skips
// published and pinned slots, so a pinned slot's contents are stable
// for as long as the reader holds the pin. Ten slots give the writer
// room to keep publishing (animation frames, rebuilt morph frames)
// while the reader is mid-frame, stalled, resized, closed or
// reopened — none of which can block the writer or tear a read.
//
// Three pins are supported: pin 0 for the current slot, pin 1 for
// a previous slot held across a crossfade, pin 2 for a service
// thread copying a published slot. Exactly one writer thread and
// one reader thread (the pin-2 copier only reads).
#include <atomic>
#include <cstdint>

namespace therum::transport
{

template <typename T>
class DecaPointerSwap
{
public:
    static constexpr int kSlots = 10;

    DecaPointerSwap() = default;
    DecaPointerSwap(const DecaPointerSwap&) = delete;
    DecaPointerSwap& operator=(const DecaPointerSwap&) = delete;

    // Writer side: claim the next writable slot (never the published
    // slot, never a pinned slot), fill it, then publish().
    T& writeSlot()
    {
        const int pub = published.load(std::memory_order_seq_cst);
        const int pin0 = pins[0].load(std::memory_order_seq_cst);
        const int pin1 = pins[1].load(std::memory_order_seq_cst);
        const int pin2 = pins[2].load(std::memory_order_seq_cst);
        for (int step = 1; step <= kSlots; ++step)
        {
            const int idx = (writeCursor + step) % kSlots;
            if (idx != pub && idx != pin0 && idx != pin1 && idx != pin2)
            {
                writeCursor = idx;
                return slots[idx];
            }
        }
        // Unreachable with 10 slots and at most 3 excluded; fall back
        // to the cursor slot rather than blocking.
        return slots[writeCursor];
    }

    void publish()
    {
        published.store(writeCursor, std::memory_order_seq_cst);
        sequence.fetch_add(1, std::memory_order_release);
    }

    // Reader side: pin the currently published slot. Returns nullptr
    // when nothing has been published yet. The pointer stays valid
    // and its contents stable until releasePin(pinIndex).
    const T* acquire(int pinIndex = 0)
    {
        // Pin-then-verify: the writer may only claim a slot that is
        // neither published nor pinned. If the published index is
        // still idx after our pin store, the writer cannot have
        // claimed idx (it was published until now, and every future
        // claim sees our pin). If it moved, retry on the new slot
        // without ever reading the old one.
        for (;;)
        {
            const int idx = published.load(std::memory_order_seq_cst);
            if (idx < 0)
                return nullptr;
            pins[pinIndex < 0 ? 0 : (pinIndex > 2 ? 2 : pinIndex)].store(idx, std::memory_order_seq_cst);
            if (published.load(std::memory_order_seq_cst) == idx)
                return &slots[idx];
        }
    }

    void releasePin(int pinIndex = 0)
    {
        pins[pinIndex < 0 ? 0 : (pinIndex > 2 ? 2 : pinIndex)].store(-1, std::memory_order_release);
    }

    // Index of a slot pointer previously returned by acquire(), or
    // -1. Lets the reader move its current slot to the previous pin
    // (crossfade source) before acquiring the newly published one.
    int indexOf(const T* p) const
    {
        if (p == nullptr)
            return -1;
        const int idx = (int)(p - slots);
        return (idx >= 0 && idx < kSlots) ? idx : -1;
    }

    void pinSlot(int pinIndex, int slotIndex)
    {
        pins[pinIndex < 0 ? 0 : (pinIndex > 2 ? 2 : pinIndex)].store(slotIndex, std::memory_order_seq_cst);
    }

    bool hasPublished() const
    {
        return published.load(std::memory_order_acquire) >= 0;
    }

    std::uint64_t publishSequence() const
    {
        return sequence.load(std::memory_order_seq_cst);
    }

    // Direct slot access for setup (pre-reserving buffers before any
    // publication). Not for concurrent use.
    T& slotForSetup(int i) { return slots[i % kSlots]; }

private:
    T slots[kSlots];
    std::atomic<int> published { -1 };
    std::atomic<int> pins[3] { -1, -1, -1 };
    std::atomic<std::uint64_t> sequence { 0 };
    int writeCursor = 0; // writer thread only
};

// Editor animation state, published by the editor thread through a
// DecaPointerSwap and read by whoever draws. The audio thread never
// reads this: animation state cannot change an audio sample, which
// is what makes editor open/closed/resized/stalled/reopened renders
// bit-identical at core level. Phase is wall-clock seconds, never a
// frame count, so a stalled editor resumes at the correct phase.
struct AnimationState
{
    std::uint64_t sequence = 0;
    double phaseSeconds = 0.0; // wall-clock animation phase
    float wtPosA = 0.0f;
    float wtPosB = 0.0f;
    float macro1 = 0.0f;
    float macro2 = 0.0f;
    int page = 0;
    int width = 0;
    int height = 0;
    bool editorOpen = false;
};

} // namespace therum::transport
