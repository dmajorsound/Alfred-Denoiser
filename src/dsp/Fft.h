// The complex FFT of the sound engine: WDL's FFT (src/core), with its results put into natural order.
//
// One object per engine, prepared for one size. The data is interleaved (re, im).

// Why a class (2026-12-23, clean-up and performance): WDL returns its results in an order of its own. Until now each
// value looked up its place with a function call, and the scratch space belonged to the thread. Now the table is read
// directly, and the scratch space is allocated in prepare(), never while audio runs. The numbers are the same.

#pragma once

#include "../core/fft.h"

#include <algorithm>
#include <vector>

class Fft
{
public:
    // n: number of complex points, a power of two
    void prepare(int n)
    {
        static const bool tablesBuilt = (WDL_fft_init(), true); // WDL's tables, once for all instances
        (void)tablesBuilt;
        size = n;
        order = WDL_fft_permute_tab(n);
        scratch.resize(2 * (size_t)n);
    }

    void forward(double* d)
    {
        WDL_fft((WDL_FFT_COMPLEX*)d, size, 0);
        std::copy(d, d + 2 * size, scratch.begin());
        for (int k = 0; k < size; ++k)
        {
            const size_t from = 2 * (size_t)order[k];
            d[2 * k] = scratch[from];
            d[2 * k + 1] = scratch[from + 1];
        }
    }

    // And back again (unscaled: the result is n times the original).
    void inverse(double* d)
    {
        std::copy(d, d + 2 * size, scratch.begin());
        for (int k = 0; k < size; ++k)
        {
            const int to = 2 * order[k];
            d[to] = scratch[2 * (size_t)k];
            d[to + 1] = scratch[2 * (size_t)k + 1];
        }
        WDL_fft((WDL_FFT_COMPLEX*)d, size, 1);
    }

private:
    int size = 0;
    const int* order = nullptr; // where WDL puts each bin
    std::vector<double> scratch;
};
