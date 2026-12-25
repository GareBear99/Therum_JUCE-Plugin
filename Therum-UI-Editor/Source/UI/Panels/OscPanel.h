#pragma once
#include <JuceHeader.h>

class OscPanel : public juce::Component
{
public:
    OscPanel();

    juce::Slider& getWtPosSlider() { return wtPos; }
    juce::ComboBox& getMorphModeBox() { return morphModeBox; }
    juce::ComboBox& getMorphPhaseBox() { return morphPhaseBox; }
    juce::Slider& getWtPosBSlider() { return wtPosB; }
    juce::Slider& getFmSlider() { return fm; }
    juce::Slider& getUnisonASlider() { return unisonA; }

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    juce::Label title;
    juce::Label wtLabel;
    juce::Slider wtPos;
    juce::Label morphModeLabel;
    juce::ComboBox morphModeBox;
    juce::Label morphPhaseLabel;
    juce::ComboBox morphPhaseBox;
    juce::Label wtBLabel, fmLabel, unisonLabel;
    juce::Slider wtPosB, fm, unisonA;
};
