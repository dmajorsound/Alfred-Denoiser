// Alfred as a plug-in. See PluginProcessor.h for the overview of the audio path.

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "../ui/Presets.h"

namespace
{
    // "A|B|C" as a list of choices
    juce::StringArray splitEnum(const char* e)
    {
        juce::StringArray a;
        if (e)
            a.addTokens(e, "|", "");
        return a;
    }

    // the project state starts with these two numbers (see getStateInformation)
    constexpr uint32_t kStateMagic = 0x41464c44; // 'AFLD'
    constexpr int kStateVersion = 1;

    // All parameters: index, default, minimum, maximum, step, name, choices.
    // Never renumber or remove one: projects and automation refer to them by index ("s1" .. "s25").
    const AlfredParamInfo kParams[] = {
        { 1, 0.0, -60.0, 24.0, 0.1, "Signal (dB)", nullptr },
        { 2, 0.0, -60.0, 24.0, 0.1, "Noise (dB)", nullptr },
        { 3, 0.0, -60.0, 24.0, 0.1, "Reverb (dB)", nullptr },
        { 4, 1.0, 0.0, 1.0, 1.0, "Power", "Off|On" },
        { 5, 0.0, 0.0, 7.0, 1.0, "Solo", "None|Signal|Noise|Signal+Noise|Reverb|Signal+Reverb|Noise+Reverb|All" },
        { 6, 0.0, 0.0, 1.0, 1.0, "Mute Signal", "Off|On" },
        { 7, 0.0, 0.0, 1.0, 1.0, "Mute Noise", "Off|On" },
        { 8, 0.0, 0.0, 1.0, 1.0, "Mute Reverb", "Off|On" },
        { 9, 0.0, 0.0, 1.0, 1.0, "View", "Basic|Expert" },
        { 10, 0.0, -12.0, 12.0, 0.1, "Noise Threshold (dB)", nullptr },
        { 11, 0.0, -12.0, 12.0, 0.1, "Tonal Threshold (dB)", nullptr },
        { 12, 0.0, -12.0, 12.0, 0.1, "Threshold 20-120 Hz (dB)", nullptr },
        { 13, 0.0, -12.0, 12.0, 0.1, "Threshold 120-500 Hz (dB)", nullptr },
        { 14, 0.0, -12.0, 12.0, 0.1, "Threshold 500 Hz-2 kHz (dB)", nullptr },
        { 15, 0.0, -12.0, 12.0, 0.1, "Threshold 2-6 kHz (dB)", nullptr },
        { 16, 0.0, -12.0, 12.0, 0.1, "Threshold 6-20 kHz (dB)", nullptr },
        { 17, 0.0, 0.0, 100.0, 0.1, "Enhance (%)", nullptr },
        { 18, 0.0, 0.0, 1.0, 1.0, "Theme", "Dark|Light" },
        { 19, 0.0, 0.0, 3.0, 1.0, "Delta", "None|Signal|Noise|Reverb" },
        { 20, 0.0, 0.0, 1.0, 1.0, "Mode", "Voice|SFX" },
        { 21, 50.0, 0.0, 100.0, 0.1, "Preserve Transients (%)", nullptr },
        { 22, 0.0, 0.0, 1.0, 1.0, "Analyzer", "Off|On" },
        { 23, 0.0, 0.0, 1.0, 1.0, "Spectrum", "Folded|Open" },
        { 24, 0.0, 0.0, 1.0, 1.0, "Voice Engine", "Classic|Neural" },
        { 25, 0.0, 0.0, 2.0, 1.0, "Enhance Model", "Classic|Restore|Sidon" },
    };
} // namespace

// =====================================================================================================================
// Setup
// =====================================================================================================================

const AlfredParamInfo* AlfredProcessor::paramInfo(int& count)
{
    count = kNumParams;
    return kParams;
}

// Stereo in, stereo out (mono works too). Every parameter becomes a JUCE parameter; the host's bypass is an
// extra one, linked to the power button.
AlfredProcessor::AlfredProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    for (const auto& s : kParams)
    {
        values[s.index] = s.def;
        const juce::String id = "s" + juce::String(s.index);
        juce::RangedAudioParameter* p = nullptr;
        if (s.choices)
            p = new juce::AudioParameterChoice(juce::ParameterID{ id, 1 }, s.label, splitEnum(s.choices), (int)s.def);
        else
            p = new juce::AudioParameterFloat(juce::ParameterID{ id, 1 }, s.label,
                                              juce::NormalisableRange<float>((float)s.lo, (float)s.hi, (float)s.step),
                                              (float)s.def);
        addParameter(p);
        params.push_back(p);
        lastParam.push_back(p->getValue());
        inGesture.push_back(0);
    }

    // the host's bypass and the power button (parameter 4) follow each other
    bypassParam = new juce::AudioParameterBool(juce::ParameterID{ "bypass", 1 }, "Bypass", false);
    addParameter(bypassParam);
    powerParam = params[3];
    powerParam->addListener(&powerListener);
    bypassParam->addListener(&bypassListener);

    enhLive = juce::SystemStats::getEnvironmentVariable("ALFRED_ENHANCE_LIVE", {}).isNotEmpty();

    // a first state at a default rate; the real rate arrives with prepareToPlay
    dsp.block(engineParams(true), false, false, false);
    dsp.prepare(srate);
    setLatencySamples(dsp.latency());
    reportedLatency = dsp.latency(); // the neural engine adds its own latency once it is loaded (prepareToPlay)
}

AlfredProcessor::~AlfredProcessor()
{
    powerParam->removeListener(&powerListener);
    bypassParam->removeListener(&bypassListener);
    cancelPendingUpdate();
}

// Input and output must match: stereo or mono.
bool AlfredProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    if (in != out)
        return false;
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

// The neural engine's two files are installed once for all plug-in formats:
//   macOS    /Library/Application Support/dmajorsound/Alfred
//   Windows  C:\ProgramData\dmajorsound\Alfred
// (or the folder named by the environment variable ALFRED_NEURAL_DIR). Without them Alfred runs its classic engine.
// The same folders hold the ONNX Runtime library and the Enhance networks (Restore, Sidon), if installed.
// Looked for once, on the first prepareToPlay.
void AlfredProcessor::loadNeural()
{
    if (neuralTried)
        return;
    neuralTried = true;

    // the folders to look in, in order: the environment variable, then for all users, then for this user
    juce::Array<juce::File> dirs;
    const juce::String env = juce::SystemStats::getEnvironmentVariable("ALFRED_NEURAL_DIR", {});
    if (env.isNotEmpty())
        dirs.add(juce::File(env));
    const juce::File common = juce::File::getSpecialLocation(juce::File::commonApplicationDataDirectory);
    const juce::File user = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
#if JUCE_MAC
    dirs.add(common.getChildFile("Application Support/dmajorsound/Alfred"));
    dirs.add(user.getChildFile("Application Support/dmajorsound/Alfred"));
    const char* libName = "libonnxruntime.dylib";
#elif JUCE_WINDOWS
    dirs.add(common.getChildFile("dmajorsound/Alfred"));
    dirs.add(user.getChildFile("dmajorsound/Alfred"));
    const char* libName = "onnxruntime.dll";
#else
    dirs.add(common.getChildFile("dmajorsound/Alfred"));
    dirs.add(user.getChildFile("dmajorsound/Alfred"));
    const char* libName = "libonnxruntime.so";
#endif

    for (const auto& d : dirs)
    {
        const juce::File lib = d.getChildFile(libName), model = d.getChildFile("deepfilternet3_48k.bin");

        // Enhance: the first folder with ONNX Runtime and at least one of the networks
        if (lib.existsAsFile() && enhModels == nullptr)
        {
            auto m = EnhanceModels::get(lib.getFullPathName().toStdString(), d.getFullPathName().toStdString());
            if (m->installed(EnhanceModels::kRestore) || m->installed(EnhanceModels::kSidon))
            {
                enhModels = m;
                enh.setModels(m);
            }
        }

        // the voice engine: the first folder with the DeepFilterNet3 weights
        if (neural != nullptr)
            continue;
        if (!model.existsAsFile())
            continue;
        std::string error;
        if ((dfnModel = DfnModel::load(model.getFullPathName().toStdString(), error)) != nullptr)
            neural = std::make_unique<DfnVoice>(dfnModel);
    }
}

// The Enhance network that is armed: chosen in the interface and installed.
int AlfredProcessor::enhModel() const
{
    if (enhModels == nullptr)
        return 0;
    const int m = (int)(values[25] + 0.5);
    return (m == EnhanceModels::kRestore || m == EnhanceModels::kSidon) && enhModels->installed(m) ? m : 0;
}

// Runs Enhance on a block. voice: the classic engine's output, restored in place; rest: what comes back at the
// Noise fader's level (or nullptr), passed through untouched.
void AlfredProcessor::enhRun(double* const* voice, const double* const* rest, int n, int nch)
{
    const int m = enhModel();

    // not in memory yet: the message thread loads it, and the block passes unchanged meanwhile
    const bool ready = enhModels->loaded(m);
    if (!ready && pendingEnhLoad.exchange(m) != m)
        triggerAsyncUpdate();

    // Enhance only works on the plain voice: power on, no delta, Signal heard, not muted, Voice mode
    const int delta = (int)(values[19] + 0.5), solo = (int)(values[5] + 0.5);
    const bool plain = powerNow && delta == 0 && (solo == 0 || (solo & 1)) && values[6] < 0.5 && values[20] < 0.5;
    const double amount = plain ? values[17] * 0.01 : 0.0;

    // The networks need seconds of audio at once and more time than playback allows. In an offline render every
    // window is worked out on the spot; during playback a passage passes unchanged the first time, is worked out
    // in the background, and is heard restored when it plays again.
    juce::ignoreUnused(nch);
    enh.process(voice, rest, n, m, amount, isNonRealtime() || enhLive);

    // for the interface
    extEnhPend = enh.waiting();
    extEnhState = amount > 0.0 ? enh.hearing() : 0;
}

// Sets everything up for a sample rate and block size: the engines, the buffers, and the latency.
void AlfredProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    loadNeural(); // before the lock: loading the model takes a moment

    // the chosen Enhance network is loaded now, so the first render does not wait for it
    if (enhModels != nullptr)
    {
        const int m = (int)(values[25] + 0.5);
        std::string error;
        if (m != 0 && enhModels->installed(m))
            enhModels->load(m, error);
    }

    const juce::SpinLock::ScopedLockType lock(stateLock);
    syncParamsFromHost();

    // the classic engine (rebuilt only when the rate changes, so its noise print stays)
    if (std::abs(sampleRate - srate) > 0.0)
    {
        srate = sampleRate;
        dsp.prepare(srate);
    }

    // the neural voice engine (converted to and from 48 kHz at other rates) and its block buffers
    if (neural)
    {
        if (!front)
        {
            atRate = std::make_unique<VoiceAtRate<DfnVoice>>(*neural);
            front = std::make_unique<VoiceFront<VoiceAtRate<DfnVoice>>>(*atRate);
        }
        atRate->setRate(sampleRate);
        front->prepare(sampleRate, juce::jmin(2, juce::jmax(1, getTotalNumInputChannels())), samplesPerBlock);
        for (int c = 0; c < 2; ++c)
        {
            nIn[c].assign((size_t)front->capacity(), 0.0f);
            nCore[c].assign((size_t)front->capacity(), 0.0);
        }
    }

    // Enhance and its block buffers
    const int nchs = juce::jmin(2, juce::jmax(1, getTotalNumInputChannels()));
    enh.prepare(nchs, samplesPerBlock, sampleRate);
    const size_t ecap = (size_t)juce::jmax(4096, front ? front->capacity() : 0);
    for (int c = 0; c < 2; ++c)
    {
        eVoice[c].assign(4096, 0.0);
        eRest[c].assign(ecap, 0.0);
    }

    // the total delay: classic engine, plus the network, plus Enhance (each only while it is in use)
    const int lat = dsp.latency() + neuralLatency() + enhLatency();
    if (lat != reportedLatency)
    {
        reportedLatency = lat;
        setLatencySamples(lat);
    }
}

// =====================================================================================================================
// Parameters
// =====================================================================================================================

double AlfredProcessor::toNorm(int i, double v) const
{
    return params[(size_t)i]->convertTo0to1((float)v);
}

double AlfredProcessor::fromNorm(int i, double n) const
{
    return (double)params[(size_t)i]->convertFrom0to1((float)n);
}

void AlfredProcessor::syncParamsFromHost()
{
    // A host change of a parameter goes to its value; the exact value is kept as long as the host only echoes it
    for (int i = 0; i < kNumParams; ++i)
    {
        const float p = params[(size_t)i]->getValue();
        if (!juce::exactlyEqual(p, lastParam[(size_t)i]))
        {
            lastParam[(size_t)i] = p;
            values[kParams[i].index] = fromNorm(i, p);
        }
    }
}

// Called by the interface (message thread) after it set values: bit n is parameter n + 1. Opens a change gesture
// if none is open, sends the value to the host, and closes the gesture when endTouch is set.
void AlfredProcessor::touch(uint64_t mask, bool endTouch)
{
    for (int i = 0; i < kNumParams; ++i)
    {
        const int bit = kParams[i].index - 1;
        if (!((mask >> bit) & 1))
            continue;

        auto* p = params[(size_t)i];
        const float n = (float)toNorm(i, values[kParams[i].index]);
        lastParam[(size_t)i] = n;
        if (!inGesture[(size_t)i])
        {
            p->beginChangeGesture();
            inGesture[(size_t)i] = 1;
        }
        p->setValueNotifyingHost(n);
        lastParam[(size_t)i] = p->getValue(); // so syncParamsFromHost does not take the echo for a change

        if (endTouch)
        {
            p->endChangeGesture();
            inGesture[(size_t)i] = 0;
        }
    }
}

// The parameter values as the sound engine wants them. power: false while the host bypasses the plug-in.
AlfredDsp::Params AlfredProcessor::engineParams(bool power) const
{
    AlfredDsp::Params p;
    p.signalDb = values[1];
    p.noiseDb = values[2];
    p.reverbDb = values[3];
    p.power = power && values[4] >= 0.5;
    p.solo = (int)values[5];
    p.muteSignal = values[6] >= 0.5;
    p.muteNoise = values[7] >= 0.5;
    p.muteReverb = values[8] >= 0.5;
    p.noiseThrDb = values[10];
    p.tonalThrDb = values[11];
    for (int b = 0; b < 5; ++b)
        p.bandThrDb[b] = values[12 + b];
    p.enhance = values[17];
    p.delta = (int)values[19];
    p.sfx = values[20] >= 0.5;
    p.preserve = values[21];
    // the analyzer averages its spectra only while the interface shows them
    p.analyzer = values[22] >= 0.5 && values[23] >= 0.5;
    return p;
}

// Message thread: what the audio thread may not do itself (report latency, load a network) and the link between
// the power button and the host's bypass.
void AlfredProcessor::handleAsyncUpdate()
{
    const int lat = pendingLatency.exchange(-1);
    if (lat >= 0 && lat != getLatencySamples())
        setLatencySamples(lat);

    // an Enhance model was chosen that is not in memory yet: load it here, off the audio thread
    const int want = pendingEnhLoad.load();
    if (want != 0 && enhModels != nullptr)
    {
        extEnhLoad = true;
        std::string error;
        enhModels->load(want, error);
        extEnhLoad = false;
        int expected = want;
        pendingEnhLoad.compare_exchange_strong(expected, 0);
    }

    // power button <-> host bypass
    const int link = pendingLink.exchange(0);
    if (link != 0 && powerParam != nullptr)
    {
        linking.store(true);
        const bool powerOn = powerParam->getValue() >= 0.5f, bypassOn = bypassParam->get();
        if (link == 1 && bypassOn == powerOn) // the power button moved: the host's bypass follows
        {
            bypassParam->beginChangeGesture();
            bypassParam->setValueNotifyingHost(powerOn ? 0.0f : 1.0f);
            bypassParam->endChangeGesture();
        }
        else if (link == 2 && bypassOn == powerOn) // the host's bypass moved: the power button follows
        {
            powerParam->beginChangeGesture();
            powerParam->setValueNotifyingHost(bypassOn ? 0.0f : 1.0f);
            powerParam->endChangeGesture();
        }
        linking.store(false);
    }
}

// =====================================================================================================================
// Audio
// =====================================================================================================================

// One block, for float and double buffers. bypassed: the host called processBlockBypassed.
template <typename T>
void AlfredProcessor::process(juce::AudioBuffer<T>& buffer, bool bypassed)
{
    const juce::SpinLock::ScopedLockType lock(stateLock);
    const int n = buffer.getNumSamples();
    const int nch = juce::jmin(2, getTotalNumInputChannels());

    syncParamsFromHost();

    // the host's bypass runs the plug-in with its power off: the input comes out delayed by the latency, so
    // switching causes no jump in timing (the bypass parameter itself is linked to the power button)
    powerNow = !bypassed && values[4] >= 0.5;

    // ---- the transport: playing or not, and where
    bool playing = false;
    {
        bool hasPos = false;
        juce::int64 tpos = 0;
        if (auto* ph = getPlayHead())
            if (auto pos = ph->getPosition())
            {
                playing = pos->getIsPlaying();
                if (auto ts = pos->getTimeInSamples())
                {
                    hasPos = true;
                    tpos = *ts;
                }
            }

        // playback starts: the neural engine forgets what it heard before, as the classic engine does, so a render
        // always begins from the same state
        if (playing && !wasPlaying && front)
            front->reset();

        // Enhance cuts the audio into windows on a fixed grid of the timeline, so a passage that plays again is cut
        // the same way and its prepared windows are found again. A jump (loop, seek) starts a new window.
        if (playing && !wasPlaying)
        {
            enh.reset();
            enh.align(hasPos ? (long long)tpos : 0);
            jumpBudget = 8;
        }
        else if (playing && hasPos && expectedPos >= 0 && jumpBudget > 0 && std::abs(tpos - expectedPos) > 256)
        {
            enh.align((long long)tpos);
            --jumpBudget; // a host whose position never agrees with the audio does not keep cutting windows
        }

        expectedPos = playing && hasPos ? tpos + n : -1;
        wasPlaying = playing;
    }

    // ---- which engines run in this block, and what the interface shows about them
    const bool neuralUsable = neural != nullptr;
    extNeural = neuralUsable ? 1 : 2;
    // when the neural engine delivers the voice, the classic engine must not look for noise in it a second time
    const bool neuralOn =
        neural != nullptr && front != nullptr && neuralUsable && powerNow && values[20] < 0.5 && values[24] >= 0.5;
    const int em = enhModel();
    extEnh = enhModels == nullptr ? 0
                                  : (enhModels->installed(EnhanceModels::kRestore) ? 1 : 0) +
                                        (enhModels->installed(EnhanceModels::kSidon) ? 2 : 0);
    extEnhOn = em != 0; // the classic engine's own Enhance steps aside
    dsp.block(engineParams(!bypassed), playing, em != 0, neuralOn);

    // ---- the samples (mono runs as left = right)
    T* l = buffer.getWritePointer(0);
    T* r = nch > 1 ? buffer.getWritePointer(1) : nullptr;
    const bool inPath = frontInPath();
    if (inPath && !frontWasInPath)
        front->reset(); // the network comes into the path: it starts afresh
    frontWasInPath = inPath;

    if (!inPath)
    {
        // ---- the classic engine alone, sample by sample
        for (int i = 0; i < n; ++i)
        {
            double a = (double)l[i], b = r ? (double)r[i] : (double)l[i];
            dsp.processSample(a, b);
            l[i] = (T)a;
            if (r)
                r[i] = (T)b;
        }

        // then Enhance on the whole output, in pieces of at most 4096 samples
        if (em != 0)
        {
            for (int start = 0; start < n; start += 4096)
            {
                const int len = juce::jmin(4096, n - start);
                for (int i = 0; i < len; ++i)
                {
                    eVoice[0][(size_t)i] = (double)l[start + i];
                    if (r)
                        eVoice[1][(size_t)i] = (double)r[start + i];
                }
                double* vp[2] = { eVoice[0].data(), eVoice[1].data() };
                enhRun(vp, nullptr, len, nch);
                for (int i = 0; i < len; ++i)
                {
                    l[start + i] = (T)vp[0][i];
                    if (r)
                        r[start + i] = (T)vp[1][i];
                }
            }
        }
    }
    else
    {
        // ---- with the neural voice engine in front: the network's voice goes through the classic engine, and what
        // the network took away comes back at the level of the Noise fader
        double levelHi, levelLo;
        VoiceFront<VoiceAtRate<DfnVoice>>::levels(dsp.noiseGain(), (int)(values[19] + 0.5), powerNow, levelHi, levelLo);
        const int cap = front->capacity();

        for (int start = 0; start < n; start += cap)
        {
            const int len = juce::jmin(cap, n - start);
            for (int i = 0; i < len; ++i)
            {
                nIn[0][(size_t)i] = (float)l[start + i];
                if (r)
                    nIn[1][(size_t)i] = (float)r[start + i];
            }

            // the network splits the block: the voice goes on to the classic engine
            const float* ip[2] = { nIn[0].data(), nIn[1].data() };
            double* cp[2] = { nCore[0].data(), nCore[1].data() };
            front->pre(ip, cp, len, neuralOn);

            for (int i = 0; i < len; ++i)
            {
                double a = cp[0][i], b = r ? cp[1][i] : cp[0][i];
                dsp.processSample(a, b);
                cp[0][i] = a;
                if (r)
                    cp[1][i] = b;
            }
            if (em != 0)
            {
                // the rest is kept apart, so that only the voice is restored
                for (int c = 0; c < 2; ++c)
                    std::fill(eRest[c].begin(), eRest[c].begin() + len, 0.0);
                double* rp[2] = { eRest[0].data(), eRest[1].data() };
                front->post(rp, len, levelHi, levelLo, dsp.latency());
                const double* rc[2] = { rp[0], rp[1] };
                enhRun(cp, rc, len, nch);
            }
            else
                front->post(cp, len, levelHi, levelLo, dsp.latency()); // the rest is mixed back in

            for (int i = 0; i < len; ++i)
            {
                l[start + i] = (T)cp[0][i];
                if (r)
                    r[start + i] = (T)cp[1][i];
            }
        }
    }

    // any extra output channels stay silent
    for (int ch = nch; ch < buffer.getNumChannels(); ++ch)
        buffer.clear(ch, 0, n);

    // a changed delay (an engine came in or went out) is reported from the message thread
    const int lat = dsp.latency() + neuralLatency() + enhLatency();
    if (lat != reportedLatency)
    {
        reportedLatency = lat;
        pendingLatency = lat;
        triggerAsyncUpdate();
    }
}

void AlfredProcessor::processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer&)
{
    process(b, false);
}

void AlfredProcessor::processBlock(juce::AudioBuffer<double>& b, juce::MidiBuffer&)
{
    process(b, false);
}

void AlfredProcessor::processBlockBypassed(juce::AudioBuffer<float>& b, juce::MidiBuffer&)
{
    process(b, true);
}

void AlfredProcessor::processBlockBypassed(juce::AudioBuffer<double>& b, juce::MidiBuffer&)
{
    process(b, true);
}

// =====================================================================================================================
// Factory presets (the host's program list)
// =====================================================================================================================

int AlfredProcessor::getNumPrograms()
{
    return AlfredPresets::kCount + 1; // the presets, and "Custom"
}

// The preset the values are now, or "Custom" (the last entry).
int AlfredProcessor::getCurrentProgram()
{
    const int p = AlfredPresets::current([this](int i) { return param(i); });
    return p >= 0 ? p : AlfredPresets::kCount;
}

const juce::String AlfredProcessor::getProgramName(int index)
{
    return index >= 0 && index < AlfredPresets::kCount ? juce::String(AlfredPresets::kList[index].name)
                                                       : juce::String("Custom");
}

// Sets the sound of a preset, as the preset menu in the window does, and tells the host the new values.
// "Custom", or the preset that is already set, changes nothing.
void AlfredProcessor::setCurrentProgram(int index)
{
    if (index < 0 || index >= AlfredPresets::kCount || index == getCurrentProgram())
        return;

    std::vector<int> touched;
    {
        const juce::SpinLock::ScopedLockType lock(stateLock);
        for (const auto& v : AlfredPresets::kSound)
            for (int i = 0; i < kNumParams; ++i)
                if (kParams[i].index == v.index)
                {
                    values[v.index] = AlfredPresets::valueOf(index, v.index);
                    lastParam[(size_t)i] = (float)toNorm(i, values[v.index]);
                    touched.push_back(i);
                }
    }
    for (int i : touched)
        params[(size_t)i]->setValueNotifyingHost(lastParam[(size_t)i]);
}

// =====================================================================================================================
// Project state
// =====================================================================================================================

// Format (unchanged since 0.30): magic, version, count, then (index, value) pairs, then the engine's float stream.
// The values are copied under the lock and written after it, so the audio thread waits as little as possible.
void AlfredProcessor::getStateInformation(juce::MemoryBlock& dest)
{
    juce::MemoryOutputStream out(dest, false);
    std::vector<float> ser;
    std::vector<double> vals;
    {
        const juce::SpinLock::ScopedLockType lock(stateLock);
        for (const auto& s : kParams)
            vals.push_back(values[s.index]);
        dsp.saveState(ser);
    }

    out.writeInt((int)kStateMagic);
    out.writeInt(kStateVersion);
    out.writeInt(kNumParams);
    for (int i = 0; i < kNumParams; ++i)
    {
        out.writeInt(kParams[i].index);
        out.writeDouble(vals[(size_t)i]);
    }
    out.writeInt((int)ser.size());
    for (float f : ser)
        out.writeFloat(f);
}

// Reads what getStateInformation wrote. Unknown indices are skipped and missing ones keep their current value, so
// older and newer projects both load.
void AlfredProcessor::setStateInformation(const void* data, int size)
{
    juce::MemoryInputStream in(data, (size_t)size, false);
    if (size < 12 || (uint32_t)in.readInt() != kStateMagic)
        return;
    const int ver = in.readInt();
    if (ver < 1)
        return;

    const int ns = in.readInt();
    std::vector<std::pair<int, double>> vals;
    for (int i = 0; i < ns && !in.isExhausted(); ++i)
    {
        const int idx = in.readInt();
        vals.push_back({ idx, in.readDouble() });
    }
    const int nser = in.readInt();
    std::vector<float> ser;
    for (int i = 0; i < nser && !in.isExhausted(); ++i)
        ser.push_back(in.readFloat());

    // apply under the lock
    std::vector<int> touched;
    {
        const juce::SpinLock::ScopedLockType lock(stateLock);
        for (auto& [idx, v] : vals)
            for (int i = 0; i < kNumParams; ++i)
                if (kParams[i].index == idx)
                {
                    values[idx] = v;
                    lastParam[(size_t)i] = (float)toNorm(i, v);
                    touched.push_back(i);
                }
        dsp.loadState(ser.data(), ser.size());
    }

    // tell the host the loaded values (the exact values stay: lastParam already matches)
    for (int i : touched)
        params[(size_t)i]->setValueNotifyingHost(lastParam[(size_t)i]);
}

// =====================================================================================================================
// Editor and entry point
// =====================================================================================================================

juce::AudioProcessorEditor* AlfredProcessor::createEditor()
{
    return new AlfredEditor(*this);
}

// JUCE calls this to make the plug-in.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AlfredProcessor();
}
