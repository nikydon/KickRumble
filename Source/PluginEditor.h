#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"

// Placeholder editor — uses JUCE's built-in GenericAudioProcessorEditor which
// auto-generates knobs/sliders for every AudioProcessorValueTreeState parameter.
// Replace with a custom component once the UI design is ready.
class KickRumbleAudioProcessorEditor : public juce::GenericAudioProcessorEditor
{
public:
    explicit KickRumbleAudioProcessorEditor(KickRumbleAudioProcessor& p);
    ~KickRumbleAudioProcessorEditor() override = default;

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(KickRumbleAudioProcessorEditor)
};
