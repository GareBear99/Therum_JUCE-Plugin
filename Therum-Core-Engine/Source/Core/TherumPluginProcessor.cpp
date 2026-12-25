#include "TherumPluginProcessor.h"
#include "TherumPluginEditor.h"
#include "ParameterIDs.h"
#include "../DSP/Filters/FilterTypeChoice.h"
#include "../DSP/Oscillators/MorphChoice.h"
#include "../DSP/Utils/WavImport.h"
#include "../Preset/FactoryContent.h"
#include "../Preset/FactoryWavetables.h"
#include "../Preset/PresetIO.h"

#include <chrono>
#include <cmath>
#include <cstring>

namespace
{
    // Filter type index 7 is appended after the seven DSP types:
    // the approved "Neon Cathedral LP" (ladder core with cathedral
    // drive/resonance shaping applied in the processor).
    constexpr int kNeonCathedralIndex = 7;

    float clamp01(float x) { return TherumPerf::clampf(x, 0.0f, 1.0f); }

    // Normalized gene-space view of a patch, for genome breeding
    // and the reactor offset layer. Order = TherumPerf::kGeneLabels.
    void patchToGenes(const float* presetValues, float genes[TherumPerf::kGenomeGenes])
    {
        // presetValues are in TherumFactory::kPresetParamIds order.
        auto v = [&](const char* id) {
            for (int i = 0; i < TherumFactory::kNumPresetParams; ++i)
                if (std::strcmp(TherumFactory::kPresetParamIds[i], id) == 0)
                    return presetValues[i];
            return 0.0f;
        };
        genes[0] = clamp01(v("oscA_wtPos"));
        genes[1] = clamp01(v("oscB_wtPos"));
        genes[2] = clamp01(v("oscA_level"));
        genes[3] = clamp01(v("oscB_level"));
        genes[4] = clamp01(v("oscA_warpAmt"));
        genes[5] = clamp01(v("oscB_warpAmt"));
        genes[6] = clamp01(v("fmBA"));
        genes[7] = clamp01(v("ringBA"));
        genes[8] = clamp01(std::log(std::max(20.0f, v("filter1_cutoff")) / 20.0f)
                           / std::log(1000.0f));
        genes[9] = clamp01(v("filter1_reso"));
        genes[10] = clamp01(v("filter1_drive"));
        genes[11] = clamp01(v("sub_level"));
        genes[12] = clamp01(v("noise_level"));
        genes[13] = clamp01(v("fx_chorusMix"));
        genes[14] = clamp01(v("fx_delayMix"));
        genes[15] = clamp01(v("fx_reverbMix"));
    }
}

TherumPluginProcessor::TherumPluginProcessor()
: AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
  apvts(*this, nullptr, "THERUM_STATE", createParameterLayout())
{
    for (int i = 0; i < 4; ++i)
        envShadow[i].prepare(44100.0);
    for (int i = 0; i < 6; ++i)
    {
        lfoShadow[i].prepare(44100.0);
        lfoShadow[i].setSeed(22222u + (uint32_t) i * 7919u);
    }
    arp.prepare(44100.0);
    for (auto& h : heldNotes) h.store(0, std::memory_order_relaxed);
    for (auto& h : rawHeldNotes) h.store(0, std::memory_order_relaxed);
}

void TherumPluginProcessor::prepareToPlay(double sampleRate, int)
{
    currentSampleRate = sampleRate;
    voiceManager.prepare(sampleRate, 16);
    for (auto& e : envShadow) e.prepare(sampleRate);
    for (auto& l : lfoShadow) l.prepare(sampleRate);
    arp.prepare(sampleRate);
    post.reset();
    guardMeter.resetBlock();
    // Zero latency, honestly: the render is sample-by-sample with no
    // lookahead, no oversampling delay and no FFT block delay (the
    // spectral morph rebuilds a table, it does not delay audio).
    // Wet FX paths are delayed by design; the dry path is not. The
    // processor post stage (EQ/comp/utility) is one-pole, also
    // zero-latency.
    setLatencySamples(0);
    refreshTableBanks();
}

void TherumPluginProcessor::releaseResources() {}

// ---------------------------------------------------------------------
// MIDI pipeline: transpose -> key/scale -> arp/clip or direct voice.
// ---------------------------------------------------------------------
void TherumPluginProcessor::triggerModSources(int note, float velocity)
{
    lastNote = note;
    lastVelocity = velocity;
    randomRng ^= randomRng << 13; randomRng ^= randomRng >> 17; randomRng ^= randomRng << 5;
    randomSource = (float) ((randomRng >> 8) & 0xFFFF) / 32768.0f - 1.0f;
    for (auto& e : envShadow) e.noteOn();
    for (auto& l : lfoShadow) l.noteOn();
}

void TherumPluginProcessor::releaseModSources()
{
    for (auto& e : envShadow) e.noteOff();
}

void TherumPluginProcessor::noteOnPipeline(int rawNote, float velocity)
{
    if (rawNote >= 0 && rawNote < 128)
        rawHeldNotes[(size_t) rawNote].store(1, std::memory_order_relaxed);
    int note = rawNote + (int) raw(TherumParams::transpose);
    note = TherumPerf::quantizeToScale(note, (int) raw(TherumParams::key_root),
                                       (int) raw(TherumParams::scale_mode));
    note = std::clamp(note, 0, 127);
    if (heldNotes[(size_t) note].load(std::memory_order_relaxed) == 0)
        ++heldNoteCount;
    heldNotes[(size_t) note].store(1, std::memory_order_relaxed);

    // Poly limit: steal the oldest pipeline note beyond the limit
    // (voice pool itself is always 16; this is the musical limit).
    const int polyLimit = std::clamp((int) raw(TherumParams::poly_count), 1, 16);
    if ((int) raw(TherumParams::voice_mode) == 0 && heldNoteCount > polyLimit)
    {
        for (int n = 0; n < 128; ++n)
            if (heldNotes[(size_t) n].load(std::memory_order_relaxed) && n != note)
            {
                heldNotes[(size_t) n].store(0, std::memory_order_relaxed);
                --heldNoteCount;
                arp.noteOff(n);
                voiceManager.noteOff(n);
                break;
            }
    }

    triggerModSources(note, velocity);
    if (arp.enabled || arp.clipEnabled)
        arp.noteOn(note, velocity);
    else
        voiceManager.noteOn(note, velocity);
}

void TherumPluginProcessor::noteOffPipeline(int rawNote)
{
    if (rawNote >= 0 && rawNote < 128)
        rawHeldNotes[(size_t) rawNote].store(0, std::memory_order_relaxed);
    int note = rawNote + (int) raw(TherumParams::transpose);
    note = TherumPerf::quantizeToScale(note, (int) raw(TherumParams::key_root),
                                       (int) raw(TherumParams::scale_mode));
    note = std::clamp(note, 0, 127);
    if (heldNotes[(size_t) note].load(std::memory_order_relaxed))
    {
        heldNotes[(size_t) note].store(0, std::memory_order_relaxed);
        --heldNoteCount;
    }
    if (arp.enabled || arp.clipEnabled)
        arp.noteOff(note);
    else
        voiceManager.noteOff(note);
    if (heldNoteCount <= 0)
    {
        heldNoteCount = 0;
        releaseModSources();
    }
}

void TherumPluginProcessor::allNotesOffPipeline()
{
    for (auto& h : heldNotes) h.store(0, std::memory_order_relaxed);
    for (auto& h : rawHeldNotes) h.store(0, std::memory_order_relaxed);
    heldNoteCount = 0;
    arp.allNotesOff();
    arp.clearSounding();
    voiceManager.allNotesOff();
    releaseModSources();
}

bool TherumPluginProcessor::isNoteHeld(int note) const
{
    return note >= 0 && note < 128 && rawHeldNotes[(size_t) note].load(std::memory_order_relaxed) != 0;
}

void TherumPluginProcessor::handleMidiMessage(const juce::MidiMessage& msg)
{
    if (msg.isNoteOn())
        noteOnPipeline(msg.getNoteNumber(), (float) msg.getFloatVelocity());
    else if (msg.isNoteOff())
        noteOffPipeline(msg.getNoteNumber());
    else if (msg.isPitchWheel())
        hostBendSemis = (float) (msg.getPitchWheelValue() - 8192) / 8192.0f
                      * raw(TherumParams::bend_range);
    else if (msg.isSustainPedalOn())
        voiceManager.setSustainPedal(true);
    else if (msg.isSustainPedalOff())
        voiceManager.setSustainPedal(false);
    else if (msg.isController() && msg.getControllerNumber() == 1)
        modWheel = (float) msg.getControllerValue() / 127.0f;
    else if (msg.isController() && msg.getControllerNumber() == 121)
    {
        // Reset All Controllers: bend, wheel and pedal back to rest.
        modWheel = 0.0f;
        hostBendSemis = 0.0f;
        editorBendAtomic.store(0.0f);
        voiceManager.setSustainPedal(false);
    }
    else if (msg.isAllNotesOff() || msg.isAllSoundOff())
        allNotesOffPipeline();
    // Aftertouch / MPE per-note data are not consumed yet; MIDI is
    // omni-channel. Pitch bend range is the bend_range parameter.
}

// Editor keyboard / wheels enter through a lock-free ring so the
// message thread can never stall the audio thread.
void TherumPluginProcessor::editorNoteOn(int note, float velocity)
{
    // SPSC control ring (slice A transport): full = drop, never block.
    voiceManager.pushControlEvent(
        therum::transport::ControlEvent::noteOn(note, velocity));
}
void TherumPluginProcessor::editorNoteOff(int note)
{
    voiceManager.pushControlEvent(
        therum::transport::ControlEvent::noteOff(note));
}
void TherumPluginProcessor::publishAnimationState(double phaseSeconds, int page,
                                                  int width, int height, bool editorOpen)
{
    // Deca pointer swap: the editor publishes animation state; the
    // audio thread never reads it, so editor open/closed/resized/
    // stalled renders stay bit-identical.
    auto& swap = voiceManager.animationSwap();
    auto& slot = swap.writeSlot();
    slot.sequence = ++animationSequence;
    slot.phaseSeconds = phaseSeconds;
    slot.wtPosA = raw(TherumParams::oscA_wtPos);
    slot.wtPosB = raw(TherumParams::oscB_wtPos);
    slot.macro1 = raw(TherumParams::macro1);
    slot.macro2 = raw(TherumParams::macro2);
    slot.page = page;
    slot.width = width;
    slot.height = height;
    slot.editorOpen = editorOpen;
    swap.publish();
}
void TherumPluginProcessor::editorPitchBend(float semis)
{
    editorBendAtomic.store(semis, std::memory_order_relaxed);
}
void TherumPluginProcessor::editorModWheel(float value01)
{
    editorModAtomic.store(clamp01(value01), std::memory_order_relaxed);
}

// ---------------------------------------------------------------------
// Audio rendering.
// ---------------------------------------------------------------------
void TherumPluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    const auto blockStart = std::chrono::steady_clock::now();
    buffer.clear();
    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();

    // Host tempo for sync/arp; manual tempo_bpm is the fallback.
    currentBpm = raw(TherumParams::tempo_bpm);
    hostPlaying = false;
    if (auto* playHead = getPlayHead())
        if (auto position = playHead->getPosition())
        {
            if (auto bpm = position->getBpm())
                if (*bpm > 20.0 && *bpm < 400.0)
                    currentBpm = *bpm;
            hostPlaying = position->getIsPlaying();
        }

    // Editor notes land at the block start via the SPSC control
    // ring, same pipeline as host MIDI.
    {
        therum::transport::ControlEvent e;
        while (voiceManager.popControlEvent(e))
        {
            if (e.type == therum::transport::ControlEvent::Type::NoteOn)
                noteOnPipeline(e.note, e.velocity);
            else if (e.type == therum::transport::ControlEvent::Type::NoteOff)
                noteOffPipeline(e.note);
            else if (e.type == therum::transport::ControlEvent::Type::AllNotesOff)
                allNotesOffPipeline();
            else if (e.type == therum::transport::ControlEvent::Type::SustainPedal)
                voiceManager.setSustainPedal(e.velocity > 0.5f);
        }
    }
    // Deterministic spectral morph in host offline bounce; the
    // background worker serves realtime rendering. On the
    // transition, prime+service synchronously so adoption timing
    // cannot depend on the worker race or host block size.
    if (isNonRealtime() != voiceManager.getDeterministicMorph())
    {
        voiceManager.setDeterministicMorph(isNonRealtime());
        if (isNonRealtime())
            voiceManager.primeMorphAndService(raw(TherumParams::oscA_wtPos),
                                              raw(TherumParams::oscB_wtPos));
    }
    const float editorMod = editorModAtomic.load(std::memory_order_relaxed);
    if (editorMod >= 0.0f)
        modWheel = editorMod;
    editorBendSemis = editorBendAtomic.load(std::memory_order_relaxed);

    // ---- structural settings (once per block) ----------------------
    const int filterIndex = (int) raw(TherumParams::filter1_type);
    const bool cathedral = filterIndex == kNeonCathedralIndex;
    voiceManager.setFilterType(cathedral ? TherumFilterType::Ladder
                                         : TherumFilterChoice::typeFromIndex(filterIndex));
    voiceManager.setAHDSR(raw(TherumParams::env1_attack), raw(TherumParams::env1_hold),
                          raw(TherumParams::env1_decay), raw(TherumParams::env1_sustain),
                          raw(TherumParams::env1_release));
    voiceManager.setEnv2AHDSR(raw(TherumParams::env2_attack), raw(TherumParams::env2_hold),
                              raw(TherumParams::env2_decay), raw(TherumParams::env2_sustain),
                              raw(TherumParams::env2_release));
    voiceManager.setMorphA(TherumMorphChoice::modeFromIndex((int) raw(TherumParams::oscA_morphMode)),
                           TherumMorphChoice::phaseFromIndex((int) raw(TherumParams::oscA_morphPhase)));
    voiceManager.setMorphB(TherumMorphChoice::modeFromIndex((int) raw(TherumParams::oscB_morphMode)),
                           TherumMorphChoice::phaseFromIndex((int) raw(TherumParams::oscB_morphPhase)));
    voiceManager.setQuality((int) raw(TherumParams::qualityMode));
    voiceManager.setPitchBendSemitones(hostBendSemis + editorBendSemis);
    voiceManager.setMonoMode((int) raw(TherumParams::voice_mode) >= 1);

    // ---- performance engine configuration --------------------------
    envShadow[0].setAHDSR(raw(TherumParams::env1_attack), raw(TherumParams::env1_hold),
                          raw(TherumParams::env1_decay), raw(TherumParams::env1_sustain),
                          raw(TherumParams::env1_release));
    envShadow[1].setAHDSR(raw(TherumParams::env2_attack), raw(TherumParams::env2_hold),
                          raw(TherumParams::env2_decay), raw(TherumParams::env2_sustain),
                          raw(TherumParams::env2_release));
    envShadow[2].setAHDSR(raw(TherumParams::env3_attack), raw(TherumParams::env3_hold),
                          raw(TherumParams::env3_decay), raw(TherumParams::env3_sustain),
                          raw(TherumParams::env3_release));
    envShadow[3].setAHDSR(raw(TherumParams::env4_attack), raw(TherumParams::env4_hold),
                          raw(TherumParams::env4_decay), raw(TherumParams::env4_sustain),
                          raw(TherumParams::env4_release));

    const char* lfoRateIds[5] = { TherumParams::lfo2_rate, TherumParams::lfo3_rate,
                                  TherumParams::lfo4_rate, TherumParams::lfo5_rate,
                                  TherumParams::lfo6_rate };
    const char* lfoShapeIds[5] = { TherumParams::lfo2_shape, TherumParams::lfo3_shape,
                                   TherumParams::lfo4_shape, TherumParams::lfo5_shape,
                                   TherumParams::lfo6_shape };
    const char* lfoSyncIds[6] = { TherumParams::lfo1_sync, TherumParams::lfo2_sync,
                                  TherumParams::lfo3_sync, TherumParams::lfo4_sync,
                                  TherumParams::lfo5_sync, TherumParams::lfo6_sync };
    const char* lfoPhaseIds[6] = { TherumParams::lfo1_phase, TherumParams::lfo2_phase,
                                   TherumParams::lfo3_phase, TherumParams::lfo4_phase,
                                   TherumParams::lfo5_phase, TherumParams::lfo6_phase };
    const char* lfoDelayIds[6] = { TherumParams::lfo1_delay, TherumParams::lfo2_delay,
                                   TherumParams::lfo3_delay, TherumParams::lfo4_delay,
                                   TherumParams::lfo5_delay, TherumParams::lfo6_delay };
    const char* lfoRiseIds[6] = { TherumParams::lfo1_rise, TherumParams::lfo2_rise,
                                  TherumParams::lfo3_rise, TherumParams::lfo4_rise,
                                  TherumParams::lfo5_rise, TherumParams::lfo6_rise };
    const char* lfoSmoothIds[6] = { TherumParams::lfo1_smooth, TherumParams::lfo2_smooth,
                                    TherumParams::lfo3_smooth, TherumParams::lfo4_smooth,
                                    TherumParams::lfo5_smooth, TherumParams::lfo6_smooth };
    for (int i = 0; i < 6; ++i)
    {
        auto& lfo = lfoShadow[i];
        lfo.shape = i == 0 ? (int) raw(TherumParams::lfo_shape)
                           : (int) raw(lfoShapeIds[i - 1]);
        const int sync = (int) raw(lfoSyncIds[i]);
        const double syncHz = TherumPerf::syncRateHz(sync, currentBpm);
        lfo.rateHz = syncHz > 0.0 ? (float) syncHz
                                  : (i == 0 ? raw(TherumParams::lfo_rate)
                                            : raw(lfoRateIds[i - 1]));
        lfo.phase0 = raw(lfoPhaseIds[i]);
        lfo.delayMs = raw(lfoDelayIds[i]);
        lfo.riseMs = raw(lfoRiseIds[i]);
        lfo.smoothMs = raw(lfoSmoothIds[i]);
    }
    // LFO 1 / ENV 2 fixed routings stay on the legacy per-voice path
    // (bit-identical at defaults) until a completion control asks
    // for the processor shadow: sync/phase/delay/rise/smooth for
    // LFO 1, hold for ENV 2.
    const bool lfo1Takeover = (int) raw(TherumParams::lfo1_sync) != 0
        || raw(TherumParams::lfo1_phase) > 0.0f || raw(TherumParams::lfo1_delay) > 0.0f
        || raw(TherumParams::lfo1_rise) > 0.0f || raw(TherumParams::lfo1_smooth) > 0.0f;
    const bool env2Takeover = raw(TherumParams::env2_hold) > 0.0f;

    // Arp/clip configuration + on/off transitions that never hang.
    const bool arpActiveNow = raw(TherumParams::arp_on) > 0.5f
                           || raw(TherumParams::clip_on) > 0.5f;
    if (arpActiveNow && ! arpWasActive)
    {
        for (int n = 0; n < 128; ++n)
            if (heldNotes[(size_t) n].load(std::memory_order_relaxed))
            {
                voiceManager.noteOff(n);
                arp.noteOn(n, lastVelocity > 0.0f ? lastVelocity : 0.8f);
            }
    }
    else if (! arpActiveNow && arpWasActive)
    {
        int sounding[32];
        const int count = arp.soundingNotes(sounding, 32);
        for (int i = 0; i < count; ++i)
            voiceManager.noteOff(sounding[i]);
        arp.clearSounding();
        arp.allNotesOff();
        for (int n = 0; n < 128; ++n)
            if (heldNotes[(size_t) n].load(std::memory_order_relaxed))
                voiceManager.noteOn(n, lastVelocity > 0.0f ? lastVelocity : 0.8f);
    }
    arpWasActive = arpActiveNow;
    arp.enabled = raw(TherumParams::arp_on) > 0.5f;
    arp.clipEnabled = raw(TherumParams::clip_on) > 0.5f;
    arp.mode = (int) raw(TherumParams::arp_mode);
    arp.division = (int) raw(TherumParams::arp_rate);
    arp.gate = raw(TherumParams::arp_gate);
    arp.octaves = (int) raw(TherumParams::arp_octaves);
    arp.swing = raw(TherumParams::swing);
    arp.bpm = currentBpm;
    {
        const char* stepIds[8] = { TherumParams::clip_step1, TherumParams::clip_step2,
                                   TherumParams::clip_step3, TherumParams::clip_step4,
                                   TherumParams::clip_step5, TherumParams::clip_step6,
                                   TherumParams::clip_step7, TherumParams::clip_step8 };
        for (int i = 0; i < 8; ++i)
            arp.clipSteps[i] = raw(stepIds[i]) > 0.5f;
    }

    // Matrix slots.
    TherumPerf::MatrixSlot slots[TherumPerf::kMatrixSlots];
    for (int i = 0; i < TherumPerf::kMatrixSlots; ++i)
    {
        slots[i].source = (int) raw(TherumParams::matrixSourceId(i + 1));
        slots[i].dest = (int) raw(TherumParams::matrixDestId(i + 1));
        slots[i].depth = raw(TherumParams::matrixDepthId(i + 1));
    }

    // ---- base voice parameters --------------------------------------
    TherumVoiceParams base;
    base.masterGainDb = raw(TherumParams::masterGain);
    base.wtPosA = raw(TherumParams::oscA_wtPos);
    base.wtPosB = raw(TherumParams::oscB_wtPos);
    base.levelA = raw(TherumParams::oscA_on) > 0.5f ? raw(TherumParams::oscA_level) : 0.0f;
    base.levelB = raw(TherumParams::oscB_on) > 0.5f ? raw(TherumParams::oscB_level) : 0.0f;
    // Historical detune params are 0..1: unison detune spread in
    // cents (0..50), so the old default 0.10 = 5 cents.
    base.uniDetuneA = raw(TherumParams::oscA_detune) * 50.0f;
    base.uniDetuneB = raw(TherumParams::oscB_detune) * 50.0f;
    base.fineA = raw(TherumParams::oscA_semi) * 100.0f + raw(TherumParams::oscA_fine);
    base.fineB = raw(TherumParams::oscB_semi) * 100.0f + raw(TherumParams::oscB_fine);
    base.octaveA = (int) raw(TherumParams::oscA_octave);
    base.octaveB = (int) raw(TherumParams::oscB_octave);
    base.panA = raw(TherumParams::oscA_pan);
    base.panB = raw(TherumParams::oscB_pan);
    base.unisonA = (int) raw(TherumParams::oscA_unison);
    base.unisonB = (int) raw(TherumParams::oscB_unison);
    base.uniSpreadA = raw(TherumParams::oscA_uniSpread);
    base.uniSpreadB = raw(TherumParams::oscB_uniSpread);
    base.warpModeA = (int) raw(TherumParams::oscA_warpMode);
    base.warpModeB = (int) raw(TherumParams::oscB_warpMode);
    base.warpAmtA = raw(TherumParams::oscA_warpAmt);
    base.warpAmtB = raw(TherumParams::oscB_warpAmt);
    base.fmBA = raw(TherumParams::fmBA);
    base.ringBA = raw(TherumParams::ringBA);
    base.subLevel = raw(TherumParams::sub_on) > 0.5f
                  && raw(TherumParams::filter1_routeS) > 0.5f
                  ? raw(TherumParams::sub_level) : 0.0f;
    base.noiseLevel = raw(TherumParams::noise_on) > 0.5f
                    && raw(TherumParams::filter1_routeN) > 0.5f
                    ? raw(TherumParams::noise_level) : 0.0f;
    // Routing A/B off silences that oscillator's filtered path
    // (there is no parallel dry path in the voice yet; see the DSP
    // interface header). Filter power off opens the filter fully.
    if (raw(TherumParams::filter1_routeA) < 0.5f) base.levelA = 0.0f;
    if (raw(TherumParams::filter1_routeB) < 0.5f) base.levelB = 0.0f;
    const bool filterOn = raw(TherumParams::filter1_on) > 0.5f;
    base.cutoffHz = filterOn ? raw(TherumParams::filter1_cutoff) : 20000.0f;
    base.reso = filterOn ? raw(TherumParams::filter1_reso) : 0.1f;
    base.drive = filterOn ? raw(TherumParams::filter1_drive) : 0.0f;
    base.keytrack = raw(TherumParams::filter1_keytrack);
    if (cathedral && filterOn)
    {
        // Neon Cathedral LP: ladder core, resonance lifted, gentle
        // drive floor, cutoff pulled into the cathedral body.
        base.reso = clamp01(base.reso + 0.18f);
        base.drive = clamp01(base.drive + 0.12f);
        base.cutoffHz = TherumPerf::clampf(base.cutoffHz * 0.82f, 20.0f, 20000.0f, base.cutoffHz);
    }
    TherumPerf::applyDest(base, TherumPerf::DstFilterFat, raw(TherumParams::filter1_fat));
    base.env2ToCutoff = env2Takeover ? 0.0f : raw(TherumParams::env2_toCutoff);
    base.env2ToWtA = env2Takeover ? 0.0f : raw(TherumParams::env2_toWtA);
    base.lfoRateHz = raw(TherumParams::lfo_rate);
    base.lfoShape = (int) raw(TherumParams::lfo_shape);
    base.lfoToCutoff = lfo1Takeover ? 0.0f : raw(TherumParams::lfo_toCutoff);
    base.lfoToWtA = lfo1Takeover ? 0.0f : raw(TherumParams::lfo_toWtA);
    base.lfoToWtB = lfo1Takeover ? 0.0f : raw(TherumParams::lfo_toWtB);
    // Mod wheel adds vibrato on top of the LFO pitch depth.
    base.lfoToPitch = (lfo1Takeover ? 0.0f : raw(TherumParams::lfo_toPitch))
                    + modWheel * 50.0f;
    base.velToCutoff = raw(TherumParams::vel_toCutoff);
    base.macro1 = raw(TherumParams::macro1);
    base.macro2 = raw(TherumParams::macro2);
    const int voiceMode = (int) raw(TherumParams::voice_mode);
    base.monoMode = voiceMode >= 1;
    // Glide curve shapes the per-sample glide in the voice
    // (extension field); Legato keeps a minimum glide so phrases
    // connect.
    const float curve = raw(TherumParams::glide_curve);
    base.glideMs = raw(TherumParams::glide_ms);
    base.glideCurve = curve;
    if (voiceMode == 2)
        base.glideMs = std::max(base.glideMs, 30.0f);
    base.distMix = raw(TherumParams::fx_distOn) > 0.5f ? raw(TherumParams::fx_distMix) : 0.0f;
    base.distDrive = raw(TherumParams::fx_distDrive);
    base.chorusMix = raw(TherumParams::fx_chorusOn) > 0.5f
                   ? clamp01(raw(TherumParams::fx_chorusMix)
                             * (0.4f + raw(TherumParams::fx_chorusDepth) * 1.2f)) : 0.0f;
    base.chorusRate = raw(TherumParams::fx_chorusRate);
    base.delayMix = raw(TherumParams::fx_delayOn) > 0.5f ? raw(TherumParams::fx_delayMix) : 0.0f;
    base.delayTimeMs = raw(TherumParams::fx_delayTime);
    base.delayFeedback = raw(TherumParams::fx_delayFeedback);
    base.reverbMix = raw(TherumParams::fx_reverbOn) > 0.5f ? raw(TherumParams::fx_reverbMix) : 0.0f;
    base.reverbSize = clamp01(raw(TherumParams::fx_reverbSize)
                              * (0.5f + raw(TherumParams::fx_reverbDecay)));

    // DSP extension scalars (banks are set on the message thread).
    dspExtension.subOctave = (int) raw(TherumParams::sub_octave);
    dspExtension.subPan = raw(TherumParams::sub_pan);
    dspExtension.noiseType = (int) raw(TherumParams::noise_type);
    dspExtension.noisePitch = raw(TherumParams::noise_pitch);
    dspExtension.noisePhase = raw(TherumParams::noise_phase);
    dspExtension.noiseRand = raw(TherumParams::noise_rand);
    dspExtension.noisePan = raw(TherumParams::noise_pan);
    dspExtension.oscPhaseA = raw(TherumParams::oscA_phase);
    dspExtension.oscRandA = raw(TherumParams::oscA_rand);
    dspExtension.oscPhaseB = raw(TherumParams::oscB_phase);
    dspExtension.oscRandB = raw(TherumParams::oscB_rand);
    dspExtension.filterPan = raw(TherumParams::filter1_pan);
    dspExtension.filterMix = raw(TherumParams::filter1_mix);
    dspExtension.env1HoldMs = raw(TherumParams::env1_hold);
    dspExtension.glideCurve = curve;
    // Consume the DSP interface: scalars every block; banks are
    // published from refreshTableBanks() on the message thread and
    // adopted by the audio thread on generation change.
    voiceManager.setExtension(dspExtension);
    base.subOctave = dspExtension.subOctave;
    base.subPan = dspExtension.subPan;
    base.noiseType = dspExtension.noiseType;
    base.noisePitch = dspExtension.noisePitch;
    base.noisePhase = dspExtension.noisePhase;
    base.noiseRand = dspExtension.noiseRand;
    base.noisePan = dspExtension.noisePan;
    base.oscPhaseA = dspExtension.oscPhaseA;
    base.oscRandA = dspExtension.oscRandA;
    base.oscPhaseB = dspExtension.oscPhaseB;
    base.oscRandB = dspExtension.oscRandB;
    base.filterPan = dspExtension.filterPan;
    base.filterMix = dspExtension.filterMix;
    base.env1HoldMs = dspExtension.env1HoldMs;
    // Oscillator engines + their parameter surface.
    base.engineA = (int) raw(TherumParams::oscA_engine);
    base.engineB = (int) raw(TherumParams::oscB_engine);
    base.grainSizeMs = raw(TherumParams::grain_size);
    base.grainDensity = raw(TherumParams::grain_density);
    base.grainSpray = raw(TherumParams::grain_spray);
    base.spectralBrightness = raw(TherumParams::spectral_brightness);
    base.spectralTilt = raw(TherumParams::spectral_tilt);
    // Per-voice ENV 3/4 + LFO 2-6 configuration and matrix slots:
    // voices apply per-voice destinations themselves; the
    // processor applies only global destinations below.
    base.env3A = raw(TherumParams::env3_attack);
    base.env3H = raw(TherumParams::env3_hold);
    base.env3D = raw(TherumParams::env3_decay);
    base.env3S = raw(TherumParams::env3_sustain);
    base.env3R = raw(TherumParams::env3_release);
    base.env4A = raw(TherumParams::env4_attack);
    base.env4H = raw(TherumParams::env4_hold);
    base.env4D = raw(TherumParams::env4_decay);
    base.env4S = raw(TherumParams::env4_sustain);
    base.env4R = raw(TherumParams::env4_release);
    for (int i = 0; i < 5; ++i)
    {
        auto& cfg = base.lfo2to6[(size_t) i];
        cfg.rateHz = lfoShadow[i + 1].rateHz; // sync already resolved
        cfg.shape = lfoShadow[i + 1].shape;
        cfg.phase = lfoShadow[i + 1].phase0;
        cfg.delayMs = lfoShadow[i + 1].delayMs;
        cfg.riseMs = lfoShadow[i + 1].riseMs;
        cfg.smoothMs = lfoShadow[i + 1].smoothMs;
    }
    for (int i = 0; i < TherumPerf::kMatrixSlots; ++i)
        base.matrix[(size_t) i] = { slots[i].source, slots[i].dest, slots[i].depth };

    // Reactor / matrix source base values.
    TherumPerf::SourceValues sources;
    sources.macro[0] = raw(TherumParams::macro1);
    sources.macro[1] = raw(TherumParams::macro2);
    sources.macro[2] = raw(TherumParams::macro3);
    sources.macro[3] = raw(TherumParams::macro4);
    sources.macro[4] = raw(TherumParams::macro5);
    sources.macro[5] = raw(TherumParams::macro6);
    sources.macro[6] = raw(TherumParams::macro7);
    sources.macro[7] = raw(TherumParams::macro8);
    sources.velocity = lastVelocity;
    sources.note = TherumPerf::clampf((lastNote - 60) / 24.0f, -1.0f, 1.0f);
    sources.modWheel = modWheel;
    sources.pitchBend = TherumPerf::clampf(
        (hostBendSemis + editorBendSemis)
            / std::max(1.0f, raw(TherumParams::bend_range)), -1.0f, 1.0f);
    sources.random = randomSource;
    for (int m = 0; m < 8; ++m)
        base.macroVals[(size_t) m] = sources.macro[m];
    base.modWheelVal = modWheel;
    base.randomVal = randomSource;

    const bool reactorOn = raw(TherumParams::reactor_on) > 0.5f;
    float currentGenes[TherumPerf::kGenomeGenes] {};
    const TherumPerf::Genome genome = genomes[genomeActive.load(std::memory_order_acquire)];
    if (reactorOn && genome.valid)
    {
        // Live patch in gene space, from the base parameters.
        currentGenes[0] = base.wtPosA;  currentGenes[1] = base.wtPosB;
        currentGenes[2] = base.levelA;  currentGenes[3] = base.levelB;
        currentGenes[4] = base.warpAmtA; currentGenes[5] = base.warpAmtB;
        currentGenes[6] = base.fmBA;    currentGenes[7] = base.ringBA;
        currentGenes[8] = clamp01(std::log(std::max(20.0f, base.cutoffHz) / 20.0f)
                                  / std::log(1000.0f));
        currentGenes[9] = base.reso;    currentGenes[10] = base.drive;
        currentGenes[11] = base.subLevel; currentGenes[12] = base.noiseLevel;
        currentGenes[13] = base.chorusMix; currentGenes[14] = base.delayMix;
        currentGenes[15] = base.reverbMix;
    }

    // Post stage settings.
    const bool eqOn = raw(TherumParams::fx_eqOn) > 0.5f;
    const float eqLowDb = eqOn ? raw(TherumParams::fx_eqLow) : 0.0f;
    const float eqMidDb = eqOn ? raw(TherumParams::fx_eqMid) : 0.0f;
    const float eqHighDb = eqOn ? raw(TherumParams::fx_eqHigh) : 0.0f;
    const bool eqActive = eqLowDb != 0.0f || eqMidDb != 0.0f || eqHighDb != 0.0f;
    const float compAmount = raw(TherumParams::fx_compOn) > 0.5f
                           ? raw(TherumParams::fx_compAmount) : 0.0f;
    const bool utilOn = raw(TherumParams::fx_utilOn) > 0.5f;
    const float utilGainDb = utilOn ? raw(TherumParams::fx_utilGain) : 0.0f;
    const float utilPan = utilOn ? raw(TherumParams::fx_utilPan) : 0.0f;
    const bool utilMono = utilOn && raw(TherumParams::fx_utilMono) > 0.5f;
    // Filter PAN now pans the filtered signal inside the voice;
    // the post balance carries utility pan only.
    const float filterPan = 0.0f;
    // Tone knobs: post high-shelf scaled by the module's mix, so
    // TONE brightens/darkens in proportion to how much of that
    // module is in the sound (in-rack tone is a DSP-slice refinement).
    const float toneDb = (raw(TherumParams::fx_distOn) > 0.5f
                            ? (raw(TherumParams::fx_distTone) - 0.5f) * 12.0f
                              * raw(TherumParams::fx_distMix) : 0.0f)
                       + (raw(TherumParams::fx_delayOn) > 0.5f
                            ? (raw(TherumParams::fx_delayTone) - 0.5f) * 12.0f
                              * raw(TherumParams::fx_delayMix) : 0.0f);

    // Post-stage coefficients are constant within a block; compute
    // them once, never per sample.
    const float eqLpCoef = 1.0f - std::exp(-6.2831853f * 200.0f / (float) currentSampleRate);
    const float eqHpCoef = 1.0f - std::exp(-6.2831853f * 4000.0f / (float) currentSampleRate);
    const float eqLowGain = std::pow(10.0f, eqLowDb / 20.0f);
    const float eqMidGain = std::pow(10.0f, eqMidDb / 20.0f);
    const float eqHighGain = std::pow(10.0f, eqHighDb / 20.0f);
    const float toneHpCoef = 1.0f - std::exp(-6.2831853f * 3000.0f / (float) currentSampleRate);
    const float toneGain = std::pow(10.0f, toneDb / 20.0f) - 1.0f;
    const float compAttack = 1.0f - std::exp(-1.0f / (0.003f * (float) currentSampleRate));
    const float compRelease = 1.0f - std::exp(-1.0f / (0.120f * (float) currentSampleRate));
    const float utilGain = std::pow(10.0f, utilGainDb / 20.0f);
    const float panAngle = (TherumPerf::clampf(filterPan + utilPan, -1.0f, 1.0f) + 1.0f)
                         * 0.78539816f;
    const float panGainL = std::cos(panAngle) * 1.41421356f;
    const float panGainR = std::sin(panAngle) * 1.41421356f;
    const bool panActive = (filterPan + utilPan) != 0.0f;

    auto postSample = [&](float& l, float& r) {
        if (eqActive)
        {
            const float lpCoef = eqLpCoef;
            const float hpCoef = eqHpCoef;
            float in[2] = { l, r };
            for (int ch = 0; ch < 2; ++ch)
            {
                post.lpState[ch] += (in[ch] - post.lpState[ch]) * lpCoef;
                post.hpState[ch] += (in[ch] - post.hpState[ch]) * hpCoef;
                const float low = post.lpState[ch];
                const float high = in[ch] - post.hpState[ch];
                const float mid = in[ch] - low - high;
                in[ch] = low * eqLowGain + mid * eqMidGain + high * eqHighGain;
            }
            l = in[0]; r = in[1];
        }
        if (toneDb != 0.0f)
        {
            const float hpCoef = toneHpCoef;
            float in[2] = { l, r };
            for (int ch = 0; ch < 2; ++ch)
            {
                post.toneState[ch] += (in[ch] - post.toneState[ch]) * hpCoef;
                const float high = in[ch] - post.toneState[ch];
                in[ch] += high * toneGain;
            }
            l = in[0]; r = in[1];
        }
        if (compAmount > 0.0f)
        {
            const float level = std::max(std::abs(l), std::abs(r));
            const float attack = compAttack;
            const float release = compRelease;
            post.compEnv += (level - post.compEnv) * (level > post.compEnv ? attack : release);
            const float threshold = 0.125f; // -18 dBFS
            if (post.compEnv > threshold)
            {
                const float ratio = 1.0f + compAmount * 9.0f;
                const float overDb = 20.0f * std::log10(post.compEnv / threshold);
                const float reductionDb = overDb * (1.0f - 1.0f / ratio);
                const float gain = std::pow(10.0f, -reductionDb / 20.0f)
                                 * (1.0f + compAmount * 0.5f); // makeup
                l *= gain; r *= gain;
            }
        }
        if (utilMono)
        {
            const float m = 0.5f * (l + r);
            l = m; r = m;
        }
        if (panActive)
        {
            // Equal-power balance (filter PAN + utility pan).
            l *= panGainL;
            r *= panGainR;
        }
        if (utilGainDb != 0.0f)
        {
            l *= utilGain; r *= utilGain;
        }
    };

    // Sample-accurate rendering: MIDI events and arp steps land on
    // their exact sample; modulation is evaluated per sample.
    TherumPerf::VisualState visual;
    // Cache every parameter the per-sample loop needs: raw() is a
    // string-keyed APVTS lookup and must never run per sample.
    const float env2ToCutoff = raw(TherumParams::env2_toCutoff);
    const float env2ToWtA = raw(TherumParams::env2_toWtA);
    const float lfoToCutoff = raw(TherumParams::lfo_toCutoff);
    const float lfoToWtA = raw(TherumParams::lfo_toWtA);
    const float lfoToWtB = raw(TherumParams::lfo_toWtB);
    const float lfoToPitch = raw(TherumParams::lfo_toPitch);
    const float noteToReso = raw(TherumParams::note_toReso);
    const float reactorAmount = raw(TherumParams::reactor_amount);
    const float reactorOrbit = raw(TherumParams::reactor_orbit);
    const float reactorWarp = raw(TherumParams::reactor_warp);
    const float reactorWtA = raw(TherumParams::reactor_wtA);
    const float reactorWtB = raw(TherumParams::reactor_wtB);
    auto renderRange = [&](int from, int to) {
        for (int i = from; i < to; ++i)
        {
            if (arpActiveNow)
            {
                TherumPerf::ArpEvent events[2];
                const int count = arp.tick(events);
                for (int e = 0; e < count; ++e)
                {
                    if (events[e].note == -2 && events[e].noteOn)
                    {
                        for (int c = 0; c < arp.chordCount; ++c)
                            voiceManager.noteOn(arp.chordNotes[(size_t) c], events[e].velocity);
                    }
                    else if (events[e].note == -2 && events[e].noteOff)
                    {
                        for (int c = 0; c < arp.chordCount; ++c)
                            voiceManager.noteOff(arp.chordNotes[(size_t) c]);
                    }
                    else if (events[e].noteOn)
                        voiceManager.noteOn(events[e].note, events[e].velocity);
                    else if (events[e].noteOff)
                        voiceManager.noteOff(events[e].note);
                }
            }

            for (int e = 0; e < 4; ++e)
                sources.env[e] = envShadow[e].process();
            for (int l = 0; l < 6; ++l)
                sources.lfo[l] = lfoShadow[l].process();

            // Note-derived sources update per sample (a note-on
            // mid-block must not wait for the next block, and the
            // render must not depend on host block size).
            sources.velocity = lastVelocity;
            sources.note = TherumPerf::clampf((lastNote - 60) / 24.0f, -1.0f, 1.0f);
            sources.random = randomSource;
            TherumVoiceParams vp = base;
            vp.randomVal = randomSource;
            vp.modWheelVal = modWheel;
            if (env2Takeover)
            {
                TherumPerf::applyDest(vp, TherumPerf::DstCutoff,
                    sources.env[1] * env2ToCutoff * 0.25f);
                TherumPerf::applyDest(vp, TherumPerf::DstWtA,
                    sources.env[1] * env2ToWtA);
            }
            if (lfo1Takeover)
            {
                TherumPerf::applyDest(vp, TherumPerf::DstCutoff,
                    sources.lfo[0] * lfoToCutoff * 0.25f);
                TherumPerf::applyDest(vp, TherumPerf::DstWtA,
                    sources.lfo[0] * lfoToWtA);
                TherumPerf::applyDest(vp, TherumPerf::DstWtB,
                    sources.lfo[0] * lfoToWtB);
                TherumPerf::applyDest(vp, TherumPerf::DstPitch,
                    sources.lfo[0] * lfoToPitch / 1200.0f);
            }
            // Global destinations only (chorus/delay/reverb/dist/
            // master = dest 16-22); per-voice destinations are
            // applied inside each voice from vp.matrix.
            for (int s = 0; s < TherumPerf::kMatrixSlots; ++s)
                if (slots[s].dest >= TherumPerf::DstChorusMix
                    && slots[s].dest <= TherumPerf::DstMaster)
                    TherumPerf::applyDest(vp, slots[s].dest,
                        sources.get(slots[s].source)
                            * TherumPerf::clampf(slots[s].depth, -1.0f, 1.0f));
            if (noteToReso != 0.0f)
                TherumPerf::applyDest(vp, TherumPerf::DstReso,
                    sources.note * noteToReso);
            if (reactorOn)
                TherumPerf::applyReactor(vp, genome, currentGenes,
                    reactorAmount, reactorOrbit, reactorWarp,
                    reactorWtA, reactorWtB);
            // Reactor off: the offset layer above is skipped whole,
            // so the main synth is bit-identical either way.

            // Triple-atomic parameter transport: publish the
            // modulated snapshot, VoiceManager acquires the newest
            // complete snapshot and renders from it.
            voiceManager.publishParams(vp);
            float l, r;
            voiceManager.renderStereo(l, r);
            postSample(l, r);
            // Final safety ceiling (post-stage gains can exceed
            // the voice limiter): soft knee above 0.99, bit-
            // identical below it, zero latency.
            auto ceiling = [](float x) {
                const float ax = std::fabs(x);
                if (ax <= 0.99f) return x;
                const float y = 0.99f + 0.01f * std::tanh((ax - 0.99f) / 0.01f);
                return x < 0.0f ? -y : y;
            };
            l = ceiling(l);
            r = ceiling(r);
            guardMeter.addSample(l, r);
            if (numChannels > 0) buffer.setSample(0, i, l);
            if (numChannels > 1) buffer.setSample(1, i, r);
            for (int ch = 2; ch < numChannels; ++ch)
                buffer.setSample(ch, i, l);
        }
    };

    int pos = 0;
    for (const auto metadata : midiMessages)
    {
        const int at = std::clamp(metadata.samplePosition, 0, numSamples);
        if (at > pos)
            renderRange(pos, at);
        handleMidiMessage(metadata.getMessage());
        pos = std::max(pos, at);
    }
    if (pos < numSamples)
        renderRange(pos, numSamples);

    // ARC Guard snapshot + visual state for the editor.
    const double elapsedMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - blockStart).count();
    const double blockMs = numSamples / std::max(1.0, currentSampleRate) * 1000.0;
    const float cpuPercent = blockMs > 0.0 ? (float) (elapsedMs / blockMs * 100.0) : 0.0f;
    guardSnapshot = guardMeter.finishBlock(guardSnapshot, cpuPercent,
                                           voiceManager.getActiveVoiceCount());
    guardMeter.resetBlock();
    visual.guard = guardSnapshot;
    for (int e = 0; e < 4; ++e) visual.env[e] = sources.env[e];
    for (int l = 0; l < 6; ++l) visual.lfo[l] = sources.lfo[l];
    for (int m = 0; m < 8; ++m) visual.macro[m] = sources.macro[m];
    visual.arpStep = arpActiveNow && heldNoteCount > 0 ? (arp.stepIndex - 1) & 7 : -1;
    visual.activeNotes = heldNoteCount;
    visual.bpm = currentBpm;
    visual.hostPlaying = hostPlaying;
    visualState.publish(visual);
}

// ---------------------------------------------------------------------
// Factory presets / programs / user presets.
// ---------------------------------------------------------------------
int TherumPluginProcessor::getNumPrograms()
{
    return TherumFactory::kNumPresets;
}

const juce::String TherumPluginProcessor::getProgramName(int index)
{
    if (index >= 0 && index < TherumFactory::kNumPresets)
        return TherumFactory::kPresets[index].name;
    return {};
}

void TherumPluginProcessor::setCurrentProgram(int index)
{
    if (index >= 0 && index < TherumFactory::kNumPresets)
        loadFactoryPreset(index);
}

void TherumPluginProcessor::applyPresetValues(int index)
{
    const auto& preset = TherumFactory::kPresets[index];
    // Exact recall: every parameter back to its default first (so
    // completion-pass controls the preset does not carry cannot
    // leak from the previous patch), then the preset's 63 values
    // and its per-oscillator wavetable selections.
    for (auto* param : getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(param))
            ranged->setValueNotifyingHost(ranged->getDefaultValue());
    for (int i = 0; i < TherumFactory::kNumPresetParams; ++i)
    {
        if (auto* param = apvts.getParameter(TherumFactory::kPresetParamIds[i]))
            param->setValueNotifyingHost(
                param->convertTo0to1(preset.values[i]));
    }
    if (auto* param = apvts.getParameter(TherumParams::oscA_table))
        param->setValueNotifyingHost(param->convertTo0to1((float) (preset.tableA + 1)));
    if (auto* param = apvts.getParameter(TherumParams::oscB_table))
        param->setValueNotifyingHost(param->convertTo0to1((float) (preset.tableB + 1)));
    // Preset macro labels are shown by the editor; macro values
    // themselves are part of the 63.
}

void TherumPluginProcessor::loadFactoryPreset(int index)
{
    if (index < 0 || index >= TherumFactory::kNumPresets)
        return;
    currentProgram = index;
    userPresetName.clear();
    {
        std::lock_guard<std::mutex> lock(tableMutex);
        userTableData[0].clear();
        userTableData[1].clear();
        userTableName[0].clear();
        userTableName[1].clear();
        lastTableSelection[0] = lastTableSelection[1] = -1;
    }
    applyPresetValues(index);
    refreshTableBanks();
}

juce::String TherumPluginProcessor::getCurrentPresetName() const
{
    if (currentProgram >= 0 && currentProgram < TherumFactory::kNumPresets)
        return TherumFactory::kPresets[currentProgram].name;
    return userPresetName.isNotEmpty() ? userPresetName
                                       : juce::String("LD - Living Reactor");
}
juce::String TherumPluginProcessor::getCurrentPresetAuthor() const
{
    if (currentProgram >= 0 && currentProgram < TherumFactory::kNumPresets)
        return TherumFactory::kPresets[currentProgram].author;
    return "Gary Doman";
}
juce::String TherumPluginProcessor::getCurrentPresetDescription() const
{
    if (currentProgram >= 0 && currentProgram < TherumFactory::kNumPresets)
        return TherumFactory::kPresets[currentProgram].description;
    return "Serum layout, Therum soul";
}
juce::String TherumPluginProcessor::getCurrentPresetCategory() const
{
    if (currentProgram >= 0 && currentProgram < TherumFactory::kNumPresets)
        return TherumFactory::kPresets[currentProgram].category;
    return "Init";
}

bool TherumPluginProcessor::saveUserPreset(const juce::File& file)
{
    auto state = apvts.copyState();
    state.setProperty("presetName", getCurrentPresetName(), nullptr);
    state.setProperty("presetIndex", currentProgram, nullptr);
    return PresetIO::saveStateToFile(state, file);
}

bool TherumPluginProcessor::loadUserPreset(const juce::File& file)
{
    juce::ValueTree state("THERUM_STATE");
    if (! PresetIO::loadStateFromFile(state, file))
        return false;
    apvts.replaceState(state);
    currentProgram = (int) state.getProperty("presetIndex", -1);
    userPresetName = state.getProperty("presetName", file.getFileNameWithoutExtension()).toString();
    {
        std::lock_guard<std::mutex> lock(tableMutex);
        lastTableSelection[0] = lastTableSelection[1] = -1;
    }
    refreshTableBanks();
    return true;
}

// ---------------------------------------------------------------------
// Wavetables: embedded factory set + user import.
// ---------------------------------------------------------------------
void TherumPluginProcessor::ensureFactoryTablesLoaded()
{
    std::lock_guard<std::mutex> lock(tableMutex);
    if (factoryTablesLoaded)
        return;
    factoryTableData.assign(TherumFactory::kNumWavetables, {});
    for (int t = 0; t < TherumFactory::kNumWavetables; ++t)
    {
        // Standard base64 (MemoryBlock::fromBase64Encoding is
        // JUCE's own "size.data" format, not RFC 4648).
        juce::MemoryOutputStream decoded;
        if (! juce::Base64::convertFromBase64(decoded, TherumFactory::kWavetableData[t]))
            continue;
        const juce::MemoryBlock compressed = decoded.getMemoryBlock();
        juce::MemoryInputStream source(compressed, false);
        juce::GZIPDecompressorInputStream inflater(
            &source, false, juce::GZIPDecompressorInputStream::zlibFormat);
        const int expected = TherumFactory::kWavetables[t].frames
                           * TherumFactory::kWavetables[t].frameSize;
        std::vector<uint8_t> deltaBytes((size_t) expected * 2);
        const int read = inflater.read(deltaBytes.data(), (int) deltaBytes.size());
        if (read != (int) deltaBytes.size())
            continue;
        auto& out = factoryTableData[(size_t) t];
        out.resize((size_t) expected);
        int prev = 0;
        for (int i = 0; i < expected; ++i)
        {
            const int delta = (int) (uint16_t) (deltaBytes[(size_t) i * 2]
                              | (deltaBytes[(size_t) i * 2 + 1] << 8));
            int q = prev + (delta >= 32768 ? delta - 65536 : delta);
            q = std::clamp(q, -32767, 32767);
            prev = q;
            out[(size_t) i] = (float) q / 32767.0f;
        }
    }
    factoryTablesLoaded = true;
}

void TherumPluginProcessor::refreshTableBanks()
{
    ensureFactoryTablesLoaded();
    std::lock_guard<std::mutex> lock(tableMutex);
    for (int osc = 0; osc < 2; ++osc)
    {
        const int selection = (int) raw(osc == 0 ? TherumParams::oscA_table
                                                 : TherumParams::oscB_table);
        if (selection == lastTableSelection[osc])
            continue; // unchanged: never rebuild banks on the editor timer
        if (! userTableData[osc].empty() && lastTableSelection[osc] != -1)
        {
            // The user changed the table selector after importing:
            // the imported table is replaced by the new selection.
            userTableData[osc].clear();
            userTableName[osc].clear();
        }
        lastTableSelection[osc] = selection;
        std::shared_ptr<WavetableBank> bank;
        const std::vector<float>* data = nullptr;
        int frames = 0;
        if (! userTableData[osc].empty())
        {
            data = &userTableData[osc];
            frames = (int) (data->size() / 2048);
        }
        else if (selection >= 1 && selection <= TherumFactory::kNumWavetables
                 && ! factoryTableData[(size_t) selection - 1].empty())
        {
            data = &factoryTableData[(size_t) selection - 1];
            frames = TherumFactory::kWavetables[selection - 1].frames;
        }
        if (data != nullptr && frames > 0)
        {
            bank = std::make_shared<WavetableBank>();
            for (int f = 0; f < frames; ++f)
                bank->addFrame(data->data() + (size_t) f * 2048, 2048);
            bank->buildMipmaps();
        }
        oscBank[osc] = bank;
        if (osc == 0) dspExtension.bankA = bank;
        else          dspExtension.bankB = bank;
    }
    // Hand the per-oscillator banks to the voices (atomic publish;
    // audio adopts on the next render, held notes keep sounding
    // through the swap).
    voiceManager.setOscillatorBanks(oscBank[0], oscBank[1]);
}

juce::String TherumPluginProcessor::getTableName(int osc) const
{
    if (osc < 0 || osc > 1)
        return {};
    if (! userTableName[osc].isEmpty())
        return userTableName[osc];
    const int selection = (int) raw(osc == 0 ? TherumParams::oscA_table
                                             : TherumParams::oscB_table);
    if (selection >= 1 && selection <= TherumFactory::kNumWavetables)
        return TherumFactory::kWavetables[selection - 1].name;
    return osc == 0 ? "Therum Default Shapes" : "Living Reactor Table";
}

bool TherumPluginProcessor::getTableFrameSamples(int osc, float framePos,
                                                 float* out, int points) const
{
    if (osc < 0 || osc > 1 || out == nullptr || points <= 0)
        return false;
    const std::vector<float>* data = nullptr;
    int frames = 0;
    if (! userTableData[osc].empty())
    {
        data = &userTableData[osc];
        frames = (int) (data->size() / 2048);
    }
    else
    {
        const int selection = (int) raw(osc == 0 ? TherumParams::oscA_table
                                                 : TherumParams::oscB_table);
        if (selection >= 1 && selection <= TherumFactory::kNumWavetables
            && factoryTablesLoaded
            && ! factoryTableData[(size_t) selection - 1].empty())
        {
            data = &factoryTableData[(size_t) selection - 1];
            frames = TherumFactory::kWavetables[selection - 1].frames;
        }
    }
    if (data == nullptr || frames <= 0)
        return false;
    // Crossfade the two nearest real frames, like the oscillator.
    const float pos = clamp01(framePos) * (float) (frames - 1);
    const int f0 = (int) std::floor(pos);
    const int f1 = std::min(frames - 1, f0 + 1);
    const float frac = pos - (float) f0;
    for (int i = 0; i < points; ++i)
    {
        const int s = i * 2048 / points;
        const float a = (*data)[(size_t) f0 * 2048 + (size_t) s];
        const float b = (*data)[(size_t) f1 * 2048 + (size_t) s];
        out[i] = a + (b - a) * frac;
    }
    return true;
}

float TherumPluginProcessor::getDefaultShapeSample(float wtPos, float phase01)
{
    // The built-in bank: sine / triangle / saw / square crossfaded
    // by wtPos (WavetableBank::buildDefaultBank order).
    const float t = phase01 - std::floor(phase01);
    const float sine = std::sin(t * 6.28318530718f);
    const float tri = t < 0.5f ? 4.0f * t - 1.0f : 3.0f - 4.0f * t;
    const float saw = 2.0f * t - 1.0f;
    const float square = t < 0.5f ? 0.8f : -0.8f;
    const float shapes[4] = { sine, tri, saw, square };
    const float pos = clamp01(wtPos) * 3.0f;
    const int i0 = std::min(2, (int) std::floor(pos));
    const float frac = pos - (float) i0;
    return shapes[i0] + (shapes[i0 + 1] - shapes[i0]) * frac;
}

bool TherumPluginProcessor::importUserWavetable(int osc, const juce::File& file,
                                                juce::String& report)
{
    if (osc < 0 || osc > 1 || ! file.existsAsFile())
    {
        report = "File not found";
        return false;
    }
    juce::MemoryBlock bytes;
    if (! file.loadFileAsData(bytes) || bytes.getSize() == 0)
    {
        report = "Could not read file";
        return false;
    }
    WavetableBank bank;
    const auto result = importWav(bank, (const uint8_t*) bytes.getData(), bytes.getSize());
    if (! result.ok || result.framesAdded <= 0)
    {
        report = result.error != nullptr ? result.error : "No frames imported";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(tableMutex);
        auto& data = userTableData[osc];
        data.clear();
        for (int f = 0; f < bank.getFrameCount(); ++f)
        {
            const auto& frame = bank.getFrame(f);
            data.insert(data.end(), frame.begin(), frame.end());
        }
        userTableName[osc] = file.getFileNameWithoutExtension();
        lastTableSelection[osc] = -1;
    }
    refreshTableBanks();
    report = juce::String(result.framesAdded) + " frames imported";
    if (result.framesDropped > 0)
        report += ", " + juce::String(result.framesDropped) + " partial dropped";
    if (result.framesSkipped > 0)
        report += ", " + juce::String(result.framesSkipped) + " skipped (bank full)";
    return true;
}

// ---------------------------------------------------------------------
// Living Reactor Genome Breeder.
// ---------------------------------------------------------------------
void TherumPluginProcessor::breedReactorGenome()
{
    const int a = std::clamp((int) raw(TherumParams::reactor_parentA),
                             0, TherumFactory::kNumPresets - 1);
    const int b = std::clamp((int) raw(TherumParams::reactor_parentB),
                             0, TherumFactory::kNumPresets - 1);
    TherumPerf::Genome parentA, parentB;
    patchToGenes(TherumFactory::kPresets[a].values, parentA.gene);
    patchToGenes(TherumFactory::kPresets[b].values, parentB.gene);
    parentA.valid = parentB.valid = true;
    const int inactive = 1 - genomeActive.load(std::memory_order_relaxed);
    genomes[inactive] = TherumPerf::breedGenomes(parentA, parentB,
                                      raw(TherumParams::reactor_mutate),
                                      0x9E3779B9u * breedSeed++);
    genomeActive.store(inactive, std::memory_order_release);
    offspringName = juce::String(TherumFactory::kPresets[a].name)
                  + " x " + TherumFactory::kPresets[b].name
                  + " #" + juce::String((int) breedSeed - 1);
}

juce::AudioProcessorEditor* TherumPluginProcessor::createEditor()
{
    // Minimal-editor proof: THERUM_MINIMAL_EDITOR=1 returns JUCE's generic
    // editor, isolating whether Live materializes any editor at all vs
    // TherumPluginEditor construction failing before the window appears.
    if (juce::SystemStats::getEnvironmentVariable("THERUM_MINIMAL_EDITOR", "") == "1")
        return new juce::GenericAudioProcessorEditor(*this);
    return new TherumPluginEditor(*this);
}

void TherumPluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty("presetIndex", currentProgram, nullptr);
    state.setProperty("presetName", getCurrentPresetName(), nullptr);
    state.setProperty("breedSeed", (int) breedSeed, nullptr);
    const TherumPerf::Genome genome = genomes[genomeActive.load(std::memory_order_acquire)];
    if (genome.valid)
    {
        juce::String genes;
        for (int i = 0; i < TherumPerf::kGenomeGenes; ++i)
            genes += juce::String(genome.gene[i], 6) + (i + 1 < TherumPerf::kGenomeGenes ? "," : "");
        state.setProperty("reactorGenome", genes, nullptr);
        state.setProperty("reactorOffspring", offspringName, nullptr);
    }
    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void TherumPluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    // Garbage/truncated/foreign state must leave the current patch
    // untouched, never half-apply: only a well-formed THERUM_STATE
    // tree replaces the APVTS. (Parameter values inside it are
    // range-clamped by APVTS, and the DSP sanitises non-finite
    // values again in TherumVoiceParams::clampAll.)
    if (data == nullptr || sizeInBytes <= 0)
        return;
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
        if (xml->hasTagName(apvts.state.getType()))
        {
            auto state = juce::ValueTree::fromXml(*xml);
            apvts.replaceState(state);
            currentProgram = (int) state.getProperty("presetIndex", -1);
            userPresetName = state.getProperty("presetName", "").toString();
            breedSeed = (uint32_t) std::max(1, (int) state.getProperty("breedSeed", 1));
            const auto genes = state.getProperty("reactorGenome", "").toString();
            if (genes.isNotEmpty())
            {
                auto parts = juce::StringArray::fromTokens(genes, ",", "");
                if (parts.size() == TherumPerf::kGenomeGenes)
                {
                    TherumPerf::Genome restored;
                    for (int i = 0; i < TherumPerf::kGenomeGenes; ++i)
                        restored.gene[i] = clamp01(parts[i].getFloatValue());
                    restored.valid = true;
                    const int inactive = 1 - genomeActive.load(std::memory_order_relaxed);
                    genomes[inactive] = restored;
                    genomeActive.store(inactive, std::memory_order_release);
                    offspringName = state.getProperty("reactorOffspring", "").toString();
                }
            }
            {
                std::lock_guard<std::mutex> lock(tableMutex);
                lastTableSelection[0] = lastTableSelection[1] = -1;
            }
            refreshTableBanks();
        }
}
juce::AudioProcessorValueTreeState::ParameterLayout TherumPluginProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> p;
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::masterGain, "Master Gain", -48.0f, 12.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterChoice>(TherumParams::qualityMode, "Quality Mode", juce::StringArray{"Eco","Standard","Ultra"}, 1));

    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::oscA_wtPos, "Osc A WT Pos", 0.0f, 1.0f, 0.25f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::oscA_level, "Osc A Level", 0.0f, 1.0f, 0.80f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::oscA_detune, "Osc A Detune", 0.0f, 1.0f, 0.10f));
    // The morph mode/phase for osc A. Crossfade is the cheap default;
    // Spectral is the quality mode (paper section 4.1). The labels
    // come from TherumMorphChoice, the same list the OscPanel
    // selectors show, so the parameter and the panel can never drift
    // apart. The phase choice is inert in Crossfade mode.
    {
        juce::StringArray morphModeChoices;
        for (const char* label : TherumMorphChoice::modeLabels)
            morphModeChoices.add(label);
        p.push_back(std::make_unique<juce::AudioParameterChoice>(TherumParams::oscA_morphMode, "Osc A Morph Mode", morphModeChoices, TherumMorphChoice::modeDefaultIndex));
        juce::StringArray morphPhaseChoices;
        for (const char* label : TherumMorphChoice::phaseLabels)
            morphPhaseChoices.add(label);
        p.push_back(std::make_unique<juce::AudioParameterChoice>(TherumParams::oscA_morphPhase, "Osc A Morph Phase", morphPhaseChoices, TherumMorphChoice::phaseDefaultIndex));
    }

    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::oscB_wtPos, "Osc B WT Pos", 0.0f, 1.0f, 0.50f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::oscB_level, "Osc B Level", 0.0f, 1.0f, 0.60f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::oscB_detune, "Osc B Detune", 0.0f, 1.0f, 0.10f));
    // The morph mode/phase for osc B (same lists as osc A).
    {
        juce::StringArray morphModeChoices;
        for (const char* label : TherumMorphChoice::modeLabels)
            morphModeChoices.add(label);
        p.push_back(std::make_unique<juce::AudioParameterChoice>(TherumParams::oscB_morphMode, "Osc B Morph Mode", morphModeChoices, TherumMorphChoice::modeDefaultIndex));
        juce::StringArray morphPhaseChoices;
        for (const char* label : TherumMorphChoice::phaseLabels)
            morphPhaseChoices.add(label);
        p.push_back(std::make_unique<juce::AudioParameterChoice>(TherumParams::oscB_morphPhase, "Osc B Morph Phase", morphPhaseChoices, TherumMorphChoice::phaseDefaultIndex));
    }

    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::sub_level, "Sub Level", 0.0f, 1.0f, 0.35f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::noise_level, "Noise Level", 0.0f, 1.0f, 0.0f));

    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::filter1_cutoff, "Filter 1 Cutoff", 20.0f, 20000.0f, 18000.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::filter1_reso, "Filter 1 Resonance", 0.1f, 1.0f, 0.15f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::filter1_drive, "Filter 1 Drive", 0.0f, 1.0f, 0.0f));
    // The voice filter type. Index 0 (Low Pass) is the shipped voice
    // filter; Ladder selects the Moog ladder (1x in production).
    // The resonance parameter drives the ladder only — in SVF mode
    // it is inert (the SVF keeps Q = 0.7071). The labels come from
    // TherumFilterChoice, the same list the FilterPanel selector
    // shows, so the parameter and the panel can never drift apart.
    juce::StringArray filterTypeChoices;
    for (const char* label : TherumFilterChoice::labels)
        filterTypeChoices.add(label);
    // Approved label restored, appended so saved indices 0-6 keep
    // their meaning. Default for a fresh patch is the cathedral.
    filterTypeChoices.add("Neon Cathedral LP");
    p.push_back(std::make_unique<juce::AudioParameterChoice>(TherumParams::filter1_type, "Filter 1 Type", filterTypeChoices, kNeonCathedralIndex));

    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::env1_attack, "Env 1 Attack", 1.0f, 5000.0f, 10.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::env1_decay, "Env 1 Decay", 1.0f, 5000.0f, 120.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::env1_sustain, "Env 1 Sustain", 0.0f, 1.0f, 0.75f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::env1_release, "Env 1 Release", 1.0f, 5000.0f, 220.0f));

    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::macro1, "Macro 1", 0.0f, 1.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::macro2, "Macro 2", 0.0f, 1.0f, 0.0f));

    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::fx_reverbMix, "Reverb Mix", 0.0f, 1.0f, 0.15f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::fx_delayMix, "Delay Mix", 0.0f, 1.0f, 0.10f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::fx_distMix, "Dist Mix", 0.0f, 1.0f, 0.10f));

    // Modern engine parameters (2026-12-22), append-only.
    auto warpChoices = juce::StringArray{"None","Bend","Sync","PWM","Asym","Flip"};
    p.push_back(std::make_unique<juce::AudioParameterInt>(TherumParams::oscA_octave, "Osc A Octave", -2, 2, 0));
    p.push_back(std::make_unique<juce::AudioParameterInt>(TherumParams::oscB_octave, "Osc B Octave", -2, 2, 0));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::oscA_pan, "Osc A Pan", -1.0f, 1.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::oscB_pan, "Osc B Pan", -1.0f, 1.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterInt>(TherumParams::oscA_unison, "Osc A Unison", 1, 7, 1));
    p.push_back(std::make_unique<juce::AudioParameterInt>(TherumParams::oscB_unison, "Osc B Unison", 1, 7, 1));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::oscA_uniSpread, "Osc A Uni Spread", 0.0f, 1.0f, 0.7f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::oscB_uniSpread, "Osc B Uni Spread", 0.0f, 1.0f, 0.7f));
    p.push_back(std::make_unique<juce::AudioParameterChoice>(TherumParams::oscA_warpMode, "Osc A Warp", warpChoices, 0));
    p.push_back(std::make_unique<juce::AudioParameterChoice>(TherumParams::oscB_warpMode, "Osc B Warp", warpChoices, 0));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::oscA_warpAmt, "Osc A Warp Amt", 0.0f, 1.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::oscB_warpAmt, "Osc B Warp Amt", 0.0f, 1.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::fmBA, "FM B>A", 0.0f, 1.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::ringBA, "Ring B>A", 0.0f, 1.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::filter1_keytrack, "Filter Keytrack", 0.0f, 1.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::env2_attack, "Env 2 Attack", 1.0f, 5000.0f, 5.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::env2_decay, "Env 2 Decay", 1.0f, 5000.0f, 250.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::env2_sustain, "Env 2 Sustain", 0.0f, 1.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::env2_release, "Env 2 Release", 1.0f, 5000.0f, 200.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::env2_toCutoff, "Env2>Cutoff", -4.0f, 4.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::env2_toWtA, "Env2>WT A", -1.0f, 1.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::lfo_rate, "LFO Rate",
        juce::NormalisableRange<float>(0.01f, 40.0f, 0.0f, 0.35f), 2.0f));
    p.push_back(std::make_unique<juce::AudioParameterChoice>(TherumParams::lfo_shape, "LFO Shape",
        juce::StringArray{"Sine","Triangle","Saw","Square","S&H"}, 0));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::lfo_toCutoff, "LFO>Cutoff", -4.0f, 4.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::lfo_toWtA, "LFO>WT A", -1.0f, 1.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::lfo_toWtB, "LFO>WT B", -1.0f, 1.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::lfo_toPitch, "LFO>Pitch", -100.0f, 100.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::vel_toCutoff, "Vel>Cutoff", -4.0f, 4.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterChoice>(TherumParams::voice_mode, "Voice Mode",
        juce::StringArray{"Poly","Mono","Legato"}, 0));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::glide_ms, "Glide", 0.0f, 500.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::fx_distDrive, "Dist Drive", 0.0f, 1.0f, 0.5f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::fx_chorusMix, "Chorus Mix", 0.0f, 1.0f, 0.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::fx_chorusRate, "Chorus Rate", 0.01f, 10.0f, 0.6f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::fx_delayTime, "Delay Time", 1.0f, 2000.0f, 375.0f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::fx_delayFeedback, "Delay Feedback", 0.0f, 0.95f, 0.35f));
    p.push_back(std::make_unique<juce::AudioParameterFloat>(TherumParams::fx_reverbSize, "Reverb Size", 0.0f, 1.0f, 0.7f));

    // ---- Completion pass (2026-12-25, slice B), append-only ----
    auto addFloat = [&p](const char* id, const char* name, float lo, float hi, float def) {
        p.push_back(std::make_unique<juce::AudioParameterFloat>(id, name, lo, hi, def));
    };
    auto addInt = [&p](const char* id, const char* name, int lo, int hi, int def) {
        p.push_back(std::make_unique<juce::AudioParameterInt>(id, name, lo, hi, def));
    };
    auto addBool = [&p](const char* id, const char* name, bool def) {
        p.push_back(std::make_unique<juce::AudioParameterBool>(id, name, def));
    };
    auto addChoice = [&p](const char* id, const char* name,
                          const juce::StringArray& choices, int def) {
        p.push_back(std::make_unique<juce::AudioParameterChoice>(id, name, choices, def));
    };

    juce::StringArray tableChoices;
    tableChoices.add("Therum Default Shapes");
    for (int i = 0; i < TherumFactory::kNumWavetables; ++i)
        tableChoices.add(TherumFactory::kWavetables[i].name);
    addChoice(TherumParams::oscA_table, "Osc A Wavetable", tableChoices, 0);
    addChoice(TherumParams::oscB_table, "Osc B Wavetable", tableChoices, 0);
    addInt(TherumParams::oscA_semi, "Osc A Semitone", -12, 12, 0);
    addInt(TherumParams::oscB_semi, "Osc B Semitone", -12, 12, 0);
    addFloat(TherumParams::oscA_fine, "Osc A Fine", -100.0f, 100.0f, 0.0f);
    addFloat(TherumParams::oscB_fine, "Osc B Fine", -100.0f, 100.0f, 0.0f);
    addFloat(TherumParams::oscA_phase, "Osc A Phase", 0.0f, 1.0f, 0.0f);
    addFloat(TherumParams::oscA_rand, "Osc A Rand Phase", 0.0f, 1.0f, 0.0f);
    addFloat(TherumParams::oscB_phase, "Osc B Phase", 0.0f, 1.0f, 0.0f);
    addFloat(TherumParams::oscB_rand, "Osc B Rand Phase", 0.0f, 1.0f, 0.0f);
    addBool(TherumParams::oscA_on, "Osc A On", true);
    addBool(TherumParams::oscB_on, "Osc B On", true);
    addInt(TherumParams::sub_octave, "Sub Octave", -2, 0, -1);
    addFloat(TherumParams::sub_pan, "Sub Pan", -1.0f, 1.0f, 0.0f);
    addBool(TherumParams::sub_on, "Sub On", true);
    addChoice(TherumParams::noise_type, "Noise Type",
              juce::StringArray{"White", "Pink", "Brown"}, 0);
    addFloat(TherumParams::noise_pitch, "Noise Pitch", -1.0f, 1.0f, 0.0f);
    addFloat(TherumParams::noise_phase, "Noise Phase", 0.0f, 1.0f, 0.0f);
    addFloat(TherumParams::noise_rand, "Noise Rand", 0.0f, 1.0f, 0.0f);
    addFloat(TherumParams::noise_pan, "Noise Pan", -1.0f, 1.0f, 0.0f);
    addBool(TherumParams::noise_on, "Noise On", true);

    addFloat(TherumParams::filter1_fat, "Filter Fat", 0.0f, 1.0f, 0.0f);
    addFloat(TherumParams::filter1_pan, "Filter Pan", -1.0f, 1.0f, 0.0f);
    addFloat(TherumParams::filter1_mix, "Filter Mix", 0.0f, 1.0f, 1.0f);
    addBool(TherumParams::filter1_on, "Filter On", true);
    addBool(TherumParams::filter1_routeA, "Filter Route A", true);
    addBool(TherumParams::filter1_routeB, "Filter Route B", true);
    addBool(TherumParams::filter1_routeN, "Filter Route N", true);
    addBool(TherumParams::filter1_routeS, "Filter Route S", true);

    // Macros 3-8 sit mid-travel in the approved picture; matrix
    // sources are centred, so 0.5 is neutral.
    addFloat(TherumParams::macro3, "Macro 3 GRAVITY", 0.0f, 1.0f, 0.5f);
    addFloat(TherumParams::macro4, "Macro 4 GENOME", 0.0f, 1.0f, 0.5f);
    addFloat(TherumParams::macro5, "Macro 5 DRIVE", 0.0f, 1.0f, 0.5f);
    addFloat(TherumParams::macro6, "Macro 6 WIDTH", 0.0f, 1.0f, 0.5f);
    addFloat(TherumParams::macro7, "Macro 7 SHIMMER", 0.0f, 1.0f, 0.5f);
    addFloat(TherumParams::macro8, "Macro 8 MUTATE", 0.0f, 1.0f, 0.5f);

    addFloat(TherumParams::env1_hold, "Env 1 Hold", 0.0f, 5000.0f, 0.0f);
    addFloat(TherumParams::env2_hold, "Env 2 Hold", 0.0f, 5000.0f, 0.0f);
    addFloat(TherumParams::env3_attack, "Env 3 Attack", 1.0f, 5000.0f, 5.0f);
    addFloat(TherumParams::env3_hold, "Env 3 Hold", 0.0f, 5000.0f, 0.0f);
    addFloat(TherumParams::env3_decay, "Env 3 Decay", 1.0f, 5000.0f, 400.0f);
    addFloat(TherumParams::env3_sustain, "Env 3 Sustain", 0.0f, 1.0f, 0.3f);
    addFloat(TherumParams::env3_release, "Env 3 Release", 1.0f, 5000.0f, 600.0f);
    addFloat(TherumParams::env4_attack, "Env 4 Attack", 1.0f, 5000.0f, 10.0f);
    addFloat(TherumParams::env4_hold, "Env 4 Hold", 0.0f, 5000.0f, 0.0f);
    addFloat(TherumParams::env4_decay, "Env 4 Decay", 1.0f, 5000.0f, 800.0f);
    addFloat(TherumParams::env4_sustain, "Env 4 Sustain", 0.0f, 1.0f, 0.2f);
    addFloat(TherumParams::env4_release, "Env 4 Release", 1.0f, 5000.0f, 800.0f);

    juce::StringArray syncChoices;
    for (int i = 0; i < TherumPerf::kNumSyncDivisions; ++i)
        syncChoices.add(TherumPerf::kSyncLabels[i]);
    auto addLfoCompletion = [&](const char* syncId, const char* phaseId,
                                const char* delayId, const char* riseId,
                                const char* smoothId, const char* label,
                                int syncDefault) {
        addChoice(syncId, (juce::String(label) + " Sync").toRawUTF8(), syncChoices, syncDefault);
        addFloat(phaseId, (juce::String(label) + " Phase").toRawUTF8(), 0.0f, 1.0f, 0.0f);
        addFloat(delayId, (juce::String(label) + " Delay").toRawUTF8(), 0.0f, 5000.0f, 0.0f);
        addFloat(riseId, (juce::String(label) + " Rise").toRawUTF8(), 0.0f, 5000.0f, 0.0f);
        addFloat(smoothId, (juce::String(label) + " Smooth").toRawUTF8(), 0.0f, 1000.0f, 0.0f);
    };
    // NOTE: parameter names above borrow the temporary String's
    // buffer only during construction; JUCE copies the name.
    addLfoCompletion(TherumParams::lfo1_sync, TherumParams::lfo1_phase,
                     TherumParams::lfo1_delay, TherumParams::lfo1_rise,
                     TherumParams::lfo1_smooth, "LFO 1", 0);
    {
        const char* rateIds[5] = { TherumParams::lfo2_rate, TherumParams::lfo3_rate,
                                   TherumParams::lfo4_rate, TherumParams::lfo5_rate,
                                   TherumParams::lfo6_rate };
        const char* shapeIds[5] = { TherumParams::lfo2_shape, TherumParams::lfo3_shape,
                                    TherumParams::lfo4_shape, TherumParams::lfo5_shape,
                                    TherumParams::lfo6_shape };
        const char* syncIds[5] = { TherumParams::lfo2_sync, TherumParams::lfo3_sync,
                                   TherumParams::lfo4_sync, TherumParams::lfo5_sync,
                                   TherumParams::lfo6_sync };
        const char* phaseIds[5] = { TherumParams::lfo2_phase, TherumParams::lfo3_phase,
                                    TherumParams::lfo4_phase, TherumParams::lfo5_phase,
                                    TherumParams::lfo6_phase };
        const char* delayIds[5] = { TherumParams::lfo2_delay, TherumParams::lfo3_delay,
                                    TherumParams::lfo4_delay, TherumParams::lfo5_delay,
                                    TherumParams::lfo6_delay };
        const char* riseIds[5] = { TherumParams::lfo2_rise, TherumParams::lfo3_rise,
                                   TherumParams::lfo4_rise, TherumParams::lfo5_rise,
                                   TherumParams::lfo6_rise };
        const char* smoothIds[5] = { TherumParams::lfo2_smooth, TherumParams::lfo3_smooth,
                                     TherumParams::lfo4_smooth, TherumParams::lfo5_smooth,
                                     TherumParams::lfo6_smooth };
        const float rateDefaults[5] = { 0.5f, 0.13f, 0.07f, 3.0f, 0.25f };
        const int shapeDefaults[5] = { 0, 1, 0, 4, 2 };
        const int syncDefaults[5] = { 6, 0, 0, 0, 8 }; // LFO2 1/4, LFO6 1/8
        const char* labels[5] = { "LFO 2", "LFO 3", "LFO 4", "LFO 5", "LFO 6" };
        for (int i = 0; i < 5; ++i)
        {
            p.push_back(std::make_unique<juce::AudioParameterFloat>(
                rateIds[i], juce::String(labels[i]) + " Rate",
                juce::NormalisableRange<float>(0.01f, 40.0f, 0.0f, 0.35f),
                rateDefaults[i]));
            addChoice(shapeIds[i], (juce::String(labels[i]) + " Shape").toRawUTF8(),
                      juce::StringArray{"Sine", "Triangle", "Saw", "Square", "S&H"},
                      shapeDefaults[i]);
            addLfoCompletion(syncIds[i], phaseIds[i], delayIds[i], riseIds[i],
                             smoothIds[i], labels[i], syncDefaults[i]);
        }
    }

    juce::StringArray sourceChoices, destChoices;
    for (int i = 0; i < TherumPerf::kNumSources; ++i)
        sourceChoices.add(TherumPerf::kSourceLabels[i]);
    for (int i = 0; i < TherumPerf::kNumDests; ++i)
        destChoices.add(TherumPerf::kDestLabels[i]);
    const auto defaults = TherumPerf::defaultMatrix();
    for (int i = 0; i < TherumPerf::kMatrixSlots; ++i)
    {
        addChoice(TherumParams::matrixSourceId(i + 1),
                  ("Matrix " + juce::String(i + 1) + " Source").toRawUTF8(),
                  sourceChoices, defaults[(size_t) i].source);
        addChoice(TherumParams::matrixDestId(i + 1),
                  ("Matrix " + juce::String(i + 1) + " Dest").toRawUTF8(),
                  destChoices, defaults[(size_t) i].dest);
        addFloat(TherumParams::matrixDepthId(i + 1),
                 ("Matrix " + juce::String(i + 1) + " Depth").toRawUTF8(),
                 -1.0f, 1.0f, defaults[(size_t) i].depth);
    }

    addBool(TherumParams::arp_on, "Arp On", false);
    juce::StringArray arpModeChoices;
    for (int i = 0; i < TherumPerf::Arpeggiator::kNumModes; ++i)
        arpModeChoices.add(TherumPerf::Arpeggiator::kModeLabels[i]);
    addChoice(TherumParams::arp_mode, "Arp Mode", arpModeChoices, 0);
    addChoice(TherumParams::arp_rate, "Arp Rate", syncChoices, 8); // 1/8
    addFloat(TherumParams::arp_gate, "Arp Gate", 0.05f, 1.0f, 0.8f);
    addInt(TherumParams::arp_octaves, "Arp Octaves", 1, 4, 1);
    addBool(TherumParams::clip_on, "Clip On", false);
    {
        const char* stepIds[8] = { TherumParams::clip_step1, TherumParams::clip_step2,
                                   TherumParams::clip_step3, TherumParams::clip_step4,
                                   TherumParams::clip_step5, TherumParams::clip_step6,
                                   TherumParams::clip_step7, TherumParams::clip_step8 };
        for (int i = 0; i < 8; ++i)
            addBool(stepIds[i], ("Clip Step " + juce::String(i + 1)).toRawUTF8(), true);
    }
    addInt(TherumParams::transpose, "Transpose", -24, 24, 0);
    juce::StringArray keyChoices;
    for (int i = 0; i < 12; ++i)
        keyChoices.add(TherumPerf::kKeyLabels[i]);
    addChoice(TherumParams::key_root, "Key", keyChoices, 9); // A, as approved
    juce::StringArray scaleChoices;
    for (int i = 0; i < TherumPerf::kNumScales; ++i)
        scaleChoices.add(TherumPerf::kScaleLabels[i]);
    addChoice(TherumParams::scale_mode, "Scale", scaleChoices, 0);
    addFloat(TherumParams::swing, "Swing", 0.0f, 0.75f, 0.0f);
    addFloat(TherumParams::tempo_bpm, "Tempo BPM", 40.0f, 240.0f, 120.0f);

    addFloat(TherumParams::glide_curve, "Glide Curve", -1.0f, 1.0f, 0.0f);
    addInt(TherumParams::poly_count, "Poly Count", 1, 16, 16);
    addFloat(TherumParams::bend_range, "Bend Range", 1.0f, 24.0f, 2.0f);
    addFloat(TherumParams::note_toReso, "Note>Reso", -1.0f, 1.0f, 0.0f);

    addBool(TherumParams::fx_distOn, "Dist On", true);
    addBool(TherumParams::fx_chorusOn, "Chorus On", true);
    addBool(TherumParams::fx_delayOn, "Delay On", true);
    addBool(TherumParams::fx_reverbOn, "Reverb On", true);
    addFloat(TherumParams::fx_distTone, "Dist Tone", 0.0f, 1.0f, 0.5f);
    addFloat(TherumParams::fx_chorusDepth, "Chorus Depth", 0.0f, 1.0f, 0.5f);
    addFloat(TherumParams::fx_delayTone, "Delay Tone", 0.0f, 1.0f, 0.5f);
    addFloat(TherumParams::fx_reverbDecay, "Reverb Decay", 0.0f, 1.0f, 0.5f);
    addFloat(TherumParams::fx_eqLow, "EQ Low", -12.0f, 12.0f, 0.0f);
    addFloat(TherumParams::fx_eqMid, "EQ Mid", -12.0f, 12.0f, 0.0f);
    addFloat(TherumParams::fx_eqHigh, "EQ High", -12.0f, 12.0f, 0.0f);
    addBool(TherumParams::fx_eqOn, "EQ On", true);
    addFloat(TherumParams::fx_compAmount, "Comp Amount", 0.0f, 1.0f, 0.0f);
    addBool(TherumParams::fx_compOn, "Comp On", true);
    addFloat(TherumParams::fx_utilGain, "Utility Gain", -24.0f, 24.0f, 0.0f);
    addFloat(TherumParams::fx_utilPan, "Utility Pan", -1.0f, 1.0f, 0.0f);
    addBool(TherumParams::fx_utilMono, "Utility Mono", false);
    addBool(TherumParams::fx_utilOn, "Utility On", true);

    // Reactor on with neutral offsets = main synth untouched;
    // off skips the layer entirely (isolation).
    addBool(TherumParams::reactor_on, "Reactor On", true);
    addFloat(TherumParams::reactor_amount, "Reactor Amount", 0.0f, 1.0f, 0.7f);
    addFloat(TherumParams::reactor_orbit, "Reactor Orbit", 0.0f, 1.0f, 0.5f);
    addFloat(TherumParams::reactor_warp, "Reactor Warp", 0.0f, 1.0f, 0.5f);
    addFloat(TherumParams::reactor_wtA, "Reactor WT A", 0.0f, 1.0f, 0.5f);
    addFloat(TherumParams::reactor_wtB, "Reactor WT B", 0.0f, 1.0f, 0.5f);
    juce::StringArray presetChoices;
    for (int i = 0; i < TherumFactory::kNumPresets; ++i)
        presetChoices.add(TherumFactory::kPresets[i].name);
    addChoice(TherumParams::reactor_parentA, "Reactor Parent A", presetChoices, 28);
    addChoice(TherumParams::reactor_parentB, "Reactor Parent B", presetChoices, 15);
    addFloat(TherumParams::reactor_mutate, "Reactor Mutate", 0.0f, 1.0f, 0.35f);

    // Oscillator engines (integration pass, append-only; defaults
    // keep every existing patch on the wavetable engine).
    {
        const juce::StringArray engineChoices { "Wavetable", "Granular", "Spectral", "Sample" };
        addChoice(TherumParams::oscA_engine, "Osc A Engine", engineChoices, 0);
        addChoice(TherumParams::oscB_engine, "Osc B Engine", engineChoices, 0);
    }
    addFloat(TherumParams::grain_size, "Grain Size", 5.0f, 500.0f, 60.0f);
    addFloat(TherumParams::grain_density, "Grain Density", 0.0f, 1.0f, 0.5f);
    addFloat(TherumParams::grain_spray, "Grain Spray", 0.0f, 1.0f, 0.25f);
    addFloat(TherumParams::spectral_brightness, "Spectral Brightness", 0.0f, 1.0f, 0.5f);
    addFloat(TherumParams::spectral_tilt, "Spectral Tilt", -1.0f, 1.0f, 0.0f);

    return { p.begin(), p.end() };
}

// JUCE plugin entry point (required by the VST3/AU wrappers).
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new TherumPluginProcessor();
}
