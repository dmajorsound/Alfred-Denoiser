// Alfred as a plug-in (VST3, AU, CLAP): the host parameters and project state, and the audio path.
//
// The audio path, in order:
//   neural voice engine   (Voice mode) splits the input into the voice and the rest
//   AlfredDsp             the sound engine: Signal, Noise and Reverb at the user's levels, and Enhance
//
// Everything runs in real time. Voice mode always uses the neural engine (since 0.55); SFX mode uses the classic
// engine alone. The network works at 48 kHz; at any other session rate it gets its input converted to 48 kHz and
// only what it changes is converted back (RateBridge.h). The classic engine always runs at the session's own rate.
//
// The parameter values live here (values[]), not in JUCE's parameters, so a value the interface sets stays exact.
// syncParamsFromHost() picks up what the host changed (automation, its own controls) once per block.

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "../common/AlfredParams.h"
#include "../dsp/AlfredDsp.h"
#include "../neural/VoiceFront.h"
#include "../neural/RateBridge.h"
#include "ErrorLog.h"

#include <array>
#include <atomic>

class AlfredProcessor : public juce::AudioProcessor, private juce::AsyncUpdater
{
public:
    AlfredProcessor();
    ~AlfredProcessor() override;

    // ---- audio
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<double>&, juce::MidiBuffer&) override;
    bool supportsDoublePrecisionProcessing() const override { return true; }

    // ---- what the host asks about the plug-in
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Alfred"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    // The factory presets (src/ui/Presets.h) as the host's program list, plus "Custom" at the end: that is the
    // program whenever the values are no preset's, and choosing it changes nothing. So a host that sets the program
    // it saved (as some do when a project loads) never overwrites the user's settings.
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    // ---- project state
    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // the host's bypass, linked to the power button
    juce::AudioProcessorParameter* getBypassParameter() const override { return bypassParam; }

    // ---- for the interface (message thread)

    AlfredDsp dsp; // read-only from the interface, except the learn / clear requests

    // parameter values in their own units (index 1..25)
    double param(int index) const { return AlfredParams::Values::valid(index) ? values[index] : 0.0; }
    void setParam(int index, double v)
    {
        if (AlfredParams::Values::valid(index))
            values[index] = v;
    }

    void touch(uint64_t mask, bool endGesture); // tell the host about values the interface set

    // what the plug-in adds around the engine, for the interface
    std::atomic<int> extNeural{ 2 }; // the neural engine: 1 ready, 2 its files are missing

    juce::SpinLock stateLock; // held by the audio thread; state save/load takes it too

    // What the error log's report says about this plug-in: version, format, host, rate and block size, engine.
    juce::String aboutText() const;

private:
    // the audio path for float and double buffers
    template <typename T>
    void process(juce::AudioBuffer<T>& buffer, bool bypassed);
    template <typename T>
    void runClassic(T* l, T* r, int n);
    template <typename T>
    void runWithFront(T* l, T* r, int n, bool power, bool neuralOn);
    template <typename T>
    void checkBlock(juce::AudioBuffer<T>& buffer, int channels, juce::int64 startTicks);
    bool transportPlaying();
    void reportLatencyChange();

    void syncParamsFromHost();                        // picks up what the host changed since the last block
    void handleAsyncUpdate() override;                // message thread: power/bypass link, latency
    void setAndNote(int index, double v);             // sets a value, so that syncParamsFromHost() takes it as known
    void notifyHost(const std::vector<int>& indices); // tells the host the values of these parameters

    // ---- parameters

    // the exact values (the host's normalized floats can be a little off; a value the interface set stays exact)
    AlfredParams::Values values;

    // the host's side of parameter i + 1
    struct HostParam
    {
        juce::RangedAudioParameter* param;
        float last;             // the host's value as last seen (to notice the host's changes)
        bool inGesture = false; // a change gesture is open with the host
    };
    std::vector<HostParam> hostParams;
    HostParam& hostParam(int index) { return hostParams[(size_t)(index - 1)]; }
    juce::AudioParameterBool* bypassParam = nullptr;

    // The power button and the host's bypass are one switch: whichever is changed, the other follows.
    struct LinkListener : juce::AudioProcessorParameter::Listener
    {
        LinkListener(AlfredProcessor& p, int w)
            : owner(p)
            , which(w)
        {
        }
        void parameterValueChanged(int, float) override
        {
            if (!owner.linking.load())
            {
                owner.pendingLink.store(which);
                owner.triggerAsyncUpdate();
            }
        }
        void parameterGestureChanged(int, bool) override {}

        AlfredProcessor& owner;
        int which; // 1 the power button changed, 2 the host's bypass changed
    };
    LinkListener powerListener{ *this, 1 }, bypassListener{ *this, 2 };
    juce::RangedAudioParameter* powerParam = nullptr;
    std::atomic<int> pendingLink{ 0 };  // which side changed last, for the message thread to follow up
    std::atomic<bool> linking{ false }; // set while one side follows the other (so it does not echo back)

    double srate = 48000.0;

    // ---- neural voice engine (Voice mode). It splits the input into the voice and the rest; the voice goes through
    // the classic engine, the rest comes back in at the level of the Noise fader. The network runs at 48 kHz; at any
    // other rate VoiceAtRate converts for it.
    void loadNeural();
    static juce::Array<juce::File> neuralFolders(); // where its files may be, in the order they are looked for

    // the network sits in the signal path whenever its files are installed, in both modes, so switching between
    // Voice and SFX never changes the plug-in's delay
    bool frontInPath() const { return neural != nullptr && front != nullptr; }
    int neuralLatency() const { return frontInPath() ? atRate->latency() : 0; }

    // DeepFilterNet3, written out in C++: its weights are the only file it needs
    std::unique_ptr<DfnVoice> neural;
    bool neuralTried = false; // the weights are looked for once
    bool wasPlaying = false;  // the transport ran in the last block (a new start resets the network)
    using NeuralAtRate = VoiceAtRate<DfnVoice>;
    std::unique_ptr<NeuralAtRate> atRate;            // the network at the session's rate
    std::unique_ptr<VoiceFront<NeuralAtRate>> front; // ... in front of the classic engine
    std::vector<float> nIn[2];                       // a block of input for the network, per channel
    std::vector<double> nCore[2];                    // what the network hands to the classic engine, per channel

    // ---- faults the audio thread noticed; it only counts them, the message thread writes them to the error log
    void logFaults();
    std::atomic<int> faultNonFinite{ 0 }; // blocks whose output had NaN or infinite samples (silenced)
    std::atomic<int> faultOverload{ 0 };  // blocks that took longer than real time to process
    double lastOverloadLog = -1.0e9;      // when the last overload was written (milliseconds)
    int loggedRate = 0, loggedBlock = 0;  // the rate and block size last written to the log
    int blockSize = 0;

    // ---- latency: changes are reported to the host from the message thread
    std::atomic<int> pendingLatency{ -1 };
    int reportedLatency = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AlfredProcessor)
};
