// Small things every part of the interface uses: rounding, formatted text, and the numbers of the fonts.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>

namespace alfred_ui
{
    constexpr double PI = 3.141592653589793;
    inline const double TINY = std::pow(10.0, -20.0); // keeps log10 away from zero

    // the fonts, set up at the start of every frame: Mulish for all text (semibold for headings), Red Hat Mono for
    // numbers
    enum Font
    {
        kFontName = 1,   // the name "Alfred"
        kFontText,       // labels and the hint line
        kFontNote,       // small notes
        kFontPart,       // the names of the three parts
        kFontPanelTitle, // the titles of the help and the error log
        kFontHeading,    // small headings
        kFontButton,     // button labels
        kFontHint,       // the smallest text
        kFontFooter,
        kFontValue,      // the parts' values
        kFontSmallNumber // small numbers
    };

    // rounds to the nearest whole number (halves go up)
    inline int iround(double v)
    {
        return (int)std::floor(v + 0.5);
    }

    // keeps v in 0..1
    inline double clamp01(double v)
    {
        return std::max(0.0, std::min(1.0, v));
    }

    // printf into a std::string (short texts only: up to 255 characters)
    inline std::string fmt(const char* f, ...)
    {
        char b[256];
        va_list ap;
        va_start(ap, f);
        std::vsnprintf(b, sizeof b, f, ap);
        va_end(ap);
        return b;
    }

    // Why 0.7 s (2026-11-28, 0.50, Bernd): the notes in the footer blink at the same pace in every dmajorsound tool.
    // whether a blinking dot is lit at a time (seconds)
    inline bool blinkOn(double now)
    {
        return ((long long)std::floor(now / 0.7) % 2) == 0;
    }
} // namespace alfred_ui
