// Alfred as a plug-in (VST3, AU, CLAP): the host parameters and project state, and the audio path.
//
// The audio path, in order:
//   neural voice engine   (optional, Voice mode) splits the input into the voice and the rest
//   AlfredDsp             the sound engine: Signal, Noise and Reverb at the user's levels
//   Enhance               (optional) Restore or Sidon rebuilds the voice as a studio recording; not real time,
//                         so it is worked out while the host renders, or on the second pass over a passage
//
// Both networks work at 48 kHz. At any other session rate they get their input converted to 48 kHz and only what
// they change is converted back (RateBridge.h); the classic engine always runs at the session's own rate.
//
// The parameter values live here (values[]), not in JUCE's parameters, so a value the interface sets stays exact.
// syncParamsFromHost() picks up what the host changed (automation, its own controls) once per block.

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "../dsp/AlfredDsp.h"
#include "../neural/VoiceFront.h"
#include "../neural/Enhance.h"
#include "../neural/RateBridge.h"

#include <array>
#include <atomic>

// The 25 host parameters, numbered as in every project saved so far (IDs "s1" .. "s25").
struct AlfredParamInfo
{
    int index;
    double def, lo, hi, step; // default, range and step
    const char* label;
    const char* choices; // "A|B|C", or nullptr for a number
};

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

    // the table of all parameters (count gets the number of entries)
    static const AlfredParamInfo* paramInfo(int& count);
    static constexpr int kNumParams = 25;

    // ---- for the interface (message thread)

    AlfredDsp dsp; // read-only from the interface, except the learn / clear requests

    // parameter values in their own units (index 1..25)
    double param(int index) const { return index >= 1 && index <= kNumParams ? values[index] : 0.0; }
    void setParam(int index, double v)
    {
        if (index >= 1 && index <= kNumParams)
            values[index] = v;
    }

    void touch(uint64_t mask, bool endGesture); // tell the host about values the interface set

    // what the plug-in adds around the engine, for the interface
    std::atomic<int> extNeural{ 2 };       // 1 ready, 2 not available right now
    std::atomic<int> extEnh{ 0 };          // Enhance networks installed: 1 Restore, 2 Sidon (bits)
    std::atomic<bool> extEnhOn{ false };   // an Enhance network is armed
    std::atomic<bool> extEnhLoad{ false }; // ... and still loading
    std::atomic<int> extEnhPend{ 0 };      // windows still to prepare
    std::atomic<int> extEnhState{ 0 };     // 1 = the restored voice is what plays

    juce::SpinLock stateLock; // held by the audio thread; state save/load takes it too

private:
    // the audio path for float and double buffers
    template <typename T>
    void process(juce::AudioBuffer<T>& buffer, bool bypassed);

    void syncParamsFromHost();         // picks up what the host changed since the last block
    void handleAsyncUpdate() override; // message thread: power/bypass link, latency, loading models
    AlfredDsp::Params engineParams(bool power) const;

    // a value in its own units to the host's 0..1 and back
    double toNorm(int i, double v) const;
    double fromNorm(int i, double n) const;

    // ---- parameters

    // the exact values (the host's normalized floats can be a little off; a value the interface set stays exact)
    double values[kNumParams + 1] = {};
    std::vector<juce::RangedAudioParameter*> params;
    std::vector<float> lastParam; // each parameter's host value as last seen (to notice the host's changes)
    std::vector<char> inGesture;  // a change gesture is open with the host for this parameter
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
    bool powerNow = true; // power on and not bypassed by the host (this block)

    // ---- neural voice engine (Voice mode). It splits the input into the voice and the rest; the voice goes through
    // the classic engine, the rest comes back in at the level of the Noise fader. The network runs at 48 kHz; at any
    // other rate VoiceAtRate converts for it.
    void loadNeural();

    // the network sits in the signal path only while the engine switch is on Neural: with the classic engine
    // Alfred has no extra delay and spends nothing on the network
    bool frontInPath() const { return neural != nullptr && front != nullptr && values[24] >= 0.5; }
    int neuralLatency() const { return frontInPath() ? atRate->latency() : 0; }
    bool frontWasInPath = false; // last block; when the network comes in, it starts afresh

    // DeepFilterNet3, written out in C++: its weights are the only file it needs
    std::shared_ptr<DfnModel> dfnModel;
    std::unique_ptr<DfnVoice> neural;
    bool neuralTried = false; // the weights are looked for once
    bool wasPlaying = false;  // the transport ran in the last block (a new start resets the network and Enhance)
    std::unique_ptr<VoiceAtRate<DfnVoice>> atRate;            // the network at the session's rate
    std::unique_ptr<VoiceFront<VoiceAtRate<DfnVoice>>> front; // ... in front of the classic engine
    std::vector<float> nIn[2];                                // a block of input for the network, per channel
    std::vector<double> nCore[2]; // what the network hands to the classic engine, per channel

    // ---- Enhance: studio restoration of the voice (Restore or Sidon), worked out while the host renders offline
    std::shared_ptr<EnhanceModels> enhModels;
    EnhanceStage enh;

    int enhModel() const; // the armed model (0 = none): chosen and installed
    int enhLatency() const { return enhModel() != 0 ? enh.latency() : 0; }
    void enhRun(double* const* voice, const double* const* rest, int n, int nch);
    std::vector<double> eVoice[2], eRest[2]; // the voice and the rest of a block, per channel
    std::atomic<int> pendingEnhLoad{ 0 };    // a model to load on the message thread (0 none)
    bool enhLive = false; // ALFRED_ENHANCE_LIVE set: Enhance runs in real time too (for testing on fast machines)

    // Enhance prepares fixed windows of the timeline. The host's play position tells which window a block is in;
    // a jump (loop, seek) starts a new one. jumpBudget limits that for hosts whose position never agrees.
    juce::int64 expectedPos = -1;
    int jumpBudget = 8;

    // ---- latency: changes are reported to the host from the message thread
    std::atomic<int> pendingLatency{ -1 };
    int reportedLatency = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AlfredProcessor)
};
