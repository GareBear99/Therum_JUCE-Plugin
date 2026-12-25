#pragma once
// Therum DSP interface declared by slice B (editor / processor /
// preset) for slice A (DSP internals), 2026-12-25.
//
// The editor and processor now own every control in the approved
// layout. Most of them act through TherumVoiceParams (the existing
// per-sample snapshot) or the processor performance engine
// (TherumPerformanceEngine.h). The fields below cannot be expressed
// in TherumVoiceParams today, so the processor fills this extension
// struct every block and the DSP slice consumes it. CONSUMED
// 2026-12-25 (integration pass): VoiceManager::setExtension /
// setOscillatorBanks are implemented and called by the processor;
// every field below is audible (test_integration gate).
//
// Required DSP consumption (one call site in
// TherumPluginProcessor::processBlock is marked TODO-DSP-HOOK):
//
//   void VoiceManager::setExtension(const TherumVoiceParamsExtension&);
//   void VoiceManager::setOscillatorBanks(
//       std::shared_ptr<const WavetableBank> bankA,
//       std::shared_ptr<const WavetableBank> bankB);
//
// setOscillatorBanks must be safe to call from the message thread
// while audio renders: swap shared_ptrs atomically / triple-buffer
// the bank pointers, never mutate a bank a voice is reading. A null
// bank means the built-in default bank for that oscillator. The
// processor builds banks (frames + mipmaps + spectra) off the audio
// thread from the embedded factory tables / user WAV import and
// keeps them alive; wtPos then sweeps the selected table's 64
// frames instead of the 4 default frames.
//
// Per-voice ENV 3/4 and LFO 2-6: implemented in TherumVoice
// 2026-12-25; per-voice matrix destinations are applied inside
// each voice, global destinations (FX/master) by the processor.

#include <memory>

class WavetableBank;

struct TherumVoiceParamsExtension
{
    // SUB: octave offset relative to the played note (-2..0,
    // default -1 = current behaviour) and stereo pan.
    int subOctave = -1;
    float subPan = 0.0f;

    // NOISE: 0 White, 1 Pink, 2 Brown; pitch = filter centre for
    // pitched noise (-1..1), phase = start phase, rand = random
    // phase amount on note-on, pan.
    int noiseType = 0;
    float noisePitch = 0.0f;
    float noisePhase = 0.0f;
    float noiseRand = 0.0f;
    float noisePan = 0.0f;

    // OSC A/B: start phase 0..1 and random-phase amount 0..1
    // (per unison copy) on note-on.
    float oscPhaseA = 0.0f, oscRandA = 0.0f;
    float oscPhaseB = 0.0f, oscRandB = 0.0f;

    // FILTER 1: stereo pan of the filtered signal and dry/wet mix
    // (1 = fully filtered, current behaviour). The processor
    // already applies filterPan as a post-FX balance so the knob
    // is audible today; the DSP slice should move it to the filter
    // output and drop the processor balance when it does.
    float filterPan = 0.0f;
    float filterMix = 1.0f;

    // ENV 1 hold stage (ms). ENV 2/3/4 hold already works in the
    // processor performance engine.
    float env1HoldMs = 0.0f;

    // Glide curve -1..1 (concave..convex). The processor maps it
    // to effective glide time today; per-sample curve shaping
    // belongs in the voice glide.
    float glideCurve = 0.0f;

    // Per-oscillator wavetable banks (null = default bank).
    std::shared_ptr<const WavetableBank> bankA;
    std::shared_ptr<const WavetableBank> bankB;
};
