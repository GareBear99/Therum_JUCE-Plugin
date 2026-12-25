#include "WavetableOscillator.h"
#include "../Utils/Fft.h"
#include <algorithm>
#include <cmath>
#include <cstring>

void WavetableOscillator::prepare(double sampleRate)
{
    sr = (sampleRate > 0.0 && sampleRate < 1.0e7) ? sampleRate : 44100.0;
    selectMip();
}

void WavetableOscillator::setFrequency(float hz)
{
    // A non-finite or above-Nyquist fundamental would fold back as an
    // unrelated tone (note 127 + octave +2 + bend exceeds Nyquist at
    // 44.1 kHz) and a NaN frequency is UB in the table read. Clamp to
    // [0, Nyquist]; the mip ladder band-limits everything below that.
    freq = std::isfinite(hz)
        ? std::clamp(hz, 0.0f, (float)(sr * 0.5))
        : 0.0f;
    selectMip();
    if (mipLo != reqMipLo.load(std::memory_order_relaxed)
        || mipHi != reqMipHi.load(std::memory_order_relaxed))
        postMorphRequest(true); // mip levels of the morph frame moved
}

void WavetableOscillator::setPosition(float normalized)
{
    const float clamped = !std::isfinite(normalized) ? 0.0f
                          : (normalized < 0.0f ? 0.0f
                          : (normalized > 1.0f ? 1.0f : normalized));
    if (clamped == pos)
        return; // no-op: the morphed frame is already built for this
                // position, so there is nothing to rebuild. Without
                // this the voice — which sets the position every
                // sample from its smoothed parameter — would mark the
                // frame dirty on every sample, and spectral morph
                // would rebuild constantly even at a
                // fixed position. A moving position still marks dirty
                // (the smoothed value changes every sample while it
                // glides), so the frame tracks the glide and stops
                // rebuilding once the smoother settles.
    pos = clamped;
    postMorphRequest(false); // service thread rebuilds; audio reads on
}

void WavetableOscillator::setMorphMode(MorphMode mode)
{
    if (mode != morphMode)
    {
        morphMode = mode;
        postMorphRequest(true);
    }
}

void WavetableOscillator::setMorphPhase(MorphPhase phaseMode)
{
    if (phaseMode != morphPhase)
    {
        morphPhase = phaseMode;
        postMorphRequest(true);
    }
}

void WavetableOscillator::postMorphRequest(bool force)
{
    if (!force
        && std::fabs(pos - lastPostedPos) < (1.0f / 1024.0f)
        && (int)morphMode == reqMode.load(std::memory_order_relaxed)
        && (int)morphPhase == reqPhase.load(std::memory_order_relaxed)
        && mipLo == reqMipLo.load(std::memory_order_relaxed)
        && mipHi == reqMipHi.load(std::memory_order_relaxed))
        return; // glide step below the request quantum: nothing new
    std::uint32_t bits = 0;
    std::memcpy(&bits, &pos, sizeof(bits));
    reqPosBits.store(bits, std::memory_order_relaxed);
    reqMode.store((int)morphMode, std::memory_order_relaxed);
    reqPhase.store((int)morphPhase, std::memory_order_relaxed);
    reqMipLo.store(mipLo, std::memory_order_relaxed);
    reqMipHi.store(mipHi, std::memory_order_relaxed);
    lastPostedPos = pos;
    morphDirty.store(true, std::memory_order_release);
}

bool WavetableOscillator::serviceMorph()
{
    // Non-audio thread only. Builds the requested spectral frame
    // into a deca slot and publishes it; process() picks it up by
    // pointer swap and crossfades to it. All FFT and allocation
    // for spectral morph happens here, never in process().
    if (!morphDirty.load(std::memory_order_acquire))
        return false;
    const std::uint32_t posBits = reqPosBits.load(std::memory_order_relaxed);
    float reqPos = 0.0f;
    std::memcpy(&reqPos, &posBits, sizeof(reqPos));
    const int reqModeV = reqMode.load(std::memory_order_relaxed);
    const int reqPhaseV = reqPhase.load(std::memory_order_relaxed);
    const int reqMipLoV = reqMipLo.load(std::memory_order_relaxed);
    const int reqMipHiV = reqMipHi.load(std::memory_order_relaxed);

    auto finish = [this, posBits, reqModeV, reqPhaseV, reqMipLoV, reqMipHiV]() {
        // Stay dirty if a newer request arrived while building.
        const bool changed =
            reqPosBits.load(std::memory_order_relaxed) != posBits
            || reqMode.load(std::memory_order_relaxed) != reqModeV
            || reqPhase.load(std::memory_order_relaxed) != reqPhaseV
            || reqMipLo.load(std::memory_order_relaxed) != reqMipLoV
            || reqMipHi.load(std::memory_order_relaxed) != reqMipHiV;
        morphDirty.store(changed, std::memory_order_release);
    };

    if (reqModeV != (int)MorphMode::Spectral
        || bank == nullptr || !bank->hasSpectra()
        || bank->getFrameCount() == 0)
    {
        finish();
        return false;
    }

    const int frames = bank->getFrameCount();
    const float clampedPos = std::clamp(reqPos, 0.0f, 1.0f);
    auto owned = std::make_shared<MorphFrameSet>();
    MorphFrameSet& set = *owned;

    std::vector<std::complex<float>>& morphed = morphScratch;
    morphed.clear();
    float gainComp = 1.0f;
    if (frames == 1)
    {
        // Nothing to morph between: the morphed frame is the only frame.
        set.frame = bank->getFrame(0);
        morphed = bank->getFrameSpectrum(0);
    }
    else
    {
        const float fpos = clampedPos * (float)(frames - 1);
        int a = (int)fpos;
        if (a >= frames - 1)
            a = frames - 2;
        const float alpha = fpos - (float)a;
        const auto& specA = bank->getFrameSpectrum(a);
        const auto& specB = bank->getFrameSpectrum(a + 1);
        morphed.assign(specA.size(), { 0.0f, 0.0f });
        const auto phaseMode = (MorphPhase)reqPhaseV;
        if (phaseMode == MorphPhase::ZeroFundamental)
        {
            // Rotate frame B so its fundamental phase matches A's, then
            // blend the complex bins. A frame with (nearly) no
            // fundamental is not rotated (nothing to align to).
            std::complex<float> rot(1.0f, 0.0f);
            const float magA = std::abs(specA[1]);
            const float magB = std::abs(specB[1]);
            if (magA > 1e-6f && magB > 1e-6f)
                rot = (specA[1] / magA) * std::conj(specB[1] / magB);
            for (size_t k = 0; k < morphed.size(); ++k)
                morphed[k] = specA[k] + alpha * (specB[k] * rot - specA[k]);
        }
        else if (phaseMode == MorphPhase::ZeroAll)
        {
            // Blend magnitudes only; every bin gets zero phase.
            for (size_t k = 0; k < morphed.size(); ++k)
            {
                const float mag = std::abs(specA[k])
                                  + alpha * (std::abs(specB[k]) - std::abs(specA[k]));
                morphed[k] = { mag, 0.0f };
            }
        }
        else // None: blend the complex bins directly.
        {
            for (size_t k = 0; k < morphed.size(); ++k)
                morphed[k] = specA[k] + alpha * (specB[k] - specA[k]);
        }
        set.frame.assign((size_t)WavetableBank::kFrameSize, 0.0f);
        if (!therum::fft::realInverse(morphed, set.frame.data(),
                                      WavetableBank::kFrameSize))
        {
            finish();
            return false;
        }
        // Peak compensation: zero-phase / fundamental-aligned
        // morphs can pile harmonics into a peak far above either
        // source frame (measured 2.21x in ZeroAll). Cap the
        // morphed peak at the interpolated source peak. The None
        // blend is a plain linear blend whose peak cannot exceed
        // the larger source peak, so it is left exact.
        if (phaseMode != MorphPhase::None)
        {
            auto framePeak = [this](int idx) {
                float peak = 0.0f;
                for (float v : bank->getFrame(idx))
                    peak = std::max(peak, std::fabs(v));
                return peak;
            };
            const float targetPeak = framePeak(a)
                + alpha * (framePeak(a + 1) - framePeak(a));
            float morphedPeak = 0.0f;
            for (float v : set.frame)
                morphedPeak = std::max(morphedPeak, std::fabs(v));
            if (targetPeak > 0.0f && morphedPeak > targetPeak)
            {
                gainComp = std::clamp(targetPeak / morphedPeak, 0.2f, 1.0f);
                for (auto& v : set.frame)
                    v *= gainComp;
                for (auto& bin : morphed)
                    bin *= gainComp;
            }
        }
    }

    set.pos = clampedPos;
    set.mode = reqModeV;
    set.phase = reqPhaseV;
    set.gainComp = gainComp;
    set.mipLo = -1;
    set.mipHi = -1;
    if (reqMipLoV >= 0 && bank->hasMipmaps())
    {
        const auto& mips = bank->getFrameMips(0);
        if (reqMipLoV < (int)mips.levels.size()
            && reqMipHiV < (int)mips.levels.size()
            && WavetableBank::makeMipLevel(
                   morphed, mips.levels[(size_t)reqMipLoV].maxHarmonic, set.lo)
            && WavetableBank::makeMipLevel(
                   morphed, mips.levels[(size_t)reqMipHiV].maxHarmonic, set.hi))
        {
            set.mipLo = reqMipLoV;
            set.mipHi = reqMipHiV;
        }
    }

    morphSwap.writeSlot() = owned;
    morphSwap.publish();
    lastGainComp.store(gainComp, std::memory_order_release);
    morphRecomputes.fetch_add(1, std::memory_order_release);
    finish();
    return true;
}

WavetableOscillator::MorphRequestKey
WavetableOscillator::morphRequestKey() const
{
    const std::uint32_t bits = reqPosBits.load(std::memory_order_relaxed);
    float reqPos = 0.0f;
    std::memcpy(&reqPos, &bits, sizeof(reqPos));
    MorphRequestKey key;
    key.posQ = (int)std::lround(std::clamp(reqPos, 0.0f, 1.0f) * 256.0f);
    key.mode = reqMode.load(std::memory_order_relaxed);
    key.phase = reqPhase.load(std::memory_order_relaxed);
    key.mipLo = reqMipLo.load(std::memory_order_relaxed);
    key.mipHi = reqMipHi.load(std::memory_order_relaxed);
    return key;
}

bool WavetableOscillator::adoptPublishedMorphFrom(WavetableOscillator& other)
{
    if (!(morphRequestKey() == other.morphRequestKey()))
        return false;
    const std::shared_ptr<MorphFrameSet>* src = other.morphSwap.acquire(2);
    if (src == nullptr || *src == nullptr || (*src)->frame.empty())
    {
        other.morphSwap.releasePin(2);
        return false;
    }
    morphSwap.writeSlot() = *src; // shared ownership, no table copy
    const float gainComp = (*src)->gainComp;
    other.morphSwap.releasePin(2);
    morphSwap.publish();
    lastGainComp.store(gainComp, std::memory_order_release);
    morphDirty.store(false, std::memory_order_release);
    return true;
}

float WavetableOscillator::readMorphSet(const MorphFrameSet& set) const
{
    if (set.frame.empty())
        return 0.0f;
    if (mipLo >= 0 && set.mipLo == mipLo && set.mipHi == mipHi)
    {
        const auto& lo = set.lo.table;
        const auto& hi = set.hi.table;
        const float vLo = readTable(lo.data(), (int)lo.size(),
                                    (float)(readPhase * (double)lo.size()));
        const float vHi = readTable(hi.data(), (int)hi.size(),
                                    (float)(readPhase * (double)hi.size()));
        return vLo + mipAlpha * (vHi - vLo);
    }
    return readTable(set.frame.data(), (int)set.frame.size(),
                     (float)(readPhase * (double)set.frame.size()));
}

void WavetableOscillator::setBank(const WavetableBank* wtBank)
{
    bank = wtBank;
    // Cached blends/morphs belong to the old bank's frames; a bank
    // swap (or rebuild in place) must not keep sounding the old
    // table. Setup-time call: the service worker must not be
    // running concurrently (VoiceManager::prepare stops it first).
    blendPos = -1.0f;
    blendMipLo = blendMipHi = -2;
    blendLo.clear();
    blendHi.clear();
    curSet = nullptr;
    prevSet = nullptr;
    prevIsFallback = false;
    curSeq = morphSwap.publishSequence();
    morphXfade = 0;
    samplesRendered = 0;
    morphSwap.releasePin(0);
    morphSwap.releasePin(1);
    // Blend/scratch buffers are preallocated; morph frame sets are
    // allocated by the service thread (never the audio thread).
    blendLo.reserve(WavetableBank::kFrameSize);
    blendHi.reserve(WavetableBank::kFrameSize);
    morphScratch.reserve(WavetableBank::kFrameSize / 2 + 1);
    selectMip();
    lastPostedPos = -1.0f;
    postMorphRequest(true);
}

void WavetableOscillator::selectMip()
{
    mipLo = -1;
    mipHi = -1;
    mipAlpha = 0.0f;
    if (bank == nullptr || !bank->hasMipmaps())
        return;

    const auto& mips = bank->getFrameMips(0);
    const int levels = (int)mips.levels.size();
    if (levels == 0)
        return;

    // Highest harmonic that fits below Nyquist at this pitch, with a
    // one-level guard band (divide by the ladder step 2^(1/4)): the
    // crossfade to the safer level then COMPLETES before the brighter
    // level's top harmonic crosses Nyquist. Without the guard the
    // fade only started at that crossing, so a fading share of an
    // already-aliasing harmonic was always present (measured: ARC
    // NMR +23.31 dB at 997 Hz). Cost: the effective harmonic cap sits
    // ~16% below Nyquist instead of at it.
    const double kAllowed = freq > 0.0f
        ? std::floor(sr / (2.0 * (double)freq)) / 1.18920711500272106671
        : (double)mips.levels[0].maxHarmonic;
    if (kAllowed >= (double)mips.levels[0].maxHarmonic)
    {
        mipLo = 0;
        mipHi = 0;
        return;
    }
    if (kAllowed <= (double)mips.levels[(size_t)(levels - 1)].maxHarmonic)
    {
        mipLo = levels - 1;
        mipHi = levels - 1;
        return;
    }
    // The two levels bracketing kAllowed: U is the smallest cap still
    // >= kAllowed (the brighter level), L the largest cap <= kAllowed
    // (the fully safe level). The blend moves from U to L in
    // log-frequency as the pitch rises: at kAllowed == U it is pure U,
    // at kAllowed == L it is pure L. The fading share of U's top
    // harmonics is the standard mipmap crossfade trade — a small,
    // fading alias contribution in exchange for no hard switching tick
    // where the harmonic count drops (paper section 4.1).
    int l = 0;
    for (int i = 0; i < levels; ++i)
    {
        if ((double)mips.levels[(size_t)i].maxHarmonic <= kAllowed)
        {
            l = i;
            break;
        }
    }
    const int u = l - 1;
    const double logU = std::log2((double)mips.levels[(size_t)u].maxHarmonic);
    const double logL = std::log2((double)mips.levels[(size_t)l].maxHarmonic);
    const double logK = std::log2(kAllowed);
    mipLo = u;
    mipHi = l;
    mipAlpha = std::clamp((float)((logU - logK) / (logU - logL)), 0.0f, 1.0f);
}

float WavetableOscillator::readHermite(const float* table, int size, float index)
{
    // 4-point Catmull-Rom spline. The table is periodic, so every tap
    // wraps; that is what makes the read click-free at the seam.
    const int i1 = (int)index % size;
    const int i0 = (i1 + size - 1) % size;
    const int i2 = (i1 + 1) % size;
    const int i3 = (i1 + 2) % size;
    const float f = index - (float)((int)index);
    const float f2 = f * f;
    const float f3 = f2 * f;
    const float p0 = table[i0];
    const float p1 = table[i1];
    const float p2 = table[i2];
    const float p3 = table[i3];
    return 0.5f * ((2.0f * p1) + (-p0 + p2) * f
                   + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * f2
                   + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * f3);
}

float WavetableOscillator::readLinear(const float* table, int size, float index)
{
    const int i0 = (int)index % size;
    const int i1 = (i0 + 1) % size;
    const float f = index - (float)((int)index);
    return table[i0] + (table[i1] - table[i0]) * f;
}

double WavetableOscillator::warpPhase(double p) const
{
    if (warpMode == WarpMode::None || warpAmt <= 0.0f)
        return p;
    const double a = (double)warpAmt;
    switch (warpMode)
    {
        case WarpMode::Bend: // power curve: harmonics stretch/compress
            return std::pow(p, 1.0 + 3.0 * a);
        case WarpMode::Sync: // hard-sync emulation: slave runs faster
        {
            const double x = p * (1.0 + 7.0 * a);
            return x - std::floor(x);
        }
        case WarpMode::Pwm: // piecewise stretch around the midpoint
        {
            const double mid = 0.5 - 0.45 * a;
            return p < mid ? p * (0.5 / mid)
                           : 0.5 + (p - mid) * (0.5 / (1.0 - mid));
        }
        case WarpMode::Asym: // sine-shaped phase skew
            return p + a * 0.25 * std::sin(p * 6.2831853071795864769);
        case WarpMode::Flip: // mirror the second half, blended
        {
            const double flipped = p < 0.5 ? p * 2.0 : 2.0 - p * 2.0;
            const double x = p + a * (flipped - p);
            return x - std::floor(x);
        }
        default:
            return p;
    }
}

float WavetableOscillator::readCrossfade()
{
    const int frames = bank->getFrameCount();
    if (frames == 1)
    {
        if (mipLo >= 0)
        {
            const auto& mips = bank->getFrameMips(0);
            const auto& lo = mips.levels[(size_t)mipLo].table;
            const auto& hi = mips.levels[(size_t)mipHi].table;
            const float vLo = readTable(lo.data(), (int)lo.size(),
                                        (float)(readPhase * (double)lo.size()));
            const float vHi = readTable(hi.data(), (int)hi.size(),
                                        (float)(readPhase * (double)hi.size()));
            return vLo + mipAlpha * (vHi - vLo);
        }
        const auto& table = bank->getFrame(0);
        return readTable(table.data(), (int)table.size(),
                         (float)(readPhase * (double)table.size()));
    }

    // Frame position: fractional frame index across the bank.
    const float fpos = pos * (float)(frames - 1);
    int a = (int)fpos;
    if (a >= frames - 1)
        a = frames - 2;
    const float alpha = fpos - (float)a;

    float out;
    if (mipLo >= 0)
    {
        // Blended-table fast path (see header). Rebuild when the
        // position or mip selection moved, at most every 32
        // samples; between rebuilds the blend lags the position
        // by <=32 samples, which is inaudible and click-free.
        ++samplesSinceBlend;
        if ((blendPos != pos || blendMipLo != mipLo || blendMipHi != mipHi)
            && samplesSinceBlend >= 32)
        {
            const auto& mipsA = bank->getFrameMips(a);
            const auto& mipsB = bank->getFrameMips(a + 1);
            auto blend = [alpha](const std::vector<float>& x,
                                 const std::vector<float>& y,
                                 std::vector<float>& dst) {
                dst.resize(x.size());
                for (size_t i = 0; i < x.size(); ++i)
                    dst[i] = x[i] + alpha * (y[i] - x[i]);
            };
            blend(mipsA.levels[(size_t)mipLo].table,
                  mipsB.levels[(size_t)mipLo].table, blendLo);
            blend(mipsA.levels[(size_t)mipHi].table,
                  mipsB.levels[(size_t)mipHi].table, blendHi);
            blendPos = pos; blendMipLo = mipLo; blendMipHi = mipHi;
            samplesSinceBlend = 0;
        }
        if (!blendLo.empty() && blendMipLo == mipLo && blendMipHi == mipHi)
        {
            const float vLo = readTable(blendLo.data(), (int)blendLo.size(),
                                        (float)(readPhase * (double)blendLo.size()));
            if (mipAlpha <= 0.0f)
                return vLo;
            const float vHi = readTable(blendHi.data(), (int)blendHi.size(),
                                        (float)(readPhase * (double)blendHi.size()));
            if (mipAlpha >= 1.0f)
                return vHi;
            return vLo + mipAlpha * (vHi - vLo);
        }
    }
    if (mipLo >= 0)
    {
        // Mipmaps exist: each frame is read from the two cached mip
        // levels (blended by mipAlpha), then the frames are
        // crossfaded by alpha. Four table reads per sample.
        const auto& mipsA = bank->getFrameMips(a);
        const auto& mipsB = bank->getFrameMips(a + 1);
        const auto& loA = mipsA.levels[(size_t)mipLo].table;
        const auto& hiA = mipsA.levels[(size_t)mipHi].table;
        const auto& loB = mipsB.levels[(size_t)mipLo].table;
        const auto& hiB = mipsB.levels[(size_t)mipHi].table;
        const float vLoA = readTable(loA.data(), (int)loA.size(),
                                     (float)(readPhase * (double)loA.size()));
        const float vHiA = readTable(hiA.data(), (int)hiA.size(),
                                     (float)(readPhase * (double)hiA.size()));
        const float vLoB = readTable(loB.data(), (int)loB.size(),
                                     (float)(readPhase * (double)loB.size()));
        const float vHiB = readTable(hiB.data(), (int)hiB.size(),
                                     (float)(readPhase * (double)hiB.size()));
        const float vA = vLoA + mipAlpha * (vHiA - vLoA);
        const float vB = vLoB + mipAlpha * (vHiB - vLoB);
        out = vA + alpha * (vB - vA);
    }
    else
    {
        // No mipmaps (bank never built them): read the base frames.
        const auto& tableA = bank->getFrame(a);
        const auto& tableB = bank->getFrame(a + 1);
        const float idxA = (float)(readPhase * (double)tableA.size());
        const float idxB = (float)(readPhase * (double)tableB.size());
        const float vA = readTable(tableA.data(), (int)tableA.size(), idxA);
        const float vB = readTable(tableB.data(), (int)tableB.size(), idxB);
        out = vA + alpha * (vB - vA);
    }
    // Per-sample crossfade (1-a)A + aB. It can sound phas-y when the
    // frames are out of phase; spectral morph (the quality mode) is
    // the answer to that, and it lands in piece 4 of step 2.
    return out;
}

float WavetableOscillator::process(float phaseModCycles)
{
    {
        const float pm = std::isfinite(phaseModCycles) ? phaseModCycles : 0.0f;
        double rp = warpPhase(phase) + (double)pm;
        rp -= std::floor(rp);
        readPhase = rp;
    }
    float out;
    if (bank == nullptr || !bank->isReady())
    {
        // No bank: direct sine, the scaffold fallback. The voice
        // always sets a bank; this only covers a miswired oscillator.
        out = (float)std::sin(readPhase * 6.2831853071795864769);
    }
    else if (morphMode == MorphMode::Spectral && bank->hasSpectra())
    {
        // Spectral morph: read the frame set the service thread
        // published through the deca swap. No FFT, allocation or
        // lock here. Without spectra (the bank never built
        // mipmaps) this branch is not taken and the crossfade
        // below renders instead — morph is never silently wrong.
        if (!morphUsed.load(std::memory_order_relaxed))
            morphUsed.store(true, std::memory_order_release);
        const std::uint64_t seq = morphSwap.publishSequence();
        if (seq != curSeq)
        {
            // A newer frame set was published. Keep the current
            // set pinned as the crossfade source (or remember the
            // crossfade blend was sounding), then take the new set.
            if (morphXfade == 0)
            {
                prevSet = curSet;
                prevIsFallback = (curSet == nullptr);
                morphXfade = samplesRendered > 0 ? kMorphXfadeSamples : 0;
            }
            // Mid-fade: keep the original source and fade progress,
            // only the destination set is replaced.
            if (const auto* slot = morphSwap.acquire(0))
                curSet = *slot;
            else
                curSet = nullptr;
            morphSwap.releasePin(0);
            curSeq = seq;
            if (curSet == nullptr)
            {
                morphXfade = 0;
                prevSet = nullptr;
                prevIsFallback = false;
            }
        }
        if (curSet != nullptr)
        {
            const float v = readMorphSet(*curSet);
            if (morphXfade > 0)
            {
                const float t = 1.0f - (float)morphXfade
                                           / (float)kMorphXfadeSamples;
                --morphXfade;
                const float prev = prevIsFallback
                    ? readCrossfade()
                    : (prevSet != nullptr ? readMorphSet(*prevSet) : v);
                out = prev + t * (v - prev);
                if (morphXfade == 0)
                {
                    prevSet = nullptr;
                    prevIsFallback = false;
                }
            }
            else
            {
                out = v;
            }
        }
        else
        {
            // No spectral frame published yet: the crossfade blend
            // sounds until the service thread delivers one.
            out = readCrossfade();
        }
    }
    else
    {
        out = readCrossfade();
    }

    ++samplesRendered;
    phase += (double)freq / sr;
    phase -= std::floor(phase); // any increment, never grows unbounded
    return out;
}
