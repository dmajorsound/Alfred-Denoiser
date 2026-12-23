// Small math helpers shared by the parts of the sound engine (AlfredDsp, RoomFilter, EnhanceCurve).
//
// They belong to the engine's fixed arithmetic: a change here changes every render (see AlfredDsp.cpp).

// Why its own file (2026-12-23, Bernd's request to clean up): the room filter and Enhance became classes of their own
// and need the same helpers. One copy for all, so the parts can never round differently.

#pragma once

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <vector>

namespace alfred_dsp
{
    // keeps divisions and logarithms away from zero
    inline const double TINY = std::pow(10.0, -20.0);

    // A stored value: (near-)denormals, infinities and NaN become 0.
    // Why written with two comparisons (2026-12-23, performance): it gives the same result for every value as the
    // earlier test on the exponent bits (0 below 2^-1021 and from infinity up), but the compiler can work on several
    // values at once. "&" instead of "&&" is on purpose: no branch.
    inline double flush(double a)
    {
        const double m = std::fabs(a);
        return ((m >= 2 * DBL_MIN) & (m <= DBL_MAX)) ? a : 0.0;
    }

    // Equal within 0.00001.
    inline bool same(double a, double b)
    {
        return std::fabs(a - b) < 0.00001;
    }

    // A value kept between 0 and 1.
    inline double clamp01(double v)
    {
        return std::max(0.0, std::min(1.0, v));
    }

    // A buffer of n zeros.
    inline void zero(std::vector<double>& v, size_t n)
    {
        v.assign(n, 0.0);
    }
} // namespace alfred_dsp
