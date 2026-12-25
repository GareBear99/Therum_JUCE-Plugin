#pragma once
// Therum performance / modulation engine (slice B, 2026-12-25).
//
// Framework-free, header-only, deterministic. This is the layer the
// processor runs between APVTS/MIDI and the voice engine:
//
//   * ENV 1-4 shadows (AHDSR; ENV 3/4 live here, ENV 1/2 shadows are
//     matrix sources and take over their fixed routings only when a
//     hold stage is dialled in, so the legacy per-voice paths stay
//     bit-identical at defaults)
//   * LFO 1-6 (shape / rate / tempo sync / phase / delay / rise /
//     smooth; LFO 2-6 live here, LFO 1 shadow likewise)
//   * macros 1-8 as centred matrix sources (macro 1/2 keep their
//     legacy voice routings in addition)
//   * a 16-slot modulation matrix applied to a *copy* of the voice
//     parameters each sample -- modulation never writes APVTS, so
//     automation, recall and manual control cannot fight it
//   * arpeggiator + clip step pattern, transpose, key/scale
//     quantize, swing, host-tempo sync with manual BPM fallback
//   * Living Reactor genome breeding (deterministic crossover +
//     mutation) and the reactor offset layer, which is skipped
//     entirely when the reactor is off (off = main synth untouched)
//   * ARC Guard measurement accumulation (peak / RMS / click delta /
//     mono correlation / HF energy ratio / block CPU)
//   * a lock-free triple buffer for audio -> editor visual state
//
// Per-voice ENV 3/4 / LFO 2-6 would need voice-internal sources;
// these are global (note-triggered) sources, like Serum's global
// LFO mode. The DSP hook for per-voice sources and for the fields
// the voice parameter snapshot cannot express yet (osc phase/rand,
// sub octave/pan, noise type/pitch/phase/rand/pan, filter mix,
// per-oscillator wavetable banks) is declared in
// TherumDspInterface.h.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "../DSP/Voicing/VoiceParams.h"

namespace TherumPerf
{
    inline float clampf(float x, float lo, float hi, float fallback = 0.0f)
    {
        return std::isnan(x) ? fallback : std::clamp(x, lo, hi);
    }

    // -----------------------------------------------------------------
    // Tempo sync divisions. Index 0 = free-running (Hz knob rules).
    // -----------------------------------------------------------------
    inline constexpr const char* kSyncLabels[] = {
        "Free", "4/1", "2/1", "1/1", "1/2", "1/2.", "1/4", "1/4.",
        "1/8", "1/8.", "1/16", "1/16.", "1/32", "1/4T", "1/8T", "1/16T"
    };
    inline constexpr int kNumSyncDivisions = 16;
    // Beats per cycle/step for each division (index 0 unused).
    inline constexpr double kSyncBeats[] = {
        0.0, 16.0, 8.0, 4.0, 2.0, 3.0, 1.0, 1.5,
        0.5, 0.75, 0.25, 0.375, 0.125, 2.0 / 3.0, 1.0 / 3.0, 1.0 / 6.0
    };
    inline double syncRateHz(int division, double bpm)
    {
        if (division <= 0 || division >= kNumSyncDivisions || bpm <= 0.0)
            return 0.0;
        return (bpm / 60.0) / kSyncBeats[division];
    }

    // -----------------------------------------------------------------
    // Key / scale quantize.
    // -----------------------------------------------------------------
    inline constexpr const char* kKeyLabels[] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    inline constexpr const char* kScaleLabels[] = {
        "Off", "Major", "Minor", "Dorian", "Phrygian", "Lydian",
        "Mixolydian", "Harmonic Minor", "Pent Major", "Pent Minor",
        "Chromatic"
    };
    inline constexpr int kNumScales = 11;
    // Semitone sets per scale (bitmask over 12 pitch classes).
    inline constexpr int kScaleMasks[kNumScales] = {
        0xFFF, // Off (everything passes)
        0xAB5, // Major        0 2 4 5 7 9 11
        0x5AD, // Minor        0 2 3 5 7 8 10
        0x6AD, // Dorian       0 2 3 5 7 9 10
        0x5AB, // Phrygian     0 1 3 5 7 8 10
        0xAD5, // Lydian       0 2 4 6 7 9 11
        0x6B5, // Mixolydian   0 2 4 5 7 9 10
        0x9AD, // Harmonic Min 0 2 3 5 7 8 11
        0x295, // Pent Major   0 2 4 7 9
        0x4A9, // Pent Minor   0 3 5 7 10
        0xFFF  // Chromatic
    };
    // Snap a note to the nearest in-scale pitch (ties snap down).
    inline int quantizeToScale(int note, int key, int scale)
    {
        note = std::clamp(note, 0, 127);
        if (scale <= 0 || scale >= kNumScales)
            return note;
        const int mask = kScaleMasks[scale];
        auto inScale = [&](int n) {
            int pc = ((n - key) % 12 + 12) % 12;
            return (mask >> pc) & 1;
        };
        if (inScale(note))
            return note;
        for (int d = 1; d <= 6; ++d)
        {
            if (note - d >= 0 && inScale(note - d)) return note - d;
            if (note + d <= 127 && inScale(note + d)) return note + d;
        }
        return note;
    }

    // -----------------------------------------------------------------
    // AHDSR envelope (attack / hold / decay / sustain / release).
    // Exponential segments, sample-accurate, retrigger from current
    // value so fast playing never clicks.
    // -----------------------------------------------------------------
    struct Envelope
    {
        double sr = 44100.0;
        float attackMs = 5.0f, holdMs = 0.0f, decayMs = 250.0f;
        float sustain = 0.0f, releaseMs = 200.0f;
        int stage = 0; // 0 idle 1 attack 2 hold 3 decay 4 sustain 5 release
        float value = 0.0f;
        double holdSamplesLeft = 0.0;
        // Segment coefficients, recomputed in setAHDSR (per block),
        // never per sample.
        float coefAttack = 0.0f, coefDecay = 0.0f, coefRelease = 0.0f, coefGlide = 0.0f;

        void prepare(double sampleRate) { sr = sampleRate > 0.0 ? sampleRate : 44100.0; setAHDSR(attackMs, holdMs, decayMs, sustain, releaseMs); }
        void setAHDSR(float a, float h, float d, float s, float r)
        {
            attackMs = clampf(a, 0.1f, 10000.0f, 5.0f);
            holdMs = clampf(h, 0.0f, 5000.0f, 0.0f);
            decayMs = clampf(d, 0.1f, 10000.0f, 250.0f);
            sustain = clampf(s, 0.0f, 1.0f, 0.0f);
            releaseMs = clampf(r, 0.1f, 10000.0f, 200.0f);
            auto coef = [this](float ms) {
                double tau = std::max(1.0, (double) ms * 0.001 * sr / 5.0);
                return (float) (1.0 - std::exp(-1.0 / tau));
            };
            coefAttack = coef(attackMs);
            coefDecay = coef(decayMs);
            coefRelease = coef(releaseMs);
            coefGlide = coef(10.0f);
        }
        void noteOn()
        {
            stage = 1;
            holdSamplesLeft = holdMs * 0.001 * sr;
        }
        void noteOff()
        {
            if (stage != 0)
                stage = 5;
        }
        bool isActive() const { return stage != 0; }
        float process()
        {
            switch (stage)
            {
                case 1:
                    value += (1.02f - value) * coefAttack;
                    if (value >= 0.999f) { value = 1.0f; stage = holdMs > 0.0f ? 2 : 3; }
                    break;
                case 2:
                    value = 1.0f;
                    if (--holdSamplesLeft <= 0.0) stage = 3;
                    break;
                case 3:
                    value += (sustain - value) * coefDecay;
                    if (std::abs(value - sustain) < 0.0005f) { value = sustain; stage = 4; }
                    break;
                case 4:
                    value += (sustain - value) * coefGlide; // glide on knob moves
                    break;
                case 5:
                    value += (0.0f - value) * coefRelease;
                    if (value < 0.0005f) { value = 0.0f; stage = 0; }
                    break;
                default:
                    value = 0.0f;
                    break;
            }
            return value;
        }
    };

    // -----------------------------------------------------------------
    // LFO with phase / delay / rise / smooth. Bipolar -1..1.
    // -----------------------------------------------------------------
    struct Lfo
    {
        double sr = 44100.0;
        int shape = 0; // 0 sine 1 tri 2 saw 3 square 4 S&H
        float rateHz = 2.0f;
        float phase0 = 0.0f;    // start phase 0..1 (PHASE knob)
        float delayMs = 0.0f;   // silence after note-on
        float riseMs = 0.0f;    // fade-in after the delay
        float smoothMs = 0.0f;  // output one-pole
        double phase = 0.0;
        double sinceNoteOn = 1.0e18; // samples; free-run until first note
        float smoothed = 0.0f;
        float held = 0.0f;
        uint32_t rng = 22222u;
        bool retrigger = true;

        void prepare(double sampleRate) { sr = sampleRate > 0.0 ? sampleRate : 44100.0; }
        void setSeed(uint32_t s) { rng = s ? s : 22222u; }
        void noteOn()
        {
            sinceNoteOn = 0.0;
            if (retrigger)
            {
                phase = phase0 - std::floor(phase0);
                held = nextRandom();
            }
        }
        float process()
        {
            float raw = 0.0f;
            const double p = phase;
            switch (shape)
            {
                case 1: raw = p < 0.5 ? (float) (4.0 * p - 1.0) : (float) (3.0 - 4.0 * p); break;
                case 2: raw = (float) (2.0 * p - 1.0); break;
                case 3: raw = p < 0.5 ? 1.0f : -1.0f; break;
                case 4: raw = held; break;
                default: raw = std::sin((float) (p * 6.283185307179586)); break;
            }
            phase += (double) rateHz / sr;
            if (phase >= 1.0) { phase -= std::floor(phase); held = nextRandom(); }
            sinceNoteOn += 1.0;

            // Delay then rise: the modulation amount fades in, the
            // oscillator itself keeps running (Serum behaviour).
            double tMs = sinceNoteOn / sr * 1000.0;
            float amount = 1.0f;
            if (tMs < delayMs)
                amount = 0.0f;
            else if (riseMs > 0.0f)
                amount = clampf((float) ((tMs - delayMs) / riseMs), 0.0f, 1.0f);
            raw *= amount;

            if (smoothMs > 0.1f)
            {
                double tau = std::max(1.0, (double) smoothMs * 0.001 * sr / 5.0);
                float c = (float) (1.0 - std::exp(-1.0 / tau));
                smoothed += (raw - smoothed) * c;
                return smoothed;
            }
            smoothed = raw;
            return raw;
        }
        float nextRandom()
        {
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            return (float) ((rng >> 8) & 0xFFFF) / 32768.0f - 1.0f;
        }
    };

    // -----------------------------------------------------------------
    // Modulation matrix.
    // -----------------------------------------------------------------
    enum ModSource
    {
        SrcNone = 0, SrcEnv1, SrcEnv2, SrcEnv3, SrcEnv4,
        SrcLfo1, SrcLfo2, SrcLfo3, SrcLfo4, SrcLfo5, SrcLfo6,
        SrcMacro1, SrcMacro2, SrcMacro3, SrcMacro4,
        SrcMacro5, SrcMacro6, SrcMacro7, SrcMacro8,
        SrcVelocity, SrcNote, SrcModWheel, SrcPitchBend, SrcRandom,
        kNumSources
    };
    inline constexpr const char* kSourceLabels[] = {
        "None", "ENV 1", "ENV 2", "ENV 3", "ENV 4",
        "LFO 1", "LFO 2", "LFO 3", "LFO 4", "LFO 5", "LFO 6",
        "MACRO 1 ORBIT", "MACRO 2 WARP", "MACRO 3 GRAVITY", "MACRO 4 GENOME",
        "MACRO 5 DRIVE", "MACRO 6 WIDTH", "MACRO 7 SHIMMER", "MACRO 8 MUTATE",
        "Velocity", "Note", "Mod Wheel", "Pitch Bend", "Random"
    };

    enum ModDest
    {
        DstNone = 0, DstCutoff, DstReso, DstWtA, DstWtB,
        DstLevelA, DstLevelB, DstPanA, DstPanB, DstWarpA, DstWarpB,
        DstFm, DstRing, DstSub, DstNoise, DstDrive, DstChorusMix,
        DstChorusRate, DstDelayMix, DstDelayFeedback, DstReverbMix,
        DstReverbSize, DstDistMix, DstMaster, DstPitch, DstUniDetune,
        DstWidth, DstGlide, DstKeytrack, DstFilterFat, DstFormantGravity,
        kNumDests
    };
    inline constexpr const char* kDestLabels[] = {
        "None", "Filter Cutoff", "Filter Reso", "WT Pos A", "WT Pos B",
        "OSC A Level", "OSC B Level", "OSC A Pan", "OSC B Pan",
        "Warp A", "Warp B", "FM B>A", "RM A>B", "Sub Level", "Noise Level",
        "Filter Drive", "Chorus Mix", "Chorus Rate", "Delay Mix",
        "Delay Feedback", "Reverb Mix", "Reverb Size", "Dist Mix",
        "Master Gain", "Pitch", "Unison Detune", "Width", "Glide",
        "Keytrack", "Filter Fat", "Formant Gravity"
    };

    struct SourceValues
    {
        float env[4] {};
        float lfo[6] {};
        float macro[8] {};   // raw knob 0..1; centred when read
        float velocity = 0.0f;
        float note = 0.0f;   // -1..1 around middle C
        float modWheel = 0.0f;
        float pitchBend = 0.0f;
        float random = 0.0f; // per-note held -1..1

        float get(int source) const
        {
            switch (source)
            {
                case SrcEnv1: return env[0];
                case SrcEnv2: return env[1];
                case SrcEnv3: return env[2];
                case SrcEnv4: return env[3];
                case SrcLfo1: return lfo[0];
                case SrcLfo2: return lfo[1];
                case SrcLfo3: return lfo[2];
                case SrcLfo4: return lfo[3];
                case SrcLfo5: return lfo[4];
                case SrcLfo6: return lfo[5];
                case SrcMacro1: case SrcMacro2: case SrcMacro3: case SrcMacro4:
                case SrcMacro5: case SrcMacro6: case SrcMacro7: case SrcMacro8:
                    // Macros are centred: mid-travel (the approved
                    // picture) is neutral, full travel is +/- depth.
                    return macro[source - SrcMacro1] * 2.0f - 1.0f;
                case SrcVelocity: return velocity;
                case SrcNote: return note;
                case SrcModWheel: return modWheel;
                case SrcPitchBend: return pitchBend;
                case SrcRandom: return random;
                default: return 0.0f;
            }
        }
    };

    struct MatrixSlot
    {
        int source = SrcNone;
        int dest = DstNone;
        float depth = 0.0f; // -1..1
    };
    inline constexpr int kMatrixSlots = 16;

    // Default assignments: the approved MATRIX rows first
    // (MACRO 3 GRAVITY -> FORMANT GRAVITY, LFO 2 -> CHORUS RATE,
    // ENV 3 -> REVERB MIX, VELO -> OSC A LEVEL, NOTE -> FILTER RES),
    // then the remaining macros / ENV 4 / LFOs to musical targets.
    inline std::array<MatrixSlot, kMatrixSlots> defaultMatrix()
    {
        return { {
            { SrcMacro3, DstFormantGravity, 0.60f },
            { SrcLfo2,   DstChorusRate,     0.35f },
            { SrcEnv3,   DstReverbMix,      0.45f },
            { SrcVelocity, DstLevelA,       0.35f },
            { SrcNote,   DstReso,           0.30f },
            { SrcMacro4, DstWtA,            0.50f },
            { SrcMacro5, DstDrive,          0.60f },
            { SrcMacro6, DstWidth,          0.70f },
            { SrcMacro7, DstChorusMix,      0.55f },
            { SrcMacro8, DstWarpA,          0.60f },
            { SrcEnv4,   DstWtB,            0.50f },
            { SrcLfo3,   DstPanA,           0.40f },
            { SrcLfo4,   DstWtB,            0.35f },
            { SrcEnv3,   DstCutoff,         0.30f },
            { SrcModWheel, DstCutoff,       0.40f },
            { SrcRandom, DstWtA,            0.25f },
        } };
    }

    // Apply one destination contribution. `amount` is source*depth,
    // already in -1..1; each destination scales it to its own range.
    inline void applyDest(TherumVoiceParams& vp, int dest, float amount)
    {
        if (amount == 0.0f)
            return;
        switch (dest)
        {
            case DstCutoff:
                vp.cutoffHz = clampf(vp.cutoffHz * std::pow(2.0f, amount * 4.0f),
                                     20.0f, 20000.0f, vp.cutoffHz);
                break;
            case DstReso:    vp.reso = clampf(vp.reso + amount * 0.7f, 0.0f, 1.0f); break;
            case DstWtA:     vp.wtPosA = clampf(vp.wtPosA + amount * 0.5f, 0.0f, 1.0f); break;
            case DstWtB:     vp.wtPosB = clampf(vp.wtPosB + amount * 0.5f, 0.0f, 1.0f); break;
            case DstLevelA:  vp.levelA = clampf(vp.levelA + amount * 0.8f, 0.0f, 1.0f); break;
            case DstLevelB:  vp.levelB = clampf(vp.levelB + amount * 0.8f, 0.0f, 1.0f); break;
            case DstPanA:    vp.panA = clampf(vp.panA + amount, -1.0f, 1.0f); break;
            case DstPanB:    vp.panB = clampf(vp.panB + amount, -1.0f, 1.0f); break;
            case DstWarpA:   vp.warpAmtA = clampf(vp.warpAmtA + amount * 0.8f, 0.0f, 1.0f); break;
            case DstWarpB:   vp.warpAmtB = clampf(vp.warpAmtB + amount * 0.8f, 0.0f, 1.0f); break;
            case DstFm:      vp.fmBA = clampf(vp.fmBA + amount * 0.8f, 0.0f, 1.0f); break;
            case DstRing:    vp.ringBA = clampf(vp.ringBA + amount * 0.8f, 0.0f, 1.0f); break;
            case DstSub:     vp.subLevel = clampf(vp.subLevel + amount * 0.8f, 0.0f, 1.0f); break;
            case DstNoise:   vp.noiseLevel = clampf(vp.noiseLevel + amount * 0.8f, 0.0f, 1.0f); break;
            case DstDrive:   vp.drive = clampf(vp.drive + amount * 0.8f, 0.0f, 1.0f); break;
            case DstChorusMix: vp.chorusMix = clampf(vp.chorusMix + amount * 0.8f, 0.0f, 1.0f); break;
            case DstChorusRate:
                vp.chorusRate = clampf(vp.chorusRate * std::pow(2.0f, amount * 3.0f),
                                       0.01f, 10.0f, vp.chorusRate);
                break;
            case DstDelayMix: vp.delayMix = clampf(vp.delayMix + amount * 0.8f, 0.0f, 1.0f); break;
            case DstDelayFeedback:
                vp.delayFeedback = clampf(vp.delayFeedback + amount * 0.6f, 0.0f, 0.95f);
                break;
            case DstReverbMix: vp.reverbMix = clampf(vp.reverbMix + amount * 0.8f, 0.0f, 1.0f); break;
            case DstReverbSize: vp.reverbSize = clampf(vp.reverbSize + amount * 0.8f, 0.0f, 1.0f); break;
            case DstDistMix: vp.distMix = clampf(vp.distMix + amount * 0.8f, 0.0f, 1.0f); break;
            case DstMaster:  vp.masterGainDb = clampf(vp.masterGainDb + amount * 12.0f, -48.0f, 12.0f); break;
            case DstPitch:
                vp.fineA = clampf(vp.fineA + amount * 1200.0f, -1200.0f, 1200.0f);
                vp.fineB = clampf(vp.fineB + amount * 1200.0f, -1200.0f, 1200.0f);
                break;
            case DstUniDetune:
                vp.uniDetuneA = clampf(vp.uniDetuneA + amount * 40.0f, 0.0f, 100.0f);
                vp.uniDetuneB = clampf(vp.uniDetuneB + amount * 40.0f, 0.0f, 100.0f);
                break;
            case DstWidth:
                vp.uniSpreadA = clampf(vp.uniSpreadA + amount * 0.8f, 0.0f, 1.0f);
                vp.uniSpreadB = clampf(vp.uniSpreadB + amount * 0.8f, 0.0f, 1.0f);
                vp.panA = clampf(vp.panA - amount * 0.35f, -1.0f, 1.0f);
                vp.panB = clampf(vp.panB + amount * 0.35f, -1.0f, 1.0f);
                break;
            case DstGlide:   vp.glideMs = clampf(vp.glideMs + amount * 300.0f, 0.0f, 500.0f); break;
            case DstKeytrack: vp.keytrack = clampf(vp.keytrack + amount * 0.8f, 0.0f, 1.0f); break;
            case DstFilterFat:
                vp.drive = clampf(vp.drive + amount * 0.55f, 0.0f, 1.0f);
                vp.reso = clampf(vp.reso + amount * 0.30f, 0.0f, 1.0f);
                vp.cutoffHz = clampf(vp.cutoffHz * std::pow(2.0f, -amount * 0.35f),
                                     20.0f, 20000.0f, vp.cutoffHz);
                break;
            case DstFormantGravity:
                // Gravity pulls the formant/filter body down and
                // thickens it: cutoff down, resonance + drive up.
                vp.cutoffHz = clampf(vp.cutoffHz * std::pow(2.0f, -amount * 1.6f),
                                     20.0f, 20000.0f, vp.cutoffHz);
                vp.reso = clampf(vp.reso + amount * 0.35f, 0.0f, 1.0f);
                vp.drive = clampf(vp.drive + amount * 0.30f, 0.0f, 1.0f);
                break;
            default: break;
        }
    }

    inline void applyMatrix(TherumVoiceParams& vp, const SourceValues& src,
                            const MatrixSlot* slots, int count)
    {
        for (int i = 0; i < count; ++i)
        {
            const auto& s = slots[i];
            if (s.source == SrcNone || s.dest == DstNone || s.depth == 0.0f)
                continue;
            applyDest(vp, s.dest, src.get(s.source) * clampf(s.depth, -1.0f, 1.0f));
        }
    }

    // -----------------------------------------------------------------
    // Arpeggiator + clip pattern.
    //
    // The processor feeds held notes (already transposed/quantized)
    // and calls tick() once per sample; tick returns note events to
    // forward to the voice manager. Swing delays odd steps.
    // -----------------------------------------------------------------
    struct ArpEvent
    {
        bool noteOn = false;
        bool noteOff = false;
        int note = -1;
        float velocity = 0.0f;
    };

    struct Arpeggiator
    {
        enum Mode { Up = 0, Down, UpDown, Random, AsPlayed, Chord, kNumModes };
        static constexpr const char* kModeLabels[kNumModes] = {
            "Up", "Down", "Up/Down", "Random", "As Played", "Chord"
        };

        bool enabled = false;
        bool clipEnabled = false;
        int mode = Up;
        int division = 8;       // kSyncBeats index (1/8 default)
        float gate = 0.8f;      // fraction of the step
        int octaves = 1;        // 1..4
        float swing = 0.0f;     // 0..0.75 of a step, odd steps late
        bool clipSteps[8] = { true, true, true, true, true, true, true, true };
        int clipSemis[8] = { 0, 0, 12, 0, 0, 0, 12, 0 };

        double sr = 44100.0;
        double bpm = 120.0;
        std::array<int, 32> held {};
        std::array<float, 32> heldVel {};
        int heldCount = 0;
        double samplesToNextStep = 0.0;
        double samplesToGateOff = -1.0;
        int stepIndex = 0;
        int soundingNote = -1;
        bool soundingChord = false;
        std::array<int, 32> chordNotes {};
        int chordCount = 0;
        uint32_t rng = 987654321u;

        void prepare(double sampleRate) { sr = sampleRate > 0.0 ? sampleRate : 44100.0; }
        bool active() const { return (enabled || clipEnabled) && heldCount > 0; }

        void noteOn(int note, float velocity)
        {
            for (int i = 0; i < heldCount; ++i)
                if (held[(size_t) i] == note) { heldVel[(size_t) i] = velocity; return; }
            if (heldCount < (int) held.size())
            {
                held[(size_t) heldCount] = note;
                heldVel[(size_t) heldCount] = velocity;
                ++heldCount;
            }
            if (heldCount == 1)
            {
                stepIndex = 0;
                samplesToNextStep = 0.0; // first step sounds immediately
            }
        }
        void noteOff(int note)
        {
            for (int i = 0; i < heldCount; ++i)
                if (held[(size_t) i] == note)
                {
                    for (int j = i + 1; j < heldCount; ++j)
                    {
                        held[(size_t) j - 1] = held[(size_t) j];
                        heldVel[(size_t) j - 1] = heldVel[(size_t) j];
                    }
                    --heldCount;
                    break;
                }
        }
        void allNotesOff() { heldCount = 0; }

        double stepSamples() const
        {
            double beats = (division > 0 && division < kNumSyncDivisions)
                         ? kSyncBeats[division] : 0.5;
            return std::max(16.0, beats * 60.0 / std::max(20.0, bpm) * sr);
        }

        int pickNote(int step, float& velocity)
        {
            // Sorted view for Up/Down/UpDown; AsPlayed uses entry order.
            std::array<int, 32> notes = held;
            std::array<float, 32> vels = heldVel;
            if (mode != AsPlayed)
                for (int i = 0; i < heldCount; ++i)
                    for (int j = i + 1; j < heldCount; ++j)
                        if (notes[(size_t) j] < notes[(size_t) i])
                        {
                            std::swap(notes[(size_t) i], notes[(size_t) j]);
                            std::swap(vels[(size_t) i], vels[(size_t) j]);
                        }
            const int span = heldCount * std::clamp(octaves, 1, 4);
            int idx = 0;
            switch (mode)
            {
                case Down: idx = span - 1 - (step % span); break;
                case UpDown:
                {
                    int cycle = std::max(1, span * 2 - 2);
                    int pos = step % cycle;
                    idx = pos < span ? pos : cycle - pos;
                    break;
                }
                case Random:
                    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                    idx = (int) (rng % (uint32_t) span);
                    break;
                default: idx = step % span; break;
            }
            velocity = vels[(size_t) (idx % heldCount)];
            return notes[(size_t) (idx % heldCount)] + 12 * (idx / heldCount);
        }

        // One sample. Returns up to two events via out[2], count back.
        int tick(ArpEvent out[2])
        {
            int n = 0;
            if (samplesToGateOff >= 0.0 && --samplesToGateOff < 0.0)
            {
                if (soundingChord)
                {
                    // Chord gate-off is emitted as a single marker;
                    // the processor releases chordNotes itself.
                    out[n++] = { false, true, -2, 0.0f };
                    soundingChord = false;
                }
                else if (soundingNote >= 0)
                {
                    out[n++] = { false, true, soundingNote, 0.0f };
                    soundingNote = -1;
                }
            }
            if (! active())
                return n;
            if (--samplesToNextStep > 0.0)
                return n;

            const double step = stepSamples();
            const int thisStep = stepIndex++;
            const bool odd = (thisStep & 1) != 0;
            samplesToNextStep = step + (odd ? -swing * step : swing * step);
            if (samplesToNextStep < 16.0)
                samplesToNextStep = 16.0;

            const int clipIdx = thisStep & 7;
            if (clipEnabled && ! clipSteps[clipIdx])
                return n; // rest step
            const int clipOffset = clipEnabled ? clipSemis[clipIdx] : 0;

            if (mode == Chord || (clipEnabled && ! enabled))
            {
                chordCount = heldCount;
                for (int i = 0; i < heldCount; ++i)
                    chordNotes[(size_t) i] = std::clamp(held[(size_t) i] + clipOffset, 0, 127);
                soundingChord = true;
                samplesToGateOff = step * clampf(gate, 0.05f, 1.0f, 0.8f);
                out[n++] = { true, false, -2, heldVel[0] }; // chord marker
                return n;
            }

            float velocity = 0.8f;
            int note = std::clamp(pickNote(thisStep, velocity) + clipOffset, 0, 127);
            soundingNote = note;
            samplesToGateOff = step * clampf(gate, 0.05f, 1.0f, 0.8f);
            out[n++] = { true, false, note, velocity };
            return n;
        }

        // Notes to release when the arp/clip is switched off mid-note.
        int soundingNotes(int* out, int maxOut) const
        {
            int n = 0;
            if (soundingNote >= 0 && n < maxOut) out[n++] = soundingNote;
            if (soundingChord)
                for (int i = 0; i < chordCount && n < maxOut; ++i)
                    out[n++] = chordNotes[(size_t) i];
            return n;
        }
        void clearSounding() { soundingNote = -1; soundingChord = false; samplesToGateOff = -1.0; }
    };

    // -----------------------------------------------------------------
    // Living Reactor genome. Genes are normalized 0..1 values for the
    // patch dimensions the reactor layer can offset. Breeding is
    // deterministic for a given seed so an offspring is reproducible
    // and testable; it never writes the main patch -- the offspring
    // drives the reactor offset layer only, and only while on.
    // -----------------------------------------------------------------
    inline constexpr int kGenomeGenes = 16;
    inline constexpr const char* kGeneLabels[kGenomeGenes] = {
        "WT Pos A", "WT Pos B", "Level A", "Level B", "Warp A", "Warp B",
        "FM", "Ring", "Cutoff", "Reso", "Drive", "Sub", "Noise",
        "Chorus", "Delay", "Reverb"
    };
    struct Genome
    {
        float gene[kGenomeGenes] {};
        bool valid = false;
    };
    inline Genome breedGenomes(const Genome& a, const Genome& b,
                               float mutateAmount, uint32_t seed)
    {
        uint32_t rng = seed ? seed : 0x9E3779B9u;
        auto next01 = [&rng]() {
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            return (float) ((rng >> 8) & 0xFFFFFF) / 16777216.0f;
        };
        Genome child;
        child.valid = true;
        const float mut = clampf(mutateAmount, 0.0f, 1.0f);
        for (int i = 0; i < kGenomeGenes; ++i)
        {
            // Uniform crossover with a blend seam, then mutation
            // scaled by the MUTATE amount.
            float pick = next01();
            float v = pick < 0.45f ? a.gene[i]
                    : pick < 0.90f ? b.gene[i]
                                   : 0.5f * (a.gene[i] + b.gene[i]);
            v += (next01() * 2.0f - 1.0f) * mut * 0.35f;
            child.gene[i] = clampf(v, 0.0f, 1.0f);
        }
        return child;
    }

    // Reactor offset layer. `current` is the live patch in the same
    // normalized gene space; the offspring pulls each dimension
    // toward itself by `amount`. Called only when the reactor is on;
    // when off the processor skips this entirely, so the main synth
    // is bit-identical with the reactor present but off.
    inline void applyReactor(TherumVoiceParams& vp, const Genome& genome,
                             const float current[kGenomeGenes], float amount,
                             float orbit, float warp, float wtOffsetA, float wtOffsetB)
    {
        auto pull = [&](int gene) {
            return (genome.gene[gene] - current[gene]) * clampf(amount, 0.0f, 1.0f);
        };
        if (genome.valid)
        {
            vp.wtPosA = clampf(vp.wtPosA + pull(0) * 0.6f, 0.0f, 1.0f);
            vp.wtPosB = clampf(vp.wtPosB + pull(1) * 0.6f, 0.0f, 1.0f);
            vp.levelA = clampf(vp.levelA + pull(2) * 0.5f, 0.0f, 1.0f);
            vp.levelB = clampf(vp.levelB + pull(3) * 0.5f, 0.0f, 1.0f);
            vp.warpAmtA = clampf(vp.warpAmtA + pull(4) * 0.7f, 0.0f, 1.0f);
            vp.warpAmtB = clampf(vp.warpAmtB + pull(5) * 0.7f, 0.0f, 1.0f);
            vp.fmBA = clampf(vp.fmBA + pull(6) * 0.7f, 0.0f, 1.0f);
            vp.ringBA = clampf(vp.ringBA + pull(7) * 0.7f, 0.0f, 1.0f);
            vp.cutoffHz = clampf(vp.cutoffHz * std::pow(2.0f, pull(8) * 3.0f),
                                 20.0f, 20000.0f, vp.cutoffHz);
            vp.reso = clampf(vp.reso + pull(9) * 0.5f, 0.0f, 1.0f);
            vp.drive = clampf(vp.drive + pull(10) * 0.6f, 0.0f, 1.0f);
            vp.subLevel = clampf(vp.subLevel + pull(11) * 0.5f, 0.0f, 1.0f);
            vp.noiseLevel = clampf(vp.noiseLevel + pull(12) * 0.5f, 0.0f, 1.0f);
            vp.chorusMix = clampf(vp.chorusMix + pull(13) * 0.6f, 0.0f, 1.0f);
            vp.delayMix = clampf(vp.delayMix + pull(14) * 0.6f, 0.0f, 1.0f);
            vp.reverbMix = clampf(vp.reverbMix + pull(15) * 0.6f, 0.0f, 1.0f);
        }
        // Reactor-page performance knobs (centred, neutral at 0.5).
        vp.cutoffHz = clampf(vp.cutoffHz * std::pow(2.0f, (orbit * 2.0f - 1.0f) * 1.5f),
                             20.0f, 20000.0f, vp.cutoffHz);
        vp.warpAmtA = clampf(vp.warpAmtA + (warp * 2.0f - 1.0f) * 0.4f, 0.0f, 1.0f);
        vp.warpAmtB = clampf(vp.warpAmtB + (warp * 2.0f - 1.0f) * 0.4f, 0.0f, 1.0f);
        vp.wtPosA = clampf(vp.wtPosA + (wtOffsetA * 2.0f - 1.0f) * 0.5f, 0.0f, 1.0f);
        vp.wtPosB = clampf(vp.wtPosB + (wtOffsetB * 2.0f - 1.0f) * 0.5f, 0.0f, 1.0f);
    }

    // -----------------------------------------------------------------
    // ARC Guard measurement. Accumulates real output statistics on
    // the audio thread (cheap: a few multiplies per sample) and
    // publishes a snapshot per block. "Alias" here is the HF-energy
    // ratio proxy; true alias/NMR measurement is the ARC AudioBench
    // render matrix, not something a live guard can claim.
    // -----------------------------------------------------------------
    struct GuardSnapshot
    {
        float peak = 0.0f;       // linear, decaying
        float rms = 0.0f;
        float maxDelta = 0.0f;   // click proxy, decaying
        float monoCorr = 1.0f;   // L/R correlation -1..1
        float hfRatio = 0.0f;    // HF energy / total energy proxy
        float cpuPercent = 0.0f; // block render time / block duration
        int activeVoices = 0;
        bool measured = false;
    };
    struct GuardMeter
    {
        double sumSq = 0.0, sumLR = 0.0, sumLL = 0.0, sumRR = 0.0;
        double sumHf = 0.0;
        float peak = 0.0f, maxDelta = 0.0f;
        float prevL = 0.0f, prevR = 0.0f, lpL = 0.0f, lpR = 0.0f;
        int count = 0;

        void addSample(float l, float r)
        {
            peak = std::max({ peak, std::abs(l), std::abs(r) });
            maxDelta = std::max({ maxDelta, std::abs(l - prevL), std::abs(r - prevR) });
            prevL = l; prevR = r;
            sumSq += (double) l * l + (double) r * r;
            sumLR += (double) l * r;
            sumLL += (double) l * l;
            sumRR += (double) r * r;
            lpL += (l - lpL) * 0.08f;  // ~ HF split proxy
            lpR += (r - lpR) * 0.08f;
            float hfL = l - lpL, hfR = r - lpR;
            sumHf += (double) hfL * hfL + (double) hfR * hfR;
            ++count;
        }
        // Fold one block into the snapshot with decay, then reset.
        GuardSnapshot finishBlock(GuardSnapshot prev, float cpuPercent, int voices) const
        {
            GuardSnapshot s = prev;
            s.measured = true;
            s.cpuPercent = cpuPercent;
            s.activeVoices = voices;
            if (count > 0)
            {
                float blockRms = (float) std::sqrt(sumSq / (2.0 * count));
                s.rms = std::max(blockRms, prev.rms * 0.92f);
                s.peak = std::max(peak, prev.peak * 0.97f);
                s.maxDelta = std::max(maxDelta, prev.maxDelta * 0.97f);
                double denom = std::sqrt(sumLL * sumRR);
                if (denom > 1.0e-12)
                    s.monoCorr = clampf((float) (sumLR / denom), -1.0f, 1.0f, 1.0f);
                if (sumSq > 1.0e-12)
                    s.hfRatio = clampf((float) (sumHf / sumSq), 0.0f, 1.0f);
            }
            return s;
        }
        void resetBlock()
        {
            sumSq = sumLR = sumLL = sumRR = sumHf = 0.0;
            peak = 0.0f; maxDelta = 0.0f; count = 0;
        }
    };

    // -----------------------------------------------------------------
    // Triple buffer: audio thread publishes, editor reads, neither
    // blocks the other and the editor can never stall audio.
    // -----------------------------------------------------------------
    template <typename T>
    struct TripleBuffer
    {
        // Packed indices: write [0:2), read [2:4), shared [4:6),
        // dirty bit 6. Publish swaps write<->shared and sets dirty;
        // read swaps read<->shared only when dirty, so repeated
        // reads are stable and neither side ever blocks or touches
        // the buffer the other side is using.
        T buffers[3] {};
        std::atomic<int> state { 0 | (1 << 2) | (2 << 4) };

        void publish(const T& value)
        {
            int s = state.load(std::memory_order_relaxed);
            buffers[s & 3] = value;
            int next;
            do
            {
                const int write = s & 3, read = (s >> 2) & 3, shared = (s >> 4) & 3;
                next = shared | (read << 2) | (write << 4) | (1 << 6);
            } while (! state.compare_exchange_weak(s, next,
                        std::memory_order_acq_rel, std::memory_order_relaxed));
        }
        const T& read()
        {
            int s = state.load(std::memory_order_acquire);
            if (s & (1 << 6))
            {
                int next;
                do
                {
                    const int write = s & 3, read = (s >> 2) & 3, shared = (s >> 4) & 3;
                    next = write | (shared << 2) | (read << 4);
                } while (! state.compare_exchange_weak(s, next,
                            std::memory_order_acq_rel, std::memory_order_relaxed));
                s = next;
            }
            return buffers[(s >> 2) & 3];
        }
    };

    // Visual state the editor paints from (one snapshot per block).
    struct VisualState
    {
        GuardSnapshot guard;
        float env[4] {};
        float lfo[6] {};
        float macro[8] {};
        int arpStep = -1;
        int activeNotes = 0;
        double bpm = 120.0;
        bool hostPlaying = false;
    };
} // namespace TherumPerf
