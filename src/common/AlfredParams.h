// Alfred's 25 parameters: their numbers, ranges, defaults and names, and what they mean for the sound engine.
//
// Plain C++ without JUCE: the plug-in, the interface, the factory presets and the test programs all use this one list.
//
// Why one list (2026-12-23, code clean-up): the numbers, the defaults and the step from values to the sound engine's
// settings used to be written out four times (plug-in, interface and two test programs) and had to be kept the same by
// hand.

#pragma once

#include "../dsp/AlfredDsp.h"

// The numbers, as the host knows them. The order is fixed: projects and automation refer to them ("s1" .. "s25"), so
// never renumber or remove one.
enum AlfredParam
{
    pSignal = 1,
    pNoise,
    pReverb,
    pPower,
    pSolo, // bits: 1 Signal, 2 Noise, 4 Reverb
    pMuteSignal,
    pMuteNoise,
    pMuteReverb,
    pView,
    pNoiseThr,
    pTonalThr,
    pBand1,
    pBand2,
    pBand3,
    pBand4,
    pBand5,
    pEnhance,
    pTheme,
    pDelta, // 0 none, 1 Signal, 2 Noise, 3 Reverb
    pMode,  // 0 Voice, 1 SFX
    pPreserve,
    pAnalyzer,
    pSpectrum,
    pEngine,      // unused since 0.55 (Voice mode always runs the neural engine)
    pEnhanceModel // unused since 0.55 (Enhance is always the real-time one)
};

namespace AlfredParams
{
    struct Info
    {
        int index;
        double def, lo, hi, step; // default, range and step
        const char* label;
        const char* choices; // "A|B|C", or nullptr for a number
    };

    // Why Noise starts at 0 dB (2026-11-25, 0.35): a new instance does nothing until a fader is moved (0.31 had started
    // it at -21 dB).
    // Why Analyzer off and Spectrum folded (2026-11-23, 0.28; 2026-11-25, 0.30 and 0.34): the analyzer costs work in
    // the audio thread and interface time (frames about 3.5x faster without it); folded, the window holds only the
    // controls. Since 0.34 opening the spectrum no longer switches the analyzer on.
    // clang-format off
    inline constexpr Info kList[] = {
        { pSignal,       0.0,  -60.0, 24.0,  0.1, "Signal (dB)",                nullptr },
        { pNoise,        0.0,  -60.0, 24.0,  0.1, "Noise (dB)",                 nullptr },
        { pReverb,       0.0,  -60.0, 24.0,  0.1, "Reverb (dB)",                nullptr },
        { pPower,        1.0,  0.0,   1.0,   1.0, "Power",                      "Off|On" },
        { pSolo,         0.0,  0.0,   7.0,   1.0, "Solo",
          "None|Signal|Noise|Signal+Noise|Reverb|Signal+Reverb|Noise+Reverb|All" },
        { pMuteSignal,   0.0,  0.0,   1.0,   1.0, "Mute Signal",                "Off|On" },
        { pMuteNoise,    0.0,  0.0,   1.0,   1.0, "Mute Noise",                 "Off|On" },
        { pMuteReverb,   0.0,  0.0,   1.0,   1.0, "Mute Reverb",                "Off|On" },
        { pView,         0.0,  0.0,   1.0,   1.0, "View",                       "Basic|Expert" },
        { pNoiseThr,     0.0,  -12.0, 12.0,  0.1, "Noise Threshold (dB)",       nullptr },
        { pTonalThr,     0.0,  -12.0, 12.0,  0.1, "Tonal Threshold (dB)",       nullptr },
        { pBand1,        0.0,  -12.0, 12.0,  0.1, "Threshold 20-120 Hz (dB)",   nullptr },
        { pBand2,        0.0,  -12.0, 12.0,  0.1, "Threshold 120-500 Hz (dB)",  nullptr },
        { pBand3,        0.0,  -12.0, 12.0,  0.1, "Threshold 500 Hz-2 kHz (dB)", nullptr },
        { pBand4,        0.0,  -12.0, 12.0,  0.1, "Threshold 2-6 kHz (dB)",     nullptr },
        { pBand5,        0.0,  -12.0, 12.0,  0.1, "Threshold 6-20 kHz (dB)",    nullptr },
        { pEnhance,      0.0,  0.0,   100.0, 0.1, "Enhance (%)",                nullptr },
        { pTheme,        0.0,  0.0,   1.0,   1.0, "Theme",                      "Dark|Light" },
        { pDelta,        0.0,  0.0,   3.0,   1.0, "Delta",                      "None|Signal|Noise|Reverb" },
        { pMode,         0.0,  0.0,   1.0,   1.0, "Mode",                       "Voice|SFX" },
        { pPreserve,     50.0, 0.0,   100.0, 0.1, "Preserve Transients (%)",    nullptr },
        { pAnalyzer,     0.0,  0.0,   1.0,   1.0, "Analyzer",                   "Off|On" },
        { pSpectrum,     0.0,  0.0,   1.0,   1.0, "Spectrum",                   "Folded|Open" },
        // Why (2026-12-13, 0.55, Bernd: "real time only, remove all offline features"): Restore and Sidon were not real
        // time, and Restore was not good enough; Voice mode runs the neural engine for good because Bernd found it
        // unusable without (strong artifacts).
        // 24 and 25 are kept so old projects and automation still load, but since 0.55 they change nothing: Voice
        // mode always runs the neural engine, and Enhance is always the classic, real-time one.
        { pEngine,       0.0,  0.0,   1.0,   1.0, "Voice Engine (unused)",      "Classic|Neural" },
        { pEnhanceModel, 0.0,  0.0,   2.0,   1.0, "Enhance Model (unused)",     "Classic|Restore|Sidon" },
    };
    // clang-format on

    inline constexpr int kCount = (int)(sizeof(kList) / sizeof(kList[0]));

    // the entry of parameter index
    constexpr const Info& info(int index)
    {
        return kList[index - 1];
    }

    // parameter n stands at place n - 1 of the list, so nothing ever has to search it
    constexpr bool inOrder()
    {
        for (int i = 0; i < kCount; ++i)
            if (kList[i].index != i + 1)
                return false;
        return true;
    }
    static_assert(inOrder() && kCount == pEnhanceModel);

    // The current values in their own units, by parameter number. A new one holds the defaults.
    class Values
    {
    public:
        Values()
        {
            for (const Info& i : kList)
                value[i.index] = i.def;
        }

        static bool valid(int index) { return index >= 1 && index <= kCount; }

        double& operator[](int index) { return value[index]; }
        double operator[](int index) const { return value[index]; }

        bool isOn(int index) const { return value[index] >= 0.5; } // a switch

        // the values as the sound engine wants them
        AlfredDsp::Params forEngine() const
        {
            AlfredDsp::Params p;
            p.signalDb = value[pSignal];
            p.noiseDb = value[pNoise];
            p.reverbDb = value[pReverb];
            p.power = isOn(pPower);
            p.solo = (int)value[pSolo];
            p.muteSignal = isOn(pMuteSignal);
            p.muteNoise = isOn(pMuteNoise);
            p.muteReverb = isOn(pMuteReverb);
            p.noiseThrDb = value[pNoiseThr];
            p.tonalThrDb = value[pTonalThr];
            for (int b = 0; b < 5; ++b)
                p.bandThrDb[b] = value[pBand1 + b];
            p.enhance = value[pEnhance];
            p.delta = (int)value[pDelta];
            p.sfx = isOn(pMode);
            p.preserve = value[pPreserve];
            // the analyzer averages its spectra only while the interface shows them
            p.analyzer = isOn(pAnalyzer) && isOn(pSpectrum);
            return p;
        }

    private:
        double value[kCount + 1] = {}; // place 0 is not used
    };
} // namespace AlfredParams
