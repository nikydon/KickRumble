#pragma once

#include <JuceHeader.h>

class KickRumbleAudioProcessor : public juce::AudioProcessor
{
public:
    KickRumbleAudioProcessor();
    ~KickRumbleAudioProcessor() override;

    // -----------------------------------------------------------------------
    // AudioProcessor interface
    // -----------------------------------------------------------------------
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;
    bool acceptsMidi()  const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // -----------------------------------------------------------------------
    // Public state
    // -----------------------------------------------------------------------
    juce::AudioProcessorValueTreeState apvts;

private:
    juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    // --- Envelope follower coefficients (computed in prepareToPlay) ---------
    // alpha = exp(-1 / (tau * fs));  one-pole IIR smoothing coefficient
    float fastAttackCoeff  = 0.0f;  // ~1 ms   — snaps to transient peaks
    float fastReleaseCoeff = 0.0f;  // ~20 ms
    float slowAttackCoeff  = 0.0f;  // ~30 ms  — tracks average signal level
    float slowReleaseCoeff = 0.0f;  // ~100 ms

    // --- Envelope follower state (per-channel, max 2) -----------------------
    float fastEnv[2] = { 0.0f, 0.0f };
    float slowEnv[2] = { 0.0f, 0.0f };

    // --- Rumble oscillator state machine ------------------------------------
    enum class RumbleState { Idle, Attack, Decay };
    RumbleState rumbleState = RumbleState::Idle;

    float rumblePhase      = 0.0f;  // current sine phase (0 .. 2π)
    float rumblePhaseInc   = 0.0f;  // phase increment per sample
    float rumbleEnv        = 0.0f;  // current amplitude envelope (0..1)
    float attackStartEnv   = 0.0f;  // envelope at moment of trigger (for smooth re-trig)
    float decayCoeff       = 1.0f;  // multiplicative decay per sample

    int attackSamples  = 0;  // length of anti-click fade-in (~2 ms)
    int attackCounter  = 0;

    // Prevents immediate re-triggering while rumble is still sounding
    int cooldownSamples = 0;
    int cooldownCounter = 0;

    double currentSampleRate = 44100.0;

    // Called when a transient is detected; sets up the oscillator for one shot
    void triggerRumble(float freqHz, float decayMs);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(KickRumbleAudioProcessor)
};
