#pragma once
#include <algorithm>
#include <array>
#include <cmath>

// One parameter snapshot for the modern voice engine. The processor
// fills this from APVTS once per block; VoiceManager smooths the
// continuous fields per sample before handing it to each voice, so
// no field here may assume it only changes at block rate.
struct TherumVoiceParams
{
    // Oscillators
    float wtPosA = 0.25f, wtPosB = 0.50f;
    float levelA = 0.80f, levelB = 0.60f;
    float fineA = 0.0f, fineB = 0.0f;          // cents, -100..100
    int   octaveA = 0, octaveB = 0;            // -2..2
    float panA = 0.0f, panB = 0.0f;            // -1..1
    int   unisonA = 1, unisonB = 1;            // 1..7 copies
    float uniDetuneA = 12.0f, uniDetuneB = 12.0f; // cents at the edge copy
    float uniSpreadA = 0.7f, uniSpreadB = 0.7f;   // stereo spread 0..1
    int   warpModeA = 0, warpModeB = 0;        // WavetableOscillator::WarpMode
    float warpAmtA = 0.0f, warpAmtB = 0.0f;    // 0..1
    float fmBA = 0.0f;                         // B -> A phase mod, 0..1
    float ringBA = 0.0f;                       // A*B blend, 0..1
    float subLevel = 0.0f;                     // sine one octave down
    float noiseLevel = 0.0f;                   // stereo white noise

    // Oscillator engines. 0 = wavetable (the approved default; every
    // existing patch renders bit-identically), 1 = granular,
    // 2 = spectral (additive), 3 = sample. The non-wavetable
    // engines are single-instance per oscillator (no unison stack);
    // wtPos scans the granular source, level/pan/octave/fine apply
    // to every engine, warp/FM/ring are wavetable-path features
    // (ring still multiplies whatever B produces).
    int   engineA = 0, engineB = 0;            // 0..3, see above
    float grainSizeMs = 60.0f;                 // granular grain length
    float grainDensity = 0.5f;                 // granular overlap 0..1
    float grainSpray = 0.25f;                  // granular start jitter
    float spectralBrightness = 0.5f;           // additive rolloff 0..1
    float spectralTilt = 0.0f;                 // additive tilt -1..1

    // Filter
    float cutoffHz = 18000.0f;
    float reso = 0.15f;                        // 0..1 (ladder + SVF Q)
    float drive = 0.0f;                        // pre-filter saturation 0..1
    float keytrack = 0.0f;                     // cutoff follows note 0..1
    float env2ToCutoff = 0.0f;                 // octaves, -4..4
    float lfoToCutoff = 0.0f;                  // octaves depth, -4..4
    float velToCutoff = 0.0f;                  // octaves at full velocity

    // Modulation
    float lfoRateHz = 2.0f;
    int   lfoShape = 0;                        // LfoGenerator::Shape
    float lfoToWtA = 0.0f, lfoToWtB = 0.0f;    // frame-position depth
    float lfoToPitch = 0.0f;                   // cents depth (vibrato)
    float env2ToWtA = 0.0f;
    float macro1 = 0.0f;                       // -> cutoff (historical)
    float macro2 = 0.0f;                       // -> FM + warp amount

    // Performance
    float pitchBendSemis = 0.0f;
    float glideMs = 0.0f;
    bool  monoMode = false;

    // Global FX (applied once in VoiceManager, never per voice)
    float distMix = 0.0f, distDrive = 0.5f;
    float chorusMix = 0.0f, chorusRate = 0.6f;
    float delayMix = 0.0f, delayTimeMs = 375.0f, delayFeedback = 0.35f;
    float reverbMix = 0.0f, reverbSize = 0.7f;

    float masterGainDb = 0.0f;

    // Integration extension (2026-12-25): fields declared in
    // Preset/TherumDspInterface.h, now consumed by the voice.
    // Defaults reproduce the previous behaviour exactly.
    int   subOctave = -1;                      // -2..0 rel. note
    float subPan = 0.0f;                       // -1..1
    int   noiseType = 0;                       // 0 white 1 pink 2 brown
    float noisePitch = 0.0f;                   // -1..1 dark..bright
    float noisePhase = 0.0f;                   // 0..1 start offset
    float noiseRand = 0.0f;                    // 0..1 random start amt
    float noisePan = 0.0f;                     // -1..1
    float oscPhaseA = 0.0f, oscRandA = 0.0f;   // note-on phase / rand
    float oscPhaseB = 0.0f, oscRandB = 0.0f;
    float filterPan = 0.0f;                    // filtered-signal pan
    float filterMix = 1.0f;                    // 1 = fully filtered
    float env1HoldMs = 0.0f;
    float glideCurve = 0.0f;                   // -1 concave..1 convex

    // Per-voice modulation (ENV 3/4 + LFO 2-6 live in each voice;
    // matrix slots use the TherumPerf source/dest numbering).
    struct ModSlot { int source = 0; int dest = 0; float depth = 0.0f; };
    std::array<ModSlot, 16> matrix {};
    // ENV 3 / ENV 4 AHDSR (ms, ms, ms, 0..1, ms)
    float env3A = 5.0f, env3H = 0.0f, env3D = 250.0f, env3S = 0.0f, env3R = 200.0f;
    float env4A = 5.0f, env4H = 0.0f, env4D = 250.0f, env4S = 0.0f, env4R = 200.0f;
    struct LfoCfg { float rateHz = 2.0f; int shape = 0;
                    float phase = 0.0f, delayMs = 0.0f, riseMs = 0.0f, smoothMs = 0.0f; };
    std::array<LfoCfg, 5> lfo2to6 {};          // LFO 2..6
    std::array<float, 8> macroVals {};         // raw 0..1, centred in voice
    float modWheelVal = 0.0f;
    float randomVal = 0.0f;                    // per-note held -1..1

    void clampAll()
    {
        // std::clamp propagates NaN, and one NaN parameter would poison
        // every smoother/FX buffer downstream for the life of the
        // instance (garbage host state / automation). Non-finite values
        // fall back to the field's safe default; infinities clamp to
        // the range end like any other out-of-range value.
        auto cf = [](float& x, float lo, float hi, float fallback) {
            x = std::isnan(x) ? fallback
                              : std::clamp(x, lo, hi);
        };
        auto c01 = [&cf](float& x) { cf(x, 0.0f, 1.0f, 0.0f); };
        c01(wtPosA); c01(wtPosB); c01(levelA); c01(levelB);
        c01(uniSpreadA); c01(uniSpreadB); c01(warpAmtA); c01(warpAmtB);
        c01(fmBA); c01(ringBA); c01(subLevel); c01(noiseLevel);
        c01(reso); c01(drive); c01(keytrack); c01(macro1); c01(macro2);
        c01(distMix); c01(distDrive); c01(chorusMix);
        c01(delayMix); c01(reverbMix); c01(reverbSize);
        cf(fineA, -1200.0f, 1200.0f, 0.0f);
        cf(fineB, -1200.0f, 1200.0f, 0.0f);
        octaveA = std::clamp(octaveA, -3, 3);
        octaveB = std::clamp(octaveB, -3, 3);
        cf(panA, -1.0f, 1.0f, 0.0f);
        cf(panB, -1.0f, 1.0f, 0.0f);
        unisonA = std::clamp(unisonA, 1, 7);
        unisonB = std::clamp(unisonB, 1, 7);
        cf(uniDetuneA, 0.0f, 100.0f, 12.0f);
        cf(uniDetuneB, 0.0f, 100.0f, 12.0f);
        cf(cutoffHz, 20.0f, 20000.0f, 18000.0f);
        cf(env2ToCutoff, -6.0f, 6.0f, 0.0f);
        cf(lfoToCutoff, -6.0f, 6.0f, 0.0f);
        cf(velToCutoff, -6.0f, 6.0f, 0.0f);
        cf(lfoRateHz, 0.0f, 40.0f, 2.0f);
        cf(lfoToWtA, -1.0f, 1.0f, 0.0f);
        cf(lfoToWtB, -1.0f, 1.0f, 0.0f);
        cf(lfoToPitch, -1200.0f, 1200.0f, 0.0f);
        cf(env2ToWtA, -1.0f, 1.0f, 0.0f);
        cf(pitchBendSemis, -48.0f, 48.0f, 0.0f);
        cf(glideMs, 0.0f, 2000.0f, 0.0f);
        cf(chorusRate, 0.01f, 10.0f, 0.6f);
        cf(delayTimeMs, 1.0f, 2000.0f, 375.0f);
        cf(delayFeedback, 0.0f, 0.95f, 0.35f);
        cf(masterGainDb, -60.0f, 24.0f, 0.0f);
        warpModeA = std::clamp(warpModeA, 0, 5);
        warpModeB = std::clamp(warpModeB, 0, 5);
        lfoShape = std::clamp(lfoShape, 0, 4);
        engineA = std::clamp(engineA, 0, 3);
        engineB = std::clamp(engineB, 0, 3);
        cf(grainSizeMs, 5.0f, 500.0f, 60.0f);
        c01(grainDensity); c01(grainSpray); c01(spectralBrightness);
        cf(spectralTilt, -1.0f, 1.0f, 0.0f);
        subOctave = std::clamp(subOctave, -2, 0);
        cf(subPan, -1.0f, 1.0f, 0.0f);
        noiseType = std::clamp(noiseType, 0, 2);
        cf(noisePitch, -1.0f, 1.0f, 0.0f);
        c01(noisePhase); c01(noiseRand);
        cf(noisePan, -1.0f, 1.0f, 0.0f);
        c01(oscPhaseA); c01(oscRandA); c01(oscPhaseB); c01(oscRandB);
        cf(filterPan, -1.0f, 1.0f, 0.0f);
        c01(filterMix);
        cf(env1HoldMs, 0.0f, 5000.0f, 0.0f);
        cf(glideCurve, -1.0f, 1.0f, 0.0f);
        for (auto& s : matrix) { s.source = std::clamp(s.source, 0, 23);
                                 s.dest = std::clamp(s.dest, 0, 29);
                                 cf(s.depth, -1.0f, 1.0f, 0.0f); }
        auto envMs = [&cf](float& x) { cf(x, 0.1f, 10000.0f, 5.0f); };
        envMs(env3A); cf(env3H, 0.0f, 5000.0f, 0.0f); envMs(env3D); c01(env3S); envMs(env3R);
        envMs(env4A); cf(env4H, 0.0f, 5000.0f, 0.0f); envMs(env4D); c01(env4S); envMs(env4R);
        for (auto& l : lfo2to6) { cf(l.rateHz, 0.0f, 40.0f, 2.0f);
            l.shape = std::clamp(l.shape, 0, 4); c01(l.phase);
            cf(l.delayMs, 0.0f, 10000.0f, 0.0f); cf(l.riseMs, 0.0f, 10000.0f, 0.0f);
            cf(l.smoothMs, 0.0f, 10000.0f, 0.0f); }
        for (auto& m : macroVals) c01(m);
        c01(modWheelVal);
        cf(randomVal, -1.0f, 1.0f, 0.0f);
    }
};
