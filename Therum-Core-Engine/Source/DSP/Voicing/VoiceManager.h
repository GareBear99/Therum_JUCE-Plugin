#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <thread>
#include <vector>
#include "../Transport/TripleAtomicSnapshot.h"
#include "../Transport/SpscRing.h"
#include "../Transport/DecaPointerSwap.h"
#include "../Filters/FilterModels.h"
#include "../FX/FxRack.h"
#include "../Oscillators/WavetableBank.h"
#include "../Utils/SmoothedParameter.h"
#include "../Utils/Limiter.h"
#include "TherumVoice.h"
#include "VoiceParams.h"
#include "../../Preset/TherumDspInterface.h"

// Voice pool + parameter smoothing + global stereo FX + limiter.
// Poly (16 voices, round-robin steal, same-note retrigger) and mono
// legato with glide and a held-note stack. Sustain pedal and pitch
// bend are performance state, set from MIDI by the processor.
//
// Threading / transport (all lock-free, audio never waits):
//  - Parameter snapshots: publishParams() from a control/editor
//    thread, renderStereo() with no params on the audio thread
//    acquires the newest complete snapshot (triple-atomic).
//  - Control events: pushControlEvent() from the editor keyboard
//    thread into an SPSC ring; the audio thread drains it at the
//    start of rendering. A stalled or absent editor pushes nothing
//    and changes nothing.
//  - Animation state: the editor publishes through a deca pointer
//    swap (animationSwap()). The audio thread never reads it, so
//    editor open/closed/resized/stalled/reopened renders are
//    bit-identical.
//  - Visual snapshot: the audio thread publishes peaks/voice count
//    through a triple-atomic snapshot for the editor to read.
//  - Spectral-morph frames are built by a background worker thread
//    (started in prepare(), stopped in the destructor and around
//    pool rebuilds) and handed over per-oscillator by deca swap;
//    process() never runs an FFT.
class VoiceManager
{
public:
    VoiceManager() = default;
    ~VoiceManager();
    VoiceManager(const VoiceManager&) = delete;
    VoiceManager& operator=(const VoiceManager&) = delete;

    void prepare(double sampleRate, int voices);

    // --- Transport (see class comment) ---
    void publishParams(const TherumVoiceParams& params)
    {
        paramSnapshot.publishValue(params);
    }
    // Audio thread: render from the newest published snapshot
    // (the last one acquired when nothing new was published).
    void renderStereo(float& outL, float& outR);
    bool pushControlEvent(const therum::transport::ControlEvent& e)
    {
        return controlRing.tryPush(e);
    }
    // Audio thread: pop one queued control event (the processor
    // drains editor notes through its transpose/arp pipeline;
    // renderStereo drains any remainder directly to voices).
    bool popControlEvent(therum::transport::ControlEvent& e)
    {
        return controlRing.tryPop(e);
    }
    // Audio thread: apply queued control events now (also done at
    // the start of every renderStereo call).
    void drainControlEvents();
    therum::transport::DecaPointerSwap<therum::transport::AnimationState>&
    animationSwap()
    {
        return animation;
    }
    // Editor thread: newest audio visual snapshot, if any.
    bool acquireVisualSnapshot(therum::transport::AudioVisualSnapshot& out)
    {
        const bool fresh = visualSnapshot.acquire();
        out = visualSnapshot.readSlot();
        return fresh;
    }
    // Service pending spectral-morph rebuilds synchronously on the
    // calling (non-audio) thread. The worker does this in the
    // background; offline renders/tests call it for determinism.
    int serviceBackgroundWork();
    // Prime morph positions and service them now, so a following
    // render starts on spectral frames deterministically.
    void primeMorphAndService(float wtPosA, float wtPosB);
    bool morphWorkPending() const;
    // Deterministic (offline bounce) morph: stops the background
    // worker and services morph rebuilds on a fixed 32-sample grid
    // inside renderStereo, so renders are bit-identical regardless
    // of host block size. Realtime mode (default) keeps FFT work
    // off the audio thread and adopts frames asynchronously.
    void setDeterministicMorph(bool enabled);
    bool getDeterministicMorph() const { return deterministicMorph; }

    // Sample-engine content. The manager owns the buffer; call from
    // a non-audio thread while not rendering (or before prepare).
    // A built-in decaying harmonic pluck is generated in prepare()
    // so the sample engine sounds with no content loaded.
    void setSampleData(std::vector<float> data, float rootHz);
    float getSampleRootHz() const { return sampleRootHz; }

    void noteOn(int midiNote, float velocity);
    void noteOff(int midiNote);
    void allNotesOff();
    void setSustainPedal(bool down);
    void setMonoMode(bool mono) { monoMode = mono; }
    void setPitchBendSemitones(float semis)
    {
        pitchBendSemis = std::isfinite(semis)
            ? std::clamp(semis, -48.0f, 48.0f) : 0.0f;
    }

    void setFilterType(TherumFilterType type);
    void setMorphA(WavetableOscillator::MorphMode mode, WavetableOscillator::MorphPhase phase);
    void setMorphB(WavetableOscillator::MorphMode mode, WavetableOscillator::MorphPhase phase);
    void setADSR(float aMs, float dMs, float s, float rMs);
    void setAHDSR(float aMs, float hMs, float dMs, float s, float rMs);
    void setEnv2AHDSR(float aMs, float hMs, float dMs, float s, float rMs);
    // Integration extension (Preset/TherumDspInterface.h): scalar
    // fields are stored and merged into every render's params;
    // banks are published atomically and adopted by the audio
    // thread at the next render (old banks retired for message-
    // thread release, never freed under a sounding voice).
    void setExtension(const TherumVoiceParamsExtension& ext);
    void setOscillatorBanks(std::shared_ptr<const WavetableBank> bankA,
                            std::shared_ptr<const WavetableBank> bankB);
    const TherumVoiceParamsExtension& getExtension() const { return extension; }
    void setQuality(int mode); // 0 Eco (linear), 1 Standard, 2 Ultra (Hermite)
    void setEnv2ADSR(float aMs, float dMs, float s, float rMs);

    // Modern stereo render: one sample, L/R out. Continuous fields
    // of `params` are smoothed per sample inside.
    void renderStereo(const TherumVoiceParams& params, float& outL, float& outR);

    // Historical mono signature (tests / older callers).
    float renderMixed(float filterCutoff, float filterReso, float macroAmount,
                      float delayMix, float reverbMix, float distMix,
                      float masterGainDb, float wtPosA, float wtPosB);

    int getActiveVoiceCount() const;
    bool isNoteActive(int midiNote) const;
    float getTailLengthSeconds() const;

private:
    TherumVoice* findFreeVoice();
    TherumVoice* findVoiceByNote(int midiNote);
    void startWorker();
    void stopWorker();
    void workerLoop();
    void buildBuiltinSample();
    int servicePassLocked(); // caller holds serviceBusy

    // Transport channels.
    therum::transport::TripleAtomicSnapshot<TherumVoiceParams> paramSnapshot;
    TherumVoiceParams lastSnapshotParams; // audio thread only
    therum::transport::SpscRing<therum::transport::ControlEvent, 1024> controlRing;
    therum::transport::DecaPointerSwap<therum::transport::AnimationState> animation;
    therum::transport::TripleAtomicSnapshot<therum::transport::AudioVisualSnapshot> visualSnapshot;
    std::uint64_t visualSequence = 0;   // audio thread only
    std::uint64_t samplePosition = 0;   // audio thread only
    float peakSincePublishL = 0.0f, peakSincePublishR = 0.0f;
    int samplesSincePublish = 0;

    // Morph background worker.
    std::thread worker;
    std::atomic<bool> workerStop { false };
    // One service pass at a time (worker vs synchronous caller):
    // per-oscillator serviceMorph() is single-threaded by contract.
    std::atomic<bool> serviceBusy { false };
    bool deterministicMorph = false;
    bool prepared = false;

    // Sample-engine buffer (owned here, read by voices).
    std::vector<float> sampleData;
    float sampleRootHz = 261.63f;

    WavetableBank bank;
    // Deque, not vector: voices hold atomics (morph transport) and
    // are not movable; deque resize never moves existing voices.
    std::deque<TherumVoice> pool;
    size_t nextVoice = 0;
    double sr = 44100.0;

    // Performance state
    bool monoMode = false;
    bool sustainDown = false;
    float pitchBendSemis = 0.0f;
    std::vector<int> heldNotes;      // mono stack, last = current
    std::vector<int> sustainedNotes; // released while pedal down

    FxRack fx;
    Limiter limiterL, limiterR;

    SmoothedParameter cutoffSmooth, resoSmooth, macroSmooth, macro2Smooth;
    SmoothedParameter wtPosASmooth, wtPosBSmooth;
    SmoothedParameter levelASmooth, levelBSmooth;
    SmoothedParameter fmSmooth, ringSmooth, subSmooth, noiseSmooth;
    SmoothedParameter warpASmooth, warpBSmooth;
    SmoothedParameter delaySmooth, reverbSmooth, distSmooth, chorusSmooth;
    SmoothedParameter masterSmooth;

    TherumVoiceParamsExtension extension;
    std::shared_ptr<const WavetableBank> pendingBankA, pendingBankB;
    std::shared_ptr<const WavetableBank> activeBankA, activeBankB;
    std::shared_ptr<const WavetableBank> retiredBankA, retiredBankB;
    std::atomic<std::uint64_t> bankGeneration { 0 };
    std::uint64_t adoptedBankGeneration = 0; // audio thread only
    float currentHoldMs = 0.0f, env2HoldMs = 0.0f;
    TherumFilterType currentFilterType = TherumFilterType::LowPass;
    WavetableOscillator::MorphMode currentMorphModeA = WavetableOscillator::MorphMode::Crossfade;
    WavetableOscillator::MorphPhase currentMorphPhaseA = WavetableOscillator::MorphPhase::None;
    WavetableOscillator::MorphMode currentMorphModeB = WavetableOscillator::MorphMode::Crossfade;
    WavetableOscillator::MorphPhase currentMorphPhaseB = WavetableOscillator::MorphPhase::None;
    float currentAttackMs = 10.0f, currentDecayMs = 120.0f;
    float currentSustain = 0.75f, currentReleaseMs = 220.0f;
    float env2AttackMs = 5.0f, env2DecayMs = 250.0f;
    float env2Sustain = 0.0f, env2ReleaseMs = 200.0f;
    // Overestimate until the first render measures the real FX mixes:
    // a host asking for the tail before rendering (offline bounce)
    // must not truncate the default delay/reverb tail to zero.
    float fxTailSeconds = 2.85f; // default patch delay/reverb estimate
    float dcStateL = 0.0f, dcStateR = 0.0f; // 5 Hz DC blocker state
    float dcCoeff = 0.0f; // computed in prepare(), not per sample
    // Cached per-sample transcendentals: recomputed only when the
    // input actually changes (master gain pow, tail log estimate).
    float cachedMasterDb = 1.0e9f, cachedMasterLin = 1.0f;
    float tailKeyDelayMix = -1.0f, tailKeyDelayFb = -1.0f;
    float tailKeyDelayMs = -1.0f, tailKeyReverbMix = -1.0f;
    float tailKeyReverbSize = -1.0f;
};
