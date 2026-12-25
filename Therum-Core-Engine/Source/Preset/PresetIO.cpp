#include "PresetIO.h"

namespace PresetIO
{
    bool saveStateToFile(const juce::ValueTree& state, const juce::File& file)
    {
        if (auto xml = state.createXml())
            return xml->writeTo(file);
        return false;
    }

    bool loadStateFromFile(juce::ValueTree& state, const juce::File& file)
    {
        if (!file.existsAsFile())
            return false;

        std::unique_ptr<juce::XmlElement> xml(juce::XmlDocument::parse(file));
        if (xml == nullptr)
            return false;
        // A foreign/garbage XML file must not replace the caller's
        // state: when the destination already has a type, the file
        // must carry the same root tag.
        if (state.isValid() && !xml->hasTagName(state.getType()))
            return false;

        state = juce::ValueTree::fromXml(*xml);
        return state.isValid();
    }
}
