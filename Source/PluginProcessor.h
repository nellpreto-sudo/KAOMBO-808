#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "Engine.h"
#include "AutoMatch.h"

class KaomboProcessor : public juce::AudioProcessor,
                        private juce::Timer
{
public:
    KaomboProcessor();
    ~KaomboProcessor() override;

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

    float getZoneDb (int zone) const         { return zoneDb[(size_t) zone].load(); }
    float getLowDb() const                   { return lowDb.load(); }     // para saber se há sinal
    float getFundamental() const             { return fundamental.load(); }
    bool hasKickSignal() const               { return keyPresent.load(); }

    // Auto-Match: um clique, ouve 4 s do 808 e ajusta a cadeia toda.
    void startAutoMatch();
    void cancelAutoMatch();
    juce::String pollAutoMatch();            // thread da interface; devolve o estado
    bool isListening() const                 { const int s = captureState.load(); return s == armed || s == recording; }
    kaombo::Targets getTargets() const;
    kaombo::Targets getEffectiveTargets() const;     // com o Ajuste Alvo
    void setTargets (const kaombo::Targets&, const juce::String& name);
    juce::String getTargetName() const;

    /** Lê até 5 minutos do ficheiro e define os alvos. Thread da interface. */
    bool matchReference (const juce::File&);

    int readScope (float* dest, int maxSamples);   // um único leitor (o editor)

private:
    void timerCallback() override;
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    kaombo::Settings readSettings() const;
    void pushAnalysis (const juce::AudioBuffer<float>&);

    kaombo::Engine engine;
    kaombo::BandMeter meter;
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::None> bypassDelay { 8192 };

    std::array<std::atomic<float>*, 16> raw {};
    std::array<std::atomic<float>, kaombo::numBands> zoneDb;
    std::atomic<float> lowDb { -120.0f }, fundamental { 0.0f };
    std::atomic<bool> keyPresent { false };

    enum CaptureState { idle, armed, recording, ready };
    void captureInput (const juce::AudioBuffer<float>&);
    std::vector<float> capture;
    double captureRate = 44100.0;
    std::atomic<int> captureState { idle }, capturePos { 0 }, captureLength { 0 };
    std::atomic<bool> matching { false }, resultReady { false };
    juce::CriticalSection captureLock, resultLock;   // nunca usados na thread de áudio
    kaombo::MatchResult result;
    juce::String status;
    std::array<std::atomic<float>, kaombo::numBands * 2> targets;
    juce::CriticalSection nameLock;            // nunca usado na thread de áudio
    juce::String targetName;

    static constexpr int scopeSize = 1 << 15;
    juce::AbstractFifo fifo { scopeSize };
    std::array<float, scopeSize> scope {};

    juce::ThreadPool pool { 1 };             // último membro: é destruído primeiro

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KaomboProcessor)
};
