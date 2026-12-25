#pragma once
#include <JuceHeader.h>
#include "TherumPluginProcessor.h"

#include <map>
#include <memory>
#include <utility>
#include <vector>

// Therum editor: Serum-exact grid in the original Therum colours
// (Gary, 2026-12-23), with the Living Reactor as a magenta add-on
// tab. Completion pass 2026-12-25 (slice B): every knob, combo,
// button, step box and key in the approved layout is a live
// control -- ENV 1-4, LFO 1-6, macros 1-8, arp/clip/transpose/
// key/scale/swing, playable keyboard with pitch/mod wheels,
// 16-slot modulation matrix assignment (combos + drag source onto
// a row), preset browser over the 36 embedded factory presets,
// per-oscillator wavetable selection/import with emerging lines
// drawn from the real table frames, and the Living Reactor Genome
// Breeder + measured ARC Guard with a true off state.
// Drawing is JUCE CPU Graphics only (Catalina-safe, no GPU), and
// paint reads the processor's triple-buffered visual snapshot, so
// a stalled or closed editor cannot touch the audio.
class TherumPluginEditor : public juce::AudioProcessorEditor,
                           private juce::Timer
{
public:
    explicit TherumPluginEditor(TherumPluginProcessor&);
    ~TherumPluginEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress&) override;
    bool keyStateChanged(bool isKeyDown) override;

    // Page indices: 0 OSC, 1 MIX, 2 FX, 3 MATRIX, 4 GLOBAL, 5 REACTOR.
    void showPage(int page);
    int getPage() const { return currentPage; }
    // Pull the latest triple-buffered visual snapshot (timer does
    // this at 30 Hz; exposed for still rendering/tests).
    void refreshVisualState();

private:
    struct Knob
    {
        juce::Slider slider;
        juce::Label label;
        int page = -1; // -1 = always visible (top bar / lower half)
    };

    // Preset browser overlay model (factory presets, filtered).
    struct BrowserModel : juce::ListBoxModel
    {
        TherumPluginEditor& editor;
        explicit BrowserModel(TherumPluginEditor& e) : editor(e) {}
        int getNumRows() override;
        void paintListBoxItem(int row, juce::Graphics&, int w, int h, bool selected) override;
        void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override;
    };

    void timerCallback() override;
    Knob& addKnob(int page, const juce::String& paramId,
                  const juce::String& label, juce::Colour colour, bool attach = true);
    juce::ComboBox& addCombo(int page, const juce::String& paramId, bool attach = true);
    juce::TextButton& addButton(int page, const juce::String& text,
                                std::function<void()> onClick, bool toggle = false,
                                const juce::String& toggleParamId = {});
    void registerComponent(juce::Component& comp, int page);
    void wireEnvKnobs();
    void wireLfoControls();
    float raw(const char* paramId) const;
    Knob* findKnob(int page, const char* label, int occurrence = 0);
    juce::ComboBox* findCombo(int page, const char* param);
    void placeKnob(Knob& knob, juce::Rectangle<int> cell);
    void placeRow(std::initializer_list<Knob*> knobs, juce::Rectangle<int> area);
    void refreshBrowser();
    void loadBrowserSelection();
    int keyboardNoteAt(juce::Point<int> pos, float& velocity) const;
    void pressKeyboardNote(int note, float velocity);
    void releaseKeyboardNote();

    // Paint helpers (all drawing lives in the editor; controls are
    // real child components laid out over the painted cards).
    void paintTopBar(juce::Graphics&);
    void paintOscPage(juce::Graphics&);
    void paintMixPage(juce::Graphics&);
    void paintFxPage(juce::Graphics&);
    void paintMatrixPage(juce::Graphics&);
    void paintGlobalPage(juce::Graphics&);
    void paintReactorPage(juce::Graphics&);
    void paintLower(juce::Graphics&);
    void paintBottomStrip(juce::Graphics&);
    void card(juce::Graphics&, juce::Rectangle<int> bounds,
              const juce::String& title, juce::Colour accent);
    void wavetableDisplay(juce::Graphics&, juce::Rectangle<int> bounds,
                          int osc, float wtPos, juce::Colour colour);
    void filterCurve(juce::Graphics&, juce::Rectangle<int> bounds);
    void envGraph(juce::Graphics&, juce::Rectangle<int> bounds);
    void lfoGraph(juce::Graphics&, juce::Rectangle<int> bounds);

    TherumPluginProcessor& processor;

    // Declaration order is load-bearing (Live-2026-11-07-014655):
    // components first, attachments after them, so attachments are
    // destroyed while every slider/combo they reference is still
    // alive. The destructor also clears them explicitly.
    std::vector<std::unique_ptr<Knob>> knobs;
    std::map<juce::String, Knob*> knobByName;
    std::vector<std::unique_ptr<juce::ComboBox>> combos;
    std::map<juce::String, juce::ComboBox*> comboByName;
    std::vector<std::unique_ptr<juce::TextButton>> buttons;
    std::vector<std::pair<juce::Component*, int>> pageComponents;
    juce::TextButton tabButtons[6];
    juce::TextButton envButtons[4];
    juce::TextButton lfoButtons[6];
    juce::Slider pitchWheel, modWheel;
    juce::Label pitchLabel, modLabel;

    // Preset browser overlay.
    BrowserModel browserModel { *this };
    juce::ListBox browserList { "presets", &browserModel };
    juce::TextEditor browserSearch;
    juce::ComboBox browserCategory;
    juce::TextButton browserClose { "CLOSE" }, browserLoad { "LOAD" };
    std::vector<int> browserRows; // factory indices currently shown
    bool browserVisible = false;

    std::unique_ptr<juce::LookAndFeel> lookAndFeel;
    std::unique_ptr<juce::FileChooser> fileChooser;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>> sliderAttachments;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> comboAttachments;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>> buttonAttachments;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>> envAttachments;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>> lfoAttachments;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> lfoComboAttachments;

    int currentPage = 0;
    int currentEnv = 0; // 0..3 = ENV 1..4
    int currentLfo = 0; // 0..5 = LFO 1..6
    int keyboardOctave = 0;
    int pressedNote = -1;
    int dragSource = -1; // matrix drag-assign source index
    juce::Point<int> dragPos;
    float animPhase = 0.0f;
    TherumPerf::VisualState visual;
    float audioPeakL = 0.0f, audioPeakR = 0.0f;
    int audioVoices = 0;

    // Card geometry, recomputed in resized() and shared with paint().
    juce::Rectangle<int> topBar, pageArea, lowerArea, bottomStrip, keyboardArea;
    juce::Rectangle<int> subCard, noiseCard, oscACard, oscBCard, filterCard;
    juce::Rectangle<int> macrosCard, envCard, lfoCard, veloCard;
    juce::Rectangle<int> pageCardA, pageCardB, pageCardC, pageCardD;
    juce::Rectangle<int> clipStepsArea, browserArea;
};
