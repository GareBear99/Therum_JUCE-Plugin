#pragma once
#include <JuceHeader.h>
#include "../DSP/Voicing/VoiceManager.h"
#include "../Preset/TherumPerformanceEngine.h"
#include "../Preset/TherumDspInterface.h"

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

// Therum processor. Audio path: MIDI (host + editor keyboard) ->
// transpose / key-scale quantize -> arp/clip scheduler -> voice
// manager, with the performance engine (ENV 3/4, LFO 1-6 shadows,
// macros 1-8, 16-slot matrix, Living Reactor offset layer) applied
// to a per-sample copy of TherumVoiceParams. Modulation never
// writes APVTS, so automation/recall/manual control cannot fight
// it, and the reactor layer is skipped entirely when off, leaving
// the main synth bit-identical. Zero latency, no oversampling.
class TherumPluginProcessor : public juce::AudioProcessor
{
public:
    TherumPluginProcessor();
    ~TherumPluginProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    const juce::String getName() const override { return "THERUM"; }
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;

    // The release tail is real now (a voice keeps rendering until its
    // envelope finishes), so report it honestly instead of zero.
    double getTailLengthSeconds() const override { return voiceManager.getTailLengthSeconds(); }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }

    // Programs are the 36 embedded factory presets.
    int getNumPrograms() override;
    int getCurrentProgram() override { return currentProgram; }
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    juce::AudioProcessorValueTreeState& getAPVTS() { return apvts; }
    const VoiceManager& getVoiceManager() const { return voiceManager; }

    // ---- editor-facing API (message thread) -------------------------
    // Preset browser: load a factory preset by index (resets every
    // parameter to its default first, then applies the preset's 63
    // values + wavetable selections, so recall is exact).
    void loadFactoryPreset (int index);
    int getCurrentPresetIndex() const { return currentProgram; }
    juce::String getCurrentPresetName() const;
    juce::String getCurrentPresetAuthor() const;
    juce::String getCurrentPresetDescription() const;
    juce::String getCurrentPresetCategory() const;
    // User preset save/load (APVTS state XML via PresetIO).
    bool saveUserPreset (const juce::File& file);
    bool loadUserPreset (const juce::File& file);

    // Editor keyboard / wheels. Notes enter the same pipeline as
    // host MIDI (transpose/scale/arp apply identically).
    void editorNoteOn (int note, float velocity);
    void editorNoteOff (int note);
    void editorPitchBend (float semis);   // -bend_range..+bend_range
    void editorModWheel (float value01);
    bool isNoteHeld (int note) const;

    // Wavetables: selection is an APVTS choice (0 = built-in
    // default shapes, 1..16 = factory tables). Decoded frame data
    // for the emerging-lines display; loading happens off the
    // audio thread. User WAV import replaces the oscillator's
    // table until a factory/default table is reselected.
    void ensureFactoryTablesLoaded();
    // Rebuild per-oscillator banks if the table selection changed
    // (message thread; editor polls this so host automation of the
    // table choice is picked up while the editor is open).
    void refreshWavetableBanks() { refreshTableBanks(); }
    juce::String getTableName (int osc) const;
    // Copy `points` samples of one frame of the oscillator's
    // current table (framePos 0..1 across its frames). Returns
    // false when only the built-in default bank is selected, in
    // which case the editor draws the default shapes from
    // getDefaultShapeSample().
    bool getTableFrameSamples (int osc, float framePos, float* out, int points) const;
    static float getDefaultShapeSample (float wtPos, float phase01);
    bool importUserWavetable (int osc, const juce::File& file, juce::String& report);

    // Living Reactor Genome Breeder (message thread). Parents are
    // factory preset indices; breeding is deterministic for the
    // current seed and only drives the reactor offset layer.
    void breedReactorGenome();
    bool reactorGenomeValid() const { return genomes[genomeActive.load(std::memory_order_acquire)].valid; }
    juce::String getReactorOffspringName() const { return offspringName; }

    // Visual state snapshot for the editor (triple-buffered; the
    // editor can stall or close without touching audio).
    const TherumPerf::VisualState& readVisualState() { return visualState.read(); }
    // Slice A transport: audio visual snapshot (triple-atomic,
    // published by VoiceManager) and deca animation state
    // (editor publishes, audio never reads it).
    bool acquireAudioVisualSnapshot(therum::transport::AudioVisualSnapshot& out)
    {
        return voiceManager.acquireVisualSnapshot(out);
    }
    void publishAnimationState(double phaseSeconds, int page, int width, int height,
                               bool editorOpen);

    // The extension struct handed to the DSP slice (see
    // Preset/TherumDspInterface.h). Filled every block.
    const TherumVoiceParamsExtension& getDspExtension() const { return dspExtension; }

private:
    struct QueuedNote { int note; float velocity; bool on; };

    void handleMidiMessage (const juce::MidiMessage& msg);
    void noteOnPipeline (int note, float velocity);
    void noteOffPipeline (int note);
    void allNotesOffPipeline();
    void triggerModSources (int note, float velocity);
    void releaseModSources();
    void refreshTableBanks(); // message thread
    void applyPresetValues (int index);
    float raw (const char* id) const
    {
        if (auto* v = apvts.getRawParameterValue (id))
            return v->load();
        return 0.0f;
    }

    juce::AudioProcessorValueTreeState apvts;
    VoiceManager voiceManager;
    double currentSampleRate = 44100.0;
    int currentProgram = -1; // -1 = init / user patch
    juce::String userPresetName;

    // Performance engine state (audio thread).
    TherumPerf::Envelope envShadow[4];
    TherumPerf::Lfo lfoShadow[6];
    TherumPerf::Arpeggiator arp;
    TherumPerf::GuardMeter guardMeter;
    TherumPerf::GuardSnapshot guardSnapshot;
    TherumPerf::TripleBuffer<TherumPerf::VisualState> visualState;
    // Double-buffered: breeding (message thread) writes the
    // inactive genome and flips the index; audio reads the active
    // one, so breeding while playing can never tear a gene set.
    TherumPerf::Genome genomes[2];
    std::atomic<int> genomeActive { 0 };
    juce::String offspringName;
    uint32_t breedSeed = 1;
    float modWheel = 0.0f;
    float editorBendSemis = 0.0f;
    float hostBendSemis = 0.0f;
    float lastVelocity = 0.0f;
    int lastNote = 60;
    float randomSource = 0.0f;
    uint32_t randomRng = 1234567u;
    int heldNoteCount = 0;
    std::array<std::atomic<int>, 128> heldNotes {}; // post-transpose/scale, pipeline
    std::array<std::atomic<int>, 128> rawHeldNotes {}; // as played, for editor key lights
    bool arpWasActive = false;
    double currentBpm = 120.0;
    bool hostPlaying = false;

    // Editor notes travel the VoiceManager SPSC control ring
    // (message -> audio); the processor drains it at block start
    // into the same pipeline as host MIDI.
    std::uint64_t animationSequence = 0;
    std::atomic<float> editorBendAtomic { 0.0f };
    std::atomic<float> editorModAtomic { -1.0f }; // -1 = untouched

    // Decoded factory tables + per-oscillator banks (message
    // thread owns; audio thread only sees them through the DSP
    // extension once the DSP slice consumes it).
    std::mutex tableMutex;
    bool factoryTablesLoaded = false;
    std::vector<std::vector<float>> factoryTableData; // 16 x 64*2048
    std::shared_ptr<const WavetableBank> oscBank[2];
    std::vector<float> userTableData[2];
    juce::String userTableName[2];
    int lastTableSelection[2] = { -1, -1 };

    TherumVoiceParamsExtension dspExtension;

    // Processor post stage: EQ / compressor / utility / filter pan
    // balance. Zero latency, one-pole based, bypassed exactly when
    // their switches are off.
    struct PostStage
    {
        float lpState[2] = { 0.0f, 0.0f };   // EQ low band split
        float hpState[2] = { 0.0f, 0.0f };   // EQ high band split
        float compEnv = 0.0f;
        float toneState[2] = { 0.0f, 0.0f };
        void reset() { lpState[0] = lpState[1] = hpState[0] = hpState[1] = toneState[0] = toneState[1] = compEnv = 0.0f; }
    };
    PostStage post;
};
