#pragma once
// Wavetable oscillator (paper section 6, rank 2). Reads the shared
// WavetableBank: up to 256 frames of 2048 samples, frame position
// interpolated by crossfade, cubic/Hermite within-frame interpolation
// (linear kept as the Eco quality mode), mipmaps selected per frequency
// and crossfaded (paper section 4.1).
//
// The oscillator never owns table data: the bank is shared (the voice
// manager holds it) and the oscillator only reads it. The bank must
// outlive the oscillator.
#include "WavetableBank.h"
#include "../Transport/DecaPointerSwap.h"
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>

class WavetableOscillator
{
public:
    enum class Interpolation
    {
        Hermite, // cubic Catmull-Rom: the default (paper section 4.1)
        Linear   // Eco quality mode: cheaper, measurably less accurate
    };

    void prepare(double sampleRate);
    void setFrequency(float hz);
    // Frame position, 0..1 across the bank (0 = first frame, 1 = last).
    // Crossfades between adjacent frames; was a no-op in the scaffold.
    void setPosition(float normalized);
    void setBank(const WavetableBank* wtBank);
    void setInterpolation(Interpolation mode) { interp = mode; }
    // How the frame position is rendered (paper section 4.1). Crossfade
    // is the cheap default (per-sample time-domain blend). Spectral is
    // the quality mode: the position is rendered by interpolating the
    // frames' spectra and IFFT'ing. That FFT work NEVER runs in
    // process(): setters post a lock-free request, a non-audio thread
    // runs serviceMorph() to build the frame, and the finished frame
    // is handed to the audio thread through a deca pointer swap.
    // Until the first spectral frame is published (or while a rebuild
    // is pending after a switch) process() reads the crossfade blend,
    // then crossfades to the spectral frame over 128 samples, so the
    // handoff is click-free and a stalled service thread can only
    // delay the spectral frame, never block or tear audio.
    enum class MorphMode
    {
        Crossfade,
        Spectral
    };
    enum class MorphPhase
    {
        None,            // blend the complex bins directly
        ZeroFundamental, // rotate frame B so its fundamental phase
                         // matches A's, then blend (aligns the frames'
                         // overall timing before the blend)
        ZeroAll          // blend magnitudes only; the morphed frame is
                         // zero-phase (all harmonics are cosines)
    };
    void setMorphMode(MorphMode mode);
    void setMorphPhase(MorphPhase phaseMode);
    // Reset the phase to zero. Called on note start so every retrigger
    // begins at the same point in the table (no click from a stale phase).
    void resetPhase() { phase = 0.0; }
    void setPhase(double p) { phase = std::isfinite(p) ? p - std::floor(p) : 0.0; }

    // Phase warp (modern warp modes). Amount 0 is always identity, so
    // a warp at depth 0 nulls against the unwarped oscillator.
    enum class WarpMode { None = 0, Bend, Sync, Pwm, Asym, Flip };
    void setWarp(WarpMode mode, float amount)
    {
        warpMode = mode;
        warpAmt = std::isfinite(amount)
            ? (amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount))
            : 0.0f;
    }

    // phaseModCycles: audio-rate phase modulation input in cycles
    // (cross-oscillator FM). 0 = plain playback. Audio thread: no
    // FFT, no allocation, no lock, no wait.
    float process(float phaseModCycles = 0.0f);

    // Non-audio thread: build and publish the pending spectral-morph
    // frame, if any. Returns true when a frame was published. The
    // VoiceManager runs this on its background worker; a standalone
    // oscillator's owner calls it from a non-audio thread. Exactly
    // one thread may call it at a time per oscillator.
    bool serviceMorph();
    bool morphRequestPending() const
    {
        return morphDirty.load(std::memory_order_acquire);
    }
    // Identity of the pending morph request (position quantised to
    // 1/256 of the bank). Unison copies and voices under the same
    // patch post identical requests; the service pass computes one
    // frame set per distinct key and copy-publishes it to the rest
    // instead of running hundreds of identical FFTs.
    struct MorphRequestKey
    {
        int posQ = -1, mode = 0, phase = 0, mipLo = -1, mipHi = -1;
        bool operator==(const MorphRequestKey& o) const
        {
            return posQ == o.posQ && mode == o.mode && phase == o.phase
                && mipLo == o.mipLo && mipHi == o.mipHi;
        }
    };
    MorphRequestKey morphRequestKey() const;
    // Service thread: copy-publish another oscillator's published
    // frame set as this oscillator's own (requests must match).
    // Returns false when there is nothing suitable to adopt.
    bool adoptPublishedMorphFrom(WavetableOscillator& other);
    // True once process() has rendered in spectral mode (the worker
    // prioritises oscillators that are actually sounding).
    bool morphRecentlyUsed() const
    {
        return morphUsed.load(std::memory_order_acquire);
    }
    void clearMorphRecentlyUsed()
    {
        morphUsed.store(false, std::memory_order_release);
    }

    // Test/verification hooks.
    float getPosition() const { return pos; }
    float getFrequency() const { return freq; }
    // Cached mip selection for the current frequency: the two level
    // indices being crossfaded and the blend (0 = all lo, 1 = all hi).
    // -1 means the bank has no mipmaps.
    int getMipLo() const { return mipLo; }
    int getMipHi() const { return mipHi; }
    float getMipAlpha() const { return mipAlpha; }
    // How many times the morphed frame was rebuilt (spectral morph,
    // on the service thread).
    int getMorphRecomputeCount() const
    {
        return morphRecomputes.load(std::memory_order_acquire);
    }
    // Gain compensation applied to the last published spectral
    // frame (1 = none). Zero-phase (ZeroAll) and fundamental-aligned
    // morphs can pile harmonics into a peak far above either source
    // frame (measured 2.21x on a string-comb table); the published
    // frame is peak-capped to the interpolated source peak.
    float getMorphGainCompensation() const
    {
        return lastGainComp.load(std::memory_order_acquire);
    }
    // Samples remaining in the morph-switch crossfade (0 = no crossfade
    // in progress). A mode/phase change crossfades the outputs over
    // kMorphXfadeSamples so the switch never clicks, like the voice
    // filter's type crossfade (VoiceFilter::kCrossfadeSamples = 128).
    int getMorphXfadeRemaining() const { return morphXfade; }

private:
    // Picks the two mip levels for the current frequency and caches the
    // crossfade. Called from setFrequency/prepare/setBank (the selection
    // depends only on f0 and the sample rate, so it is never recomputed
    // per sample; call setFrequency whenever the pitch changes).
    void selectMip();
    // Post the current position/mode/phase/mip selection as a
    // lock-free morph request for serviceMorph(). Audio-thread safe:
    // a few atomic stores, quantised so a position glide posts at
    // most one request per 1/1024 of the bank.
    void postMorphRequest(bool force);
    // One read from a published morph frame set (its mip levels when
    // they match the current selection, else the base frame).
    struct MorphFrameSet;
    float readMorphSet(const MorphFrameSet& set) const;
    // The crossfade-mode read (also the spectral fallback while a
    // rebuild is pending).
    float readCrossfade();
    // One table read at a fractional index (wraps). Hermite is 4-point
    // Catmull-Rom; Linear is the 2-point Eco read.
    static float readHermite(const float* table, int size, float index);
    static float readLinear(const float* table, int size, float index);
    float readTable(const float* table, int size, float index) const
    {
        return interp == Interpolation::Hermite
                   ? readHermite(table, size, index)
                   : readLinear(table, size, index);
    }

    double sr = 44100.0;
    float freq = 220.0f;
    float pos = 0.0f;
    // Double phase accumulator. A float accumulator drifts ~2e-4 cycles
    // over one second of 44.1 kHz rendering (systematic rounding over
    // 44,100 additions) — inaudible as pitch, but it swamps the
    // interpolation error the tests measure, and it costs one double add
    // per sample. The table index is still float.
    double phase = 0.0;
    double readPhase = 0.0; // warped/modulated phase for the current read
    WarpMode warpMode = WarpMode::None;
    float warpAmt = 0.0f;
    double warpPhase(double p) const;
    Interpolation interp = Interpolation::Hermite;
    const WavetableBank* bank = nullptr;
    // Cached mip selection (see selectMip). -1 = bank has no mipmaps.
    int mipLo = -1;
    int mipHi = -1;
    float mipAlpha = 0.0f;
    // Spectral morph (the quality mode), built off the audio thread.
    // Setters post a request (atomics below); serviceMorph() builds
    // the frame into a deca slot and publishes it; process() only
    // reads published slots. See the MorphMode comment above.
    MorphMode morphMode = MorphMode::Crossfade;
    MorphPhase morphPhase = MorphPhase::None;
    struct MorphFrameSet
    {
        std::vector<float> frame;              // 2048 samples
        WavetableBank::MipLevel lo, hi;        // its two mip levels
        int mipLo = -1, mipHi = -1;            // levels lo/hi hold
        float pos = -1.0f;
        int mode = 0, phase = 0;
        float gainComp = 1.0f;
    };
    // Slots hold shared ownership of an immutable frame set: the
    // audio thread copies the shared_ptr once per publication
    // (never per sample), adopters share the same set instead of
    // copying kilobytes of tables, and lifetime is guaranteed
    // however long a crossfade holds the previous set.
    therum::transport::DecaPointerSwap<std::shared_ptr<MorphFrameSet>> morphSwap;
    // Request channel (audio/control -> service thread).
    std::atomic<std::uint32_t> reqPosBits { 0 };
    std::atomic<int> reqMode { 0 };
    std::atomic<int> reqPhase { 0 };
    std::atomic<int> reqMipLo { -1 };
    std::atomic<int> reqMipHi { -1 };
    std::atomic<bool> morphDirty { false };
    std::atomic<bool> morphUsed { false };
    std::atomic<int> morphRecomputes { 0 };
    std::atomic<float> lastGainComp { 1.0f };
    float lastPostedPos = -1.0f; // audio thread only
    // Service-thread scratch (capacities reserved in setBank).
    std::vector<std::complex<float>> morphScratch;
    // Audio-thread read state: current published set (pin 0) and
    // the crossfade source (pin 1, or the crossfade blend itself
    // when prevIsFallback). A newly published set crossfades in
    // over kMorphXfadeSamples, the same standard as the voice
    // filter's type crossfade, so a mode/phase/position switch
    // never clicks. The very first set acquired before any sample
    // has rendered is taken without a fade (nothing to fade from).
    static constexpr int kMorphXfadeSamples = 128;
    std::shared_ptr<MorphFrameSet> curSet;
    std::shared_ptr<MorphFrameSet> prevSet;
    bool prevIsFallback = false;
    std::uint64_t curSeq = 0;
    int morphXfade = 0; // samples remaining in the crossfade
    std::uint64_t samplesRendered = 0;
    // Crossfade-mode blended mip tables: the two frames at the
    // current position pre-blended per mip level, rebuilt at most
    // every 32 samples while the position moves. Turns 4 Hermite
    // reads/sample into 2 (unison stacks share the position).
    std::vector<float> blendLo, blendHi;
    float blendPos = -1.0f;
    int blendMipLo = -2, blendMipHi = -2;
    int samplesSinceBlend = 32;
};
