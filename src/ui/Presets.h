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
        Value values[6]; // up to six values that differ from the defaults; index 0 ends the list
    };

    // the parameters a preset sets, with their defaults
    // clang-format off
    inline constexpr Value kSound[] = {
        { 1, 0 },  { 2, 0 },  { 3, 0 },                         // Signal, Noise, Reverb (dB)
        { 5, 0 },  { 6, 0 },  { 7, 0 },  { 8, 0 },              // solo; mute Signal, Noise, Reverb
        { 10, 0 }, { 11, 0 },                                   // noise and tonal threshold (dB)
        { 12, 0 }, { 13, 0 }, { 14, 0 }, { 15, 0 }, { 16, 0 }, // band thresholds (dB)
        { 17, 0 }, { 19, 0 }, { 20, 0 }, { 21, 50 },            // Enhance (%), delta, Mode (1 = SFX), Preserve (%)
    };

    // The list. The values are starting points, to be tuned by ear.
    inline constexpr Preset kList[] = {
        { "Default",                     { } },
        { "Dialog: Light Cleanup",       { { 2, -10 } } },
        { "Dialog: Exterior / Traffic",  { { 2, -18 }, { 21, 60 } } },
        { "Dialog: Hum / AC",            { { 2, -20 }, { 11, 4 } } },
        { "Dialog: Dry the Room",        { { 3, -12 }, { 2, -6 } } },
        { "Voice-Over / ADR Polish",     { { 2, -15 }, { 3, -6 }, { 17, 40 } } },
        { "SFX: Field Recording",        { { 20, 1 }, { 2, -12 }, { 21, 80 } } },
        { "Room Tone Extract",           { { 6, 1 }, { 8, 1 } } },
    };
    // clang-format on

    inline constexpr int kCount = (int)(sizeof(kList) / sizeof(kList[0]));
    inline constexpr int kSoundCount = (int)(sizeof(kSound) / sizeof(kSound[0]));

    // The value preset p gives parameter index (its default when the preset does not name it).
    inline double valueOf(int p, int index)
    {
        for (const Value& v : kList[p].values)
            if (v.index == index)
                return v.value;
        for (const Value& v : kSound)
            if (v.index == index)
                return v.value;
        return 0.0;
    }

    // The preset whose sound the current values are, or -1 (the user changed something since).
    // param(index) gives the current value of a parameter.
    template <class Get>
    int current(const Get& param)
    {
        for (int p = 0; p < kCount; ++p)
        {
            bool same = true;
            for (const Value& v : kSound)
                if (std::abs(param(v.index) - valueOf(p, v.index)) > 0.05)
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
