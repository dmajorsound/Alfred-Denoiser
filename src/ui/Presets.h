// Alfred's factory presets: starting points for typical film situations.
//
// A preset sets only the sound: the three faders, solo, mute, delta, the thresholds, Enhance, Mode and Preserve
// Transients. Everything a preset does not name goes back to its default. View, theme, the spectrum, the power
// button, and a learned noise print are never touched.
//
// The interface lists them in the preset menu, and the plug-in offers the same list to the host (programs).
// Plain C++ without JUCE, so the interface, the plug-in and the tests share it.

// Why (2026-12-10, 0.54): eight factory presets as starting points for typical film situations, the same list in the
// window and in the host's preset menu, plus "Custom", which never changes anything. The values are not yet tuned by
// Bernd by ear (open in the handoff).

#pragma once

#include "../common/AlfredParams.h"

#include <cmath>

namespace AlfredPresets
{
    // one parameter value (index as the host knows it, value in its own units)
    struct Value
    {
        int index;
        double value;
    };

    struct Preset
    {
        const char* name;
        const char* hint; // what the interface says about it
        Value values[6];  // up to six values that differ from the defaults; index 0 ends the list
    };

    // the parameters a preset sets
    inline constexpr int kSound[] = { pSignal,     pNoise,    pReverb,   pSolo,  pMuteSignal, pMuteNoise,
                                      pMuteReverb, pNoiseThr, pTonalThr, pBand1, pBand2,      pBand3,
                                      pBand4,      pBand5,    pEnhance,  pDelta, pMode,       pPreserve };

    // clang-format off
    // The list. The values are starting points, to be tuned by ear.
    inline constexpr Preset kList[] = {
        { "Default",
          "Default: every part as it is recorded.",
          { } },
        { "Dialog: Light Cleanup",
          "Light cleanup: takes the steady noise down a little.",
          { { pNoise, -10 } } },
        { "Dialog: Exterior / Traffic",
          "Exterior: takes traffic and wind noise down, keeps consonants and hits.",
          { { pNoise, -18 }, { pPreserve, 60 } } },
        { "Dialog: Hum / AC",
          "Hum and air conditioning: takes steady tones and hiss down.",
          { { pNoise, -20 }, { pTonalThr, 4 } } },
        { "Dialog: Dry the Room",
          "Dry the room: takes the reverb down, the noise a little.",
          { { pReverb, -12 }, { pNoise, -6 } } },
        { "Voice-Over / ADR Polish",
          "Voice-over and ADR: less noise and room, a closer studio voice.",
          { { pNoise, -15 }, { pReverb, -6 }, { pEnhance, 40 } } },
        { "SFX: Field Recording",
          "Field recording (SFX mode): any sound stays, the steady noise goes down.",
          { { pMode, 1 }, { pNoise, -12 }, { pPreserve, 80 } } },
        { "Room Tone Extract",
          "Room tone: only the steady noise remains, to fill gaps in the background.",
          { { pMuteSignal, 1 }, { pMuteReverb, 1 } } },
    };
    // clang-format on

    inline constexpr int kCount = (int)(sizeof(kList) / sizeof(kList[0]));

    // The value preset p gives parameter index (its default when the preset does not name it).
    inline double valueOf(int p, int index)
    {
        for (const Value& v : kList[p].values)
            if (v.index == index)
                return v.value;
        return AlfredParams::info(index).def;
    }

    // The preset whose sound the current values are, or -1 (the user changed something since).
    // param(index) gives the current value of a parameter.
    template <class Get>
    int current(const Get& param)
    {
        for (int p = 0; p < kCount; ++p)
        {
            bool same = true;
            for (int i : kSound)
                if (std::abs(param(i) - valueOf(p, i)) > 0.05)
                {
                    same = false;
                    break;
                }
            if (same)
                return p;
        }
        return -1;
    }
} // namespace AlfredPresets
