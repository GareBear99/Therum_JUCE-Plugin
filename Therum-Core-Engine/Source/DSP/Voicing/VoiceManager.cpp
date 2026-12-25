#include "VoiceManager.h"
#include <cmath>
#include <algorithm>
#include <chrono>
#include <thread>

VoiceManager::~VoiceManager()
{
    stopWorker();
}

void VoiceManager::startWorker()
{
    if (worker.joinable())
        return;
    workerStop.store(false, std::memory_order_release);
    worker = std::thread([this] { workerLoop(); });
}

void VoiceManager::stopWorker()
{
    if (!worker.joinable())
        return;
    workerStop.store(true, std::memory_order_release);
    worker.join();
}

void VoiceManager::workerLoop()
{
    while (!workerStop.load(std::memory_order_acquire))
    {
        bool didWork = false;
        // Cheap idle check first: gathering/sorting every oscillator
        // on every poll would burn a measurable slice of a core for
        // nothing when no morph work is pending.
        if (morphWorkPending()
            && !serviceBusy.exchange(true, std::memory_order_acq_rel))
        {
            didWork = servicePassLocked() > 0;
            serviceBusy.store(false, std::memory_order_release);
        }
        if (!didWork)
            std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
}

int VoiceManager::servicePassLocked()
{
    // One FFT build per distinct morph request; identical requests
    // (unison copies, voices under one patch) adopt the computed
    // frame set by copy-publish. Sounding oscillators first, so a
    // morph switch on a held note publishes within a millisecond
    // instead of behind idle voices.
    std::vector<WavetableOscillator*> oscs;
    oscs.reserve(pool.size() * 14);
    for (auto& v : pool)
        v.collectOscillators(oscs);
    std::stable_sort(oscs.begin(), oscs.end(),
        [](const WavetableOscillator* a, const WavetableOscillator* b) {
            return a->morphRecentlyUsed() && !b->morphRecentlyUsed();
        });
    std::vector<WavetableOscillator*> serviced;
    int published = 0;
    for (auto* osc : oscs)
    {
        if (!osc->morphRequestPending())
            continue;
        bool adopted = false;
        for (auto* done : serviced)
        {
            if (osc->adoptPublishedMorphFrom(*done))
            {
                adopted = true;
                break;
            }
        }
        if (adopted)
        {
            ++published;
            continue;
        }
        if (osc->serviceMorph())
        {
            ++published;
            serviced.push_back(osc);
        }
    }
    for (auto& v : pool)
        v.clearMorphRecentlyUsed();
    return published;
}

int VoiceManager::serviceBackgroundWork()
{
    while (serviceBusy.exchange(true, std::memory_order_acq_rel))
        std::this_thread::yield();
    const int published = servicePassLocked();
    serviceBusy.store(false, std::memory_order_release);
    return published;
}

void VoiceManager::setDeterministicMorph(bool enabled)
{
    if (enabled == deterministicMorph)
        return;
    deterministicMorph = enabled;
    if (enabled)
        stopWorker();
    else if (prepared)
        startWorker();
}

void VoiceManager::primeMorphAndService(float wtPosA, float wtPosB)
{
    for (auto& v : pool)
        v.primeMorphPositions(v.isActive() ? v.getCurrentHz() : 440.0f,
                              wtPosA, wtPosB);
    serviceBackgroundWork();
}

bool VoiceManager::morphWorkPending() const
{
    for (const auto& v : pool)
        if (v.morphRequestPending())
            return true;
    return false;
}

void VoiceManager::buildBuiltinSample()
{
    // Two-second decaying harmonic pluck at middle C: the sample
    // engine's factory content, generated (no file, no licence).
    const int n = (int)(sr * 2.0);
    sampleData.assign((size_t)n, 0.0f);
    const double f0 = 261.63;
    double peak = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double t = (double)i / sr;
        const double env = std::exp(-t * 2.2);
        double v = 0.0;
        for (int k = 1; k <= 12; ++k)
            v += std::sin(6.283185307179586 * f0 * (double)k * t)
               * std::exp(-(double)(k - 1) * 0.55) / (double)k;
        sampleData[(size_t)i] = (float)(v * env);
        peak = std::max(peak, std::fabs((double)sampleData[(size_t)i]));
    }
    if (peak > 0.0)
        for (auto& x : sampleData)
            x = (float)((double)x * (0.9 / peak));
    sampleRootHz = (float)f0;
}

void VoiceManager::setSampleData(std::vector<float> data, float rootHz)
{
    sampleData = std::move(data);
    sampleRootHz = std::isfinite(rootHz)
        ? std::clamp(rootHz, 1.0f, 20000.0f) : 261.63f;
    for (auto& v : pool)
        v.setSampleData(&sampleData, sampleRootHz);
}

void VoiceManager::drainControlEvents()
{
    therum::transport::ControlEvent e;
    while (controlRing.tryPop(e))
    {
        switch (e.type)
        {
            case therum::transport::ControlEvent::Type::NoteOn:
                noteOn(e.note, e.velocity);
                break;
            case therum::transport::ControlEvent::Type::NoteOff:
                noteOff(e.note);
                break;
            case therum::transport::ControlEvent::Type::AllNotesOff:
                allNotesOff();
                break;
            case therum::transport::ControlEvent::Type::SustainPedal:
                setSustainPedal(e.velocity > 0.5f);
                break;
        }
    }
}

void VoiceManager::renderStereo(float& outL, float& outR)
{
    if (paramSnapshot.acquire())
        lastSnapshotParams = paramSnapshot.readSlot();
    renderStereo(lastSnapshotParams, outL, outR);
}

void VoiceManager::prepare(double sampleRate, int voices)
{
    stopWorker(); // pool is rebuilt below; worker must not iterate it
    // Clamp the rate: an absurd host rate would size the FX buffers
    // (2 s delay) into a huge allocation on the audio thread's behalf.
    sr = (sampleRate > 0.0 && sampleRate < 1.0e7)
        ? std::clamp(sampleRate, 8000.0, 384000.0) : 44100.0;
    voices = std::clamp(voices, 1, 64);
    bank.buildDefaultBank();
    bank.buildMipmaps();
    if (sampleData.empty())
        buildBuiltinSample();
    pool.resize((size_t)voices);
    for (size_t i = 0; i < pool.size(); ++i)
    {
        auto& v = pool[i];
        v.prepare(sr, &bank, (int)i);
        v.setFilterType(currentFilterType);
        v.setMorphA(currentMorphModeA, currentMorphPhaseA);
        v.setMorphB(currentMorphModeB, currentMorphPhaseB);
        v.setAHDSR(currentAttackMs, currentHoldMs, currentDecayMs,
                   currentSustain, currentReleaseMs);
        v.setEnv2AHDSR(env2AttackMs, env2HoldMs, env2DecayMs,
                       env2Sustain, env2ReleaseMs);
        v.setBanks(activeBankA ? activeBankA.get() : &bank,
                   activeBankB ? activeBankB.get() : &bank);
        v.setSampleData(&sampleData, sampleRootHz);
    }
    nextVoice = 0;
    heldNotes.clear();
    sustainedNotes.clear();
    sustainDown = false;

    auto prep = [this](SmoothedParameter& s) { s.prepare(sr, 10.0f); };
    prep(cutoffSmooth); prep(resoSmooth); prep(macroSmooth); prep(macro2Smooth);
    prep(wtPosASmooth); prep(wtPosBSmooth); prep(levelASmooth); prep(levelBSmooth);
    prep(fmSmooth); prep(ringSmooth); prep(subSmooth); prep(noiseSmooth);
    prep(warpASmooth); prep(warpBSmooth);
    prep(delaySmooth); prep(reverbSmooth); prep(distSmooth); prep(chorusSmooth);
    prep(masterSmooth);

    fx.prepare(sr);
    limiterL.prepare(sr, 100.0f);
    limiterR.prepare(sr, 100.0f);
    limiterL.setThreshold(0.99f);
    limiterR.setThreshold(0.99f);
    dcCoeff = 1.0f - std::exp(-6.28318530718f * 5.0f / (float)sr);
    cachedMasterDb = 1.0e9f;
    tailKeyDelayMix = -1.0f;
    prepared = true;
    if (!deterministicMorph)
        startWorker();
}

TherumVoice* VoiceManager::findFreeVoice()
{
    if (pool.empty())
        return nullptr;
    for (size_t i = 0; i < pool.size(); ++i)
    {
        const size_t idx = (nextVoice + i) % pool.size();
        if (!pool[idx].isActive())
        {
            nextVoice = (idx + 1) % pool.size();
            return &pool[idx];
        }
    }
    TherumVoice* stolen = &pool[nextVoice];
    nextVoice = (nextVoice + 1) % pool.size();
    return stolen;
}

TherumVoice* VoiceManager::findVoiceByNote(int midiNote)
{
    for (auto& v : pool)
        if (v.isActive() && v.getMidiNote() == midiNote)
            return &v;
    return nullptr;
}

bool VoiceManager::isNoteActive(int midiNote) const
{
    for (const auto& v : pool)
        if (v.isActive() && v.getMidiNote() == midiNote)
            return true;
    return false;
}

void VoiceManager::noteOn(int midiNote, float velocity)
{
    midiNote = std::clamp(midiNote, 0, 127);
    velocity = std::isfinite(velocity) ? std::clamp(velocity, 0.0f, 1.0f) : 0.0f;
    sustainedNotes.erase(std::remove(sustainedNotes.begin(), sustainedNotes.end(), midiNote),
                         sustainedNotes.end());
    if (monoMode)
    {
        heldNotes.erase(std::remove(heldNotes.begin(), heldNotes.end(), midiNote),
                        heldNotes.end());
        const bool legato = !pool.empty() && pool[0].isActive()
            && (!heldNotes.empty() || pool[0].getMidiNote() != midiNote);
        heldNotes.push_back(midiNote);
        if (pool.empty())
            return;
        if (legato)
            pool[0].setTargetNote(midiNote, velocity);
        else
        {
            pool[0].setNoteOnExtension(extension.oscPhaseA, extension.oscRandA,
                                       extension.oscPhaseB, extension.oscRandB,
                                       extension.noisePhase, extension.noiseRand);
            pool[0].start(midiNote, velocity);
        }
        return;
    }
    auto applyNoteOn = [this](TherumVoice* v) {
        v->setNoteOnExtension(extension.oscPhaseA, extension.oscRandA,
                              extension.oscPhaseB, extension.oscRandB,
                              extension.noisePhase, extension.noiseRand);
    };
    if (auto* existing = findVoiceByNote(midiNote))
    {
        applyNoteOn(existing);
        existing->start(midiNote, velocity);
        return;
    }
    if (auto* v = findFreeVoice())
    {
        applyNoteOn(v);
        v->start(midiNote, velocity);
    }
}

void VoiceManager::noteOff(int midiNote)
{
    midiNote = std::clamp(midiNote, 0, 127);
    if (sustainDown)
    {
        if (std::find(sustainedNotes.begin(), sustainedNotes.end(), midiNote)
            == sustainedNotes.end())
            sustainedNotes.push_back(midiNote);
        heldNotes.erase(std::remove(heldNotes.begin(), heldNotes.end(), midiNote),
                        heldNotes.end());
        return;
    }
    if (monoMode)
    {
        heldNotes.erase(std::remove(heldNotes.begin(), heldNotes.end(), midiNote),
                        heldNotes.end());
        if (!heldNotes.empty() && !pool.empty() && pool[0].isActive()
            && pool[0].getMidiNote() == midiNote)
        {
            // Fall back to the previous held note, legato.
            pool[0].setTargetNote(heldNotes.back(), 0.8f);
            return;
        }
        if (!pool.empty() && pool[0].getMidiNote() == midiNote)
            pool[0].stop();
        return;
    }
    if (auto* v = findVoiceByNote(midiNote))
        v->stop();
}

void VoiceManager::setSustainPedal(bool down)
{
    if (down == sustainDown)
        return;
    sustainDown = down;
    if (!down)
    {
        for (int n : sustainedNotes)
        {
            if (monoMode)
            {
                if (!pool.empty() && pool[0].getMidiNote() == n && heldNotes.empty())
                    pool[0].stop();
            }
            else if (auto* v = findVoiceByNote(n))
            {
                v->stop();
            }
        }
        sustainedNotes.clear();
    }
}

void VoiceManager::allNotesOff()
{
    heldNotes.clear();
    sustainedNotes.clear();
    for (auto& v : pool)
        if (v.isActive())
            v.stop();
}

void VoiceManager::setFilterType(TherumFilterType type)
{
    if (type == currentFilterType)
        return;
    currentFilterType = type;
    for (auto& v : pool)
        v.setFilterType(type);
}

void VoiceManager::setMorphA(WavetableOscillator::MorphMode mode, WavetableOscillator::MorphPhase phase)
{
    if (mode == currentMorphModeA && phase == currentMorphPhaseA)
        return;
    currentMorphModeA = mode;
    currentMorphPhaseA = phase;
    for (auto& v : pool)
        v.setMorphA(mode, phase);
}

void VoiceManager::setMorphB(WavetableOscillator::MorphMode mode, WavetableOscillator::MorphPhase phase)
{
    if (mode == currentMorphModeB && phase == currentMorphPhaseB)
        return;
    currentMorphModeB = mode;
    currentMorphPhaseB = phase;
    for (auto& v : pool)
        v.setMorphB(mode, phase);
}

void VoiceManager::setADSR(float aMs, float dMs, float s, float rMs)
{
    if (!std::isfinite(aMs)) aMs = 10.0f;
    if (!std::isfinite(dMs)) dMs = 120.0f;
    if (!std::isfinite(s)) s = 0.75f;
    if (!std::isfinite(rMs)) rMs = 220.0f;
    if (aMs == currentAttackMs && dMs == currentDecayMs
        && s == currentSustain && rMs == currentReleaseMs)
        return;
    currentAttackMs = aMs; currentDecayMs = dMs;
    currentSustain = s; currentReleaseMs = rMs;
    for (auto& v : pool)
        v.setADSR(aMs, dMs, s, rMs);
}

void VoiceManager::setQuality(int mode)
{
    const auto interp = mode <= 0 ? WavetableOscillator::Interpolation::Linear
                                  : WavetableOscillator::Interpolation::Hermite;
    for (auto& v : pool)
        v.setInterpolation(interp);
}

void VoiceManager::setAHDSR(float aMs, float hMs, float dMs, float s, float rMs)
{
    if (!std::isfinite(hMs)) hMs = 0.0f;
    hMs = std::clamp(hMs, 0.0f, 60000.0f);
    const bool holdChanged = hMs != currentHoldMs;
    currentHoldMs = hMs;
    // Reuse setADSR's change detection/storage, then push hold.
    const float pa = currentAttackMs, pd = currentDecayMs;
    const float ps = currentSustain, pr = currentReleaseMs;
    setADSR(aMs, dMs, s, rMs);
    if (holdChanged || pa != currentAttackMs || pd != currentDecayMs
        || ps != currentSustain || pr != currentReleaseMs)
        for (auto& v : pool)
            v.setAHDSR(currentAttackMs, currentHoldMs, currentDecayMs,
                       currentSustain, currentReleaseMs);
}

void VoiceManager::setEnv2AHDSR(float aMs, float hMs, float dMs, float s, float rMs)
{
    if (!std::isfinite(hMs)) hMs = 0.0f;
    hMs = std::clamp(hMs, 0.0f, 60000.0f);
    const bool holdChanged = hMs != env2HoldMs;
    env2HoldMs = hMs;
    const float pa = env2AttackMs, pd = env2DecayMs;
    const float ps = env2Sustain, pr = env2ReleaseMs;
    setEnv2ADSR(aMs, dMs, s, rMs);
    if (holdChanged || pa != env2AttackMs || pd != env2DecayMs
        || ps != env2Sustain || pr != env2ReleaseMs)
        for (auto& v : pool)
            v.setEnv2AHDSR(env2AttackMs, env2HoldMs, env2DecayMs,
                           env2Sustain, env2ReleaseMs);
}

void VoiceManager::setExtension(const TherumVoiceParamsExtension& ext)
{
    // Scalars only here; banks travel via setOscillatorBanks so a
    // per-block call never copies shared_ptrs on the audio thread.
    extension.subOctave = ext.subOctave;
    extension.subPan = ext.subPan;
    extension.noiseType = ext.noiseType;
    extension.noisePitch = ext.noisePitch;
    extension.noisePhase = ext.noisePhase;
    extension.noiseRand = ext.noiseRand;
    extension.noisePan = ext.noisePan;
    extension.oscPhaseA = ext.oscPhaseA;
    extension.oscRandA = ext.oscRandA;
    extension.oscPhaseB = ext.oscPhaseB;
    extension.oscRandB = ext.oscRandB;
    extension.filterPan = ext.filterPan;
    extension.filterMix = ext.filterMix;
    extension.env1HoldMs = ext.env1HoldMs;
    extension.glideCurve = ext.glideCurve;
    if (ext.env1HoldMs != currentHoldMs)
        setAHDSR(currentAttackMs, ext.env1HoldMs, currentDecayMs,
                 currentSustain, currentReleaseMs);
}

void VoiceManager::setOscillatorBanks(
    std::shared_ptr<const WavetableBank> bankA,
    std::shared_ptr<const WavetableBank> bankB)
{
    // Message thread: release banks retired by earlier adoptions,
    // then publish the new pair atomically for audio adoption.
    std::atomic_store(&retiredBankA, std::shared_ptr<const WavetableBank>());
    std::atomic_store(&retiredBankB, std::shared_ptr<const WavetableBank>());
    extension.bankA = bankA;
    extension.bankB = bankB;
    std::atomic_store(&pendingBankA, std::move(bankA));
    std::atomic_store(&pendingBankB, std::move(bankB));
    bankGeneration.fetch_add(1, std::memory_order_release);
}

void VoiceManager::setEnv2ADSR(float aMs, float dMs, float s, float rMs)
{
    if (!std::isfinite(aMs)) aMs = 5.0f;
    if (!std::isfinite(dMs)) dMs = 250.0f;
    if (!std::isfinite(s)) s = 0.0f;
    if (!std::isfinite(rMs)) rMs = 200.0f;
    if (aMs == env2AttackMs && dMs == env2DecayMs
        && s == env2Sustain && rMs == env2ReleaseMs)
        return;
    env2AttackMs = aMs; env2DecayMs = dMs;
    env2Sustain = s; env2ReleaseMs = rMs;
    for (auto& v : pool)
        v.setEnv2ADSR(aMs, dMs, s, rMs);
}

void VoiceManager::renderStereo(const TherumVoiceParams& paramsIn, float& outL, float& outR)
{
    drainControlEvents();
    if (deterministicMorph && (samplePosition & 31) == 0
        && morphWorkPending())
        serviceBackgroundWork();
    // Adopt published oscillator banks (audio thread, only on
    // change): voices repoint at the new immutable bank; the old
    // bank is retired, not freed here.
    if (bankGeneration.load(std::memory_order_acquire) != adoptedBankGeneration)
    {
        adoptedBankGeneration = bankGeneration.load(std::memory_order_acquire);
        auto pendA = std::atomic_load(&pendingBankA);
        auto pendB = std::atomic_load(&pendingBankB);
        if (pendA != activeBankA || pendB != activeBankB)
        {
            std::atomic_store(&retiredBankA, activeBankA);
            std::atomic_store(&retiredBankB, activeBankB);
            activeBankA = pendA;
            activeBankB = pendB;
            for (auto& v : pool)
                v.setBanks(activeBankA ? activeBankA.get() : &bank,
                           activeBankB ? activeBankB.get() : &bank);
        }
    }
    TherumVoiceParams p = paramsIn;
    // Extension merge: a non-default snapshot field wins (direct
    // DSP callers), otherwise the extension value applies (the
    // processor fills both from the same knobs each block).
    if (p.subOctave == -1) p.subOctave = extension.subOctave;
    if (p.subPan == 0.0f) p.subPan = extension.subPan;
    if (p.noiseType == 0) p.noiseType = extension.noiseType;
    if (p.noisePitch == 0.0f) p.noisePitch = extension.noisePitch;
    if (p.noisePhase == 0.0f) p.noisePhase = extension.noisePhase;
    if (p.noiseRand == 0.0f) p.noiseRand = extension.noiseRand;
    if (p.noisePan == 0.0f) p.noisePan = extension.noisePan;
    if (p.oscPhaseA == 0.0f) p.oscPhaseA = extension.oscPhaseA;
    if (p.oscRandA == 0.0f) p.oscRandA = extension.oscRandA;
    if (p.oscPhaseB == 0.0f) p.oscPhaseB = extension.oscPhaseB;
    if (p.oscRandB == 0.0f) p.oscRandB = extension.oscRandB;
    if (p.filterPan == 0.0f) p.filterPan = extension.filterPan;
    if (p.filterMix == 1.0f) p.filterMix = extension.filterMix;
    if (p.env1HoldMs == 0.0f) p.env1HoldMs = extension.env1HoldMs;
    if (p.glideCurve == 0.0f) p.glideCurve = extension.glideCurve;
    p.clampAll();
    monoMode = p.monoMode;
    p.pitchBendSemis = std::clamp(p.pitchBendSemis + pitchBendSemis, -48.0f, 48.0f);

    // Smooth continuous parameters per sample (snap on first use).
    auto smooth = [](SmoothedParameter& s, float target) {
        s.setTarget(target);
        return s.process();
    };
    p.cutoffHz = smooth(cutoffSmooth, p.cutoffHz);
    p.reso = smooth(resoSmooth, p.reso);
    p.macro1 = smooth(macroSmooth, p.macro1);
    p.macro2 = smooth(macro2Smooth, p.macro2);
    p.wtPosA = smooth(wtPosASmooth, p.wtPosA);
    p.wtPosB = smooth(wtPosBSmooth, p.wtPosB);
    p.levelA = smooth(levelASmooth, p.levelA);
    p.levelB = smooth(levelBSmooth, p.levelB);
    p.fmBA = smooth(fmSmooth, p.fmBA);
    p.ringBA = smooth(ringSmooth, p.ringBA);
    p.subLevel = smooth(subSmooth, p.subLevel);
    p.noiseLevel = smooth(noiseSmooth, p.noiseLevel);
    p.warpAmtA = smooth(warpASmooth, p.warpAmtA);
    p.warpAmtB = smooth(warpBSmooth, p.warpAmtB);
    const float delayMix = smooth(delaySmooth, p.delayMix);
    const float reverbMix = smooth(reverbSmooth, p.reverbMix);
    const float distMix = smooth(distSmooth, p.distMix);
    const float chorusMix = smooth(chorusSmooth, p.chorusMix);
    if (p.masterGainDb != cachedMasterDb)
    {
        cachedMasterDb = p.masterGainDb;
        cachedMasterLin = std::pow(10.0f, p.masterGainDb * 0.05f);
    }
    const float masterLin = smooth(masterSmooth, cachedMasterLin);

    float mixL = 0.0f, mixR = 0.0f;
    bool anyActive = false;
    for (auto& v : pool)
    {
        float l, r;
        v.renderStereo(p, l, r);
        mixL += l;
        mixR += r;
        anyActive = anyActive || v.isActive();
    }
    mixL *= masterLin;
    mixR *= masterLin;

    fx.setDistMix(distMix);
    fx.setDistDrive(p.distDrive);
    fx.setChorusMix(chorusMix);
    fx.setChorusRate(p.chorusRate);
    fx.setDelayMix(delayMix);
    fx.setDelayTimeMs(p.delayTimeMs);
    fx.setDelayFeedback(p.delayFeedback);
    fx.setReverbMix(reverbMix);
    fx.setReverbSize(p.reverbSize);
    fx.processStereo(mixL, mixR);

    // Honest tail: time for the feedback loops to decay to -60 dB.
    // Recomputed only when an FX input changes (the log/pow work
    // does not belong in every sample). The reverb term is the
    // FDN's real RT60 for the size setting.
    if (delayMix != tailKeyDelayMix || p.delayFeedback != tailKeyDelayFb
        || p.delayTimeMs != tailKeyDelayMs
        || reverbMix != tailKeyReverbMix
        || p.reverbSize != tailKeyReverbSize)
    {
        tailKeyDelayMix = delayMix;
        tailKeyDelayFb = p.delayFeedback;
        tailKeyDelayMs = p.delayTimeMs;
        tailKeyReverbMix = reverbMix;
        tailKeyReverbSize = p.reverbSize;
        fxTailSeconds = 0.0f;
        if (delayMix > 0.0f && p.delayFeedback > 0.01f)
        {
            const float repeats = std::log(0.001f) / std::log(p.delayFeedback);
            fxTailSeconds = std::max(fxTailSeconds,
                p.delayTimeMs * 0.001f * (1.0f + repeats));
        }
        else if (delayMix > 0.0f)
            fxTailSeconds = std::max(fxTailSeconds, p.delayTimeMs * 0.001f);
        if (reverbMix > 0.0f)
            fxTailSeconds = std::max(fxTailSeconds,
                FxRack::reverbRt60Seconds(p.reverbSize));
    }

    // DC blocker (~5 Hz): warp/FM/distortion patches can carry DC
    // that wastes headroom and thumps on note-off.
    dcStateL += dcCoeff * (mixL - dcStateL);
    dcStateR += dcCoeff * (mixR - dcStateR);
    if (mixL == 0.0f && std::fabs(dcStateL) < 1e-6f) dcStateL = 0.0f;
    if (mixR == 0.0f && std::fabs(dcStateR) < 1e-6f) dcStateR = 0.0f;
    if (!std::isfinite(mixL) || !std::isfinite(mixR))
    {
        // Last-resort guard: nothing upstream should produce this
        // after clampAll, but a NaN must never reach the host or
        // stick in the DC/FX state.
        mixL = std::isfinite(mixL) ? mixL : 0.0f;
        mixR = std::isfinite(mixR) ? mixR : 0.0f;
        dcStateL = dcStateR = 0.0f;
        fx.reset();
    }
    outL = limiterL.process(mixL - dcStateL);
    outR = limiterR.process(mixR - dcStateR);
    // Exact digital silence once everything has decayed below
    // audibility (-160 dBFS): no denormal tail, no DC residue.
    if (!anyActive && std::fabs(outL) < 3e-7f) { outL = 0.0f; dcStateL = 0.0f; }
    if (!anyActive && std::fabs(outR) < 3e-7f) { outR = 0.0f; dcStateR = 0.0f; }

    // Visual snapshot for the editor (triple-atomic, ~86 Hz at
    // 44.1 kHz): peaks and voice count only; publishing can never
    // block or alter the audio above.
    peakSincePublishL = std::max(peakSincePublishL, std::fabs(outL));
    peakSincePublishR = std::max(peakSincePublishR, std::fabs(outR));
    ++samplePosition;
    if (++samplesSincePublish >= 512)
    {
        samplesSincePublish = 0;
        auto& snap = visualSnapshot.writeSlot();
        snap.sequence = ++visualSequence;
        snap.samplePosition = samplePosition;
        snap.peakL = peakSincePublishL;
        snap.peakR = peakSincePublishR;
        snap.activeVoices = getActiveVoiceCount();
        visualSnapshot.publish();
        peakSincePublishL = 0.0f;
        peakSincePublishR = 0.0f;
    }
}

float VoiceManager::renderMixed(float filterCutoff, float filterReso, float macroAmount,
                                float delayMix, float reverbMix, float distMix,
                                float masterGainDb, float wtPosA, float wtPosB)
{
    TherumVoiceParams p;
    p.cutoffHz = filterCutoff;
    p.reso = filterReso;
    p.macro1 = macroAmount;
    p.delayMix = delayMix;
    p.reverbMix = reverbMix;
    p.distMix = distMix;
    p.masterGainDb = masterGainDb;
    p.wtPosA = wtPosA;
    p.wtPosB = wtPosB;
    // Historical balance/breadth for the mono path.
    p.levelA = 0.62f;
    p.levelB = 0.38f;
    p.fineB = 8.63f; // the old hardcoded x1.005 B detune, in cents
    p.uniSpreadA = 0.0f;
    p.uniSpreadB = 0.0f;
    float l, r;
    renderStereo(p, l, r);
    return l;
}

int VoiceManager::getActiveVoiceCount() const
{
    int n = 0;
    for (const auto& v : pool)
        if (v.isActive())
            ++n;
    return n;
}

float VoiceManager::getTailLengthSeconds() const
{
    float tail = fxTailSeconds;
    if (!pool.empty())
        tail = std::max(tail, pool.front().getReleaseSeconds());
    return tail;
}
