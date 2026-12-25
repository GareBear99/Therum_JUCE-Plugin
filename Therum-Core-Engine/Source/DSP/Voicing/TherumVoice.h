#pragma once
#include <array>
#include "../Oscillators/WavetableOscillator.h"
#include "../Oscillators/WavetableBank.h"
#include "../Oscillators/NoiseOscillator.h"
#include "../Oscillators/GranularOscillator.h"
#include "../Oscillators/SpectralOscillator.h"
#include "../Oscillators/SampleOscillator.h"
#include "../Modulation/EnvelopeGenerator.h"
#include "../Modulation/LfoGenerator.h"
#include "../Filters/VoiceFilter.h"
#include "VoiceParams.h"

// One modern voice: osc A + osc B (each up to 7 unison copies with
// detune + stereo spread + phase warp), cross-oscillator FM (B->A
// phase modulation) and ring modulation, sub sine, stereo noise,
// Env2 + LFO modulation, stereo filter pair. FX are global (see
// VoiceManager) so tails outlive voices. Each oscillator can
// switch engine (TherumVoiceParams::engineA/B): wavetable (default),
// granular, spectral (additive) or sample; the non-wavetable
// engines are single-instance and share level/pan/octave/fine.
class TherumVoice
{
public:
    static constexpr int kMaxUnison = 7;

    void prepare(double sampleRate, const WavetableBank* sharedBank, int voiceIndex = 0);
    void start(int midiNote, float velocity, bool legato = false);
    void stop();
    void setTargetNote(int midiNote, float velocity); // mono legato glide

    void renderStereo(const TherumVoiceParams& p, float& outL, float& outR);

    // Historical mono signature (tests / older callers). FX mixes are
    // ignored here now: FX moved global so tails ring after release.
    float render(float filterCutoff, float filterReso, float macroAmount,
                 float delayMix, float reverbMix, float distMix,
                 float wtPosA, float wtPosB);

    void setFilterType(TherumFilterType t)
    {
        filterL.setType(t);
        filterR.setType(t);
    }
    void setMorphA(WavetableOscillator::MorphMode mode, WavetableOscillator::MorphPhase phase)
    {
        for (auto& o : oscA) { o.setMorphMode(mode); o.setMorphPhase(phase); }
    }
    void setMorphB(WavetableOscillator::MorphMode mode, WavetableOscillator::MorphPhase phase)
    {
        for (auto& o : oscB) { o.setMorphMode(mode); o.setMorphPhase(phase); }
    }
    void setInterpolation(WavetableOscillator::Interpolation m)
    {
        for (auto& o : oscA) o.setInterpolation(m);
        for (auto& o : oscB) o.setInterpolation(m);
    }
    // Sample-engine data (owned by VoiceManager; setup-time call).
    void setSampleData(const std::vector<float>* data, float rootHz)
    {
        sampA.setSampleData(data); sampA.setRootHz(rootHz);
        sampB.setSampleData(data); sampB.setRootHz(rootHz);
    }
    // Service pending spectral-morph rebuilds (non-audio thread).
    // Returns how many oscillator frames were published.
    int serviceMorph()
    {
        int n = 0;
        for (auto& o : oscA) if (o.serviceMorph()) ++n;
        for (auto& o : oscB) if (o.serviceMorph()) ++n;
        return n;
    }
    bool morphRequestPending() const
    {
        for (const auto& o : oscA) if (o.morphRequestPending()) return true;
        for (const auto& o : oscB) if (o.morphRequestPending()) return true;
        return false;
    }
    bool morphRecentlyUsed() const
    {
        for (const auto& o : oscA) if (o.morphRecentlyUsed()) return true;
        for (const auto& o : oscB) if (o.morphRecentlyUsed()) return true;
        return false;
    }
    void clearMorphRecentlyUsed()
    {
        for (auto& o : oscA) o.clearMorphRecentlyUsed();
        for (auto& o : oscB) o.clearMorphRecentlyUsed();
    }
    void collectOscillators(std::vector<WavetableOscillator*>& out)
    {
        for (auto& o : oscA) out.push_back(&o);
        for (auto& o : oscB) out.push_back(&o);
    }
    // Prime morph requests at the given positions (offline/test
    // path: post + service synchronously before rendering).
    void primeMorphPositions(float freqHz, float posA, float posB)
    {
        for (auto& o : oscA) { o.setFrequency(freqHz); o.setPosition(posA); }
        for (auto& o : oscB) { o.setFrequency(freqHz); o.setPosition(posB); }
    }
    void setADSR(float aMs, float dMs, float s, float rMs) { ampEnv.setADSR(aMs, dMs, s, rMs); }
    void setAHDSR(float aMs, float hMs, float dMs, float s, float rMs) { ampEnv.setAHDSR(aMs, hMs, dMs, s, rMs); }
    void setEnv2ADSR(float aMs, float dMs, float s, float rMs) { modEnv.setADSR(aMs, dMs, s, rMs); }
    void setEnv2AHDSR(float aMs, float hMs, float dMs, float s, float rMs) { modEnv.setAHDSR(aMs, hMs, dMs, s, rMs); }
    // Per-oscillator wavetable banks (null already resolved by the
    // manager to the built-in bank). Called only on change.
    void setBanks(const WavetableBank* bankA, const WavetableBank* bankB)
    {
        for (auto& o : oscA) o.setBank(bankA);
        for (auto& o : oscB) o.setBank(bankB);
    }
    // Note-on extension values (phase/rand/noise start), set by the
    // manager from the latest extension before start().
    void setNoteOnExtension(float phA, float randA, float phB, float randB,
                            float noisePh, float noiseRand)
    {
        noteOnPhaseA = phA; noteOnRandA = randA;
        noteOnPhaseB = phB; noteOnRandB = randB;
        noteOnNoisePhase = noisePh; noteOnNoiseRand = noiseRand;
    }

    bool isActive() const { return active; }
    int getMidiNote() const { return midiNote; }
    float getReleaseSeconds() const { return ampEnv.getReleaseSeconds(); }
    float getCurrentHz() const { return currentHz; }

private:
    void updateFrequencies(const TherumVoiceParams& p, float lfoPitchCents);

    std::array<WavetableOscillator, kMaxUnison> oscA;
    std::array<WavetableOscillator, kMaxUnison> oscB;
    GranularOscillator granA, granB;
    SpectralOscillator specA, specB;
    SampleOscillator sampA, sampB;
    NoiseOscillator noiseL, noiseR;
    EnvelopeGenerator ampEnv, modEnv;
    EnvelopeGenerator env3, env4;   // per-voice ENV 3/4
    LfoGenerator lfo;
    LfoGenerator lfo2to6[5];        // per-voice LFO 2-6
    double lfoAge[5] {};            // samples since note-on (delay/rise)
    float lfoSmoothState[5] {};
    float env3Key[5] { -1,-1,-1,-1,-1 }, env4Key[5] { -1,-1,-1,-1,-1 };
    float lastAmpEnv = 0.0f;
    float noteOnPhaseA = 0.0f, noteOnRandA = 0.0f;
    float noteOnPhaseB = 0.0f, noteOnRandB = 0.0f;
    float noteOnNoisePhase = 0.0f, noteOnNoiseRand = 0.0f;
    unsigned int phaseRng = 1234567u;
    float glideStartHz = 440.0f;
    VoiceFilter filterL, filterR;

    double sr = 44100.0;
    bool active = false;
    int midiNote = -1;
    float velocity = 0.0f;
    float currentHz = 440.0f;
    float targetHz = 440.0f;
    double subPhase = 0.0;
    float lastFreqKey = -1.0f;
    int sampleCounter = 0;
    // Cached equal-power pan gains per unison copy (cos/sin per
    // sample per copy was the top CPU cost at unison 7+7).
    float panGainAL[kMaxUnison] {}, panGainAR[kMaxUnison] {};
    float panGainBL[kMaxUnison] {}, panGainBR[kMaxUnison] {};
    float panKey = -1.0e9f;
    // Engine base frequencies (octave/fine/bend applied), refreshed
    // with the wavetable stack frequencies at control rate.
    float engineFreqA = 440.0f, engineFreqB = 440.0f;
    int voiceIndex = 0;
};
