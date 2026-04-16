#include "PluginEditor.h"

KickRumbleAudioProcessorEditor::KickRumbleAudioProcessorEditor(KickRumbleAudioProcessor& p)
    : juce::GenericAudioProcessorEditor(p)
{
    // Size chosen to comfortably display four parameter rows
    setSize(400, 200);
}
