#include "TherumVoice.h"
#include <cmath>
#include <algorithm>

static float midiToHz(int note)
{
    return 440.0f * std::pow(2.0f, (note - 69) / 12.0f);
}

static float centsToRatio(float cents)
{
    return std::pow(2.0f, cents / 1200.0f);
}

// Equal-power pan gains for pan in -1..1, via a 2048-entry LUT
// (linear interp, error < 1e-7): matrix pan modulation recomputes
// gains per sample per unison copy, and cos/sin dominated there.
static void panGains(float pan, float& gl, float& gr)
{
    static const struct PanLut {
        float cosT[2049];
        PanLut() {
            for (int i = 0; i <= 2048; ++i)
                cosT[i] = std::cos((float)i / 2048.0f * 1.57079632679f);
        }
    } lut;
    const float t = (std::clamp(pan, -1.0f, 1.0f) + 1.0f) * 0.5f; // 0..1
    const float idx = t * 2048.0f;
    const int i0 = std::min(2047, (int)idx);
    const float frac = idx - (float)i0;
    const float c = lut.cosT[i0] + (lut.cosT[i0 + 1] - lut.cosT[i0]) * frac;
    const float sIdx = (1.0f - t) * 2048.0f;
    const int j0 = std::min(2047, (int)sIdx);
    const float sFrac = sIdx - (float)j0;
    const float s = lut.cosT[j0] + (lut.cosT[j0 + 1] - lut.cosT[j0]) * sFrac;
    // Centre = unity per channel (historical mono level preserved).
    gl = 1.41421356f * c;
    gr = 1.41421356f * s;
}

void TherumVoice::prepare(double sampleRate, const WavetableBank* sharedBank, int voiceIdx)
{
    sr = (sampleRate > 0.0 && sampleRate < 1.0e7) ? sampleRate : 44100.0;
    voiceIndex = voiceIdx;
    for (auto& o : oscA) { o.prepare(sr); o.setBank(sharedBank); }
    for (auto& o : oscB) { o.prepare(sr); o.setBank(sharedBank); }
    granA.prepare(sr); granB.prepare(sr);
    granA.setSeed(22222u + (unsigned)voiceIndex * 7919u);
    granB.setSeed(987654u + (unsigned)voiceIndex * 104729u);
    specA.prepare(sr); specB.prepare(sr);
    sampA.prepare(sr); sampB.prepare(sr);
    noiseL.setSeed(22222u + (unsigned)voiceIndex * 7919u);
    noiseR.setSeed(987654u + (unsigned)voiceIndex * 104729u);
    ampEnv.prepare(sr);
    ampEnv.setADSR(10.0f, 120.0f, 0.75f, 220.0f);
    modEnv.prepare(sr);
    modEnv.setADSR(5.0f, 250.0f, 0.0f, 200.0f);
    env3.prepare(sr); env3.setADSR(5.0f, 250.0f, 0.0f, 200.0f);
    env4.prepare(sr); env4.setADSR(5.0f, 250.0f, 0.0f, 200.0f);
    env3Key[0] = env4Key[0] = -1.0f;
    lfo.prepare(sr);
    lfo.setSeed(424242u + (unsigned)voiceIndex * 31337u);
    for (int i = 0; i < 5; ++i)
    {
        lfo2to6[i].prepare(sr);
        lfo2to6[i].setSeed(424242u + (unsigned)voiceIndex * 31337u
                           + (unsigned)(i + 1) * 1013904223u);
        lfoAge[i] = 1.0e18; lfoSmoothState[i] = 0.0f;
    }
    phaseRng = 1234567u + (unsigned)voiceIndex * 2654435761u;
    filterL.prepare(sr);
    filterR.prepare(sr);
    filterL.setType(TherumFilterType::LowPass);
    filterR.setType(TherumFilterType::LowPass);
    active = false;
    midiNote = -1;
    lastFreqKey = -1.0f;
}

void TherumVoice::start(int note, float vel, bool legato)
{
    midiNote = std::clamp(note, 0, 127);
    velocity = std::isfinite(vel) ? std::clamp(vel, 0.0f, 1.0f) : 0.0f;
    note = midiNote;
    targetHz = midiToHz(note);
    glideStartHz = currentHz;
    if (!legato || !active)
    {
        currentHz = targetHz;
        glideStartHz = currentHz;
        // Deterministic unison phase spread: copies start offset so a
        // unison stack is wide from the first sample, reproducibly.
        // PHASE shifts the whole stack; RAND adds a per-copy random
        // offset scaled by the knob (0 = historical phases exactly).
        auto nextU = [this]() {
            phaseRng ^= phaseRng << 13; phaseRng ^= phaseRng >> 17;
            phaseRng ^= phaseRng << 5;
            return (double)((phaseRng >> 8) & 0xFFFF) / 65536.0;
        };
        for (int i = 0; i < kMaxUnison; ++i)
        {
            oscA[(size_t)i].setPhase(i * 0.61803398875 + noteOnPhaseA
                                     + noteOnRandA * nextU());
            oscB[(size_t)i].setPhase(0.25 + i * 0.75487766624 + noteOnPhaseB
                                     + noteOnRandB * nextU());
        }
        subPhase = 0.0;
        const double noiseOff = noteOnNoisePhase + noteOnNoiseRand * nextU();
        if (noiseOff > 0.0)
        {
            const unsigned steps = (unsigned)(noiseOff * 8192.0);
            noiseL.advance(steps);
            noiseR.advance(steps + 4096u);
        }
        else { noiseL.resetColour(); noiseR.resetColour(); }
        granA.reset(); granB.reset();
        specA.reset(); specB.reset();
        sampA.reset(); sampB.reset();
        filterL.reset();
        filterR.reset();
        lfo.resetPhase();
        for (int i = 0; i < 5; ++i) lfoAge[i] = 0.0;
        ampEnv.noteOn();
        modEnv.noteOn();
        env3.noteOn();
        env4.noteOn();
    }
    lastFreqKey = -1.0f;
    active = true;
}

void TherumVoice::setTargetNote(int note, float vel)
{
    midiNote = std::clamp(note, 0, 127);
    velocity = std::isfinite(vel) ? std::clamp(vel, 0.0f, 1.0f) : velocity;
    glideStartHz = currentHz;
    targetHz = midiToHz(midiNote);
    active = true;
}

void TherumVoice::stop()
{
    ampEnv.noteOff();
    modEnv.noteOff();
    env3.noteOff();
    env4.noteOff();
}

void TherumVoice::updateFrequencies(const TherumVoiceParams& p, float lfoPitchCents)
{
    const float bendRatio = std::pow(2.0f, p.pitchBendSemis / 12.0f);
    const float baseA = currentHz * bendRatio * centsToRatio(p.fineA + lfoPitchCents)
                      * std::pow(2.0f, (float)p.octaveA);
    const float baseB = currentHz * bendRatio * centsToRatio(p.fineB + lfoPitchCents)
                      * std::pow(2.0f, (float)p.octaveB);
    auto setStack = [](std::array<WavetableOscillator, kMaxUnison>& stack,
                       float base, int count, float detuneCents) {
        for (int i = 0; i < kMaxUnison; ++i)
        {
            const float t = count <= 1 ? 0.0f
                : ((float)i / (float)(count - 1)) * 2.0f - 1.0f;
            stack[(size_t)i].setFrequency(base * centsToRatio(t * detuneCents));
        }
    };
    setStack(oscA, baseA, p.unisonA, p.uniDetuneA);
    setStack(oscB, baseB, p.unisonB, p.uniDetuneB);
    engineFreqA = baseA;
    engineFreqB = baseB;
}

void TherumVoice::renderStereo(const TherumVoiceParams& pIn, float& outL, float& outR)
{
    outL = 0.0f;
    outR = 0.0f;
    if (!active)
        return;
    if (ampEnv.isFinished())
    {
        active = false;
        midiNote = -1;
        return;
    }

    // Per-voice modulation: ENV 3/4 and LFO 2-6 live in this voice
    // (retriggered by its own note-on), and the 16-slot matrix is
    // applied to a local copy for every per-voice destination.
    // Global destinations (chorus/delay/reverb/dist/master, dest
    // 16-22 in TherumPerf numbering) are applied by the processor.
    bool needMod = false;
    bool needSrc[24] {};
    for (const auto& slot : pIn.matrix)
        if (slot.source != 0 && slot.depth != 0.0f
            && slot.dest != 0 && !(slot.dest >= 16 && slot.dest <= 22))
        {
            needMod = true;
            if (slot.source < 24) needSrc[slot.source] = true;
        }
    TherumVoiceParams pLocal;
    if (needMod) pLocal = pIn;
    TherumVoiceParams& p = needMod ? pLocal : const_cast<TherumVoiceParams&>(pIn);
    {
        auto cfgEnv = [](EnvelopeGenerator& e, float key[5],
                         float a, float h, float d, float s, float r) {
            if (key[0] != a || key[1] != h || key[2] != d || key[3] != s || key[4] != r)
            {
                key[0]=a; key[1]=h; key[2]=d; key[3]=s; key[4]=r;
                e.setAHDSR(a, h, d, s, r);
            }
        };
        cfgEnv(env3, env3Key, p.env3A, p.env3H, p.env3D, p.env3S, p.env3R);
        cfgEnv(env4, env4Key, p.env4A, p.env4H, p.env4D, p.env4S, p.env4R);
    }
    const float env3Val = env3.process();
    const float env4Val = env4.process();
    float lfoVals[5];
    for (int i = 0; i < 5; ++i)
    {
        const auto& cfg = p.lfo2to6[(size_t)i];
        lfo2to6[i].setRate(cfg.rateHz);
        lfo2to6[i].setShape((LfoGenerator::Shape)std::clamp(cfg.shape, 0, 4));
        if (lfoAge[i] == 0.0)
            lfo2to6[i].resetPhase(cfg.phase); // PHASE knob at note-on
        if (!needSrc[6 + i])
        {
            lfo2to6[i].advance(cfg.rateHz);
            lfoAge[i] += 1.0;
            lfoVals[i] = 0.0f;
            continue;
        }
        float v = lfo2to6[i].processBipolar();
        lfoAge[i] += 1.0;
        const double tMs = lfoAge[i] / sr * 1000.0;
        float amount = 1.0f;
        if (tMs < cfg.delayMs) amount = 0.0f;
        else if (cfg.riseMs > 0.0f)
            amount = std::clamp((float)((tMs - cfg.delayMs) / cfg.riseMs), 0.0f, 1.0f);
        v *= amount;
        if (cfg.smoothMs > 0.1f)
        {
            const double tau = std::max(1.0, (double)cfg.smoothMs * 0.001 * sr / 5.0);
            const float c = (float)(1.0 - std::exp(-1.0 / tau));
            lfoSmoothState[i] += (v - lfoSmoothState[i]) * c;
            v = lfoSmoothState[i];
        }
        else lfoSmoothState[i] = v;
        lfoVals[i] = v;
    }
    lfo.setRate(p.lfoRateHz);
    lfo.setShape((LfoGenerator::Shape)std::clamp(p.lfoShape, 0, 4));
    const float lfoVal = lfo.processBipolar();
    const float env2 = modEnv.process();
    if (needMod)
    {
        auto srcVal = [&](int source) -> float {
            switch (source)
            {
                case 1: return lastAmpEnv;
                case 2: return env2;
                case 3: return env3Val;
                case 4: return env4Val;
                case 5: return lfoVal;
                case 6: case 7: case 8: case 9: case 10:
                    return lfoVals[source - 6];
                case 11: case 12: case 13: case 14:
                case 15: case 16: case 17: case 18:
                    return p.macroVals[(size_t)(source - 11)] * 2.0f - 1.0f;
                case 19: return velocity;
                case 20: return std::clamp((midiNote - 60) / 24.0f, -1.0f, 1.0f);
                case 21: return p.modWheelVal;
                case 22: return std::clamp(p.pitchBendSemis / 12.0f, -1.0f, 1.0f);
                case 23: return p.randomVal;
                default: return 0.0f;
            }
        };
        auto cl = [](float x, float lo, float hi) {
            return std::isnan(x) ? lo : std::clamp(x, lo, hi);
        };
        for (const auto& slot : pIn.matrix)
        {
            if (slot.source == 0 || slot.dest == 0 || slot.depth == 0.0f)
                continue;
            const float amt = srcVal(slot.source) * cl(slot.depth, -1.0f, 1.0f);
            if (amt == 0.0f) continue;
            switch (slot.dest)
            {
                case 1: p.cutoffHz = cl(p.cutoffHz * std::exp2(amt * 4.0f), 20.0f, 20000.0f); break;
                case 2: p.reso = cl(p.reso + amt * 0.7f, 0.0f, 1.0f); break;
                case 3: p.wtPosA = cl(p.wtPosA + amt * 0.5f, 0.0f, 1.0f); break;
                case 4: p.wtPosB = cl(p.wtPosB + amt * 0.5f, 0.0f, 1.0f); break;
                case 5: p.levelA = cl(p.levelA + amt * 0.8f, 0.0f, 1.0f); break;
                case 6: p.levelB = cl(p.levelB + amt * 0.8f, 0.0f, 1.0f); break;
                case 7: p.panA = cl(p.panA + amt, -1.0f, 1.0f); break;
                case 8: p.panB = cl(p.panB + amt, -1.0f, 1.0f); break;
                case 9: p.warpAmtA = cl(p.warpAmtA + amt * 0.8f, 0.0f, 1.0f); break;
                case 10: p.warpAmtB = cl(p.warpAmtB + amt * 0.8f, 0.0f, 1.0f); break;
                case 11: p.fmBA = cl(p.fmBA + amt * 0.8f, 0.0f, 1.0f); break;
                case 12: p.ringBA = cl(p.ringBA + amt * 0.8f, 0.0f, 1.0f); break;
                case 13: p.subLevel = cl(p.subLevel + amt * 0.8f, 0.0f, 1.0f); break;
                case 14: p.noiseLevel = cl(p.noiseLevel + amt * 0.8f, 0.0f, 1.0f); break;
                case 15: p.drive = cl(p.drive + amt * 0.8f, 0.0f, 1.0f); break;
                case 23: p.fineA = cl(p.fineA + amt * 1200.0f, -1200.0f, 1200.0f);
                         p.fineB = cl(p.fineB + amt * 1200.0f, -1200.0f, 1200.0f); break;
                case 24: p.uniDetuneA = cl(p.uniDetuneA + amt * 40.0f, 0.0f, 100.0f);
                         p.uniDetuneB = cl(p.uniDetuneB + amt * 40.0f, 0.0f, 100.0f); break;
                case 25: p.uniSpreadA = cl(p.uniSpreadA + amt * 0.8f, 0.0f, 1.0f);
                         p.uniSpreadB = cl(p.uniSpreadB + amt * 0.8f, 0.0f, 1.0f);
                         p.panA = cl(p.panA - amt * 0.35f, -1.0f, 1.0f);
                         p.panB = cl(p.panB + amt * 0.35f, -1.0f, 1.0f); break;
                case 26: p.glideMs = cl(p.glideMs + amt * 300.0f, 0.0f, 500.0f); break;
                case 27: p.keytrack = cl(p.keytrack + amt * 0.8f, 0.0f, 1.0f); break;
                case 28: p.drive = cl(p.drive + amt * 0.55f, 0.0f, 1.0f);
                         p.reso = cl(p.reso + amt * 0.30f, 0.0f, 1.0f);
                         p.cutoffHz = cl(p.cutoffHz * std::exp2(-amt * 0.35f), 20.0f, 20000.0f); break;
                case 29: p.cutoffHz = cl(p.cutoffHz * std::exp2(-amt * 1.6f), 20.0f, 20000.0f);
                         p.reso = cl(p.reso + amt * 0.35f, 0.0f, 1.0f);
                         p.drive = cl(p.drive + amt * 0.30f, 0.0f, 1.0f); break;
                default: break; // global dests: processor
            }
        }
    }

    // Glide: exponential approach to the target pitch. Curve 0 is
    // the historical glide exactly; +1 convex (fast departure,
    // slow settle), -1 concave (slow departure, fast arrival),
    // shaped per sample by the remaining fraction.
    if (p.glideMs > 0.5f && currentHz != targetHz)
    {
        float coeff = 1.0f - std::exp(-1.0f / (float)(p.glideMs * 0.001 * sr));
        if (p.glideCurve != 0.0f)
        {
            const float span = std::fabs(targetHz - glideStartHz);
            const float frac = span > 0.0f
                ? std::clamp(std::fabs(targetHz - currentHz) / span, 0.0f, 1.0f)
                : 0.0f;
            const float factor = std::clamp(
                1.0f + p.glideCurve * (frac - 0.5f) * 1.5f, 0.1f, 3.0f);
            coeff = std::clamp(coeff * factor, 0.0f, 1.0f);
        }
        currentHz += coeff * (targetHz - currentHz);
        if (std::fabs(currentHz - targetHz) < targetHz * 0.0001f)
            currentHz = targetHz;
    }
    else
    {
        currentHz = targetHz;
    }

    // Frequency updates at control rate (every 32 samples or on a
    // pitch jump): setFrequency re-selects mip levels, which is
    // wasted work per sample for a settled pitch.
    ++sampleCounter;
    const float freqKey = currentHz * (1.0f + p.pitchBendSemis)
                        + p.fineA + p.fineB + (float)(p.octaveA * 100 + p.octaveB)
                        + p.uniDetuneA + p.uniDetuneB;
    if (lastFreqKey < 0.0f || (sampleCounter & 31) == 0
        || std::fabs(freqKey - lastFreqKey) > 0.5f)
    {
        updateFrequencies(p, lfoVal * p.lfoToPitch);
        lastFreqKey = freqKey;
    }

    const float warpA = std::clamp(p.warpAmtA + p.macro2 * 0.5f, 0.0f, 1.0f);
    const float warpB = std::clamp(p.warpAmtB + p.macro2 * 0.5f, 0.0f, 1.0f);
    const float fmAmt = std::clamp(p.fmBA + p.macro2 * 0.5f, 0.0f, 1.0f);

    const float newPanKey = p.panA * 1000.0f + p.panB * 100.0f
        + p.uniSpreadA * 10.0f + p.uniSpreadB + (float)(p.unisonA * 10 + p.unisonB);
    if (newPanKey != panKey)
    {
        panKey = newPanKey;
        for (int i = 0; i < kMaxUnison; ++i)
        {
            const float tA = p.unisonA <= 1 ? 0.0f
                : ((float)i / (float)(p.unisonA - 1)) * 2.0f - 1.0f;
            const float tB = p.unisonB <= 1 ? 0.0f
                : ((float)i / (float)(p.unisonB - 1)) * 2.0f - 1.0f;
            panGains(p.panA + tA * p.uniSpreadA, panGainAL[i], panGainAR[i]);
            panGains(p.panB + tB * p.uniSpreadB, panGainBL[i], panGainBR[i]);
        }
    }

    float aL = 0.0f, aR = 0.0f, bL = 0.0f, bR = 0.0f;
    float bMono = 0.0f;

    // Osc B first: it is the FM/ring modulator for A. Engine 0 is
    // the wavetable stack; 1/2/3 are the single-instance granular /
    // spectral / sample engines (level/pan/octave/fine shared).
    auto renderEngine = [this, &p](int engine, bool isA, float wtPos,
                                   float panL, float panR,
                                   float& outL, float& outR) {
        const float freq = isA ? engineFreqA : engineFreqB;
        float s = 0.0f;
        if (engine == 1)
        {
            GranularOscillator& g = isA ? granA : granB;
            g.setFrequency(freq);
            g.setGrainSizeMs(p.grainSizeMs);
            g.setDensity(p.grainDensity);
            g.setSpray(p.grainSpray);
            g.setPosition(wtPos);
            s = g.process();
        }
        else if (engine == 2)
        {
            SpectralOscillator& sp = isA ? specA : specB;
            sp.setFrequency(freq);
            sp.setBrightness(p.spectralBrightness);
            sp.setTilt(p.spectralTilt);
            s = sp.process();
        }
        else // 3: sample
        {
            SampleOscillator& so = isA ? sampA : sampB;
            so.setFrequency(freq);
            s = so.process();
        }
        outL = s * panL;
        outR = s * panR;
        return s;
    };
    {
        const float pos = std::clamp(p.wtPosB + lfoVal * p.lfoToWtB, 0.0f, 1.0f);
        if (p.engineB == 0)
        {
            const float comp = 1.0f / std::sqrt((float)p.unisonB);
            for (int i = 0; i < p.unisonB; ++i)
            {
                auto& o = oscB[(size_t)i];
                o.setPosition(pos);
                o.setWarp((WavetableOscillator::WarpMode)std::clamp(p.warpModeB, 0, 5), warpB);
                const float s = o.process() * comp;
                bL += s * panGainBL[i];
                bR += s * panGainBR[i];
                bMono += s;
            }
            bMono /= (float)p.unisonB;
        }
        else
        {
            float gl, gr;
            panGains(p.panB, gl, gr);
            bMono = renderEngine(p.engineB, false, pos, gl, gr, bL, bR);
        }
    }
    {
        const float pos = std::clamp(p.wtPosA + lfoVal * p.lfoToWtA + env2 * p.env2ToWtA,
                                     0.0f, 1.0f);
        if (p.engineA == 0)
        {
            const float comp = 1.0f / std::sqrt((float)p.unisonA);
            // FM index: fmAmt 1 = ~2.5 cycles peak phase deviation.
            const float phaseMod = fmAmt * fmAmt * 2.5f * bMono;
            for (int i = 0; i < p.unisonA; ++i)
            {
                auto& o = oscA[(size_t)i];
                o.setPosition(pos);
                o.setWarp((WavetableOscillator::WarpMode)std::clamp(p.warpModeA, 0, 5), warpA);
                float s = o.process(phaseMod) * comp;
                if (p.ringBA > 0.0f)
                    s += p.ringBA * (s * bMono * 2.0f - s);
                aL += s * panGainAL[i];
                aR += s * panGainAR[i];
            }
        }
        else
        {
            float gl, gr;
            panGains(p.panA, gl, gr);
            float mono = renderEngine(p.engineA, true, pos, gl, gr, aL, aR);
            if (p.ringBA > 0.0f)
            {
                const float ringed = mono + p.ringBA * (mono * bMono * 2.0f - mono);
                const float scale = mono != 0.0f ? ringed / mono : 1.0f;
                aL *= scale;
                aR *= scale;
            }
        }
    }

    float mixL = aL * p.levelA + bL * p.levelB;
    float mixR = aR * p.levelA + bR * p.levelB;

    if (p.subLevel > 0.0f)
    {
        const float sub = std::sin((float)(subPhase * 6.283185307179586))
                        * p.subLevel;
        if (p.subPan == 0.0f) { mixL += sub; mixR += sub; }
        else
        {
            float gl, gr; panGains(p.subPan, gl, gr);
            mixL += sub * gl; mixR += sub * gr;
        }
    }
    const float subRatio = p.subOctave <= -2 ? 0.25f
                         : p.subOctave == -1 ? 0.5f : 1.0f;
    subPhase += (double)(currentHz * subRatio) / sr;
    subPhase -= std::floor(subPhase);

    if (p.noiseLevel > 0.0f)
    {
        float nL, nR;
        if (p.noiseType == 0 && p.noisePitch == 0.0f)
        {
            nL = noiseL.process(); nR = noiseR.process();
        }
        else
        {
            nL = noiseL.process(p.noiseType, p.noisePitch, sr);
            nR = noiseR.process(p.noiseType, p.noisePitch, sr);
        }
        if (p.noisePan == 0.0f)
        {
            mixL += nL * p.noiseLevel;
            mixR += nR * p.noiseLevel;
        }
        else
        {
            float gl, gr; panGains(p.noisePan, gl, gr);
            mixL += nL * p.noiseLevel * gl;
            mixR += nR * p.noiseLevel * gr;
        }
    }

    // Filter cutoff: base * macro1 (historical 0.5..1.0) * keytrack *
    // Env2/LFO/velocity in octaves.
    float oct = env2 * p.env2ToCutoff + lfoVal * p.lfoToCutoff
              + velocity * p.velToCutoff;
    if (p.keytrack > 0.0f && midiNote >= 0)
        oct += p.keytrack * (float)(midiNote - 60) / 12.0f;
    const float cutoff = std::clamp(
        p.cutoffHz * (0.5f + p.macro1 * 0.5f) * std::exp2(oct),
        20.0f, 20000.0f);
    filterL.setCutoff(cutoff);
    filterR.setCutoff(cutoff);
    filterL.setResonance(p.reso);
    filterR.setResonance(p.reso);
    filterL.setDrive(p.drive);
    filterR.setDrive(p.drive);

    lastAmpEnv = ampEnv.process();
    const float amp = lastAmpEnv * velocity * 0.2f;
    float wetL = filterL.process(mixL);
    float wetR = filterR.process(mixR);
    if (p.filterPan != 0.0f)
    {
        float gl, gr; panGains(p.filterPan, gl, gr);
        wetL *= gl; wetR *= gr;
    }
    if (p.filterMix >= 1.0f)
    {
        outL = wetL * amp;
        outR = wetR * amp;
    }
    else
    {
        const float dry = 1.0f - std::clamp(p.filterMix, 0.0f, 1.0f);
        outL = (mixL * dry + wetL * p.filterMix) * amp;
        outR = (mixR * dry + wetR * p.filterMix) * amp;
    }
}

float TherumVoice::render(float filterCutoff, float filterReso, float macroAmount,
                          float, float, float, float wtPosA, float wtPosB)
{
    TherumVoiceParams p;
    p.cutoffHz = filterCutoff;
    p.reso = filterReso;
    p.macro1 = macroAmount;
    p.wtPosA = wtPosA;
    p.wtPosB = wtPosB;
    // Historical balance: A 0.62 / B 0.38 of the summed raw signal.
    p.levelA = 0.62f;
    p.levelB = 0.38f;
    p.uniSpreadA = 0.0f;
    p.uniSpreadB = 0.0f;
    float l, r;
    renderStereo(p, l, r);
    return l;
}
