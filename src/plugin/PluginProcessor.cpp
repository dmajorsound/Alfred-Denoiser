// Alfred as a plug-in. See PluginProcessor.h for the overview of the audio path.

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "../ui/Presets.h"

#include <cmath>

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

    // Why Noise starts at 0 dB (2026-11-25, 0.35): a new instance does nothing until a fader is moved (0.31 had started
    // it at -21 dB).
    // Why Analyzer off and Spectrum folded (2026-11-23, 0.28; 2026-11-25, 0.30 and 0.34): the analyzer costs work in
    // the audio thread and interface time (frames about 3.5x faster without it); folded, the window holds only the
    // controls. Since 0.34 opening the spectrum no longer switches the analyzer on.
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
        // Why (2026-12-13, 0.55, Bernd: "real time only, remove all offline features"): Restore and Sidon were not real
        // time, and Restore was not good enough; Voice mode runs the neural engine for good because Bernd found it
        // unusable without (strong artifacts).
        // 24 and 25 are kept so old projects and automation still load, but since 0.55 they change nothing: Voice
        // mode always runs the neural engine, and Enhance is always the classic, real-time one.
        { 24, 0.0, 0.0, 1.0, 1.0, "Voice Engine (unused)", "Classic|Neural" },
        { 25, 0.0, 0.0, 2.0, 1.0, "Enhance Model (unused)", "Classic|Restore|Sidon" },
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

    // Why (2026-11-25, 0.35; kept in 0.45 when the power button moved before VOICE / SFX): the power button and the
    // host's bypass always show the same state.
    // the host's bypass and the power button (parameter 4) follow each other
    bypassParam = new juce::AudioParameterBool(juce::ParameterID{ "bypass", 1 }, "Bypass", false);
    addParameter(bypassParam);
    powerParam = params[3];
    powerParam->addListener(&powerListener);
    bypassParam->addListener(&bypassListener);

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

// Why the fallback (2026-12-13, 0.55): when the files are missing, Voice mode still works with the classic engine and
// the interface says so in red.
// The neural engine's weights are installed once for all plug-in formats:
//   macOS    /Library/Application Support/dmajorsound/Alfred
//   Windows  C:\ProgramData\dmajorsound\Alfred
// (or the folder named by the environment variable ALFRED_NEURAL_DIR). Without them Alfred runs its classic engine
// in Voice mode too, and the interface says the files are missing.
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
#else
    dirs.add(common.getChildFile("dmajorsound/Alfred"));
    dirs.add(user.getChildFile("dmajorsound/Alfred"));
#endif

    // the first folder with the DeepFilterNet3 weights
    juce::String problems;
    for (const auto& d : dirs)
    {
        const juce::File model = d.getChildFile("deepfilternet3_48k.bin");
        if (!model.existsAsFile())
            continue;
        std::string error;
        try
        {
            dfnModel = DfnModel::load(model.getFullPathName().toStdString(), error);
            if (dfnModel != nullptr)
            {
                neural = std::make_unique<DfnVoice>(dfnModel);
                return;
            }
        }
        catch (const std::exception& e)
        {
            dfnModel = nullptr;
            error = e.what();
        }
        problems << " " << model.getFullPathName() << " could not be read (" << juce::String(error) << ").";
    }

    // not found, or not readable: Voice mode runs the classic engine, and the log says why
    ErrorLog::get().add(ErrorLog::kError,
                        "Neural engine files are missing or damaged: Voice mode runs the classic engine. Please "
                        "reinstall Alfred." +
                            problems);
}

// Sets everything up for a sample rate and block size: the engines, the buffers, and the latency.
void AlfredProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    // the log notes the session's rate and block size (support needs them to make sense of an error)
    if ((int)sampleRate != loggedRate || samplesPerBlock != loggedBlock)
    {
        loggedRate = (int)sampleRate;
        loggedBlock = samplesPerBlock;
        ErrorLog::get().add(ErrorLog::kInfo, juce::String("Alfred ") + JucePlugin_VersionString + " (" +
                                                 getWrapperTypeDescription(wrapperType) + ") in " +
                                                 juce::PluginHostType().getHostDescription() + ": " +
                                                 juce::String(loggedRate) + " Hz, " + juce::String(loggedBlock) +
                                                 " samples per block.");
    }
    blockSize = samplesPerBlock;

    try
    {
        loadNeural(); // before the lock: loading the model takes a moment
    }
    catch (const std::exception& e)
    {
        ErrorLog::get().add(ErrorLog::kError, juce::String("Loading the neural engine failed: ") + e.what());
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

    // Why the delay is the same in SFX (2026-12-13, 0.55): switching modes never shifts the audio. Cost: SFX went from
    // about 107 ms to 147 ms at 48 kHz; Bernd was told a shorter SFX delay is possible if he wants it.
    // the total delay: classic engine, plus the network (when it is installed)
    const int lat = dsp.latency() + neuralLatency();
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

// Message thread: what the audio thread may not do itself (report latency) and the link between
// the power button and the host's bypass.
void AlfredProcessor::handleAsyncUpdate()
{
    logFaults();

    const int lat = pendingLatency.exchange(-1);
    if (lat >= 0 && lat != getLatencySamples())
        setLatencySamples(lat);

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

// Message thread: writes what the audio thread counted to the error log. An overload is written once at least 4
// blocks were late, and at most once a minute (it tends to come in runs); broken output each time it happens again
// after 10 seconds.
void AlfredProcessor::logFaults()
{
    const int bad = faultNonFinite.exchange(0);
    if (bad > 0)
        ErrorLog::get().add(ErrorLog::kError, "The output had invalid samples (NaN or infinite) in " +
                                                  juce::String(bad) +
                                                  " block(s); Alfred silenced them. Please send this log.");

    const double now = juce::Time::getMillisecondCounterHiRes();
    if (faultOverload.load() >= 4 && now - lastOverloadLog > 60000.0)
    {
        const int slow = faultOverload.exchange(0);
        lastOverloadLog = now;
        ErrorLog::get().add(ErrorLog::kWarning,
                            "Alfred took longer than real time for " + juce::String(slow) + " block(s) at " +
                                juce::String((int)srate) + " Hz, " + juce::String(blockSize) +
                                " samples: the computer is overloaded, audio may drop out. A larger buffer helps.");
    }
}

// For the error log's report: one line each, no paths and no names.
juce::String AlfredProcessor::aboutText() const
{
    juce::String s;
    s << "Alfred " << JucePlugin_VersionString << " (" << getWrapperTypeDescription(wrapperType) << ")\n";
    s << "Host: " << juce::PluginHostType().getHostDescription() << "\n";
    s << "Session: " << (int)srate << " Hz, " << blockSize << " samples per block, latency " << getLatencySamples()
      << " samples\n";
    s << "Neural engine: " << (extNeural.load() == 1 ? "ready" : "files missing") << "\n";
    s << "Mode: " << (values[20] >= 0.5 ? "SFX" : "Voice") << "\n";
    return s;
}

// =====================================================================================================================
// Audio
// =====================================================================================================================

// One block, for float and double buffers. bypassed: the host called processBlockBypassed.
template <typename T>
void AlfredProcessor::process(juce::AudioBuffer<T>& buffer, bool bypassed)
{
    const juce::int64 t0 = juce::Time::getHighResolutionTicks(); // for the overload check at the end
    const juce::SpinLock::ScopedLockType lock(stateLock);
    const int n = buffer.getNumSamples();
    const int nch = juce::jmin(2, getTotalNumInputChannels());

    syncParamsFromHost();

    // the host's bypass runs the plug-in with its power off: the input comes out delayed by the latency, so
    // switching causes no jump in timing (the bypass parameter itself is linked to the power button)
    powerNow = !bypassed && values[4] >= 0.5;

    // Why (2026-11-25, 0.32): the same audio rendered from the same place must give the same samples every time.
    // ---- the transport: a new start makes the neural engine forget what it heard before, as the classic engine
    // does, so a render always begins from the same state
    bool playing = false;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            playing = pos->getIsPlaying();
    if (playing && !wasPlaying && front)
        front->reset();
    wasPlaying = playing;

    // ---- which engine delivers the voice, and what the interface shows about it. Since 0.55 Voice mode always runs
    // the neural engine; SFX mode runs the classic engine alone (the network only knows speech). When the
    // network's files are missing, Voice mode falls back to the classic engine and the interface says so.
    extNeural = neural != nullptr ? 1 : 2;
    // when the neural engine delivers the voice, the classic engine must not look for noise in it a second time
    const bool neuralOn = frontInPath() && powerNow && values[20] < 0.5;
    dsp.block(engineParams(!bypassed), playing, false, neuralOn);

    // ---- the samples (mono runs as left = right)
    T* l = buffer.getWritePointer(0);
    T* r = nch > 1 ? buffer.getWritePointer(1) : nullptr;

    if (!frontInPath())
    {
        // ---- the classic engine alone, sample by sample (only when the network's files are missing)
        for (int i = 0; i < n; ++i)
        {
            double a = (double)l[i], b = r ? (double)r[i] : (double)l[i];
            dsp.processSample(a, b);
            l[i] = (T)a;
            if (r)
                r[i] = (T)b;
        }
    }
    else
    {
        // ---- with the neural voice engine in front: the network's voice goes through the classic engine, and what
        // the network took away comes back at the level of the Noise fader. In SFX mode the network only passes
        // the input through, delayed, so the plug-in's delay stays the same in both modes.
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

    // Why (2026-12-14, 0.56, Bernd's request for an error log): broken output is now silenced instead of passed to the
    // host, and it counts as a real error. Overload only counts as a warning: Bernd wants only serious problems to
    // blink, nothing should distract while working.
    // ---- faults for the error log. Invalid samples (which would be a bug) never reach the host: the block is
    // silenced. A block that took longer than its own duration means the computer can not keep up (only counted
    // in real time; an offline render may take as long as it likes).
    bool finite = true;
    for (int ch = 0; ch < nch && finite; ++ch)
    {
        const T* p = buffer.getReadPointer(ch);
        for (int i = 0; i < n; ++i)
            if (!std::isfinite((double)p[i]))
            {
                finite = false;
                break;
            }
    }
    bool report = false;
    if (!finite)
    {
        buffer.clear();
        report = faultNonFinite.fetch_add(1) == 0;
    }
    if (!isNonRealtime() && n > 0)
    {
        const double took = juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - t0);
        if (took > (double)n / srate)
        {
            // a single slow block (the first after a start, the system busy for a moment) is no fault: the message
            // thread hears of the 4th, and again every 500 (it writes at most one a minute)
            const int before = faultOverload.fetch_add(1);
            report = report || before == 3 || (before > 3 && before % 500 == 0);
        }
    }
    if (report)
        triggerAsyncUpdate();

    // a changed delay is reported from the message thread
    const int lat = dsp.latency() + neuralLatency();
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
    if (size < 12 || (uint32_t)in.readInt() != kStateMagic || in.readInt() < 1)
    {
        ErrorLog::get().add(ErrorLog::kWarning, "The project's saved Alfred settings could not be read (" +
                                                    juce::String(size) + " bytes); the current settings stay.");
        return;
    }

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
