// Therum processor exercise test (slice B, 2026-12-25).
// Headless JUCE console test: instantiates the real processor,
// exercises EVERY parameter (min / max / default) with notes
// sounding, loads all 36 factory presets, and proves arp/clip,
// reactor off-isolation, editor-keyboard injection, wavetable
// loading/display data, genome breeding and state round-trip.
// Build via the plugin CMake target or a console app linking the
// Therum sources + juce_audio_utils/processors/gui_basics/dsp.
#include "../../Core/TherumPluginProcessor.h"
#include "../../Core/ParameterIDs.h"
#include "../FactoryContent.h"

#include <cmath>
#include <cstdio>
#include <cstring>

static int checks = 0, failures = 0;
#define CHECK(cond, msg) do { ++checks; if (!(cond)) { ++failures; \
    std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, msg); } } while (0)

static float render(TherumPluginProcessor& proc, int blocks, bool noteOn)
{
    juce::AudioBuffer<float> buffer(2, 512);
    float peak = 0.0f;
    for (int b = 0; b < blocks; ++b)
    {
        juce::MidiBuffer midi;
        if (noteOn && b == 0)
        {
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), 0);
            midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8) 90), 0);
            midi.addEvent(juce::MidiMessage::noteOn(1, 67, (juce::uint8) 90), 0);
        }
        proc.processBlock(buffer, midi);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                const float s = buffer.getSample(ch, i);
                CHECK(std::isfinite(s), "output finite");
                peak = std::max(peak, std::abs(s));
            }
    }
    return peak;
}

static void allNotesOff(TherumPluginProcessor& proc)
{
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::allNotesOff(1), 0);
    proc.processBlock(buffer, midi);
    juce::MidiBuffer empty;
    for (int i = 0; i < 40; ++i)
        proc.processBlock(buffer, empty);
}

static void setParam(TherumPluginProcessor& proc, const char* id, float value)
{
    if (auto* param = proc.getAPVTS().getParameter(id))
        param->setValueNotifyingHost(param->convertTo0to1(value));
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    juce::ScopedJuceInitialiser_GUI juceInit;
    TherumPluginProcessor proc;
    proc.prepareToPlay(48000.0, 512);
    CHECK(proc.getLatencySamples() == 0, "zero latency");
    CHECK(proc.getNumPrograms() == 36, "36 programs");

    // Default patch sounds.
    const float defaultPeak = render(proc, 30, true);
    CHECK(defaultPeak > 0.01f, "default patch audible");
    allNotesOff(proc);

    // Every parameter exercised at both ends + default, notes on.
    int paramCount = 0;
    for (auto* param : proc.getParameters())
    {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(param);
        if (ranged == nullptr)
            continue;
        ++paramCount;
        for (float normalised : { 0.0f, 1.0f })
        {
            ranged->setValueNotifyingHost(normalised);
            render(proc, 6, true);
            allNotesOff(proc);
        }
        ranged->setValueNotifyingHost(ranged->getDefaultValue());
    }
    std::printf("parameters exercised: %d\n", paramCount);
    CHECK(paramCount >= 180, "completion parameter count");

    // All 36 factory presets load, sound, and recall exactly.
    for (int i = 0; i < TherumFactory::kNumPresets; ++i)
    {
        proc.loadFactoryPreset(i);
        CHECK(proc.getCurrentPresetName() == TherumFactory::kPresets[i].name,
              "preset name");
        const float peak = render(proc, 40, true);
        CHECK(peak > 0.005f && peak <= 1.05f, "preset audible, not clipping host");
        allNotesOff(proc);
    }
    // Exact recall: reload Glass Lead, check a carried value.
    for (int i = 0; i < TherumFactory::kNumPresets; ++i)
        if (juce::String(TherumFactory::kPresets[i].name) == "Glass Lead")
        {
            proc.loadFactoryPreset(i);
            auto* cutoff = proc.getAPVTS().getRawParameterValue(TherumParams::filter1_cutoff);
            CHECK(std::abs(cutoff->load() - 9000.0f) < 1.0f, "preset value recall");
            auto* table = proc.getAPVTS().getRawParameterValue(TherumParams::oscA_table);
            CHECK((int) table->load() == TherumFactory::kPresets[i].tableA + 1,
                  "preset wavetable recall");
        }

    // Wavetable display data is real frame data.
    proc.ensureFactoryTablesLoaded();
    setParam(proc, TherumParams::oscA_table, 4.0f); // Glass Partials
    proc.refreshWavetableBanks();
    float frame[97] {};
    CHECK(proc.getTableFrameSamples(0, 0.5f, frame, 97), "real frame samples");
    float framePeak = 0.0f;
    for (float s : frame) framePeak = std::max(framePeak, std::abs(s));
    CHECK(framePeak > 0.05f, "frame data non-silent");
    CHECK(proc.getTableName(0) == "Glass Partials", "table name");
    CHECK(proc.getDspExtension().bankA != nullptr, "per-osc bank built");
    CHECK(proc.getDspExtension().bankA != nullptr
          && proc.getDspExtension().bankA->getFrameCount() == 64, "64 frames in bank");

    // User wavetable import replaces osc A's table; changing the
    // selector afterwards replaces the import with the factory table.
    {
        auto wavFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
                           .getChildFile("therum_user_table_test.wav");
        juce::MemoryBlock wav;
        auto append32 = [&wav](uint32_t v) { wav.append(&v, 4); };
        auto append16 = [&wav](uint16_t v) { wav.append(&v, 2); };
        const int frames = 4, frameSize = 2048;
        const uint32_t dataBytes = (uint32_t) (frames * frameSize * 4);
        wav.append("RIFF", 4); append32(36 + dataBytes); wav.append("WAVE", 4);
        wav.append("fmt ", 4); append32(16); append16(3); append16(1);
        append32(48000); append32(48000 * 4); append16(4); append16(32);
        wav.append("data", 4); append32(dataBytes);
        for (int f = 0; f < frames; ++f)
            for (int i = 0; i < frameSize; ++i)
            {
                const float v = 0.5f * std::sin(6.2831853f * (f + 1) * i / frameSize);
                wav.append(&v, 4);
            }
        wavFile.replaceWithData(wav.getData(), wav.getSize());
        juce::String report;
        CHECK(proc.importUserWavetable(0, wavFile, report), "user table imports");
        CHECK(proc.getTableName(0) == "therum_user_table_test", "user table named");
        CHECK(proc.getDspExtension().bankA != nullptr
              && proc.getDspExtension().bankA->getFrameCount() == frames,
              "user bank frames");
        setParam(proc, TherumParams::oscA_table, 2.0f); // Pulse Width
        proc.refreshWavetableBanks();
        CHECK(proc.getTableName(0) == "Pulse Width",
              "selector replaces user table");
        wavFile.deleteFile();
    }

    // Arp: held chord steps; clip rests; scale quantizes.
    proc.loadFactoryPreset(0);
    setParam(proc, TherumParams::arp_on, 1.0f);
    setParam(proc, TherumParams::tempo_bpm, 240.0f);
    const float arpPeak = render(proc, 90, true);
    CHECK(arpPeak > 0.005f, "arp sounds");
    CHECK(proc.readVisualState().arpStep >= 0, "arp step advancing");
    allNotesOff(proc);
    setParam(proc, TherumParams::arp_on, 0.0f);
    setParam(proc, TherumParams::clip_on, 1.0f);
    CHECK(render(proc, 60, true) > 0.005f, "clip sounds");
    allNotesOff(proc);
    setParam(proc, TherumParams::clip_on, 0.0f);

    // Editor keyboard + wheels enter the same pipeline.
    proc.editorNoteOn(60, 0.9f);
    CHECK(render(proc, 30, false) > 0.005f, "editor keyboard sounds");
    CHECK(proc.isNoteHeld(60), "editor note held");
    proc.editorPitchBend(2.0f);
    proc.editorModWheel(1.0f);
    render(proc, 10, false);
    proc.editorPitchBend(0.0f);
    proc.editorNoteOff(60);
    allNotesOff(proc);

    // Reactor: breed, then off-isolation is bit-identical.
    // Two fresh instances with identical history: one reactor OFF
    // with extreme reactor knobs + a bred genome, one reactor ON
    // at exact neutral (amount 0, centred knobs) with the same
    // genome. Any sample difference is reactor leakage.
    auto renderReactorCase = [](bool reactorOn, bool extreme) {
        TherumPluginProcessor p;
        p.prepareToPlay(48000.0, 512);
        p.loadFactoryPreset(28); // Neon Pad
        p.breedReactorGenome();
        setParam(p, TherumParams::reactor_on, reactorOn ? 1.0f : 0.0f);
        setParam(p, TherumParams::reactor_amount, extreme ? 1.0f : 0.0f);
        setParam(p, TherumParams::reactor_orbit, extreme ? 1.0f : 0.5f);
        setParam(p, TherumParams::reactor_warp, extreme ? 0.9f : 0.5f);
        setParam(p, TherumParams::reactor_wtA, extreme ? 0.0f : 0.5f);
        setParam(p, TherumParams::reactor_wtB, extreme ? 1.0f : 0.5f);
        juce::AudioBuffer<float> buffer(2, 512);
        std::vector<float> out;
        for (int b = 0; b < 30; ++b)
        {
            juce::MidiBuffer midi;
            if (b == 0)
                midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), 0);
            p.processBlock(buffer, midi);
            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                out.push_back(buffer.getSample(0, i));
                out.push_back(buffer.getSample(1, i));
            }
        }
        return out;
    };
    proc.loadFactoryPreset(28);
    proc.breedReactorGenome();
    CHECK(proc.reactorGenomeValid(), "genome bred");
    CHECK(proc.getReactorOffspringName().isNotEmpty(), "offspring named");
    const auto offExtreme = renderReactorCase(false, true);
    const auto onNeutral = renderReactorCase(true, false);
    const auto onExtreme = renderReactorCase(true, true);
    CHECK(offExtreme.size() == onNeutral.size(), "render sizes match");
    double maxDiff = 0.0, onDiff = 0.0;
    for (size_t i = 0; i < offExtreme.size() && i < onNeutral.size(); ++i)
    {
        maxDiff = std::max(maxDiff, (double) std::abs(offExtreme[i] - onNeutral[i]));
        onDiff = std::max(onDiff, (double) std::abs(onExtreme[i] - onNeutral[i]));
    }
    std::printf("reactor off-extreme vs on-neutral max diff: %g\n", maxDiff);
    CHECK(maxDiff == 0.0, "reactor off leaves main synth bit-identical");
    CHECK(onDiff > 1.0e-4, "reactor on audibly offsets");
    render(proc, 10, true);
    allNotesOff(proc);

    // ARC Guard measurement populated.
    const auto& visual = proc.readVisualState();
    CHECK(visual.guard.measured, "guard measured");
    CHECK(visual.guard.peak > 0.0f, "guard peak measured");

    // State round-trip incl. genome + preset identity.
    juce::MemoryBlock state;
    proc.getStateInformation(state);
    TherumPluginProcessor proc3;
    proc3.prepareToPlay(48000.0, 512);
    proc3.setStateInformation(state.getData(), (int) state.getSize());
    CHECK(proc3.getCurrentPresetName() == proc.getCurrentPresetName(),
          "state preset identity");
    CHECK(proc3.reactorGenomeValid() == proc.reactorGenomeValid(),
          "state genome recall");
    // Garbage state leaves the patch untouched.
    const auto nameBefore = proc3.getCurrentPresetName();
    const char garbage[] = "not a therum state";
    proc3.setStateInformation(garbage, (int) sizeof(garbage));
    CHECK(proc3.getCurrentPresetName() == nameBefore, "garbage state rejected");

    // User preset save/load round-trip.
    auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory)
                   .getChildFile("therum_exercise_test.therumpreset");
    CHECK(proc.saveUserPreset(tmp), "user preset saves");
    TherumPluginProcessor proc4;
    proc4.prepareToPlay(48000.0, 512);
    CHECK(proc4.loadUserPreset(tmp), "user preset loads");
    tmp.deleteFile();

    std::printf("processor-exercise: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
