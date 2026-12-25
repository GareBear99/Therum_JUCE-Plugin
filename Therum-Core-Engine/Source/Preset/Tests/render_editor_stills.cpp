// Render editor stills for eye-checking (slice B).
// Usage: render_editor_stills <output-dir>
// Needs a display (xvfb-run on a headless VM).
#include "../../Core/TherumPluginProcessor.h"
#include "../../Core/TherumPluginEditor.h"

#include <cstdio>

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    const juce::File outDir(argc > 1 ? argv[1] : ".");
    outDir.createDirectory();

    TherumPluginProcessor proc;
    proc.prepareToPlay(48000.0, 512);
    proc.loadFactoryPreset(28); // Neon Pad
    proc.breedReactorGenome();
    // Sound a chord so guard/meters/keyboard lights are live.
    juce::AudioBuffer<float> buffer(2, 512);
    for (int b = 0; b < 60; ++b)
    {
        juce::MidiBuffer midi;
        if (b == 0)
        {
            midi.addEvent(juce::MidiMessage::noteOn(1, 57, (juce::uint8) 100), 0);
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 90), 0);
            midi.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8) 90), 0);
        }
        proc.processBlock(buffer, midi);
    }

    std::unique_ptr<juce::AudioProcessorEditor> editor(proc.createEditor());
    editor->setSize(1280, 720);
    editor->setVisible(true);
    auto* therumEditor = dynamic_cast<TherumPluginEditor*>(editor.get());
    const char* names[6] = { "osc", "mix", "fx", "matrix", "global", "reactor" };
    for (int page = 0; page < 6; ++page)
    {
        if (therumEditor != nullptr)
        {
            therumEditor->showPage(page);
            therumEditor->refreshVisualState();
        }
        // No modal dispatch loop in a plugin build
        // (JUCE_MODAL_LOOPS_PERMITTED is off); the snapshot paints
        // synchronously, which is all a still needs.
        editor->resized();
        editor->repaint();
        auto image = editor->createComponentSnapshot(editor->getLocalBounds());
        auto file = outDir.getChildFile(juce::String("still-") + names[page] + ".png");
        file.deleteFile(); // FileOutputStream appends to existing files
        juce::FileOutputStream stream(file);
        juce::PNGImageFormat png;
        if (! png.writeImageToStream(image, stream))
        {
            std::printf("failed to write %s\n", file.getFullPathName().toRawUTF8());
            return 1;
        }
        std::printf("wrote %s\n", file.getFullPathName().toRawUTF8());
    }
    return 0;
}
