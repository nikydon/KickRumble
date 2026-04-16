#include "PluginProcessor.h"
#include "PluginEditor.h"

static constexpr float kTwoPi = juce::MathConstants<float>::twoPi;

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

KickRumbleAudioProcessor::KickRumbleAudioProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput ("Input",  juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "Parameters", createParameterLayout())
{
}

KickRumbleAudioProcessor::~KickRumbleAudioProcessor() {}

juce::AudioProcessorValueTreeState::ParameterLayout
KickRumbleAudioProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        "threshold", "Threshold",
        juce::NormalisableRange<float>(-60.0f, 0.0f, 0.1f), -20.0f,
        juce::AudioParameterFloatAttributes().withLabel("dB")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        "rumbleFreq", "Rumble Freq",
        juce::NormalisableRange<float>(30.0f, 100.0f, 0.1f), 60.0f,
        juce::AudioParameterFloatAttributes().withLabel("Hz")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        "decay", "Decay",
        juce::NormalisableRange<float>(50.0f, 500.0f, 1.0f), 150.0f,
        juce::AudioParameterFloatAttributes().withLabel("ms")));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        "mix", "Mix",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 50.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));

    return { params.begin(), params.end() };
}

// ---------------------------------------------------------------------------
// Boilerplate
// ---------------------------------------------------------------------------

const juce::String KickRumbleAudioProcessor::getName() const { return JucePlugin_Name; }
bool KickRumbleAudioProcessor::acceptsMidi()  const { return false; }
bool KickRumbleAudioProcessor::producesMidi() const { return false; }
bool KickRumbleAudioProcessor::isMidiEffect() const { return false; }
bool KickRumbleAudioProcessor::hasEditor()    const { return true; }

// Tail = maximum possible rumble duration so the host keeps processing after input stops
double KickRumbleAudioProcessor::getTailLengthSeconds() const { return 0.5; }

int KickRumbleAudioProcessor::getNumPrograms()    { return 1; }
int KickRumbleAudioProcessor::getCurrentProgram() { return 0; }
void KickRumbleAudioProcessor::setCurrentProgram(int) {}
const juce::String KickRumbleAudioProcessor::getProgramName(int) { return {}; }
void KickRumbleAudioProcessor::changeProgramName(int, const juce::String&) {}

juce::AudioProcessorEditor* KickRumbleAudioProcessor::createEditor()
{
    return new KickRumbleAudioProcessorEditor(*this);
}

bool KickRumbleAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    // Accept mono or stereo in/out, as long as they match
    const auto& out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() &&
        out != juce::AudioChannelSet::stereo())
        return false;

    return out == layouts.getMainInputChannelSet();
}

// ---------------------------------------------------------------------------
// Prepare / Reset
// ---------------------------------------------------------------------------

void KickRumbleAudioProcessor::prepareToPlay(double sampleRate, int /*samplesPerBlock*/)
{
    currentSampleRate = sampleRate;

    // One-pole IIR coefficient: alpha = exp(-1 / (tau * fs))
    // Higher alpha → slower (more smoothing); lower → faster response.
    const auto coeff = [&](float tauSeconds) {
        return std::exp(-1.0f / (tauSeconds * (float)sampleRate));
    };

    fastAttackCoeff  = coeff(0.001f);   // 1 ms  — follows transient peaks tightly
    fastReleaseCoeff = coeff(0.020f);   // 20 ms
    slowAttackCoeff  = coeff(0.030f);   // 30 ms — smoothed background level
    slowReleaseCoeff = coeff(0.100f);   // 100 ms

    // ~2 ms linear fade-in prevents clicks when the sine burst is triggered
    attackSamples = juce::jmax(1, (int)(0.002 * sampleRate));

    // 50 ms cooldown: minimum gap between consecutive rumble triggers.
    // Even at 500 ms decay, the rumble is below -6 dB within ~50 ms for most
    // settings, so re-triggering before then would just refresh the note.
    cooldownSamples = (int)(0.050 * sampleRate);

    // Reset all runtime state
    for (int ch = 0; ch < 2; ++ch)
        fastEnv[ch] = slowEnv[ch] = 0.0f;

    rumbleState   = RumbleState::Idle;
    rumblePhase   = 0.0f;
    rumbleEnv     = 0.0f;
    attackCounter = 0;
    cooldownCounter = 0;
}

void KickRumbleAudioProcessor::releaseResources() {}

// ---------------------------------------------------------------------------
// Rumble trigger
// ---------------------------------------------------------------------------

void KickRumbleAudioProcessor::triggerRumble(float freqHz, float decayMs)
{
    // Phase increment per sample for the target sine frequency
    rumblePhaseInc = kTwoPi * freqHz / (float)currentSampleRate;

    // Multiplicative coefficient so amplitude reaches -60 dB after decayMs.
    // Derived from:  coeff^decaySamples = 0.001  →  coeff = 0.001^(1/decaySamples)
    const float decaySamples = decayMs * 0.001f * (float)currentSampleRate;
    decayCoeff = std::pow(0.001f, 1.0f / decaySamples);

    // Capture current amplitude so the attack ramps from here to 1.0,
    // which avoids discontinuities on the rare re-trigger during decay.
    attackStartEnv = rumbleEnv;

    rumbleState   = RumbleState::Attack;
    attackCounter = 0;
    cooldownCounter = cooldownSamples;
}

// ---------------------------------------------------------------------------
// Process
// ---------------------------------------------------------------------------

void KickRumbleAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer,
                                            juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numChannels = buffer.getNumChannels();
    const int numSamples  = buffer.getNumSamples();

    // Read all parameters once per block (thread-safe atomic load)
    const float thresholdDb  = apvts.getRawParameterValue("threshold")->load();
    const float rumbleFreqHz = apvts.getRawParameterValue("rumbleFreq")->load();
    const float decayMs      = apvts.getRawParameterValue("decay")->load();
    const float mixPct       = apvts.getRawParameterValue("mix")->load();

    const float thresholdLin = juce::Decibels::decibelsToGain(thresholdDb);
    const float mixGain      = mixPct * 0.01f;

    // Use channel 0 for transient detection (kick is normally mono-compatible)
    const float* detectionPtr = buffer.getReadPointer(0);

    for (int n = 0; n < numSamples; ++n)
    {
        // =================================================================
        // Stage 1: Transient Detection
        //
        // Two envelope followers track the signal — one fast, one slow.
        // A sharp amplitude spike (kick hit) causes the fast follower to
        // jump far above the slow follower, revealing the transient.
        // =================================================================

        const float absIn = std::abs(detectionPtr[n]);

        // Fast envelope — separate attack/release slopes
        if (absIn > fastEnv[0])
            fastEnv[0] = fastAttackCoeff  * fastEnv[0] + (1.0f - fastAttackCoeff)  * absIn;
        else
            fastEnv[0] = fastReleaseCoeff * fastEnv[0];

        // Slow envelope — lags behind and represents the background level
        if (absIn > slowEnv[0])
            slowEnv[0] = slowAttackCoeff  * slowEnv[0] + (1.0f - slowAttackCoeff)  * absIn;
        else
            slowEnv[0] = slowReleaseCoeff * slowEnv[0];

        // Tick down the cooldown counter
        if (cooldownCounter > 0)
            --cooldownCounter;

        // Trigger condition:
        //   1) Fast envelope exceeds the user-set absolute threshold (minimum level).
        //   2) Fast is at least 6 dB above slow (ratio of 2.0) — confirms a sharp
        //      transient rather than a sustained signal or gradual build-up.
        //   3) Cooldown has expired — prevents double-triggers on the same hit.
        const bool aboveThreshold = (fastEnv[0] > thresholdLin);
        const bool isTransient    = (fastEnv[0] > slowEnv[0] * 2.0f);

        if (aboveThreshold && isTransient && cooldownCounter == 0)
            triggerRumble(rumbleFreqHz, decayMs);

        // =================================================================
        // Stage 2: Rumble Synthesis
        //
        // One-shot sine oscillator with a two-stage envelope:
        //   Attack — linear fade-in (~2 ms) to eliminate click at trigger
        //   Decay  — exponential decay down to silence
        // =================================================================

        float rumbleSample = 0.0f;

        if (rumbleState != RumbleState::Idle)
        {
            // Advance sine phase and wrap to [0, 2π)
            rumblePhase += rumblePhaseInc;
            if (rumblePhase >= kTwoPi)
                rumblePhase -= kTwoPi;

            if (rumbleState == RumbleState::Attack)
            {
                // Linear interpolation from attackStartEnv → 1.0 over attackSamples.
                // Starting from attackStartEnv (not zero) keeps the waveform continuous
                // if this is a re-trigger during a previous rumble's decay.
                ++attackCounter;
                const float t = (float)attackCounter / (float)attackSamples;
                rumbleEnv = attackStartEnv + (1.0f - attackStartEnv) * t;

                if (attackCounter >= attackSamples)
                {
                    rumbleEnv   = 1.0f;
                    rumbleState = RumbleState::Decay;
                }
            }
            else // RumbleState::Decay
            {
                // Multiply amplitude by decayCoeff each sample — exponential decay
                rumbleEnv *= decayCoeff;

                // Once below -80 dB, snap to silence and go idle
                if (rumbleEnv < 1e-4f)
                {
                    rumbleEnv   = 0.0f;
                    rumbleState = RumbleState::Idle;
                }
            }

            rumbleSample = std::sin(rumblePhase) * rumbleEnv;
        }

        // =================================================================
        // Stage 3: Mix
        //
        // Add the scaled rumble to every channel.  The dry signal is fully
        // preserved; rumbleSample is the wet additive layer.
        // =================================================================

        const float scaledRumble = rumbleSample * mixGain;
        for (int ch = 0; ch < numChannels; ++ch)
            buffer.getWritePointer(ch)[n] += scaledRumble;
    }
}

// ---------------------------------------------------------------------------
// State persistence
// ---------------------------------------------------------------------------

void KickRumbleAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    copyXmlToBinary(*xml, destData);
}

void KickRumbleAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState && xmlState->hasTagName(apvts.state.getType()))
        apvts.replaceState(juce::ValueTree::fromXml(*xmlState));
}

// ---------------------------------------------------------------------------
// Plugin factory
// ---------------------------------------------------------------------------

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new KickRumbleAudioProcessor();
}
