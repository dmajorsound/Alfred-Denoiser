#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "../dsp/AlfredDsp.h"
#include "../neural/VoiceFront.h"
#include "../neural/Enhance.h"
#include <array>
#include <atomic>

// the 25 host parameters, numbered as in every project saved so far (IDs "s1" .. "s25")
struct AlfredParamInfo
{
    int index;
    double def, lo, hi, step;
    const char* label;
    const char* choices;      // "A|B|C", or nullptr for a number
};

// Alfred as a plug-in: the host parameters, the sound engine (AlfredDsp), the neural voice engine in front of it
// and Enhance (Restore / Sidon) behind it.
class AlfredProcessor : public juce::AudioProcessor,
                        private juce::AsyncUpdater
{
public:
    AlfredProcessor();
    ~AlfredProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    bool supportsDoublePrecisionProcessing() const override { return true; }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Alfred"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorParameter* getBypassParameter() const override { return bypassParam; }

    static const AlfredParamInfo* paramInfo(int& count);
    static constexpr int kNumParams = 25;

    // ---- for the interface (message thread)
    AlfredDsp dsp;                          // read-only from the interface, except the learn / clear requests
    double param(int index) const { return index >= 1 && index <= kNumParams ? values[index] : 0.0; }
    void setParam(int index, double v) { if (index >= 1 && index <= kNumParams) values[index] = v; }
    void touch(uint64_t mask, bool endGesture);     // tell the host about values the interface set
    // what the plug-in adds around the engine, for the interface
    std::atomic<int> extNeural { 2 };       // 1 ready, 2 not available right now
    std::atomic<int> extEnh { 0 };          // Enhance networks installed: 1 Restore, 2 Sidon (bits), at 48 kHz
    std::atomic<bool> extEnhOn { false }, extEnhLoad { false };
    std::atomic<int> extEnhPend { 0 }, extEnhState { 0 };

    juce::SpinLock stateLock;     // held by the audio thread; state save/load takes it too

private:
    template <typename T> void process(juce::AudioBuffer<T>& buffer, bool bypassed);
    void syncParamsFromHost();
    void handleAsyncUpdate() override;
    AlfredDsp::Params engineParams(bool power) const;

    double toNorm(int i, double v) const;
    double fromNorm(int i, double n) const;

    // the exact values (the host's normalized floats can be a little off; a value the interface set stays exact)
    double values[kNumParams + 1] = {};
    std::vector<juce::RangedAudioParameter*> params;
    std::vector<float> lastParam;
    std::vector<char> inGesture;
    juce::AudioParameterBool* bypassParam = nullptr;
    // The power button and the host's bypass are one switch: whichever is changed, the other follows.
    struct LinkListener : juce::AudioProcessorParameter::Listener
    {
        LinkListener(AlfredProcessor& p, int w) : owner(p), which(w) {}
        void parameterValueChanged(int, float) override { if (!owner.linking.load()) { owner.pendingLink.store(which); owner.triggerAsyncUpdate(); } }
        void parameterGestureChanged(int, bool) override {}
        AlfredProcessor& owner; int which;
    };
    LinkListener powerListener { *this, 1 }, bypassListener { *this, 2 };
    juce::RangedAudioParameter* powerParam = nullptr;
    std::atomic<int> pendingLink { 0 };
    std::atomic<bool> linking { false };
    double srate = 48000.0;
    bool powerNow = true;              // power on and not bypassed by the host (this block)
    // ---- neural voice engine (48 kHz, Voice mode). It splits the input into the voice and the rest; the voice
    // goes through the classic engine, the rest comes back in at the level of the Noise fader.
    void loadNeural();
    // the network sits in the signal path only while the engine switch is on Neural (at 48 kHz): with the classic
    // engine Alfred has no extra delay and spends nothing on the network
    bool frontInPath() const { return neural != nullptr && front != nullptr && std::abs(srate - 48000.0) < 1.0 && values[24] >= 0.5; }
    int neuralLatency() const { return frontInPath() ? DfnVoice::kLatency : 0; }
    bool frontWasInPath = false;
    // DeepFilterNet3, written out in C++: its weights are the only file it needs
    std::shared_ptr<DfnModel> dfnModel;
    std::unique_ptr<DfnVoice> neural;
    bool neuralTried = false;
    bool wasPlaying = false;
    std::unique_ptr<VoiceFront<DfnVoice>> front;
    std::vector<float> nIn[2];
    std::vector<double> nCore[2];

    // ---- Enhance: studio restoration of the voice (Restore or Sidon), worked out while the host renders offline
    std::shared_ptr<EnhanceModels> enhModels;
    EnhanceStage enh;
    int enhModel() const;                 // the armed model (0 = none): chosen, installed, 48 kHz
    int enhLatency() const { return enhModel() != 0 ? EnhanceStage::kLatency : 0; }
    void enhRun(double* const* voice, const double* const* rest, int n, int nch);
    std::vector<double> eVoice[2], eRest[2];
    std::atomic<int> pendingEnhLoad { 0 };
    bool enhLive = false;
    juce::int64 expectedPos = -1; int jumpBudget = 8;

    std::atomic<int> pendingLatency { -1 };
    int reportedLatency = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AlfredProcessor)
};
