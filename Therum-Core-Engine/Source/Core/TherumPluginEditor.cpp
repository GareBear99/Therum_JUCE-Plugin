#include "TherumPluginEditor.h"
#include "ParameterIDs.h"
#include "../Preset/FactoryContent.h"

#include <cmath>

// Original Therum HTML colours, verbatim.
namespace TherumColours
{
    const juce::Colour bg      { 0xff050816 };
    const juce::Colour shell   { 0xff0b1124 };
    const juce::Colour card    { 0xff13192c };
    const juce::Colour alt     { 0xff0d1224 };
    const juce::Colour cyan    { 0xff00f6ff };
    const juce::Colour magenta { 0xffff4fd8 };
    const juce::Colour violet  { 0xff8b5cf6 };
    const juce::Colour amber   { 0xffff8c46 };
    const juce::Colour text    { 0xffeef4ff };
    const juce::Colour muted   { 0xffa8b8d8 };
    const juce::Colour line    { 0xff232c4a };
}
using namespace TherumColours;

namespace
{
    // Serum-style rotary: dark disc, thin track arc, coloured value
    // arc, pointer line. Colour comes from the slider's fill colour.
    struct TherumLookAndFeel : juce::LookAndFeel_V4
    {
        void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                              float sliderPos, float startAngle, float endAngle,
                              juce::Slider& slider) override
        {
            auto bounds = juce::Rectangle<float>((float) x, (float) y,
                                                 (float) width, (float) height).reduced(2.0f);
            auto centre = bounds.getCentre();
            auto radius = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.5f;
            auto colour = slider.findColour(juce::Slider::rotarySliderFillColourId);
            if (! slider.isEnabled())
                colour = muted.withAlpha(0.35f);

            g.setColour(alt);
            g.fillEllipse(centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f);
            g.setColour(line);
            g.drawEllipse(centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f, 1.0f);

            auto arcRadius = radius - 2.5f;
            juce::Path track, value;
            track.addCentredArc(centre.x, centre.y, arcRadius, arcRadius, 0.0f,
                                startAngle, endAngle, true);
            g.setColour(line.withAlpha(0.9f));
            g.strokePath(track, juce::PathStrokeType(2.0f));

            auto angle = startAngle + sliderPos * (endAngle - startAngle);
            value.addCentredArc(centre.x, centre.y, arcRadius, arcRadius, 0.0f,
                                startAngle, angle, true);
            g.setColour(colour);
            g.strokePath(value, juce::PathStrokeType(2.4f));

            juce::Point<float> pointer(centre.x + std::sin(angle) * radius * 0.72f,
                                       centre.y - std::cos(angle) * radius * 0.72f);
            g.drawLine({ centre, pointer }, 2.0f);
            g.fillEllipse(centre.x - 2.0f, centre.y - 2.0f, 4.0f, 4.0f);
        }

        juce::Font getComboBoxFont(juce::ComboBox&) override
        {
            return juce::Font(12.5f);
        }
        juce::Font getTextButtonFont(juce::TextButton&, int) override
        {
            return juce::Font(12.0f);
        }
    };

    juce::Font font(float size, bool bold = false)
    {
        return juce::Font(size, bold ? juce::Font::bold : juce::Font::plain);
    }
}

TherumPluginEditor::TherumPluginEditor(TherumPluginProcessor& p)
    : AudioProcessorEditor(&p), processor(p)
{
    lookAndFeel = std::make_unique<TherumLookAndFeel>();
    setLookAndFeel(lookAndFeel.get());

    setResizable(true, true);
    setResizeLimits(1100, 620, 1920, 1080);

    // ---- top bar tabs -------------------------------------------------
    const char* tabNames[6] = { "OSC", "MIX", "FX", "MATRIX", "GLOBAL", "REACTOR\nADD-ON" };
    for (int i = 0; i < 6; ++i)
    {
        tabButtons[i].setButtonText(tabNames[i]);
        tabButtons[i].setColour(juce::TextButton::buttonColourId, alt);
        tabButtons[i].setColour(juce::TextButton::textColourOffId, muted);
        tabButtons[i].onClick = [this, i] { showPage(i); };
        addAndMakeVisible(tabButtons[i]);
    }
    addKnob(-1, TherumParams::masterGain, "MASTER", cyan);
    addButton(-1, "<", [this] {
        int i = processor.getCurrentPresetIndex();
        processor.loadFactoryPreset(i <= 0 ? TherumFactory::kNumPresets - 1 : i - 1);
        repaint();
    });
    addButton(-1, ">", [this] {
        int i = processor.getCurrentPresetIndex();
        processor.loadFactoryPreset(i < 0 || i + 1 >= TherumFactory::kNumPresets ? 0 : i + 1);
        repaint();
    });
    addButton(-1, "BROWSE", [this] {
        browserVisible = ! browserVisible;
        refreshBrowser();
        resized(); repaint();
    });

    // ---- OSC page -----------------------------------------------------
    // SUB / NOISE column
    addKnob(0, TherumParams::sub_octave, "OCTAVE", cyan);
    addKnob(0, TherumParams::sub_pan, "PAN", cyan);
    addKnob(0, TherumParams::sub_level, "LEVEL", cyan);
    addKnob(0, TherumParams::noise_pitch, "PITCH", violet);
    addKnob(0, TherumParams::noise_phase, "PHASE", violet);
    addKnob(0, TherumParams::noise_rand, "RAND", violet);
    addCombo(0, TherumParams::noise_type);
    addButton(0, "", [] {}, true, TherumParams::sub_on);
    addButton(0, "", [] {}, true, TherumParams::noise_on);

    // OSC A (cyan) / OSC B (magenta): Serum's exact two knob rows.
    addCombo(0, TherumParams::oscA_octave);
    addCombo(0, TherumParams::oscB_octave);
    addCombo(0, TherumParams::oscA_warpMode);
    addCombo(0, TherumParams::oscB_warpMode);
    addCombo(0, TherumParams::oscA_table);
    addCombo(0, TherumParams::oscB_table);
    addCombo(0, TherumParams::oscA_semi);
    addCombo(0, TherumParams::oscB_semi);
    addKnob(0, TherumParams::oscA_fine, "FIN", cyan);
    addKnob(0, TherumParams::oscB_fine, "FIN", magenta);
    addButton(0, "", [] {}, true, TherumParams::oscA_on);
    addButton(0, "", [] {}, true, TherumParams::oscB_on);
    for (int osc = 0; osc < 2; ++osc)
        addButton(0, "IMPORT", [this, osc] {
            fileChooser = std::make_unique<juce::FileChooser>(
                "Import wavetable WAV", juce::File(), "*.wav");
            fileChooser->launchAsync(juce::FileBrowserComponent::openMode
                                     | juce::FileBrowserComponent::canSelectFiles,
                [this, osc](const juce::FileChooser& fc) {
                    auto file = fc.getResult();
                    if (file.existsAsFile())
                    {
                        juce::String report;
                        processor.importUserWavetable(osc, file, report);
                        repaint();
                    }
                });
        });
    addKnob(0, TherumParams::oscA_unison, "UNISON", cyan);
    addKnob(0, TherumParams::oscA_detune, "DETUNE", cyan);
    addKnob(0, TherumParams::oscA_uniSpread, "BLEND", cyan);
    addKnob(0, TherumParams::oscA_phase, "PHASE", cyan);
    addKnob(0, TherumParams::oscA_rand, "RAND", cyan);
    addKnob(0, TherumParams::oscA_wtPos, "WT POS", cyan);
    addKnob(0, TherumParams::oscA_warpAmt, "WARP", cyan);
    addKnob(0, TherumParams::fmBA, "FM B>A", cyan);
    addKnob(0, TherumParams::oscA_pan, "PAN", cyan);
    addKnob(0, TherumParams::oscA_level, "LEVEL", cyan);

    addKnob(0, TherumParams::oscB_unison, "UNISON", magenta);
    addKnob(0, TherumParams::oscB_detune, "DETUNE", magenta);
    addKnob(0, TherumParams::oscB_uniSpread, "BLEND", magenta);
    addKnob(0, TherumParams::oscB_phase, "PHASE", magenta);
    addKnob(0, TherumParams::oscB_rand, "RAND", magenta);
    addKnob(0, TherumParams::oscB_wtPos, "WT POS", magenta);
    addKnob(0, TherumParams::oscB_warpAmt, "WARP", magenta);
    addKnob(0, TherumParams::ringBA, "RM A>B", magenta);
    addKnob(0, TherumParams::oscB_pan, "PAN", magenta);
    addKnob(0, TherumParams::oscB_level, "LEVEL", magenta);

    // FILTER 1 (amber)
    addCombo(0, TherumParams::filter1_type);
    addKnob(0, TherumParams::filter1_cutoff, "CUTOFF", amber);
    addKnob(0, TherumParams::filter1_reso, "RES", amber);
    addKnob(0, TherumParams::filter1_pan, "PAN", amber);
    addKnob(0, TherumParams::filter1_drive, "DRIVE", amber);
    addKnob(0, TherumParams::filter1_fat, "FAT", amber);
    addKnob(0, TherumParams::filter1_mix, "MIX", amber);
    addKnob(0, TherumParams::noise_level, "LEVEL", violet); // NOISE LEVEL, occ 3
    addButton(0, "", [] {}, true, TherumParams::filter1_on);
    addButton(0, "A", [] {}, true, TherumParams::filter1_routeA);
    addButton(0, "B", [] {}, true, TherumParams::filter1_routeB);
    addButton(0, "N", [] {}, true, TherumParams::filter1_routeN);
    addButton(0, "S", [] {}, true, TherumParams::filter1_routeS);

    // ---- MIX page: same engine params, channel-strip view -------------
    addKnob(1, TherumParams::oscA_level, "LEVEL", cyan);
    addKnob(1, TherumParams::oscA_pan, "PAN", cyan);
    addKnob(1, TherumParams::oscB_level, "LEVEL", magenta);
    addKnob(1, TherumParams::oscB_pan, "PAN", magenta);
    addKnob(1, TherumParams::sub_level, "LEVEL", cyan);
    addKnob(1, TherumParams::sub_pan, "PAN", cyan);
    addKnob(1, TherumParams::noise_level, "LEVEL", violet);
    addKnob(1, TherumParams::noise_pan, "PAN", violet);
    addKnob(1, TherumParams::filter1_drive, "DRIVE", amber);
    addKnob(1, TherumParams::filter1_keytrack, "KEYTRK", amber);
    addKnob(1, TherumParams::masterGain, "MASTER", cyan);

    // ---- FX page -------------------------------------------------------
    addKnob(2, TherumParams::fx_distDrive, "DRIVE", amber);
    addKnob(2, TherumParams::fx_distTone, "TONE", amber);
    addKnob(2, TherumParams::fx_distMix, "MIX", amber);
    addKnob(2, TherumParams::fx_chorusRate, "RATE", cyan);
    addKnob(2, TherumParams::fx_chorusDepth, "DEPTH", cyan);
    addKnob(2, TherumParams::fx_chorusMix, "MIX", cyan);
    addKnob(2, TherumParams::fx_delayTime, "TIME", violet);
    addKnob(2, TherumParams::fx_delayFeedback, "FEEDBK", violet);
    addKnob(2, TherumParams::fx_delayTone, "TONE", violet);
    addKnob(2, TherumParams::fx_delayMix, "MIX", violet);
    addKnob(2, TherumParams::fx_reverbSize, "SIZE", magenta);
    addKnob(2, TherumParams::fx_reverbDecay, "DECAY", magenta);
    addKnob(2, TherumParams::fx_reverbMix, "MIX", magenta);
    addKnob(2, TherumParams::fx_eqLow, "LOW", cyan);
    addKnob(2, TherumParams::fx_eqMid, "MID", cyan);
    addKnob(2, TherumParams::fx_eqHigh, "HIGH", cyan);
    addKnob(2, TherumParams::fx_compAmount, "AMOUNT", amber);
    addKnob(2, TherumParams::fx_utilGain, "GAIN", violet);
    addKnob(2, TherumParams::fx_utilPan, "PAN", violet);
    addButton(2, "", [] {}, true, TherumParams::fx_distOn);
    addButton(2, "", [] {}, true, TherumParams::fx_chorusOn);
    addButton(2, "", [] {}, true, TherumParams::fx_delayOn);
    addButton(2, "", [] {}, true, TherumParams::fx_reverbOn);
    addButton(2, "", [] {}, true, TherumParams::fx_eqOn);
    addButton(2, "", [] {}, true, TherumParams::fx_compOn);
    addButton(2, "MONO", [] {}, true, TherumParams::fx_utilMono);
    addButton(2, "", [] {}, true, TherumParams::fx_utilOn);

    // ---- MATRIX page: the engine's real fixed routings -----------------
    for (int i = 0; i < TherumPerf::kMatrixSlots; ++i)
    {
        addCombo(3, TherumParams::matrixSourceId(i + 1));
        addCombo(3, TherumParams::matrixDestId(i + 1));
        addKnob(3, TherumParams::matrixDepthId(i + 1),
                "DEPTH " + juce::String(i + 1), violet);
    }
    // Legacy fixed routings stay reachable here too.
    addKnob(3, TherumParams::env2_toCutoff, "ENV2>CUT", cyan);
    addKnob(3, TherumParams::env2_toWtA, "ENV2>WT A", cyan);
    addKnob(3, TherumParams::lfo_toCutoff, "LFO1>CUT", violet);
    addKnob(3, TherumParams::lfo_toWtA, "LFO1>WT A", violet);
    addKnob(3, TherumParams::lfo_toWtB, "LFO1>WT B", violet);
    addKnob(3, TherumParams::lfo_toPitch, "LFO1>PITCH", violet);

    // ---- GLOBAL page ---------------------------------------------------
    addCombo(4, TherumParams::qualityMode);
    addCombo(4, TherumParams::voice_mode);
    addCombo(4, TherumParams::oscA_morphMode);
    addCombo(4, TherumParams::oscA_morphPhase);
    addCombo(4, TherumParams::oscB_morphMode);
    addCombo(4, TherumParams::oscB_morphPhase);
    addKnob(4, TherumParams::glide_ms, "PORTA", violet);
    addKnob(4, TherumParams::filter1_keytrack, "KEYTRK", amber);
    addKnob(4, TherumParams::masterGain, "MASTER", cyan);
    addKnob(4, TherumParams::poly_count, "POLY", cyan);
    addKnob(4, TherumParams::bend_range, "BEND", cyan);
    addKnob(4, TherumParams::tempo_bpm, "TEMPO", violet);
    addKnob(4, TherumParams::glide_curve, "CURVE", violet);
    addButton(4, "PRESET BROWSER", [this] {
        browserVisible = true; refreshBrowser(); resized(); repaint();
    });
    addButton(4, "SAVE PRESET", [this] {
        fileChooser = std::make_unique<juce::FileChooser>(
            "Save Therum preset", juce::File(), "*.therumpreset");
        fileChooser->launchAsync(juce::FileBrowserComponent::saveMode
                                 | juce::FileBrowserComponent::canSelectFiles,
            [this](const juce::FileChooser& fc) {
                auto file = fc.getResult();
                if (file != juce::File())
                    processor.saveUserPreset(file);
            });
    });
    addButton(4, "LOAD PRESET", [this] {
        fileChooser = std::make_unique<juce::FileChooser>(
            "Load Therum preset", juce::File(), "*.therumpreset;*.xml");
        fileChooser->launchAsync(juce::FileBrowserComponent::openMode
                                 | juce::FileBrowserComponent::canSelectFiles,
            [this](const juce::FileChooser& fc) {
                auto file = fc.getResult();
                if (file.existsAsFile() && processor.loadUserPreset(file))
                    repaint();
            });
    });

    // ---- REACTOR add-on page: isolated offset-layer controls ---------
    addKnob(5, TherumParams::reactor_orbit, "ORBIT", magenta);
    addKnob(5, TherumParams::reactor_warp, "WARP", magenta);
    addKnob(5, TherumParams::reactor_wtA, "WT A", cyan);
    addKnob(5, TherumParams::reactor_wtB, "WT B", magenta);
    addKnob(5, TherumParams::reactor_amount, "AMOUNT", magenta);
    addKnob(5, TherumParams::reactor_mutate, "MUTATE", cyan);
    addCombo(5, TherumParams::reactor_parentA);
    addCombo(5, TherumParams::reactor_parentB);
    addButton(5, "BREED", [this] { processor.breedReactorGenome(); repaint(); });
    addButton(5, "REACTOR ON", [] {}, true, TherumParams::reactor_on);

    // ---- lower half (always visible, exactly as Serum) -----------------
    // MACROS 1-8: 1/2 legacy voice routes, 3-8 centred matrix sources.
    addKnob(-1, TherumParams::macro1, "ORBIT", magenta);
    addKnob(-1, TherumParams::macro2, "WARP", magenta);
    addKnob(-1, TherumParams::macro3, "GRAVITY", magenta);
    addKnob(-1, TherumParams::macro4, "GENOME", magenta);
    addKnob(-1, TherumParams::macro5, "DRIVE", cyan);
    addKnob(-1, TherumParams::macro6, "WIDTH", cyan);
    addKnob(-1, TherumParams::macro7, "SHIMMER", cyan);
    addKnob(-1, TherumParams::macro8, "MUTATE", cyan);

    // ENV 1 / ENV 2 selector + ATK HOLD DEC SUS REL row.
    for (int i = 0; i < 4; ++i)
    {
        envButtons[i].setButtonText("ENV " + juce::String(i + 1));
        envButtons[i].setColour(juce::TextButton::buttonColourId, alt);
        envButtons[i].setColour(juce::TextButton::textColourOffId, muted);
        envButtons[i].onClick = [this, i] { currentEnv = i; wireEnvKnobs(); resized(); repaint(); };
        addAndMakeVisible(envButtons[i]);
    }
    addKnob(-1, TherumParams::env1_attack, "ATK", cyan, false);   // rewired by wireEnvKnobs
    addKnob(-1, TherumParams::env1_hold, "HOLD", cyan, false);
    addKnob(-1, TherumParams::env1_decay, "DEC", cyan, false);
    addKnob(-1, TherumParams::env1_sustain, "SUS", cyan, false);
    addKnob(-1, TherumParams::env1_release, "REL", cyan, false);
    wireEnvKnobs();

    // LFO 1-6 selector + shape/sync combos + Serum row, all rewired
    // to the selected LFO by wireLfoControls().
    for (int i = 0; i < 6; ++i)
    {
        lfoButtons[i].setButtonText("LFO " + juce::String(i + 1));
        lfoButtons[i].setColour(juce::TextButton::buttonColourId, alt);
        lfoButtons[i].setColour(juce::TextButton::textColourOffId, muted);
        lfoButtons[i].onClick = [this, i] { currentLfo = i; wireLfoControls(); resized(); repaint(); };
        addAndMakeVisible(lfoButtons[i]);
    }
    addCombo(-1, TherumParams::lfo_shape, false);
    addCombo(-1, TherumParams::lfo1_sync, false);
    addKnob(-1, TherumParams::lfo_rate, "RATE", violet, false);
    addKnob(-1, TherumParams::lfo1_rise, "RISE", violet, false);
    addKnob(-1, TherumParams::lfo1_delay, "DELAY", violet, false);
    addKnob(-1, TherumParams::lfo1_smooth, "SMOOTH", violet, false);
    addKnob(-1, TherumParams::lfo1_phase, "PHASE", violet, false);
    wireLfoControls();

    // VELO / VOICING
    addKnob(-1, TherumParams::vel_toCutoff, "VEL>CUT", amber);
    addKnob(-1, TherumParams::note_toReso, "NOTE>RES", amber);
    addCombo(-1, TherumParams::voice_mode);

    // Bottom strip: arp/clip/transpose/key/scale/swing + PORTA/CURVE
    addButton(-1, "ARP", [] {}, true, TherumParams::arp_on);
    addButton(-1, "CLIP", [] {}, true, TherumParams::clip_on);
    addCombo(-1, TherumParams::arp_mode);
    addCombo(-1, TherumParams::arp_rate);
    addKnob(-1, TherumParams::arp_gate, "GATE", magenta);
    addKnob(-1, TherumParams::arp_octaves, "OCT", magenta);
    addKnob(-1, TherumParams::swing, "SWING", magenta);
    addCombo(-1, TherumParams::transpose);
    addCombo(-1, TherumParams::key_root);
    addCombo(-1, TherumParams::scale_mode);
    addButton(-1, "OCT-", [this] { keyboardOctave = juce::jlimit(-2, 2, keyboardOctave - 1); repaint(); });
    addButton(-1, "OCT+", [this] { keyboardOctave = juce::jlimit(-2, 2, keyboardOctave + 1); repaint(); });
    addKnob(-1, TherumParams::glide_ms, "PORTA", violet);
    addKnob(-1, TherumParams::glide_curve, "CURVE", violet);

    // Pitch / mod wheels (real performance controls).
    for (auto* wheel : { &pitchWheel, &modWheel })
    {
        wheel->setSliderStyle(juce::Slider::LinearVertical);
        wheel->setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        wheel->setColour(juce::Slider::thumbColourId, cyan);
        wheel->setColour(juce::Slider::trackColourId, line);
        wheel->setColour(juce::Slider::backgroundColourId, alt);
        addAndMakeVisible(*wheel);
    }
    pitchWheel.setRange(-1.0, 1.0, 0.0);
    pitchWheel.setValue(0.0, juce::dontSendNotification);
    pitchWheel.onValueChange = [this] {
        processor.editorPitchBend((float) pitchWheel.getValue() * raw(TherumParams::bend_range));
    };
    pitchWheel.onDragEnd = [this] { pitchWheel.setValue(0.0, juce::sendNotification); };
    modWheel.setRange(0.0, 1.0, 0.0);
    modWheel.setValue(0.0, juce::dontSendNotification);
    modWheel.onValueChange = [this] { processor.editorModWheel((float) modWheel.getValue()); };
    pitchLabel.setText("PITCH", juce::dontSendNotification);
    modLabel.setText("MOD", juce::dontSendNotification);
    for (auto* label : { &pitchLabel, &modLabel })
    {
        label->setFont(font(8.5f, true));
        label->setJustificationType(juce::Justification::centred);
        label->setColour(juce::Label::textColourId, muted);
        addAndMakeVisible(*label);
    }

    // Preset browser overlay components.
    browserCategory.addItemList({ "All", "Init", "Bass", "Lead", "Pad", "FX" }, 1);
    browserCategory.setSelectedId(1, juce::dontSendNotification);
    browserCategory.onChange = [this] { refreshBrowser(); };
    browserSearch.setTextToShowWhenEmpty("Search presets...", muted);
    browserSearch.onTextChange = [this] { refreshBrowser(); };
    browserClose.onClick = [this] { browserVisible = false; resized(); repaint(); };
    browserLoad.onClick = [this] { loadBrowserSelection(); };
    for (auto* comp : { (juce::Component*) &browserList, (juce::Component*) &browserSearch,
                        (juce::Component*) &browserCategory, (juce::Component*) &browserClose,
                        (juce::Component*) &browserLoad })
    {
        addAndMakeVisible(*comp);
        comp->setVisible(false);
    }
    processor.ensureFactoryTablesLoaded();
    setWantsKeyboardFocus(true);

    setSize(1280, 720);
    showPage(0);
    startTimerHz(30);
}

TherumPluginEditor::~TherumPluginEditor()
{
    stopTimer();
    // Release every attachment while the controls they reference are
    // still alive (declaration order already guarantees this; explicit
    // clearing keeps it true even if the header is reordered).
    envAttachments.clear();
    lfoAttachments.clear();
    lfoComboAttachments.clear();
    sliderAttachments.clear();
    comboAttachments.clear();
    buttonAttachments.clear();
    setLookAndFeel(nullptr);
}

float TherumPluginEditor::raw(const char* paramId) const
{
    if (auto* value = processor.getAPVTS().getRawParameterValue(paramId))
        return value->load();
    return 0.0f;
}

TherumPluginEditor::Knob& TherumPluginEditor::addKnob(int page, const juce::String& paramId,
                                                      const juce::String& label, juce::Colour colour, bool attach)
{
    auto knob = std::make_unique<Knob>();
    knob->page = page;
    knob->slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    knob->slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    knob->slider.setColour(juce::Slider::rotarySliderFillColourId, colour);
    knob->label.setText(label, juce::dontSendNotification);
    knob->label.setFont(font(10.0f, true));
    knob->label.setJustificationType(juce::Justification::centred);
    knob->label.setColour(juce::Label::textColourId, muted);
    addAndMakeVisible(knob->slider);
    addAndMakeVisible(knob->label);

    // Every knob in the approved grid is a live parameter now;
    // there is no decorative/disabled slot left.
    knob->slider.setTooltip(paramId);
    knob->slider.setPopupDisplayEnabled(true, false, this);
    if (attach)
        sliderAttachments.push_back(std::make_unique<
            juce::AudioProcessorValueTreeState::SliderAttachment>(
                processor.getAPVTS(), paramId, knob->slider));

    auto* rawKnob = knob.get();
    knobs.push_back(std::move(knob));
    // Name key: page + label (+ param) so duplicates across pages and
    // the two LEVEL knobs in the SUB/NOISE column stay addressable.
    auto key = juce::String(page) + ":" + label + ":" + paramId + ":"
             + juce::String((int) knobs.size());
    knobByName[key] = rawKnob;
    rawKnob->label.setName(key);
    return *rawKnob;
}

juce::ComboBox& TherumPluginEditor::addCombo(int page, const juce::String& paramId, bool attach)
{
    auto combo = std::make_unique<juce::ComboBox>();
    combo->setColour(juce::ComboBox::backgroundColourId, alt);
    combo->setColour(juce::ComboBox::textColourId, text);
    combo->setColour(juce::ComboBox::outlineColourId, line);
    combo->setColour(juce::ComboBox::arrowColourId, cyan);
    combo->setName(juce::String(page) + ":" + paramId);

    if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(
            processor.getAPVTS().getParameter(paramId)))
        combo->addItemList(choice->choices, 1);
    else if (auto* integer = dynamic_cast<juce::AudioParameterInt*>(
                 processor.getAPVTS().getParameter(paramId)))
        for (int v = integer->getRange().getStart(); v <= integer->getRange().getEnd(); ++v)
            combo->addItem((v > 0 ? "+" : "") + juce::String(v), v - integer->getRange().getStart() + 1);

    addAndMakeVisible(*combo);
    if (attach)
        comboAttachments.push_back(std::make_unique<
            juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
                processor.getAPVTS(), paramId, *combo));

    auto* rawCombo = combo.get();
    combos.push_back(std::move(combo));
    comboByName[rawCombo->getName()] = rawCombo;
    registerComponent(*rawCombo, page);
    return *rawCombo;
}

void TherumPluginEditor::registerComponent(juce::Component& comp, int page)
{
    pageComponents.push_back({ &comp, page });
}

juce::TextButton& TherumPluginEditor::addButton(int page, const juce::String& buttonText,
                                                std::function<void()> onClick, bool toggle,
                                                const juce::String& toggleParamId)
{
    auto button = std::make_unique<juce::TextButton>(buttonText);
    button->setColour(juce::TextButton::buttonColourId, alt);
    button->setColour(juce::TextButton::buttonOnColourId, cyan.withAlpha(0.35f));
    button->setColour(juce::TextButton::textColourOffId, muted);
    button->setColour(juce::TextButton::textColourOnId, text);
    button->onClick = std::move(onClick);
    if (toggle)
    {
        button->setClickingTogglesState(true);
        if (toggleParamId.isNotEmpty())
            buttonAttachments.push_back(std::make_unique<
                juce::AudioProcessorValueTreeState::ButtonAttachment>(
                    processor.getAPVTS(), toggleParamId, *button));
    }
    addAndMakeVisible(*button);
    auto* rawButton = button.get();
    buttons.push_back(std::move(button));
    registerComponent(*rawButton, page);
    return *rawButton;
}

TherumPluginEditor::Knob* TherumPluginEditor::findKnob(int page, const char* label, int occurrence)
{
    for (auto& knob : knobs)
        if (knob->page == page && knob->label.getText() == label && occurrence-- == 0)
            return knob.get();
    return nullptr;
}

juce::ComboBox* TherumPluginEditor::findCombo(int page, const char* param)
{
    auto it = comboByName.find(juce::String(page) + ":" + param);
    return it != comboByName.end() ? it->second : nullptr;
}

void TherumPluginEditor::wireEnvKnobs()
{
    envAttachments.clear();
    // ATK/HOLD/DEC/SUS/REL knobs are created unattached; this binds
    // them to the selected ENV 1-4 so one row serves all four,
    // with exactly one attachment per knob at any time.
    static const char* envIds[4][5] = {
        { TherumParams::env1_attack, TherumParams::env1_hold, TherumParams::env1_decay,
          TherumParams::env1_sustain, TherumParams::env1_release },
        { TherumParams::env2_attack, TherumParams::env2_hold, TherumParams::env2_decay,
          TherumParams::env2_sustain, TherumParams::env2_release },
        { TherumParams::env3_attack, TherumParams::env3_hold, TherumParams::env3_decay,
          TherumParams::env3_sustain, TherumParams::env3_release },
        { TherumParams::env4_attack, TherumParams::env4_hold, TherumParams::env4_decay,
          TherumParams::env4_sustain, TherumParams::env4_release },
    };
    const char* labels[5] = { "ATK", "HOLD", "DEC", "SUS", "REL" };
    for (int i = 0; i < 5; ++i)
    {
        Knob* found = findKnob(-1, labels[i]);
        if (found == nullptr)
            continue;
        envAttachments.push_back(std::make_unique<
            juce::AudioProcessorValueTreeState::SliderAttachment>(
                processor.getAPVTS(), envIds[currentEnv][i], found->slider));
    }
    for (int i = 0; i < 4; ++i)
    {
        const bool active = i == currentEnv;
        envButtons[i].setColour(juce::TextButton::buttonColourId,
                                active ? cyan.withAlpha(0.25f) : alt);
        envButtons[i].setColour(juce::TextButton::textColourOffId, active ? text : muted);
    }
}

void TherumPluginEditor::wireLfoControls()
{
    lfoAttachments.clear();
    lfoComboAttachments.clear();
    // One RATE/RISE/DELAY/SMOOTH/PHASE row + shape/sync combos
    // serve LFO 1-6; exactly one attachment per control.
    static const char* rateIds[6] = { TherumParams::lfo_rate, TherumParams::lfo2_rate,
        TherumParams::lfo3_rate, TherumParams::lfo4_rate, TherumParams::lfo5_rate,
        TherumParams::lfo6_rate };
    static const char* shapeIds[6] = { TherumParams::lfo_shape, TherumParams::lfo2_shape,
        TherumParams::lfo3_shape, TherumParams::lfo4_shape, TherumParams::lfo5_shape,
        TherumParams::lfo6_shape };
    static const char* syncIds[6] = { TherumParams::lfo1_sync, TherumParams::lfo2_sync,
        TherumParams::lfo3_sync, TherumParams::lfo4_sync, TherumParams::lfo5_sync,
        TherumParams::lfo6_sync };
    static const char* riseIds[6] = { TherumParams::lfo1_rise, TherumParams::lfo2_rise,
        TherumParams::lfo3_rise, TherumParams::lfo4_rise, TherumParams::lfo5_rise,
        TherumParams::lfo6_rise };
    static const char* delayIds[6] = { TherumParams::lfo1_delay, TherumParams::lfo2_delay,
        TherumParams::lfo3_delay, TherumParams::lfo4_delay, TherumParams::lfo5_delay,
        TherumParams::lfo6_delay };
    static const char* smoothIds[6] = { TherumParams::lfo1_smooth, TherumParams::lfo2_smooth,
        TherumParams::lfo3_smooth, TherumParams::lfo4_smooth, TherumParams::lfo5_smooth,
        TherumParams::lfo6_smooth };
    static const char* phaseIds[6] = { TherumParams::lfo1_phase, TherumParams::lfo2_phase,
        TherumParams::lfo3_phase, TherumParams::lfo4_phase, TherumParams::lfo5_phase,
        TherumParams::lfo6_phase };
    const char* labels[5] = { "RATE", "RISE", "DELAY", "SMOOTH", "PHASE" };
    const char* knobIds[5] = { rateIds[currentLfo], riseIds[currentLfo],
                               delayIds[currentLfo], smoothIds[currentLfo],
                               phaseIds[currentLfo] };
    for (int i = 0; i < 5; ++i)
        if (auto* knob = findKnob(-1, labels[i]))
            lfoAttachments.push_back(std::make_unique<
                juce::AudioProcessorValueTreeState::SliderAttachment>(
                    processor.getAPVTS(), knobIds[i], knob->slider));
    // Shape/sync combos were created unattached; bind them to the
    // selected LFO (exactly one attachment each).
    if (auto* shape = findCombo(-1, TherumParams::lfo_shape))
        lfoComboAttachments.push_back(std::make_unique<
            juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
                processor.getAPVTS(), shapeIds[currentLfo], *shape));
    if (auto* sync = findCombo(-1, TherumParams::lfo1_sync))
        lfoComboAttachments.push_back(std::make_unique<
            juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
                processor.getAPVTS(), syncIds[currentLfo], *sync));
    for (int i = 0; i < 6; ++i)
    {
        const bool active = i == currentLfo;
        lfoButtons[i].setColour(juce::TextButton::buttonColourId,
                                active ? violet.withAlpha(0.35f) : alt);
        lfoButtons[i].setColour(juce::TextButton::textColourOffId, active ? text : muted);
    }
}

void TherumPluginEditor::showPage(int page)
{
    currentPage = juce::jlimit(0, 5, page);
    for (auto& knob : knobs)
    {
        bool visible = knob->page < 0 || knob->page == currentPage;
        knob->slider.setVisible(visible);
        knob->label.setVisible(visible);
    }
    for (auto& entry : pageComponents)
        entry.first->setVisible(entry.second < 0 || entry.second == currentPage);
    for (auto* comp : { (juce::Component*) &browserList, (juce::Component*) &browserSearch,
                        (juce::Component*) &browserCategory, (juce::Component*) &browserClose,
                        (juce::Component*) &browserLoad })
        comp->setVisible(browserVisible);
    for (int i = 0; i < 6; ++i)
    {
        bool active = i == currentPage;
        tabButtons[i].setColour(juce::TextButton::buttonColourId,
                                active ? (i == 5 ? magenta.withAlpha(0.28f)
                                                 : cyan.withAlpha(0.22f)) : alt);
        tabButtons[i].setColour(juce::TextButton::textColourOffId, active ? text : muted);
    }
    repaint();
}

void TherumPluginEditor::refreshVisualState()
{
    visual = processor.readVisualState();
    // Audio visual snapshot (triple-atomic, VoiceManager -> editor):
    // peaks/voice count straight from the render path.
    therum::transport::AudioVisualSnapshot snap;
    if (processor.acquireAudioVisualSnapshot(snap))
    {
        audioPeakL = snap.peakL;
        audioPeakR = snap.peakR;
        audioVoices = snap.activeVoices;
    }
}

void TherumPluginEditor::timerCallback()
{
    animPhase += 0.02f;
    refreshVisualState();
    processor.refreshWavetableBanks();
    // Deca animation state: editor publishes, audio never reads.
    processor.publishAnimationState(animPhase, currentPage,
                                    getWidth(), getHeight(), true);
    repaint();
}

int TherumPluginEditor::keyboardNoteAt(juce::Point<int> pos, float& velocity) const
{
    if (! keyboardArea.contains(pos))
        return -1;
    // 3 octaves of real piano keys starting at C2 + octave shift.
    const int whiteKeys = 21;
    const float keyWidth = (float) keyboardArea.getWidth() / (float) whiteKeys;
    const int whiteSemis[7] = { 0, 2, 4, 5, 7, 9, 11 };
    const int base = 36 + keyboardOctave * 12;
    velocity = juce::jlimit(0.25f, 1.0f,
        0.35f + 0.65f * (float) (pos.y - keyboardArea.getY())
              / (float) juce::jmax(1, keyboardArea.getHeight()));
    // Black keys first (they overlap the white keys' top area).
    if (pos.y < keyboardArea.getY() + keyboardArea.getHeight() * 62 / 100)
    {
        for (int i = 0; i < whiteKeys - 1; ++i)
        {
            const int semi = whiteSemis[i % 7];
            if (semi == 4 || semi == 11)
                continue; // no black key after E / B
            const float cx = keyboardArea.getX() + (i + 1) * keyWidth;
            if (std::abs(pos.x - cx) < keyWidth * 0.32f)
                return base + (i / 7) * 12 + semi + 1;
        }
    }
    const int index = juce::jlimit(0, whiteKeys - 1,
        (int) ((pos.x - keyboardArea.getX()) / keyWidth));
    return base + (index / 7) * 12 + whiteSemis[index % 7];
}

void TherumPluginEditor::pressKeyboardNote(int note, float velocity)
{
    if (note < 0 || note == pressedNote)
        return;
    releaseKeyboardNote();
    pressedNote = note;
    processor.editorNoteOn(note, velocity);
    repaint();
}

void TherumPluginEditor::releaseKeyboardNote()
{
    if (pressedNote >= 0)
        processor.editorNoteOff(pressedNote);
    pressedNote = -1;
}

void TherumPluginEditor::mouseDown(const juce::MouseEvent& event)
{
    grabKeyboardFocus();
    if (browserVisible)
        return;
    // Clip step boxes toggle their step.
    if (clipStepsArea.contains(event.getPosition()))
    {
        const int step = juce::jlimit(0, 7,
            (event.x - clipStepsArea.getX()) * 8 / juce::jmax(1, clipStepsArea.getWidth()));
        static const char* stepIds[8] = { TherumParams::clip_step1, TherumParams::clip_step2,
            TherumParams::clip_step3, TherumParams::clip_step4, TherumParams::clip_step5,
            TherumParams::clip_step6, TherumParams::clip_step7, TherumParams::clip_step8 };
        if (auto* param = processor.getAPVTS().getParameter(stepIds[step]))
            param->setValueNotifyingHost(raw(stepIds[step]) > 0.5f ? 0.0f : 1.0f);
        repaint();
        return;
    }
    // Matrix drag-assign: grab a source chip on the MATRIX page.
    if (currentPage == 3)
    {
        auto chips = pageArea.reduced(14).withTrimmedTop(30).withHeight(22);
        const int chipWidth = chips.getWidth() / 12;
        if (chips.contains(event.getPosition()))
        {
            const int chip = juce::jlimit(0, 11,
                (event.x - chips.getX()) / juce::jmax(1, chipWidth));
            // Chip order: ENV1-4, LFO1-6, MACRO3, MACRO4 (full list
            // is in every row's source combo).
            static const int chipSources[12] = {
                TherumPerf::SrcEnv1, TherumPerf::SrcEnv2, TherumPerf::SrcEnv3,
                TherumPerf::SrcEnv4, TherumPerf::SrcLfo1, TherumPerf::SrcLfo2,
                TherumPerf::SrcLfo3, TherumPerf::SrcLfo4, TherumPerf::SrcLfo5,
                TherumPerf::SrcLfo6, TherumPerf::SrcMacro3, TherumPerf::SrcMacro4 };
            dragSource = chipSources[chip];
            dragPos = event.getPosition();
            return;
        }
    }
    float velocity = 0.8f;
    const int note = keyboardNoteAt(event.getPosition(), velocity);
    if (note >= 0)
        pressKeyboardNote(note, velocity);
}

void TherumPluginEditor::mouseDrag(const juce::MouseEvent& event)
{
    dragPos = event.getPosition();
    if (dragSource >= 0)
    {
        repaint();
        return;
    }
    float velocity = 0.8f;
    const int note = keyboardNoteAt(event.getPosition(), velocity);
    if (note >= 0 && pressedNote >= 0)
        pressKeyboardNote(note, velocity); // glissando
}

void TherumPluginEditor::mouseUp(const juce::MouseEvent& event)
{
    if (dragSource >= 0 && currentPage == 3)
    {
        // Drop on a matrix row assigns that slot's source.
        auto rowsArea = pageArea.reduced(14).withTrimmedTop(54).withTrimmedBottom(64);
        const int rowHeight = rowsArea.getHeight() / 8;
        const int column = event.x < pageArea.getCentreX() ? 0 : 1;
        const int row = juce::jlimit(0, 7,
            (event.y - rowsArea.getY()) / juce::jmax(1, rowHeight));
        if (rowsArea.contains(event.getPosition()))
        {
            const int slot = column * 8 + row + 1;
            if (auto* param = processor.getAPVTS().getParameter(
                    TherumParams::matrixSourceId(slot)))
                param->setValueNotifyingHost(
                    param->convertTo0to1((float) dragSource));
        }
        dragSource = -1;
        repaint();
        return;
    }
    dragSource = -1;
    releaseKeyboardNote();
    repaint();
}

bool TherumPluginEditor::keyPressed(const juce::KeyPress& key)
{
    // Computer-keyboard playing: a..k white keys, w/e/t/y/u black.
    const juce::String chars = "awsedftgyhujkolp;";
    const int semis[17] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    const int idx = chars.indexOfChar(key.getTextCharacter());
    if (idx >= 0 && ! key.getModifiers().isCommandDown())
    {
        pressKeyboardNote(48 + keyboardOctave * 12 + semis[idx], 0.85f);
        return true;
    }
    if (key.getTextCharacter() == 'z') { keyboardOctave = juce::jlimit(-2, 2, keyboardOctave - 1); return true; }
    if (key.getTextCharacter() == 'x') { keyboardOctave = juce::jlimit(-2, 2, keyboardOctave + 1); return true; }
    return false;
}

bool TherumPluginEditor::keyStateChanged(bool isKeyDown)
{
    if (! isKeyDown)
        releaseKeyboardNote();
    return false;
}

// ---- preset browser -------------------------------------------------
int TherumPluginEditor::BrowserModel::getNumRows()
{
    return (int) editor.browserRows.size();
}
void TherumPluginEditor::BrowserModel::paintListBoxItem(int row, juce::Graphics& g,
                                                        int w, int h, bool selected)
{
    if (row < 0 || row >= (int) editor.browserRows.size())
        return;
    const auto& preset = TherumFactory::kPresets[editor.browserRows[(size_t) row]];
    g.fillAll(selected ? cyan.withAlpha(0.25f) : alt);
    g.setColour(text);
    g.setFont(font(12.5f, true));
    g.drawText(preset.name, 8, 0, w / 2, h, juce::Justification::centredLeft);
    g.setColour(muted);
    g.setFont(font(11.0f));
    g.drawText(juce::String(preset.category) + "  -  " + preset.description,
               w / 2, 0, w / 2 - 8, h, juce::Justification::centredLeft);
}
void TherumPluginEditor::BrowserModel::listBoxItemDoubleClicked(int, const juce::MouseEvent&)
{
    editor.loadBrowserSelection();
}
void TherumPluginEditor::refreshBrowser()
{
    browserRows.clear();
    const auto category = browserCategory.getText();
    const auto search = browserSearch.getText().trim();
    for (int i = 0; i < TherumFactory::kNumPresets; ++i)
    {
        const auto& preset = TherumFactory::kPresets[i];
        if (category.isNotEmpty() && category != "All" && category != preset.category)
            continue;
        if (search.isNotEmpty()
            && ! juce::String(preset.name).containsIgnoreCase(search)
            && ! juce::String(preset.tags).containsIgnoreCase(search)
            && ! juce::String(preset.category).containsIgnoreCase(search))
            continue;
        browserRows.push_back(i);
    }
    browserList.updateContent();
    browserList.repaint();
}
void TherumPluginEditor::loadBrowserSelection()
{
    const int row = browserList.getSelectedRow();
    if (row >= 0 && row < (int) browserRows.size())
    {
        processor.loadFactoryPreset(browserRows[(size_t) row]);
        browserVisible = false;
        resized();
        repaint();
    }
}

// ---------------------------------------------------------------------
// Layout: Serum grid proportions, scaled to the window.
// ---------------------------------------------------------------------
void TherumPluginEditor::placeKnob(Knob& knob, juce::Rectangle<int> cell)
{
    auto labelArea = cell.removeFromBottom(13);
    int size = juce::jmin(cell.getWidth(), cell.getHeight());
    knob.slider.setBounds(cell.withSizeKeepingCentre(size, size));
    knob.label.setBounds(labelArea);
}

void TherumPluginEditor::placeRow(std::initializer_list<Knob*> row, juce::Rectangle<int> area)
{
    int count = (int) row.size();
    if (count == 0) return;
    int cellWidth = area.getWidth() / count;
    int i = 0;
    for (auto* knob : row)
        if (knob != nullptr)
            placeKnob(*knob, area.withX(area.getX() + i++ * cellWidth).withWidth(cellWidth));
}

void TherumPluginEditor::resized()
{
    // The base class can trigger resized() before the constructor body
    // has created any controls; there is nothing to lay out yet.
    if (knobs.empty())
        return;
    auto bounds = getLocalBounds().reduced(8);
    topBar = bounds.removeFromTop(juce::jmax(52, getHeight() * 64 / 720));
    bounds.removeFromTop(6);
    bottomStrip = bounds.removeFromBottom(juce::jmax(84, getHeight() * 96 / 720));
    bounds.removeFromBottom(6);
    lowerArea = bounds.removeFromBottom(getHeight() * 220 / 720);
    bounds.removeFromBottom(6);
    pageArea = bounds;

    auto K = [this](int page, const char* label, int occurrence = 0) -> Knob*
    {
        for (auto& knob : knobs)
            if (knob->page == page && knob->label.getText() == label && occurrence-- == 0)
                return knob.get();
        return nullptr;
    };
    auto C = [this](int page, const char* param) -> juce::ComboBox*
    {
        auto it = comboByName.find(juce::String(page) + ":" + param);
        return it != comboByName.end() ? it->second : nullptr;
    };
    auto B = [this](int index) -> juce::TextButton*
    {
        return index >= 0 && index < (int) buttons.size() ? buttons[(size_t) index].get() : nullptr;
    };
    auto powerAt = [&B](int index, juce::Rectangle<int> cardArea)
    {
        if (auto* button = B(index))
            button->setBounds(cardArea.getRight() - 20, cardArea.getY() + 5, 13, 13);
    };

    // Top bar: logo left (painted), tabs centre, preset + MASTER right.
    {
        auto area = topBar;
        area.removeFromLeft(getWidth() * 150 / 1280);
        auto masterCell = area.removeFromRight(64);
        placeKnob(*K(-1, "MASTER"), masterCell);
        auto presetArea = area.removeFromRight(getWidth() * 230 / 1280);
        // Approved b1f7dce1 header: preset text + MASTER only.
        // Prev/next/BROWSE are not on the approved surface; the
        // preset browser remains reachable from GLOBAL.
        if (auto* b = B(0)) b->setBounds(0, 0, 0, 0);
        if (auto* b = B(1)) b->setBounds(0, 0, 0, 0);
        if (auto* b = B(2)) b->setBounds(0, 0, 0, 0);
        int tabWidth = area.getWidth() / 6;
        for (int i = 0; i < 6; ++i)
            tabButtons[i].setBounds(area.withX(area.getX() + i * tabWidth + 3)
                                        .withWidth(tabWidth - 6)
                                        .reduced(0, 4));
    }

    // Column geometry shared by OSC page and lower half.
    auto columns = [this](juce::Rectangle<int> area)
    {
        struct Cols { juce::Rectangle<int> a, b, c, d; };
        int gap = 6;
        int w = area.getWidth();
        Cols cols;
        cols.a = area.removeFromLeft(w * 185 / 1280);
        area.removeFromLeft(gap);
        cols.b = area.removeFromLeft(w * 405 / 1280);
        area.removeFromLeft(gap);
        cols.c = area.removeFromLeft(w * 405 / 1280);
        area.removeFromLeft(gap);
        cols.d = area;
        return cols;
    };

    {
        auto cols = columns(pageArea);
        auto left = cols.a;
        subCard = left.removeFromTop(left.getHeight() * 52 / 100);
        left.removeFromTop(6);
        noiseCard = left;
        oscACard = cols.b;
        oscBCard = cols.c;
        filterCard = cols.d;
        pageCardA = cols.a; pageCardB = cols.b; pageCardC = cols.c; pageCardD = cols.d;
    }
    {
        auto cols = columns(lowerArea);
        macrosCard = cols.a; envCard = cols.b; lfoCard = cols.c; veloCard = cols.d;
    }

    // ---- OSC page controls ----
    {
        auto area = subCard.reduced(8);
        area.removeFromTop(58); // title + waveform (painted)
        placeRow({ K(0,"OCTAVE",0), K(0,"PAN",0), K(0,"LEVEL",0) }, area);
        powerAt(3, subCard);
        area = noiseCard.reduced(8);
        area.removeFromTop(20);
        if (auto* combo = C(0, TherumParams::noise_type))
            combo->setBounds(area.removeFromTop(24).reduced(0, 2));
        area.removeFromTop(8);
        placeRow({ K(0,"PHASE",0), K(0,"RAND",0), K(0,"PITCH",0) }, area); // approved row; NOISE LEVEL is on MIX
        powerAt(4, noiseCard);
    }
    for (int osc = 0; osc < 2; ++osc)
    {
        auto area = (osc == 0 ? oscACard : oscBCard).reduced(8);
        area.removeFromTop(20);                       // title
        powerAt(osc == 0 ? 5 : 6, osc == 0 ? oscACard : oscBCard);
        auto tableRow = area.removeFromTop(24);
        if (auto* combo = C(0, osc == 0 ? TherumParams::oscA_table : TherumParams::oscB_table))
            combo->setBounds(tableRow.withTrimmedRight(64).reduced(0, 2));
        if (auto* b = B(osc == 0 ? 7 : 8))
            b->setBounds(tableRow.removeFromRight(62).reduced(0, 2));
        auto octRow = area.removeFromTop(24);
        if (auto* combo = C(0, osc == 0 ? TherumParams::oscA_octave : TherumParams::oscB_octave))
            combo->setBounds(octRow.removeFromLeft(52).reduced(0, 2));
        if (auto* combo = C(0, osc == 0 ? TherumParams::oscA_semi : TherumParams::oscB_semi))
            combo->setBounds(octRow.removeFromLeft(52).reduced(2, 2));
        if (auto* fin = K(0, "FIN", osc))
            placeKnob(*fin, octRow.removeFromLeft(44));
        if (auto* combo = C(0, osc == 0 ? TherumParams::oscA_warpMode : TherumParams::oscB_warpMode))
            combo->setBounds(octRow.removeFromRight(92).reduced(0, 2));
        area.removeFromTop(pageArea.getHeight() * 118 / 320); // 3D display (painted)
        int rowHeight = area.getHeight() / 2;
        placeRow({ K(0,"UNISON",osc), K(0,"DETUNE",osc), K(0,"BLEND",osc),
                   K(0,"PHASE",osc+1), K(0,"RAND",osc+1) },
                 area.removeFromTop(rowHeight));
        placeRow({ K(0,"WT POS",osc), K(0,"WARP",osc),
                   K(0, osc == 0 ? "FM B>A" : "RM A>B"), K(0,"PAN",osc+1),
                   K(0,"LEVEL",osc+1) }, area);
    }
    {
        auto area = filterCard.reduced(8);
        area.removeFromTop(20);
        powerAt(9, filterCard);
        if (auto* combo = C(0, TherumParams::filter1_type))
            combo->setBounds(area.removeFromTop(24).reduced(0, 2));
        area.removeFromTop(pageArea.getHeight() * 92 / 320); // curve (painted)
        auto routeRow = area.removeFromTop(20);
        routeRow.removeFromLeft(52); // "ROUTING" label (painted)
        for (int i = 0; i < 4; ++i)
            if (auto* b = B(10 + i))
                b->setBounds(routeRow.removeFromLeft(26).reduced(2, 1));
        int rowHeight = area.getHeight() / 2;
        placeRow({ K(0,"CUTOFF"), K(0,"RES"), K(0,"PAN",3) }, area.removeFromTop(rowHeight));
        placeRow({ K(0,"DRIVE"), K(0,"FAT"), K(0,"MIX") }, area);
    }

    // ---- MIX page: four channel strips + filter/master ----
    {
        auto strip = [this, &K](juce::Rectangle<int> cardArea, int levelOcc, int panOcc)
        {
            auto area = cardArea.reduced(10);
            area.removeFromTop(90);
            placeRow({ K(1,"LEVEL",levelOcc), K(1,"PAN",panOcc) },
                     area.removeFromTop(84));
        };
        strip(pageCardA, 0, 0);
        strip(pageCardB, 1, 1);
        // SUB / NOISE share the narrow first column on the OSC page;
        // on MIX they get full strips in columns C and D is filter.
        auto area = pageCardC.reduced(10);
        area.removeFromTop(90);
        placeRow({ K(1,"LEVEL",2), K(1,"PAN",2) }, area.removeFromTop(84));
        area = pageCardD.reduced(10);
        area.removeFromTop(64);
        placeRow({ K(1,"DRIVE"), K(1,"KEYTRK"), K(1,"MASTER") }, area.removeFromTop(84));
        // noise strip under sub strip
        auto noiseArea = pageCardC.reduced(10);
        noiseArea.removeFromTop(200);
        placeRow({ K(1,"LEVEL",3), K(1,"PAN",3) }, noiseArea.removeFromTop(84));
    }

    // ---- FX page: 7 modules across (approved rail order) ----
    {
        auto fxArea = pageArea;
        const int moduleWidth = fxArea.getWidth() / 7;
        auto module = [&](int index) {
            return fxArea.withX(fxArea.getX() + index * moduleWidth)
                         .withWidth(moduleWidth - 4);
        };
        auto place = [this, &K, &powerAt](juce::Rectangle<int> cardArea, int powerIndex,
                                std::initializer_list<Knob*> row)
        {
            powerAt(powerIndex, cardArea);
            auto area = cardArea.reduced(6);
            area.removeFromTop(34);
            const int knobHeight = juce::jmax(48, (area.getHeight() - 30) / 4);
            for (auto* knob : row)
                if (knob != nullptr)
                    placeKnob(*knob, area.removeFromTop(knobHeight));
        };
        place(module(0), 14, { K(2,"DRIVE"), K(2,"TONE",0), K(2,"MIX",0) });
        place(module(1), 15, { K(2,"RATE"), K(2,"DEPTH"), K(2,"MIX",1) });
        place(module(2), 16, { K(2,"TIME"), K(2,"FEEDBK"), K(2,"TONE",1), K(2,"MIX",2) });
        place(module(3), 17, { K(2,"SIZE"), K(2,"DECAY"), K(2,"MIX",3) });
        place(module(4), 18, { K(2,"LOW"), K(2,"MID"), K(2,"HIGH") });
        place(module(5), 19, { K(2,"AMOUNT") });
        place(module(6), 21, { K(2,"GAIN"), K(2,"PAN") });
        if (auto* b = B(20))
            b->setBounds(module(6).reduced(10).withTrimmedTop(190).withHeight(24));
    }

    // ---- MATRIX page: 16 assignable rows, two columns ----
    {
        auto rowsArea = pageArea.reduced(14).withTrimmedTop(54).withTrimmedBottom(64);
        const int rowHeight = rowsArea.getHeight() / 8;
        for (int i = 0; i < TherumPerf::kMatrixSlots; ++i)
        {
            auto column = rowsArea.withWidth(rowsArea.getWidth() / 2 - 6);
            if (i >= 8)
                column.translate(rowsArea.getWidth() / 2 + 6, 0);
            auto row = column.withY(rowsArea.getY() + (i % 8) * rowHeight)
                             .withHeight(rowHeight - 4);
            if (auto* combo = C(3, TherumParams::matrixSourceId(i + 1)))
                combo->setBounds(row.removeFromLeft(row.getWidth() * 38 / 100).reduced(0, 3));
            if (auto* combo = C(3, TherumParams::matrixDestId(i + 1)))
                combo->setBounds(row.removeFromLeft(row.getWidth() * 62 / 100).reduced(2, 3));
            if (auto* knob = K(3, ("DEPTH " + juce::String(i + 1)).toRawUTF8()))
            {
                // Compact row: slider + label side by side (the
                // standard knob cell reserves label height below,
                // which would crush the slider in a matrix row).
                const int sliderSize = juce::jmin(row.getHeight(), 30);
                knob->slider.setBounds(row.removeFromLeft(sliderSize + 4)
                                           .withSizeKeepingCentre(sliderSize, sliderSize));
                knob->label.setBounds(row.removeFromLeft(64));
                knob->label.setJustificationType(juce::Justification::centredLeft);
            }
        }
        // Legacy fixed routings along the bottom edge.
        auto legacy = pageArea.reduced(14).removeFromBottom(46);
        placeRow({ K(3,"ENV2>CUT"), K(3,"ENV2>WT A"), K(3,"LFO1>CUT"),
                   K(3,"LFO1>WT A"), K(3,"LFO1>WT B"), K(3,"LFO1>PITCH") }, legacy);
    }

    // ---- GLOBAL page ----
    {
        auto area = pageCardB.reduced(14);
        area.removeFromTop(56);
        const char* comboIds[4] = { TherumParams::qualityMode, TherumParams::voice_mode,
                                    TherumParams::oscA_morphMode, TherumParams::oscA_morphPhase };
        for (auto* id : comboIds)
        {
            if (auto* combo = C(4, id))
                combo->setBounds(area.removeFromTop(30).removeFromRight(170).reduced(0, 3));
            area.removeFromTop(14);
        }
        area = pageCardC.reduced(14);
        area.removeFromTop(56);
        const char* comboIds2[2] = { TherumParams::oscB_morphMode, TherumParams::oscB_morphPhase };
        for (auto* id : comboIds2)
        {
            if (auto* combo = C(4, id))
                combo->setBounds(area.removeFromTop(30).removeFromRight(170).reduced(0, 3));
            area.removeFromTop(14);
        }
        placeRow({ K(4,"PORTA"), K(4,"KEYTRK"), K(4,"MASTER") },
                 area.removeFromTop(92));
        auto right = pageCardD.reduced(14);
        right.removeFromTop(56);
        placeRow({ K(4,"POLY"), K(4,"BEND") }, right.removeFromTop(64));
        placeRow({ K(4,"TEMPO"), K(4,"CURVE") }, right.removeFromTop(64));
        for (int i = 0; i < 3; ++i)
            if (auto* b = B(22 + i))
                b->setBounds(right.removeFromTop(30).reduced(0, 3));
    }

    // ---- REACTOR page knobs under the constellation ----
    {
        // Approved REACTOR page has no knob row under the CORE;
        // ORBIT/WARP live on the always-visible MACROS.
        for (auto* label : { "ORBIT", "WARP", "WT A", "WT B", "AMOUNT", "MUTATE" })
            if (auto* knob = K(5, label))
            {
                knob->slider.setBounds(0, 0, 0, 0);
                knob->label.setBounds(0, 0, 0, 0);
            }
        // Genome Breeder controls in the right panel.
        auto side = pageArea.reduced(14).withTrimmedTop(30);
        side.removeFromLeft(pageArea.getWidth() * 58 / 100);
        auto genome = side.removeFromTop(side.getHeight() * 52 / 100).reduced(12);
        genome.removeFromTop(40); // title + parent labels (painted)
        auto comboRow = genome.removeFromTop(26);
        if (auto* combo = C(5, TherumParams::reactor_parentA))
            combo->setBounds(comboRow.removeFromLeft(comboRow.getWidth() / 2).reduced(0, 2));
        if (auto* combo = C(5, TherumParams::reactor_parentB))
            combo->setBounds(comboRow.reduced(4, 2));
        auto buttonRow = genome.removeFromTop(30);
        if (auto* b = B(25)) b->setBounds(buttonRow.removeFromLeft(110).reduced(0, 2));
        if (auto* b = B(26)) b->setBounds(buttonRow.removeFromLeft(130).reduced(4, 2));
    }

    // ---- lower half ----
    {
        auto area = macrosCard.reduced(8);
        area.removeFromTop(20);
        const char* macroLabels[8] = { "ORBIT","WARP","GRAVITY","GENOME",
                                       "DRIVE","WIDTH","SHIMMER","MUTATE" };
        int rowHeight = area.getHeight() / 4;
        for (int r = 0; r < 4; ++r)
            placeRow({ K(-1, macroLabels[r*2]), K(-1, macroLabels[r*2+1]) },
                     area.removeFromTop(rowHeight));
    }
    {
        auto area = envCard.reduced(8);
        auto header = area.removeFromTop(22);
        for (int i = 0; i < 4; ++i)
            envButtons[i].setBounds(header.removeFromLeft(58).reduced(2, 1));
        area.removeFromTop(lowerArea.getHeight() * 118 / 236); // graph (painted)
        placeRow({ K(-1,"ATK"), K(-1,"HOLD"), K(-1,"DEC"), K(-1,"SUS"), K(-1,"REL") }, area);
    }
    {
        auto area = lfoCard.reduced(8);
        auto header = area.removeFromTop(22);
        for (int i = 0; i < 6; ++i)
            lfoButtons[i].setBounds(header.removeFromLeft(42).reduced(1, 1));
        if (auto* combo = C(-1, TherumParams::lfo1_sync))
            combo->setBounds(header.removeFromRight(66).reduced(1, 1));
        if (auto* combo = C(-1, TherumParams::lfo_shape))
            combo->setBounds(header.removeFromRight(92).reduced(1, 1));
        area.removeFromTop(lowerArea.getHeight() * 118 / 236); // graph (painted)
        placeRow({ K(-1,"RATE"), K(-1,"RISE"), K(-1,"DELAY"), K(-1,"SMOOTH"), K(-1,"PHASE") }, area);
    }
    {
        auto area = veloCard.reduced(8);
        area.removeFromTop(20);
        area.removeFromTop(lowerArea.getHeight() * 92 / 236); // velo curve (painted)
        area.removeFromTop(18);                               // VOICING label (painted)
        auto row = area;
        placeKnob(*K(-1,"VEL>CUT"), row.removeFromLeft(66));
        placeKnob(*K(-1,"NOTE>RES"), row.removeFromLeft(66));
        if (auto* combo = C(-1, TherumParams::voice_mode))
            combo->setBounds(row.removeFromTop(28).reduced(4, 2));
    }

    // ---- bottom strip: arp/clip | wheels | keyboard | porta/curve ----
    {
        auto area = bottomStrip.reduced(6, 4);
        auto arpArea = area.removeFromLeft(getWidth() * 362 / 1280);
        auto arpTop = arpArea.removeFromTop(26);
        if (auto* b = B(27)) b->setBounds(arpTop.removeFromLeft(52).reduced(1, 1));
        if (auto* b = B(28)) b->setBounds(arpTop.removeFromLeft(52).reduced(1, 1));
        if (auto* combo = C(-1, TherumParams::arp_mode))
            combo->setBounds(arpTop.removeFromLeft(86).reduced(1, 1));
        if (auto* combo = C(-1, TherumParams::arp_rate))
            combo->setBounds(arpTop.removeFromLeft(62).reduced(1, 1));
        clipStepsArea = arpArea.removeFromTop(20).reduced(2, 2);
        auto arpBottom = arpArea;
        placeRow({ K(-1,"GATE"), K(-1,"OCT"), K(-1,"SWING") },
                 arpBottom.removeFromLeft(138));
        if (auto* combo = C(-1, TherumParams::transpose))
            combo->setBounds(arpBottom.removeFromLeft(54).reduced(1, 4));
        if (auto* combo = C(-1, TherumParams::key_root))
            combo->setBounds(arpBottom.removeFromLeft(56).reduced(1, 4));
        if (auto* combo = C(-1, TherumParams::scale_mode))
            combo->setBounds(arpBottom.reduced(1, 4));

        auto portaArea = area.removeFromRight(132);
        placeRow({ K(-1,"PORTA"), K(-1,"CURVE") }, portaArea);
        auto wheelArea = area.removeFromLeft(112);
        auto pitchCell = wheelArea.removeFromLeft(36);
        pitchLabel.setBounds(pitchCell.removeFromBottom(12));
        pitchWheel.setBounds(pitchCell.reduced(4, 0));
        auto modCell = wheelArea.removeFromLeft(36);
        modLabel.setBounds(modCell.removeFromBottom(12));
        modWheel.setBounds(modCell.reduced(4, 0));
        auto octArea = wheelArea;
        if (auto* b = B(29)) b->setBounds(octArea.removeFromTop(24).reduced(1, 1));
        if (auto* b = B(30)) b->setBounds(octArea.removeFromTop(24).reduced(1, 1));
        keyboardArea = area.reduced(4, 6);
    }

    // Preset browser overlay.
    {
        browserArea = getLocalBounds().reduced(getWidth() / 6, getHeight() / 7);
        auto area = browserArea.reduced(12);
        auto header = area.removeFromTop(32);
        browserSearch.setBounds(header.removeFromLeft(area.getWidth() / 2).reduced(0, 2));
        browserCategory.setBounds(header.removeFromLeft(120).reduced(4, 2));
        browserClose.setBounds(header.removeFromRight(80).reduced(0, 2));
        browserLoad.setBounds(header.removeFromRight(80).reduced(4, 2));
        browserList.setBounds(area);
        if (browserVisible)
            browserList.toFront(false);
    }
}

// ---------------------------------------------------------------------
// Painting: cards, displays and labels. Controls sit on top as real
// child components, so everything painted here is either a display
// driven by live parameter values or an honest label.
// ---------------------------------------------------------------------
void TherumPluginEditor::card(juce::Graphics& g, juce::Rectangle<int> bounds,
                              const juce::String& title, juce::Colour accent)
{
    g.setColour(TherumColours::card);
    g.fillRoundedRectangle(bounds.toFloat(), 6.0f);
    g.setColour(line);
    g.drawRoundedRectangle(bounds.toFloat(), 6.0f, 1.0f);
    if (title.isNotEmpty())
    {
        g.setColour(accent);
        g.drawRect(bounds.getX() + 8, bounds.getY() + 7, 8, 8, 1);
        g.setColour(text);
        g.setFont(font(12.0f, true));
        g.drawText(title, bounds.getX() + 22, bounds.getY() + 3,
                   bounds.getWidth() - 30, 16, juce::Justification::centredLeft);
    }
}

void TherumPluginEditor::wavetableDisplay(juce::Graphics& g, juce::Rectangle<int> bounds,
                                          int osc, float wtPos, juce::Colour colour)
{
    g.setColour(juce::Colour(0xff04060f));
    g.fillRoundedRectangle(bounds.toFloat(), 4.0f);
    g.setColour(line);
    g.drawRoundedRectangle(bounds.toFloat(), 4.0f, 1.0f);

    // Approved b1f7dce1 wave3d geometry exactly: 13 rows, front
    // row at the bottom with the largest amplitude emerging
    // toward the viewer, rows rising and shrinking with a
    // rightward x-offset, sine-windowed so lines taper at the
    // edges. Real wavetable frames underneath, smoothed and
    // sampled in a narrow WT-POS neighbourhood so the stack
    // cannot slope or spike the way the drifted build did.
    const int rows = 13;
    const int points = 96;
    auto area = bounds.toFloat();
    float samples[points + 1];
    const float scaleY = area.getHeight() / 114.0f;
    for (int i = 0; i < rows; ++i)
    {
        const float fr = (float) i / (float) (rows - 1); // 0 front, 1 back
        const float framePos = juce::jlimit(0.0f, 1.0f,
                                            wtPos + (fr - 0.5f) * 0.18f);
        const bool real = processor.getTableFrameSamples(osc, framePos, samples, points + 1);
        const float yFront = area.getBottom() - 12.0f * scaleY;
        const float yBack = area.getY() + 16.0f * scaleY;
        const float yBase = yFront + (yBack - yFront) * fr;
        const float amp = (26.0f - 16.0f * fr) * scaleY;
        const float xOff = (-8.0f + 34.0f * fr) * area.getWidth() / 386.0f;
        juce::Path wave;
        for (int p = 0; p <= points; ++p)
        {
            const float t = (float) p / (float) points;
            float v;
            if (real)
            {
                const int lo = juce::jmax(0, p - 2), hi = juce::jmin(points, p + 2);
                float sum = 0.0f;
                for (int q = lo; q <= hi; ++q) sum += samples[q];
                v = sum / (float) (hi - lo + 1);
            }
            else
                v = TherumPluginProcessor::getDefaultShapeSample(framePos, t);
            const float window = 0.55f + 0.45f * std::sin(t * juce::MathConstants<float>::pi);
            const float x = area.getX() + 18.0f + t * (area.getWidth() - 36.0f) + xOff;
            const float y = yBase - juce::jlimit(-1.0f, 1.0f, v) * amp * window;
            if (p == 0) wave.startNewSubPath(x, y);
            else        wave.lineTo(x, y);
        }
        auto rowColour = (i % 3 == 0)
            ? colour.interpolatedWith(magenta, fr * 0.55f)
            : juce::Colour(0xff03050e).interpolatedWith(colour, 0.25f + 0.65f * fr);
        g.setColour(rowColour);
        g.strokePath(wave, juce::PathStrokeType(i == 0 || i == rows - 1 ? 2.0f : 1.0f));
    }
}

void TherumPluginEditor::filterCurve(juce::Graphics& g, juce::Rectangle<int> bounds)
{
    g.setColour(juce::Colour(0xff04060f));
    g.fillRoundedRectangle(bounds.toFloat(), 4.0f);
    g.setColour(line);
    g.drawRoundedRectangle(bounds.toFloat(), 4.0f, 1.0f);

    const float cutoff = raw(TherumParams::filter1_cutoff);
    const float reso = raw(TherumParams::filter1_reso);
    const int type = (int) raw(TherumParams::filter1_type);
    const float norm = std::log(juce::jlimit(20.0f, 20000.0f, cutoff) / 20.0f)
                     / std::log(1000.0f);
    auto area = bounds.toFloat().reduced(4.0f);
    const float kneeX = area.getX() + norm * area.getWidth() * 0.92f;
    const float topY = area.getY() + area.getHeight() * 0.18f;
    const float floorY = area.getBottom() - area.getHeight() * 0.14f;
    const float peakY = topY - reso * area.getHeight() * 0.14f;

    juce::Path curve;
    switch (type)
    {
        case 1: // High Pass
            curve.startNewSubPath(area.getX(), floorY);
            curve.lineTo(juce::jmax(area.getX(), kneeX - 30.0f), floorY);
            curve.quadraticTo(kneeX, peakY, juce::jmin(area.getRight(), kneeX + 26.0f), topY);
            curve.lineTo(area.getRight(), topY);
            break;
        case 2: // Band Pass
            curve.startNewSubPath(area.getX(), floorY);
            curve.quadraticTo(kneeX - 40.0f, floorY, kneeX, peakY);
            curve.quadraticTo(kneeX + 40.0f, floorY, area.getRight(), floorY);
            break;
        case 3: // Notch
            curve.startNewSubPath(area.getX(), topY);
            curve.lineTo(juce::jmax(area.getX(), kneeX - 18.0f), topY);
            curve.lineTo(kneeX, floorY);
            curve.lineTo(juce::jmin(area.getRight(), kneeX + 18.0f), topY);
            curve.lineTo(area.getRight(), topY);
            break;
        case 5: // Comb: teeth
            curve.startNewSubPath(area.getX(), topY);
            for (int i = 0; i < 12; ++i)
            {
                const float x = area.getX() + (i + 0.5f) * area.getWidth() / 12.0f;
                curve.lineTo(x - 4.0f, topY);
                curve.lineTo(x, floorY - reso * 10.0f);
                curve.lineTo(x + 4.0f, topY);
            }
            curve.lineTo(area.getRight(), topY);
            break;
        case 6: // Formant: three humps
            curve.startNewSubPath(area.getX(), floorY);
            for (int i = 0; i < 3; ++i)
            {
                const float cx = area.getX() + area.getWidth() * (0.22f + i * 0.28f)
                               + (norm - 0.5f) * 30.0f;
                curve.quadraticTo(cx - 26.0f, floorY, cx, peakY + i * 6.0f);
                curve.quadraticTo(cx + 26.0f, floorY, cx + 44.0f, floorY);
            }
            curve.lineTo(area.getRight(), floorY);
            break;
        default: // Low Pass / Ladder / Neon Cathedral LP
            curve.startNewSubPath(area.getX(), topY);
            curve.lineTo(juce::jmax(area.getX(), kneeX - 26.0f), topY);
            curve.quadraticTo(kneeX, peakY,
                              juce::jmin(area.getRight(), kneeX + 30.0f), floorY);
            curve.lineTo(area.getRight(), floorY);
            break;
    }
    juce::Path fill = curve;
    fill.lineTo(area.getRight(), area.getBottom());
    fill.lineTo(area.getX(), area.getBottom());
    fill.closeSubPath();
    g.setColour(amber.withAlpha(0.30f));
    g.fillPath(fill);
    g.setColour(amber);
    g.strokePath(curve, juce::PathStrokeType(2.2f));
}

void TherumPluginEditor::envGraph(juce::Graphics& g, juce::Rectangle<int> bounds)
{
    g.setColour(juce::Colour(0xff04060f));
    g.fillRoundedRectangle(bounds.toFloat(), 4.0f);
    g.setColour(line);
    g.drawRoundedRectangle(bounds.toFloat(), 4.0f, 1.0f);

    static const char* envIds[4][5] = {
        { TherumParams::env1_attack, TherumParams::env1_hold, TherumParams::env1_decay,
          TherumParams::env1_sustain, TherumParams::env1_release },
        { TherumParams::env2_attack, TherumParams::env2_hold, TherumParams::env2_decay,
          TherumParams::env2_sustain, TherumParams::env2_release },
        { TherumParams::env3_attack, TherumParams::env3_hold, TherumParams::env3_decay,
          TherumParams::env3_sustain, TherumParams::env3_release },
        { TherumParams::env4_attack, TherumParams::env4_hold, TherumParams::env4_decay,
          TherumParams::env4_sustain, TherumParams::env4_release },
    };
    const char* const* ids = envIds[currentEnv];
    auto logNorm = [](float ms) {
        return std::log(juce::jlimit(1.0f, 5000.0f, ms)) / std::log(5000.0f);
    };
    float atk = logNorm(raw(ids[0])) * 0.26f;
    float hold = logNorm(raw(ids[1])) * 0.14f;
    float dec = logNorm(raw(ids[2])) * 0.30f;
    float sus = juce::jlimit(0.0f, 1.0f, raw(ids[3]));
    float rel = logNorm(raw(ids[4])) * 0.26f;

    auto area = bounds.toFloat().reduced(5.0f);
    float x0 = area.getX(), x1 = x0 + atk * area.getWidth();
    float xh = x1 + hold * area.getWidth();
    float x2 = xh + dec * area.getWidth();
    float x3 = juce::jmin(area.getRight() - rel * area.getWidth(), x2 + area.getWidth() * 0.12f);
    float top = area.getY() + 4.0f, bottom = area.getBottom() - 3.0f;
    float susY = bottom - sus * (bottom - top);

    // Approved ENV shape: fast attack to a peak, then a smooth
    // exponential decay toward sustain, magenta playhead moving.
    juce::Path env;
    const float peakX = x0 + juce::jmax(atk, 0.04f) * area.getWidth();
    for (int p = 0; p <= 100; ++p)
    {
        const float u = (float) p / 100.0f;
        const float x = x0 + u * area.getWidth();
        float v;
        if (x < peakX)
            v = (x - x0) / juce::jmax(1.0f, peakX - x0);
        else
        {
            const float d = (x - peakX) / juce::jmax(1.0f, area.getRight() - peakX);
            const float decay = std::exp(-d * (2.0f + dec * 8.0f));
            v = sus + (1.0f - sus) * decay;
            if (x > x3)
                v *= juce::jmax(0.0f, 1.0f - (x - x3)
                               / juce::jmax(1.0f, area.getRight() - x3));
        }
        const float y = bottom - juce::jlimit(0.0f, 1.0f, v) * (bottom - top);
        if (p == 0) env.startNewSubPath(x, y); else env.lineTo(x, y);
    }

    juce::Path fill = env;
    fill.lineTo(area.getRight(), bottom);
    fill.lineTo(x0, bottom);
    fill.closeSubPath();
    g.setColour(cyan.withAlpha(0.25f));
    g.fillPath(fill);
    g.setColour(cyan);
    g.strokePath(env, juce::PathStrokeType(2.0f));
    const float playX = x0 + std::fmod(animPhase * 0.25f, 1.0f) * area.getWidth();
    g.setColour(magenta);
    g.drawLine(playX, area.getY(), playX, area.getBottom(), 2.0f);
}

void TherumPluginEditor::lfoGraph(juce::Graphics& g, juce::Rectangle<int> bounds)
{
    g.setColour(juce::Colour(0xff04060f));
    g.fillRoundedRectangle(bounds.toFloat(), 4.0f);
    g.setColour(line);
    g.drawRoundedRectangle(bounds.toFloat(), 4.0f, 1.0f);

    static const char* shapeIds[6] = { TherumParams::lfo_shape, TherumParams::lfo2_shape,
        TherumParams::lfo3_shape, TherumParams::lfo4_shape, TherumParams::lfo5_shape,
        TherumParams::lfo6_shape };
    static const char* rateIds[6] = { TherumParams::lfo_rate, TherumParams::lfo2_rate,
        TherumParams::lfo3_rate, TherumParams::lfo4_rate, TherumParams::lfo5_rate,
        TherumParams::lfo6_rate };
    int shape = (int) raw(shapeIds[currentLfo]);
    float rate = raw(rateIds[currentLfo]);
    auto area = bounds.toFloat().reduced(5.0f);
    float midY = area.getCentreY();
    float amp = area.getHeight() * 0.42f;

    juce::Path wave;
    const int points = 96;
    for (int p = 0; p <= points; ++p)
    {
        float t = (float) p / (float) points;
        float phase = t * juce::MathConstants<float>::twoPi
                    + animPhase * juce::jlimit(0.2f, 4.0f, rate * 0.35f);
        float v = 0.0f;
        switch (shape)
        {
            case 1: v = 2.0f * std::abs(2.0f * (phase / juce::MathConstants<float>::twoPi
                        - std::floor(phase / juce::MathConstants<float>::twoPi + 0.5f))) - 1.0f; break;
            case 2: v = 2.0f * (phase / juce::MathConstants<float>::twoPi
                        - std::floor(phase / juce::MathConstants<float>::twoPi)) - 1.0f; break;
            case 3: v = std::sin(phase) >= 0.0f ? 0.85f : -0.85f; break;
            case 4: v = std::sin(std::floor(phase * 2.2f) * 12.9898f) * 0.8f; break;
            default: v = std::sin(phase); break;
        }
        float x = area.getX() + t * area.getWidth();
        float y = midY - v * amp;
        if (p == 0) wave.startNewSubPath(x, y);
        else        wave.lineTo(x, y);
    }
    juce::Path fill = wave;
    fill.lineTo(area.getRight(), area.getBottom());
    fill.lineTo(area.getX(), area.getBottom());
    fill.closeSubPath();
    g.setColour(violet.withAlpha(0.30f));
    g.fillPath(fill);
    g.setColour(violet.brighter(0.35f));
    g.strokePath(wave, juce::PathStrokeType(2.0f));
}

void TherumPluginEditor::paintTopBar(juce::Graphics& g)
{
    g.setColour(shell);
    g.fillRoundedRectangle(topBar.toFloat(), 6.0f);
    g.setColour(line);
    g.drawRoundedRectangle(topBar.toFloat(), 6.0f, 1.0f);

    g.setColour(cyan);
    g.setFont(font(30.0f, true));
    g.drawText("THERUM", topBar.getX() + 12, topBar.getY() + 4, 170, 34,
               juce::Justification::centredLeft);
    g.setColour(magenta);
    g.setFont(font(10.0f, true));
    g.drawText("TIZWILDIN", topBar.getX() + 14, topBar.getBottom() - 18, 120, 14,
               juce::Justification::centredLeft);

    // Preset block: live name/artist/description from the processor.
    auto preset = topBar.withTrimmedRight(64);
    preset = preset.removeFromRight(getWidth() * 230 / 1280).reduced(6, 0);
    // Approved header: no prev/next/browse block.
    g.setColour(cyan);
    g.setFont(font(13.0f, true));
    g.drawText(processor.getCurrentPresetName(), preset.getX(), preset.getY() + 4,
               preset.getWidth(), 18, juce::Justification::centredLeft);
    g.setColour(muted);
    g.setFont(font(9.5f));
    g.drawText("ARTIST: " + processor.getCurrentPresetAuthor(),
               preset.getX(), preset.getY() + 24,
               preset.getWidth(), 13, juce::Justification::centredLeft);
    g.drawText("DESC: " + processor.getCurrentPresetDescription(),
               preset.getX(), preset.getY() + 37,
               preset.getWidth(), 13, juce::Justification::centredLeft);
}

void TherumPluginEditor::paintOscPage(juce::Graphics& g)
{
    card(g, subCard, "SUB", cyan);
    g.setColour(muted);
    g.setFont(font(9.5f, true));
    g.drawText("DIRECT OUT", subCard.getRight() - 106, subCard.getY() + 4, 78, 14,
               juce::Justification::centredRight);
    {
        auto wave = subCard.reduced(10).withTrimmedTop(24).withHeight(30);
        g.setColour(juce::Colour(0xff04060f));
        g.fillRoundedRectangle(wave.toFloat(), 3.0f);
        juce::Path path;
        for (int p = 0; p <= 48; ++p)
        {
            float t = (float) p / 48.0f;
            float x = wave.getX() + t * wave.getWidth();
            float y = wave.getCentreY()
                    - std::sin(t * juce::MathConstants<float>::twoPi + animPhase * 0.5f)
                      * wave.getHeight() * 0.32f;
            if (p == 0) path.startNewSubPath(x, y); else path.lineTo(x, y);
        }
        g.setColour(cyan);
        g.strokePath(path, juce::PathStrokeType(1.6f));
    }

    card(g, noiseCard, "NOISE", violet); // type combo sits in the card

    for (int osc = 0; osc < 2; ++osc)
    {
        auto bounds = osc == 0 ? oscACard : oscBCard;
        auto colour = osc == 0 ? cyan : magenta;
        card(g, bounds, osc == 0 ? "OSC A" : "OSC B", colour);
        auto area = bounds.reduced(8);
        area.removeFromTop(20);
        area.removeFromTop(24); // wavetable selector combo + IMPORT
        auto octRow = area.removeFromTop(24);
        g.setColour(muted);
        g.setFont(font(8.5f, true));
        g.drawText("WARP MODE", octRow.getRight() - 168, octRow.getY(), 66, 24,
                   juce::Justification::centredRight);
        auto display = area.removeFromTop(pageArea.getHeight() * 118 / 320).reduced(0, 3);
        wavetableDisplay(g, display, osc,
                         raw(osc == 0 ? TherumParams::oscA_wtPos : TherumParams::oscB_wtPos),
                         colour);
    }

    card(g, filterCard, "FILTER 1", amber);
    {
        auto area = filterCard.reduced(8);
        area.removeFromTop(44);
        auto curve = area.removeFromTop(pageArea.getHeight() * 92 / 320).reduced(0, 3);
        filterCurve(g, curve);
        g.setColour(muted);
        g.setFont(font(10.0f, true));
        g.drawText("ROUTING", area.getX() + 4, area.getY() + 2,
                   52, 16, juce::Justification::centredLeft);
    }
}

void TherumPluginEditor::paintMixPage(juce::Graphics& g)
{
    card(g, pageCardA, "OSC A", cyan);
    card(g, pageCardB, "OSC B", magenta);
    card(g, pageCardC, "SUB / NOISE", violet);
    card(g, pageCardD, "FILTER / MASTER", amber);
    auto meter = [this, &g](juce::Rectangle<int> cardArea, float level, juce::Colour colour)
    {
        auto area = cardArea.reduced(14).withTrimmedTop(34).withHeight(16);
        g.setColour(alt);
        g.fillRoundedRectangle(area.toFloat(), 3.0f);
        g.setColour(colour);
        g.fillRoundedRectangle(area.withWidth((int) (area.getWidth()
                                 * juce::jlimit(0.0f, 1.0f, level))).toFloat(), 3.0f);
    };
    meter(pageCardA, raw(TherumParams::oscA_level), cyan);
    meter(pageCardB, raw(TherumParams::oscB_level), magenta);
    meter(pageCardC, raw(TherumParams::sub_level), violet);
    meter(pageCardD, visual.guard.peak, amber); // measured output peak
    g.setColour(muted);
    g.setFont(font(10.5f, true));
    g.drawText("SUB", pageCardC.getX() + 14, pageCardC.getY() + 72, 60, 14,
               juce::Justification::centredLeft);
    g.drawText("NOISE", pageCardC.getX() + 14, pageCardC.getY() + 182, 60, 14,
               juce::Justification::centredLeft);
    g.setColour(muted);
    g.setFont(font(11.0f));
    g.drawText("Bars show channel level settings; FILTER / MASTER bar is the measured output peak.",
               pageCardA.getX() + 12, pageCardA.getBottom() - 34,
               pageArea.getWidth() - 24, 18, juce::Justification::centredLeft);
}

void TherumPluginEditor::paintFxPage(juce::Graphics& g)
{
    const char* titles[7] = { "DISTORTION", "CHORUS", "DELAY", "REVERB",
                              "EQUALIZER", "COMPRESSOR", "UTILITY" };
    const juce::Colour colours[7] = { amber, cyan, violet, magenta,
                                      cyan, amber, violet };
    const int moduleWidth = pageArea.getWidth() / 7;
    for (int i = 0; i < 7; ++i)
        card(g, pageArea.withX(pageArea.getX() + i * moduleWidth)
                        .withWidth(moduleWidth - 4), titles[i], colours[i]);
    g.setColour(muted);
    g.setFont(font(11.0f));
    g.drawText("FX MAIN  |  distortion > chorus > delay > reverb > EQ > compressor > utility"
               "   (power squares bypass each module)",
               pageArea.getX() + 12, pageArea.getBottom() - 26,
               pageArea.getWidth() - 24, 18, juce::Justification::centredLeft);
}

void TherumPluginEditor::paintMatrixPage(juce::Graphics& g)
{
    card(g, pageArea, "MATRIX - drag any source onto any row, or assign with the combos", violet);
    // Source chips (drag onto a row to assign).
    auto chips = pageArea.reduced(14).withTrimmedTop(30).withHeight(22);
    const char* chipLabels[12] = { "ENV1", "ENV2", "ENV3", "ENV4",
                                   "LFO1", "LFO2", "LFO3", "LFO4", "LFO5", "LFO6",
                                   "GRAVITY", "GENOME" };
    const int chipWidth = chips.getWidth() / 12;
    for (int i = 0; i < 12; ++i)
    {
        auto chip = chips.withX(chips.getX() + i * chipWidth).withWidth(chipWidth - 4);
        g.setColour(alt);
        g.fillRoundedRectangle(chip.toFloat(), 3.0f);
        g.setColour(violet.withAlpha(0.6f));
        g.drawRoundedRectangle(chip.toFloat(), 3.0f, 1.0f);
        g.setColour(text);
        g.setFont(font(9.5f, true));
        g.drawText(chipLabels[i], chip, juce::Justification::centred);
    }
    if (dragSource >= 0)
    {
        g.setColour(magenta);
        g.fillEllipse((float) dragPos.x - 5.0f, (float) dragPos.y - 5.0f, 10.0f, 10.0f);
    }
    // Depth % bars beside each row.
    auto rowsArea = pageArea.reduced(14).withTrimmedTop(54).withTrimmedBottom(64);
    const int rowHeight = rowsArea.getHeight() / 8;
    for (int i = 0; i < TherumPerf::kMatrixSlots; ++i)
    {
        auto column = rowsArea.withWidth(rowsArea.getWidth() / 2 - 6);
        if (i >= 8)
            column.translate(rowsArea.getWidth() / 2 + 6, 0);
        auto row = column.withY(rowsArea.getY() + (i % 8) * rowHeight)
                         .withHeight(rowHeight - 4);
        const float depth = raw(TherumParams::matrixDepthId(i + 1));
        auto bar = row.removeFromRight(54).reduced(2, rowHeight / 3);
        g.setColour(alt);
        g.fillRoundedRectangle(bar.toFloat(), 2.0f);
        g.setColour(depth >= 0.0f ? cyan : magenta);
        const int fill = (int) (bar.getWidth() * 0.5f * std::abs(depth));
        if (depth >= 0.0f)
            g.fillRect(bar.getCentreX(), bar.getY(), fill, bar.getHeight());
        else
            g.fillRect(bar.getCentreX() - fill, bar.getY(), fill, bar.getHeight());
        g.setColour(muted);
        g.setFont(font(9.0f, true));
        g.drawText(juce::String((int) std::round(depth * 100.0f)) + "%",
                   bar.getX(), bar.getBottom() + 1, bar.getWidth(), 11,
                   juce::Justification::centred);
    }
    g.setColour(muted);
    g.setFont(font(10.5f));
    g.drawText("Legacy:",
               pageArea.getX() + 14, pageArea.getBottom() - 62,
               70, 14, juce::Justification::centredLeft);
}

void TherumPluginEditor::paintGlobalPage(juce::Graphics& g)
{
    card(g, pageArea, "GLOBAL", cyan);
    {
        auto info = pageCardA.reduced(14);
        info.removeFromTop(42);
        g.setColour(cyan);
        g.setFont(font(13.0f, true));
        g.drawText(processor.getCurrentPresetName(), info.removeFromTop(20),
                   juce::Justification::centredLeft);
        g.setColour(text);
        g.setFont(font(11.5f));
        g.drawText(processor.getCurrentPresetCategory() + " - "
                       + processor.getCurrentPresetAuthor(),
                   info.removeFromTop(18), juce::Justification::centredLeft);
        g.setColour(muted);
        g.drawFittedText(processor.getCurrentPresetDescription(),
                         info.removeFromTop(44), juce::Justification::topLeft, 3);
        info.removeFromTop(10);
        g.setColour(text);
        g.drawText(juce::String("OSC A table: ") + processor.getTableName(0),
                   info.removeFromTop(18), juce::Justification::centredLeft);
        g.drawText(juce::String("OSC B table: ") + processor.getTableName(1),
                   info.removeFromTop(18), juce::Justification::centredLeft);
        g.drawText(raw(TherumParams::reactor_on) > 0.5f
                       ? "Living Reactor: ON (add-on layer)"
                       : "Living Reactor: OFF (main synth untouched)",
                   info.removeFromTop(18), juce::Justification::centredLeft);
        g.drawText("Held: " + juce::String(visual.activeNotes)
                       + "  " + juce::String(visual.bpm, 1) + " BPM",
                   info.removeFromTop(18), juce::Justification::centredLeft);
    }
    const char* leftRows[4] = { "Quality mode", "Voice mode",
                                "OSC A morph mode", "OSC A morph phase" };
    const char* rightRows[2] = { "OSC B morph mode", "OSC B morph phase" };
    g.setFont(font(12.5f));
    g.setColour(text);
    for (int i = 0; i < 4; ++i)
    {
        auto column = pageCardB.reduced(14);
        g.drawText(leftRows[i], column.getX(), column.getY() + 56 + i * 44,
                   column.getWidth() - 184, 30, juce::Justification::centredLeft);
    }
    for (int i = 0; i < 2; ++i)
    {
        auto column = pageCardC.reduced(14);
        g.drawText(rightRows[i], column.getX(), column.getY() + 56 + i * 44,
                   column.getWidth() - 184, 30, juce::Justification::centredLeft);
    }
    g.setColour(muted);
    g.setFont(font(11.0f));
    g.drawText("PORTA / KEYTRK / MASTER below. Poly count, bend range, tempo and glide curve on the right.",
               pageArea.getX() + 14, pageArea.getBottom() - 30,
               pageArea.getWidth() - 28, 18, juce::Justification::centredLeft);
}

void TherumPluginEditor::paintReactorPage(juce::Graphics& g)
{
    const bool reactorOn = raw(TherumParams::reactor_on) > 0.5f;
    card(g, pageArea, reactorOn
         ? "REACTOR ADD-ON - Living Reactor (Genome Breeder + ARC Guard)"
         : "REACTOR ADD-ON - OFF (main synth untouched)", magenta);

    // Harmonic constellation: 28 nodes on concentric rings,
    // driven by the live reactor parameters and measured voices.
    auto field = pageArea.reduced(14).withTrimmedTop(30)
                         .withWidth(pageArea.getWidth() * 58 / 100 - 28)
                         .withTrimmedBottom(28);
    auto centre = field.getCentre().toFloat();
    const float orbit = raw(TherumParams::reactor_orbit);
    const float warp = raw(TherumParams::reactor_warp);
    const float wtA = raw(TherumParams::reactor_wtA);
    const juce::Colour nodeColours[4] = { cyan, magenta, violet, amber };
    const float dim = reactorOn ? 1.0f : 0.35f;

    // Approved b1f7dce1 CORE exactly: three elliptical rings
    // (118/86/54, ry = 0.72 rx), 28 nodes on
    // r = 42 + (i%4)*26 + 10 sin(t*1.4+i), x scaled 1.25 and
    // y scaled 0.72, links i -> i+5, filled magenta CORE r20.
    // Live reactor params modulate orbit/warp underneath
    // without changing the approved proportions.
    const float unit = field.getHeight() / 320.0f;
    const float ringRadii[3] = { 118.0f, 86.0f, 54.0f };
    const juce::Colour ringColours[3] = { violet, cyan, magenta };
    for (int ring = 0; ring < 3; ++ring)
    {
        const float r = ringRadii[ring] * unit * (0.92f + orbit * 0.16f);
        g.setColour(ringColours[ring].withAlpha(0.55f * dim));
        g.drawEllipse(centre.x - r, centre.y - r * 0.72f,
                      r * 2.0f, r * 1.44f, 1.0f);
    }
    juce::Point<float> nodes[28];
    for (int i = 0; i < 28; ++i)
    {
        const float angle = i / 28.0f * juce::MathConstants<float>::twoPi
                          + animPhase * 0.35f;
        const float radius = (42.0f + (i % 4) * 26.0f
                              + 10.0f * std::sin(animPhase * 1.4f + (float) i))
                           * unit * (0.85f + warp * 0.3f + wtA * 0.1f);
        nodes[i] = { centre.x + std::cos(angle) * radius * 1.25f,
                     centre.y + std::sin(angle) * radius * 0.72f };
    }
    g.setColour(violet.withAlpha(0.5f * dim));
    for (int i = 0; i < 28; ++i)
        g.drawLine({ nodes[i], nodes[(i + 5) % 28] }, 1.0f);
    for (int i = 0; i < 28; ++i)
    {
        const float r = (4.0f + (i % 3)) * unit;
        g.setColour(nodeColours[i % 4].withAlpha(dim));
        g.fillEllipse(nodes[i].x - r, nodes[i].y - r, r * 2.0f, r * 2.0f);
    }
    const float coreR = 20.0f * unit;
    g.setColour(magenta.withAlpha(0.5f * dim));
    g.fillEllipse(centre.x - coreR, centre.y - coreR, coreR * 2.0f, coreR * 2.0f);
    g.setColour(magenta.withAlpha(dim));
    g.drawEllipse(centre.x - coreR, centre.y - coreR, coreR * 2.0f, coreR * 2.0f, 2.0f);
    g.setColour(text.withAlpha(dim));
    g.setFont(font(11.0f, true));
    g.drawText("CORE", (int) centre.x - 22, (int) centre.y - 8, 44, 16,
               juce::Justification::centred);
    g.setColour(muted);
    g.setFont(font(11.0f, true));
    g.drawText("nodes = harmonics - angle = phase - distance = FM / warp depth",
               field.getX(), field.getBottom() + 4, field.getWidth(), 16,
               juce::Justification::centred);

    // Genome Breeder panel.
    auto side = pageArea.reduced(14).withTrimmedTop(30);
    side.removeFromLeft(pageArea.getWidth() * 58 / 100);
    auto genome = side.removeFromTop(side.getHeight() * 52 / 100);
    card(g, genome, "GENOME BREEDER", magenta);
    g.setFont(font(11.5f, true));
    g.setColour(cyan);
    g.drawText("PARENT A", genome.getX() + 14, genome.getY() + 24,
               genome.getWidth() / 2 - 20, 16, juce::Justification::centredLeft);
    g.setColour(violet.brighter(0.4f));
    g.drawText("PARENT B", genome.getCentreX() + 8, genome.getY() + 24,
               genome.getWidth() / 2 - 20, 16, juce::Justification::centredLeft);
    g.setColour(text);
    g.setFont(font(11.5f));
    g.drawText(processor.reactorGenomeValid()
                   ? "OFFSPRING  " + processor.getReactorOffspringName()
                   : "OFFSPRING  (breed to create one)",
               genome.getX() + 14, genome.getBottom() - 24,
               genome.getWidth() - 28, 16, juce::Justification::centredLeft);

    // ARC Guard: measured, not targeted. Values come from the
    // processor's per-block output measurement (triple-buffered).
    side.removeFromTop(8);
    card(g, side, "ARC GUARD - survival rule", cyan);
    const auto& guard = visual.guard;
    struct GuardRow { const char* label; float value01; juce::String text; bool pass; };
    const GuardRow rows[5] = {
        { "alias", guard.hfRatio,
          juce::String((int) std::round(guard.hfRatio * 100.0f)) + "% HF",
          guard.hfRatio < 0.65f },
        { "peak", guard.peak,
          juce::String(guard.peak, 2), guard.peak <= 0.995f },
        { "mono", (guard.monoCorr + 1.0f) * 0.5f,
          juce::String(guard.monoCorr, 2), guard.monoCorr > 0.0f },
        { "clicks", juce::jlimit(0.0f, 1.0f, guard.maxDelta / 0.35f),
          juce::String(guard.maxDelta, 3), guard.maxDelta < 0.35f },
        { "CPU", juce::jlimit(0.0f, 1.0f, guard.cpuPercent / 100.0f),
          juce::String(guard.cpuPercent, 1) + "%", guard.cpuPercent < 50.0f },
    };
    const int rowHeight = juce::jmax(13, (side.getHeight() - 28 - 22) / 5);
    for (int i = 0; i < 5; ++i)
    {
        const int y = side.getY() + 26 + i * rowHeight;
        g.setColour(text);
        g.setFont(font(11.5f));
        g.drawText(rows[i].label, side.getX() + 14, y, 52, 16,
                   juce::Justification::centredLeft);
        auto bar = juce::Rectangle<int>(side.getX() + 72, y + 2,
                                        side.getWidth() - 190, 11);
        g.setColour(alt);
        g.fillRoundedRectangle(bar.toFloat(), 2.0f);
        g.setColour(rows[i].pass ? cyan : amber);
        g.fillRoundedRectangle(
            bar.withWidth((int) (bar.getWidth()
                                 * juce::jlimit(0.0f, 1.0f, rows[i].value01))).toFloat(),
            2.0f);
        g.setFont(font(10.0f, true));
        g.drawText(guard.measured ? rows[i].text + (rows[i].pass ? " PASS" : " CHECK")
                                  : juce::String("waiting"),
                   bar.getRight() + 8, y, 110, 16, juce::Justification::centredLeft);
    }
    g.setColour(muted);
    g.setFont(font(10.0f));
    g.drawText("Live output measurement. True alias/NMR is the ARC AudioBench matrix.",
               side.getX() + 14, side.getBottom() - 18, side.getWidth() - 28, 14,
               juce::Justification::centredLeft);
}

void TherumPluginEditor::paintLower(juce::Graphics& g)
{
    card(g, macrosCard, "MACROS", magenta);

    card(g, envCard, "", cyan);
    {
        auto area = envCard.reduced(8);
        area.removeFromTop(22);
        auto graph = area.removeFromTop(lowerArea.getHeight() * 118 / 236).reduced(0, 3);
        envGraph(g, graph);
    }

    card(g, lfoCard, "", violet); // LFO 1-6 selector buttons are the title
    {
        auto area = lfoCard.reduced(8);
        area.removeFromTop(22);
        auto graph = area.removeFromTop(lowerArea.getHeight() * 118 / 236).reduced(0, 3);
        lfoGraph(g, graph);
    }

    card(g, veloCard, "VELO   NOTE", amber);
    {
        auto area = veloCard.reduced(8);
        area.removeFromTop(20);
        auto graph = area.removeFromTop(lowerArea.getHeight() * 92 / 236).reduced(0, 3);
        g.setColour(juce::Colour(0xff04060f));
        g.fillRoundedRectangle(graph.toFloat(), 4.0f);
        g.setColour(line);
        g.drawRoundedRectangle(graph.toFloat(), 4.0f, 1.0f);
        float depth = juce::jlimit(-1.0f, 1.0f, raw(TherumParams::vel_toCutoff) * 0.25f);
        juce::Path curve;
        for (int p = 0; p <= 48; ++p)
        {
            float t = (float) p / 48.0f;
            float v = std::pow(t, 1.6f - depth * 0.9f);
            float x = graph.getX() + 4.0f + t * (graph.getWidth() - 8.0f);
            float y = graph.getBottom() - 4.0f - v * (graph.getHeight() - 10.0f);
            if (p == 0) curve.startNewSubPath(x, y); else curve.lineTo(x, y);
        }
        g.setColour(amber);
        g.strokePath(curve, juce::PathStrokeType(2.0f));
        g.setColour(text);
        g.setFont(font(11.0f, true));
        const int mode = (int) raw(TherumParams::voice_mode);
        g.drawText(mode == 0 ? "VOICING POLY " + juce::String((int) raw(TherumParams::poly_count))
                             : mode == 1 ? "VOICING MONO" : "VOICING LEGATO",
                   area.getX() + 2, area.getY() + 4, 170, 16,
                   juce::Justification::centredLeft);
    }
}

void TherumPluginEditor::paintBottomStrip(juce::Graphics& g)
{
    g.setColour(shell);
    g.fillRoundedRectangle(bottomStrip.toFloat(), 6.0f);
    g.setColour(line);
    g.drawRoundedRectangle(bottomStrip.toFloat(), 6.0f, 1.0f);

    // Clip step boxes (click toggles; lit = step on, bright = now).
    static const char* stepIds[8] = { TherumParams::clip_step1, TherumParams::clip_step2,
        TherumParams::clip_step3, TherumParams::clip_step4, TherumParams::clip_step5,
        TherumParams::clip_step6, TherumParams::clip_step7, TherumParams::clip_step8 };
    const int stepWidth = clipStepsArea.getWidth() / 8;
    for (int i = 0; i < 8; ++i)
    {
        auto box = clipStepsArea.withX(clipStepsArea.getX() + i * stepWidth)
                                .withWidth(stepWidth - 3);
        const bool on = raw(stepIds[i]) > 0.5f;
        const bool now = visual.arpStep == i;
        g.setColour(now ? magenta : on ? cyan.withAlpha(0.55f) : alt);
        g.fillRoundedRectangle(box.toFloat(), 2.0f);
        g.setColour(line);
        g.drawRoundedRectangle(box.toFloat(), 2.0f, 1.0f);
    }
    g.setColour(muted);
    g.setFont(font(8.5f, true));
    g.setFont(font(10.0f, true));
    g.drawText("CLIP", bottomStrip.getX() + 10, bottomStrip.getY() + 6,
               40, 14, juce::Justification::centredLeft);
    g.setColour(magenta);
    g.drawText("ARP", bottomStrip.getX() + 80, bottomStrip.getY() + 6,
               40, 14, juce::Justification::centredLeft);
    g.setColour(muted);
    g.drawText("TRANSPOSE 0    KEY  A min    SCALE Major    SWING OFF",
               keyboardArea.getX(), bottomStrip.getY() + 6,
               340, 14, juce::Justification::centredLeft);
    g.drawText("VOICING  POLY 16",
               bottomStrip.getRight() - 150, bottomStrip.getY() + 6,
               140, 14, juce::Justification::centredLeft);

    // Piano keyboard: 3 octaves, real white/black keys, held and
    // pressed notes lit. Click/drag plays through the processor
    // pipeline (transpose/scale/arp apply), velocity from height.
    const int whiteKeys = 21;
    const float keyWidth = (float) keyboardArea.getWidth() / (float) whiteKeys;
    const int whiteSemis[7] = { 0, 2, 4, 5, 7, 9, 11 };
    const int base = 36 + keyboardOctave * 12;
    for (int i = 0; i < whiteKeys; ++i)
    {
        const int note = base + (i / 7) * 12 + whiteSemis[i % 7];
        auto key = juce::Rectangle<float>(keyboardArea.getX() + i * keyWidth,
                                          (float) keyboardArea.getY(),
                                          keyWidth - 1.0f,
                                          (float) keyboardArea.getHeight());
        const bool lit = note == pressedNote || processor.isNoteHeld(note);
        g.setColour(lit ? cyan : juce::Colour(0xffe8ecf6));
        g.fillRect(key);
    }
    for (int i = 0; i < whiteKeys - 1; ++i)
    {
        const int semi = whiteSemis[i % 7];
        if (semi == 4 || semi == 11)
            continue;
        const int note = base + (i / 7) * 12 + semi + 1;
        auto key = juce::Rectangle<float>(
            keyboardArea.getX() + (i + 1) * keyWidth - keyWidth * 0.32f,
            (float) keyboardArea.getY(), keyWidth * 0.64f,
            keyboardArea.getHeight() * 0.62f);
        const bool lit = note == pressedNote || processor.isNoteHeld(note);
        g.setColour(lit ? magenta : juce::Colour(0xff0a0d1a));
        g.fillRect(key);
    }
}

void TherumPluginEditor::paint(juce::Graphics& g)
{
    g.fillAll(bg);
    paintTopBar(g);
    switch (currentPage)
    {
        case 0: paintOscPage(g); break;
        case 1: paintMixPage(g); break;
        case 2: paintFxPage(g); break;
        case 3: paintMatrixPage(g); break;
        case 4: paintGlobalPage(g); break;
        case 5: paintReactorPage(g); break;
        default: break;
    }
    paintLower(g);
    paintBottomStrip(g);
    if (browserVisible)
    {
        g.setColour(juce::Colours::black.withAlpha(0.55f));
        g.fillRect(getLocalBounds());
        g.setColour(shell);
        g.fillRoundedRectangle(browserArea.toFloat(), 8.0f);
        g.setColour(cyan);
        g.drawRoundedRectangle(browserArea.toFloat(), 8.0f, 1.5f);
        g.setFont(font(14.0f, true));
        g.drawText("FACTORY PRESETS - " + juce::String((int) browserRows.size())
                       + " of " + juce::String(TherumFactory::kNumPresets),
                   browserArea.getX() + 14, browserArea.getY() - 22,
                   browserArea.getWidth() - 28, 18, juce::Justification::centredLeft);
    }
}
