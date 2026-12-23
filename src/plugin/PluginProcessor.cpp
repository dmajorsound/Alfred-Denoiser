// Alfred as a plug-in. See PluginProcessor.h for the overview of the audio path.

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "../ui/Presets.h"

#include <algorithm>
#include <cmath>
#include <iterator>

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
} // namespace

// =====================================================================================================================
// Setup
// =====================================================================================================================

// Stereo in, stereo out (mono works too). Every parameter becomes a JUCE parameter; the host's bypass is an
// extra one, linked to the power button.
AlfredProcessor::AlfredProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    for (const auto& s : AlfredParams::kList)
    {
        const juce::String id = "s" + juce::String(s.index);
        juce::RangedAudioParameter* p = nullptr;
        if (s.choices)
            p = new juce::AudioParameterChoice(juce::ParameterID{ id, 1 }, s.label, splitEnum(s.choices), (int)s.def);
        else
            p = new juce::AudioParameterFloat(juce::ParameterID{ id, 1 }, s.label,
                                              juce::NormalisableRange<float>((float)s.lo, (float)s.hi, (float)s.step),
                                              (float)s.def);
        addParameter(p);
        hostParams.push_back({ p, p->getValue() });
    }

    // Why (2026-11-25, 0.35; kept in 0.45 when the power button moved before VOICE / SFX): the power button and the
    // host's bypass always show the same state.
    // the host's bypass and the power button follow each other
    bypassParam = new juce::AudioParameterBool(juce::ParameterID{ "bypass", 1 }, "Bypass", false);
    addParameter(bypassParam);
    powerParam = hostParam(pPower).param;
    powerParam->addListener(&powerListener);
    bypassParam->addListener(&bypassListener);

    // a first state at a default rate; the real rate arrives with prepareToPlay
    dsp.block(values.forEngine(), false, false);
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

// Where the neural engine's files may be, in order: the folder named by the environment variable, then the ones for all
// users, then for this user. The installer puts them, once for all plug-in formats, in
//   macOS    /Library/Application Support/dmajorsound/Alfred
//   Windows  C:\ProgramData\dmajorsound\Alfred
juce::Array<juce::File> AlfredProcessor::neuralFolders()
{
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
    return dirs;
}

// Why the fallback (2026-12-13, 0.55): when the files are missing, Voice mode still works with the classic engine and
// the interface says so in red.
// Loads the neural engine's weights. Without them Alfred runs its classic engine in Voice mode too, and the interface
// says the files are missing. Looked for once, on the first prepareToPlay.
void AlfredProcessor::loadNeural()
{
    if (neuralTried)
        return;
    neuralTried = true;

    // the first folder with the DeepFilterNet3 weights
    juce::String problems;
    for (const auto& d : neuralFolders())
    {
        const juce::File model = d.getChildFile("deepfilternet3_48k.bin");
        if (!model.existsAsFile())
            continue;
        std::string error;
        try
        {
            if (auto weights = DfnModel::load(model.getFullPathName().toStdString(), error))
            {
                neural = std::make_unique<DfnVoice>(std::move(weights));
                return;
            }
        }
        catch (const std::exception& e)
        {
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
            atRate = std::make_unique<NeuralAtRate>(*neural);
            front = std::make_unique<VoiceFront<NeuralAtRate>>(*atRate);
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

// A host change of a parameter goes to its value; the exact value is kept as long as the host only echoes it.
void AlfredProcessor::syncParamsFromHost()
{
    for (int i = 1; i <= AlfredParams::kCount; ++i)
    {
        HostParam& h = hostParam(i);
        const float p = h.param->getValue();
        if (!juce::exactlyEqual(p, h.last))
        {
            h.last = p;
            values[i] = (double)h.param->convertFrom0to1(p);
        }
    }
}

// Sets a value that does not come from the host (a preset, a project). It stays exact: the host will only echo it.
void AlfredProcessor::setAndNote(int index, double v)
{
    HostParam& h = hostParam(index);
    values[index] = v;
    h.last = h.param->convertTo0to1((float)v);
}

void AlfredProcessor::notifyHost(const std::vector<int>& indices)
{
    for (int i : indices)
        hostParam(i).param->setValueNotifyingHost(hostParam(i).last);
}

// Called by the interface (message thread) after it set values: bit n is parameter n + 1. Opens a change gesture
// if none is open, sends the value to the host, and closes the gesture when endTouch is set.
void AlfredProcessor::touch(uint64_t mask, bool endTouch)
{
    for (int i = 1; i <= AlfredParams::kCount; ++i)
    {
        if (!((mask >> (i - 1)) & 1))
            continue;

        HostParam& h = hostParam(i);
        const float n = h.param->convertTo0to1((float)values[i]);
        h.last = n;
        if (!h.inGesture)
        {
            h.param->beginChangeGesture();
            h.inGesture = true;
        }
        h.param->setValueNotifyingHost(n);
        h.last = h.param->getValue(); // so syncParamsFromHost does not take the echo for a change

        if (endTouch)
        {
            h.param->endChangeGesture();
            h.inGesture = false;
        }
    }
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
    s << "Mode: " << (values.isOn(pMode) ? "SFX" : "Voice") << "\n";
    return s;
}

// =====================================================================================================================
// Audio
// =====================================================================================================================

// Whether the host's transport is running.
bool AlfredProcessor::transportPlaying()
{
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            return pos->getIsPlaying();
    return false;
}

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
    AlfredDsp::Params settings = values.forEngine();
    settings.power = settings.power && !bypassed;

    // Why (2026-11-25, 0.32): the same audio rendered from the same place must give the same samples every time.
    // ---- the transport: a new start makes the neural engine forget what it heard before, as the classic engine
    // does, so a render always begins from the same state
    const bool playing = transportPlaying();
    if (playing && !wasPlaying && front)
        front->reset();
    wasPlaying = playing;

    // ---- which engine delivers the voice, and what the interface shows about it. Since 0.55 Voice mode always runs
    // the neural engine; SFX mode runs the classic engine alone (the network only knows speech). When the
    // network's files are missing, Voice mode falls back to the classic engine and the interface says so.
    extNeural = neural != nullptr ? 1 : 2;
    // when the neural engine delivers the voice, the classic engine must not look for noise in it a second time
    const bool neuralOn = frontInPath() && settings.power && !settings.sfx;
    dsp.block(settings, playing, neuralOn);

    // ---- the samples (mono runs as left = right)
    T* l = buffer.getWritePointer(0);
    T* r = nch > 1 ? buffer.getWritePointer(1) : nullptr;
    if (frontInPath())
        runWithFront(l, r, n, settings.power, neuralOn);
    else
        runClassic(l, r, n);

    // any extra output channels stay silent
    for (int ch = nch; ch < buffer.getNumChannels(); ++ch)
        buffer.clear(ch, 0, n);

    checkBlock(buffer, nch, t0);
    reportLatencyChange();
}

// The classic engine alone, sample by sample (only when the network's files are missing). r: nullptr for mono.
template <typename T>
void AlfredProcessor::runClassic(T* l, T* r, int n)
{
    for (int i = 0; i < n; ++i)
    {
        double a = (double)l[i], b = r ? (double)r[i] : a;
        dsp.processSample(a, b);
        l[i] = (T)a;
        if (r)
            r[i] = (T)b;
    }
}

// With the neural voice engine in front: the network's voice goes through the classic engine, and what the network
// took away comes back at the level of the Noise fader. In SFX mode the network only passes the input through,
// delayed, so the plug-in's delay stays the same in both modes. r: nullptr for mono.
template <typename T>
void AlfredProcessor::runWithFront(T* l, T* r, int n, bool power, bool neuralOn)
{
    double levelHi, levelLo;
    VoiceFront<NeuralAtRate>::levels(dsp.noiseGain(), (int)(values[pDelta] + 0.5), power, levelHi, levelLo);
    const int cap = front->capacity();

    const float* ip[2] = { nIn[0].data(), nIn[1].data() };
    double* cp[2] = { nCore[0].data(), nCore[1].data() };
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
        front->pre(ip, cp, len, neuralOn);
        for (int i = 0; i < len; ++i)
        {
            double a = cp[0][i], b = r ? cp[1][i] : a;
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

// Why (2026-12-14, 0.56, Bernd's request for an error log): broken output is now silenced instead of passed to the
// host, and it counts as a real error. Overload only counts as a warning: Bernd wants only serious problems to
// blink, nothing should distract while working.
// Faults for the error log. Invalid samples (which would be a bug) never reach the host: the block is silenced. A
// block that took longer than its own duration means the computer can not keep up (only counted in real time; an
// offline render may take as long as it likes). startTicks: when the block began.
template <typename T>
void AlfredProcessor::checkBlock(juce::AudioBuffer<T>& buffer, int channels, juce::int64 startTicks)
{
    const int n = buffer.getNumSamples();
    auto finite = [&](int ch)
    {
        const T* p = buffer.getReadPointer(ch);
        return std::all_of(p, p + n, [](T v) { return std::isfinite(v); });
    };

    bool report = false;
    for (int ch = 0; ch < channels; ++ch)
        if (!finite(ch))
        {
            buffer.clear();
            report = faultNonFinite.fetch_add(1) == 0;
            break;
        }

    if (!isNonRealtime() && n > 0)
    {
        const double took = juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - startTicks);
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
}

// A changed delay is reported to the host from the message thread.
void AlfredProcessor::reportLatencyChange()
{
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

    {
        const juce::SpinLock::ScopedLockType lock(stateLock);
        for (int i : AlfredPresets::kSound)
            setAndNote(i, AlfredPresets::valueOf(index, i));
    }
    notifyHost({ std::begin(AlfredPresets::kSound), std::end(AlfredPresets::kSound) });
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
    AlfredParams::Values vals;
    {
        const juce::SpinLock::ScopedLockType lock(stateLock);
        vals = values;
        dsp.saveState(ser);
    }

    out.writeInt((int)kStateMagic);
    out.writeInt(kStateVersion);
    out.writeInt(AlfredParams::kCount);
    for (int i = 1; i <= AlfredParams::kCount; ++i)
    {
        out.writeInt(i);
        out.writeDouble(vals[i]);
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
        for (const auto& [index, v] : vals)
            if (AlfredParams::Values::valid(index))
            {
                setAndNote(index, v);
                touched.push_back(index);
            }
        dsp.loadState(ser.data(), ser.size());
    }

    // tell the host the loaded values (the exact values stay: the host's side already matches)
    notifyHost(touched);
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
