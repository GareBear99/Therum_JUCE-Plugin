#pragma once
// Triple-atomic snapshot: one writer, one reader, lock-free, wait-free.
//
// Three slots rotate between writer, reader and a shared middle slot.
// The shared index is the only atomic; a dirty bit in it says "the
// middle slot holds data the reader has not taken yet". The writer
// only ever writes its own slot, the reader only ever reads its own
// slot, and the two exchange slots through the atomic, so a reader
// can never observe a torn (half-written) snapshot and neither side
// ever waits for the other. A stalled reader costs the writer
// nothing; a stalled writer leaves the reader with its last complete
// snapshot. This is the transport for parameter snapshots
// (control/editor -> audio) and visual snapshots (audio -> editor).
//
// Contract: exactly one writer thread calls writeSlot()/publish(),
// exactly one reader thread calls acquire()/readSlot(). T must be
// default-constructible and assignable.
#include <atomic>
#include <cstdint>

namespace therum::transport
{

template <typename T>
class TripleAtomicSnapshot
{
public:
    TripleAtomicSnapshot() : shared(2) {} // write=0, read=1, shared=2

    TripleAtomicSnapshot(const TripleAtomicSnapshot&) = delete;
    TripleAtomicSnapshot& operator=(const TripleAtomicSnapshot&) = delete;

    // Writer side. Fill the returned slot, then publish().
    T& writeSlot() { return slots[writeIdx]; }

    void publish()
    {
        // Hand the written slot to the shared position (dirty), take
        // the slot that was there as the next write slot.
        const int old = shared.exchange(writeIdx | kDirty,
                                        std::memory_order_acq_rel);
        writeIdx = old & kIndexMask;
    }

    void publishValue(const T& value)
    {
        writeSlot() = value;
        publish();
    }

    // Reader side. Returns true when a newer snapshot was taken.
    // After acquire(), readSlot() is stable until the next acquire().
    bool acquire()
    {
        if ((shared.load(std::memory_order_acquire) & kDirty) == 0)
            return false;
        const int old = shared.exchange(readIdx,
                                        std::memory_order_acq_rel);
        readIdx = old & kIndexMask;
        return true;
    }

    const T& readSlot() const { return slots[readIdx]; }

    bool hasPending() const
    {
        return (shared.load(std::memory_order_acquire) & kDirty) != 0;
    }

private:
    static constexpr int kIndexMask = 3;
    static constexpr int kDirty = 4;

    T slots[3];
    std::atomic<int> shared;
    int writeIdx = 0; // writer thread only
    int readIdx = 1;  // reader thread only
};

// Audio -> editor visual state. Published by the audio thread at
// block-ish rate, read by the editor timer. Plain data only; the
// editor must never write audio state back through this channel.
struct AudioVisualSnapshot
{
    std::uint64_t sequence = 0;
    std::uint64_t samplePosition = 0;
    float peakL = 0.0f;
    float peakR = 0.0f;
    int activeVoices = 0;
};

} // namespace therum::transport
