#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "Engine.h"
#include "Analysis.h"

class KaomboProcessor : public juce::AudioProcessor
{
public:
    KaomboProcessor();

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlock;
    using juce::AudioProcessor::processBlockBypassed;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                        { return true; }
    const juce::String getName() const override            { return "KAOMBO 808"; }
    bool acceptsMidi() const override                      { return false; }
    bool producesMidi() const override                     { return false; }
    double getTailLengthSeconds() const override           { return 0.1; }
    int getNumPrograms() override                          { return 1; }
    int getCurrentProgram() override                       { return 0; }
    void setCurrentProgram (int) override                  {}
    const juce::String getProgramName (int) override       { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // --- usado pela interface ---
    juce::AudioProcessorValueTreeState apvts;

    float getBandDb (int band) const         { return bandDb[(size_t) band].load(); }
    kaombo::Targets getTargets() const;
    void setTargets (const kaombo::Targets&, const juce::String& name);
    juce::String getTargetName() const;

    /** Lê até 5 minutos do ficheiro e define os alvos. Thread da interface. */
    bool matchReference (const juce::File&);

    int readScope (float* dest, int maxSamples);   // um único leitor (o editor)

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    kaombo::Settings readSettings() const;
    void pushAnalysis (const juce::AudioBuffer<float>&);

    kaombo::Engine engine;
    kaombo::BandMeter meter;
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::None> bypassDelay { 8192 };

    std::array<std::atomic<float>*, 11> raw {};
    std::array<std::atomic<float>, kaombo::numBands> bandDb;
    std::array<std::atomic<float>, kaombo::numBands * 2> targets;
    juce::CriticalSection nameLock;            // nunca usado na thread de áudio
    juce::String targetName;

    static constexpr int scopeSize = 1 << 15;
    juce::AbstractFifo fifo { scopeSize };
    std::array<float, scopeSize> scope {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KaomboProcessor)
};
