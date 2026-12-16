// Alfred's sound engine - see AlfredDsp.h for what it does and in which order.
//
// A note on the arithmetic: every step is written in a fixed order, so renders stay identical to the last bit from
// version to version (tests/dsp_regress.cpp checks this on every build). Where a line has brackets that look
// unneeded, such as a + (b - c) or a * (b / c), they keep that order and must stay. Two further habits are kept on
// purpose:
//  - values that are stored drop denormals and inf/NaN (see flush), so silence never slows the processor down and a
//    broken value cannot spread;
//  - "equal" compares with a tolerance of 0.00001.
// Why the fixed order (2026-11-23, 0.27 port; 2026-11-28, 0.51 rewrite): the engine began as a JSFX and was ported so
// that it renders bit-identical to it (0.51: 416 of 416 test renders, 44.1/48/96 kHz, block sizes 64-4096). Keeping
// that order is what lets CI prove that a code change did not change the sound (job "Sound engine unchanged"). An
// intended sound change regenerates tests/dsp_regress.txt in the same commit.
#include "AlfredDsp.h"
#include "../core/fft.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
    // ---------------------------------------------------------------------------------------------- general
    const double BIG = std::pow(10.0, 30.0);   // "no estimate yet"
    const double TINY = std::pow(10.0, -20.0); // keeps divisions and logarithms away from zero
    constexpr double PI = 3.141592653589793;
    constexpr double OSUB = AlfredDsp::OSUB;

    // ---------------------------------------------------------------------------------------------- noise estimate
    // Adaptive mode: a bin may stand this far above its neighborhood before it counts as a peak (a tone).
    constexpr double CAPM = 1.6;
    // The minimum tracker keeps the lowest level of SUBW sub-windows (together about two seconds).
    constexpr int SUBW = 8;
    // The tracked minimum lies below the mean of the noise; this factor (measured with white noise) brings it back.
    constexpr double BIAS = 2.89;
    // From the lower quartile of a neighborhood to the mean of the tracked minima.
    constexpr double PCTF = 1.19;
    // A learned noise print: the average that was measured, times this.
    constexpr double PBIAS = 1.5;

    // ---------------------------------------------------------------------------------------------- signal gain
    // Transient safety: it starts when a bin and its neighbors stand TSL0 times above the noise, and is complete at
    // TSL1 times.
    constexpr double TSL0 = 12;
    constexpr double TSL1 = 20;
    // The deepest cut of the noise part, as a logarithm of the gain (-40 dB).
    const double LOGGMIN = std::log(0.01);
    // Presence of signal: the ratio of the local to the wide average of the a-priori SNR, between ZMIN and ZMAX.
    constexpr double ZMIN = 0.1;
    constexpr double ZMAX = 0.316;
    // Seconds the gain takes to close again after a sound.
    constexpr double RELT = 0.02;
    // Seconds of memory in the signal-to-noise estimate (decision-directed).
    constexpr double DDT = 0.08;
    // 0.5 = log-spectral amplitude gain, 0 = Wiener gain.
    constexpr double LSAK = 0.5;
    // Weight of the quick view of the SNR against the slow, smoothed one.
    constexpr double ZFK = 2;
    // The most a bin may be judged "probably no signal".
    constexpr double QMAX = 0.95;

    // ---------------------------------------------------------------------------------------------- voice gate
    // Voice mode: seconds the gate looks ahead, holds after the last voice frame, and takes to close.
    constexpr double LOOKT = 0.064;
    constexpr double VHOLDT = 0.15;
    constexpr double VRELT = 0.25;
    // How clearly a pitch must show for a frame to count as voiced.
    constexpr double VTH = 0.33;
    // How far the 80 Hz - 3.5 kHz band must stand above the noise (power ratio) for a voiced frame (VSNR), and to
    // keep the gate open once a voice is there (VSNRH).
    constexpr double VSNR = 3;
    constexpr double VSNRH = 2.5;
    // Share of the steady-noise reduction that also works inside the voice: below 1 kHz (INDLO), above 3 kHz (INDHI).
    constexpr double INDLO = 0.7;
    constexpr double INDHI = 1.0;

    // ---------------------------------------------------------------------------------------------- room filter
    // Why 16 taps and an update every 4th frame (handoff, Dec 2026, reverb tests): updating every 2nd frame (WPS 2) or
    // 24 taps each gave only +0.05 dB on the test set at more CPU, so they were left out.
    // A linear predictor per bin (WPE) that takes out the late reverb it can predict from the past.
    constexpr int WPK = 16;        // frames of the past it listens to
    constexpr int WPD = 4;         // frames it stays away from the present (so it never touches the direct sound)
    constexpr double WPA = 0.9995; // its memory, per update
    constexpr double WPV = 0.6;    // smoothing of the level it weights its learning with
    constexpr double WPP = 0.1;    // how readily a fresh filter starts to act
    constexpr double WPG = 4;      // it only learns where the last frames stood this far above the noise (power)
    constexpr int WPS = 4;         // every bin is updated on every WPS-th frame (a power of two; spreads the cost)
    constexpr int WHN = 32;        // frames of spectrum history kept for it (a power of two, at least WPD + WPK)

    // ---------------------------------------------------------------------------------------------- reverb model
    // Why RVLEB (2026-11-30, 0.53 "better dereverb"): the late-reverb estimate from the decay learned per band. Test
    // set (3 synthetic rooms, T60 0.4-1.0 s, Reverb at -60 dB): reverb in pauses -1.6 -> -9.9 dB, SI-SDR +1.5 -> +3.0
    // dB.
    constexpr double RVMAX = 0.97; // the most of a bin the reverb part may claim
    constexpr double RVQ = 0.25;   // share of decaying frames in which its estimate may reach the sound itself
    constexpr double RVLR = 0.004; // how quickly it learns how strongly the room answers (per frame)
    constexpr double RVB0 = 0.02;  // the room answer it starts from
    constexpr double RVLEB = 0.5;  // the tail is at least this share of the sound 50 ms ago, faded by the band's decay

    // ---------------------------------------------------------------------------------------------- Enhance
    // Why ENHDRY (2026-11-30, 0.53 "closer Enhance"): Enhance should bring the voice closer, so at 100 % it also takes
    // the room down. Together with more body at 160 Hz and the low cut at 110 Hz, Bernd approved it by ear (A3 and film
    // dialog).
    constexpr int ENB = 23;       // third-octave bands from 80 Hz (Voice mode)
    constexpr double ENHMAX = 9;  // the most it moves a band at 100 % (dB)
    constexpr double ENLR = 0.5;  // share of a level difference between words it takes back
    constexpr double ENLMAX = 6;  // ... by at most this many dB up or down at 100 %
    constexpr double ENHDRY = 12; // at 100 % the Reverb part also comes down by this many dB (a closer voice)

    // ---------------------------------------------------------------------------------------------- helpers
    // A stored value: denormals, infinities and NaN become 0 (looks only at the exponent bits).
    inline double flush(double a)
    {
        uint64_t w;
        std::memcpy(&w, &a, 8);
        const uint32_t hw = (uint32_t)(w >> 32);
        return (((hw + 0x00100000u) & 0x7ff00000u) > 0x00200000u) ? a : 0.0;
    }

    // Equal within 0.00001.
    inline bool same(double a, double b)
    {
        return std::fabs(a - b) < 0.00001;
    }

    // Decibels to a linear gain; -60 dB and below is silence.
    double db2g(double d)
    {
        return d <= -59.95 ? 0 : std::exp(d * 0.11512925464970229);
    }

    // The exponential integral E1, used by the log-spectral amplitude gain (a series below 1, a rational
    // approximation above).
    double expint1(double v)
    {
        return v < 1 ? ((-std::log(v) - 0.5772156649) + (v - v * v * 0.25)) +
                           (v * v * v * 0.0555555556 - v * v * v * v * 0.0104166667)
                     : (std::exp(-v) / v) * ((v * v + 2.334733 * v + 0.250621) / (v * v + 3.330657 * v + 1.681534));
    }

    // A tone or noise? Noise jumps from frame to frame (its spread is about as large as its average), a hum holds its
    // level. m1, m2: average of the level and of its square. thr: spread / average below which it counts as a tone.
    // Returns 0 (noise) .. 1 (tone).
    double steadyWeight(double m1, double m2, double thr)
    {
        const double v = std::sqrt(std::max(0.0, m2 - m1 * m1)) / (m1 + TINY);
        return std::max(0.0, std::min(1.0, (thr - v) / 0.4));
    }

    // The fixed Enhance curve of SFX mode (dB at frequency f): a low cut below about 140 Hz and a little more body
    // around 200 Hz.
    double enhanceDbSfx(double f)
    {
        const double x = std::log(std::max(f, 10.0) / 210) * (1.442695 / 0.55);
        return (f < 100 ? -12 : f < 150 ? -12 * ((150 - f) / 50) : 0) + 3 * std::exp(-x * x);
    }

    // A soft step from 0 to 1 over a tenth of an octave around a band edge (lf and edge as log2 of the frequency).
    double bandStep(double lf, double edge)
    {
        return std::max(0.0, std::min(1.0, (lf - edge + 0.05) / 0.1));
    }

    // The complex FFT of n points on interleaved (re, im) data, results in natural order.
    void fftForward(double* d, int n, std::vector<double>& tmp)
    {
        WDL_fft((WDL_FFT_COMPLEX*)d, n, 0);
        tmp.assign(d, d + 2 * n);
        for (int x = 0; x < 2 * n; x += 2)
        {
            const int y = WDL_fft_permute(n, x / 2) * 2;
            d[x] = tmp[(size_t)y];
            d[x + 1] = tmp[(size_t)y + 1];
        }
    }

    // And back again (unscaled: the result is n times the original).
    void fftInverse(double* d, int n, std::vector<double>& tmp)
    {
        tmp.assign(d, d + 2 * n);
        for (int x = 0; x < 2 * n; x += 2)
        {
            const int y = WDL_fft_permute(n, x / 2) * 2;
            d[y] = tmp[(size_t)x];
            d[y + 1] = tmp[(size_t)x + 1];
        }
        WDL_fft((WDL_FFT_COMPLEX*)d, n, 1);
    }

    // The FFT tables are built once, when the plug-in is loaded.
    struct FftInit
    {
        FftInit() { WDL_fft_init(); }
    } fftInit;

    // Scratch space for the reordering after an FFT (one per thread, so instances never share it).
    thread_local std::vector<double> fftTmp;

    // A buffer of n zeros.
    void zero(std::vector<double>& v, size_t n)
    {
        v.assign(n, 0.0);
    }
} // namespace

// A new instance starts at 48 kHz with flat settings; prepare() sets the host's rate.
AlfredDsp::AlfredDsp()
{
    setup();
    updateParams(par);
}

// =====================================================================================================================
// Noise estimate helpers
// =====================================================================================================================

// How tonal is each bin of a noise estimate? Compares it with the lower quartile of its neighborhood (the smooth
// floor): 0 = part of the floor, 1 = a peak. Works on a slice of bins (k0, cnt), so the cost spreads over frames.
void AlfredDsp::tonalSlice(const double* src, double* dst, int k0, int cnt)
{
    int k = k0;
    for (int n = std::max(0, std::min(cnt, nb - k0)); n > 0; --n)
    {
        const int w = std::min(nbw, std::max(2, (int)std::floor(k * 0.5)));
        const int lo = std::max(0, k - w), cw = std::min(nb - 1, k + w) - lo + 1;

        // sort the neighborhood (insertion sort: it is short) to find its lower quartile
        for (int i = 0; i < cw; ++i)
        {
            const double t = src[lo + i];
            int j = i;
            while (j > 0 && qtmp[(size_t)j - 1] > t)
            {
                qtmp[(size_t)j] = qtmp[(size_t)j - 1];
                j -= 1;
            }
            qtmp[(size_t)j] = t;
        }

        // above 1.5 times the floor a bin starts to count as tonal, at 3 times it is fully tonal
        const double base = std::min(src[k], qtmp[(size_t)std::floor(cw * 0.25)] * PCTF * CAPM) + TINY;
        dst[k] = flush(src[k] > 0.5 * BIG ? 0 : std::max(0.0, std::min(1.0, (src[k] / base - 1.5) / 1.5)));
        k += 1;
    }
}

// The five band thresholds work on fixed ranges: 20-120 Hz, 120-500 Hz, 500 Hz-2 kHz, 2-6 kHz, 6-20 kHz. Each shifts
// the noise estimate in its range (dB); at the edges they cross over within a tenth of an octave.
double AlfredDsp::bandDb(double f) const
{
    const double lf = std::log(std::max(f, 1.0)) * 1.442695;
    const double* b = par.bandThrDb;
    return b[0] + (b[1] - b[0]) * bandStep(lf, 6.907) + (b[2] - b[1]) * bandStep(lf, 8.966) +
           (b[3] - b[2]) * bandStep(lf, 10.966) + (b[4] - b[3]) * bandStep(lf, 12.551);
}

// Learned print: the steadiness test joins the neighbor test (tonalSlice). A bin counts as a tone if either says so.
void AlfredDsp::steadyPrint(int k0, int cnt)
{
    int k = k0;
    for (int n = std::max(0, std::min(cnt, nb - k0)); n > 0; --n)
    {
        ptw[(size_t)k] = flush(std::max(ptw[(size_t)k], pst[(size_t)k]));
        k += 1;
    }
}

// Adaptive mode: the same, once a bin has been seen at its noise floor often enough (80 frames) to judge it.
void AlfredDsp::steadyAdapt(int k0, int cnt)
{
    int k = k0;
    for (int n = std::max(0, std::min(cnt, nb - k0)); n > 0; --n)
    {
        if (acn[(size_t)k] >= 80)
            atw[(size_t)k] = flush(std::max(atw[(size_t)k], steadyWeight(am1[(size_t)k], am2[(size_t)k], 0.7)));
        k += 1;
    }
}

// The noise estimates with the thresholds applied: the smooth floor times the noise threshold, the peaks (tones) times
// the tonal threshold, both times the band threshold.

// ... for the learned print
void AlfredDsp::effRange(int k0, int cnt)
{
    int k = k0;
    for (int n = std::max(0, std::min(cnt, nb - k0)); n > 0; --n)
    {
        const double t = ptw[(size_t)k];
        eff[(size_t)k] = flush(prof[(size_t)k] * PBIAS * (thn * (1 - t) + tht * t) * bwt[(size_t)k]);
        k += 1;
    }
}

// ... and for the adaptive estimate
void AlfredDsp::anzRange(int k0, int cnt)
{
    int k = k0;
    for (int n = std::max(0, std::min(cnt, nb - k0)); n > 0; --n)
    {
        const double t = atw[(size_t)k];
        anz[(size_t)k] = flush(std::min(BIG, BIAS * amin[(size_t)k] * (thn * (1 - t) + tht * t) * bwt[(size_t)k]));
        k += 1;
    }
}

// The thresholds have changed: the band weights and both estimates are worked out again for every bin.
void AlfredDsp::buildProfile()
{
    const double hz = srate / NL;
    for (int k = 0; k < nb; ++k)
        bwt[(size_t)k] = flush(std::exp(bandDb(k * hz) * 0.2302585093));
    effRange(0, nb);
    if (wclosed)
        anzRange(0, nb);
}

// =====================================================================================================================
// Enhance
// =====================================================================================================================

// Builds the Enhance curve (dB per bin, enhc), which the synthesis scales with the Enhance fader.
//  SFX mode:   a fixed curve - a low cut below about 140 Hz and a little more body around 200 Hz.
//  Voice mode: the long-term tone of the Signal part while a voice sounds (23 third-octave bands, 80 Hz to 13 kHz)
//              is compared with the average tone of clean, closely miked studio speech (ENT). At 100 % the voice
//              moves onto that tone, by at most ENHMAX dB per band, with a low cut below 110 Hz.
void AlfredDsp::enhRebuild()
{
    if (mode_fx)
    {
        for (int k = 0; k < nb; ++k)
            enhc[(size_t)k] = flush(enhanceDbSfx(k * enhz));
    }
    else
    {
        // the voice's own level between 200 Hz and 4 kHz is the reference the target tone is placed on
        double ref = 0, n = 0;
        for (int b = 0; b < ENB; ++b)
            if (b >= 4 && b <= 17)
            {
                ref += 10 * std::log10(elt[(size_t)b] + TINY);
                n += 1;
            }
        ref /= n;

        // the correction per band; it fades in over the first 100 voiced frames, while the tone is still uncertain
        const double cf = std::min(1.0, ecount / 100.0);
        for (int b = 0; b < ENB; ++b)
        {
            // above 4 kHz it only ever adds (it must not make a voice duller)
            const double c =
                (b >= 3 && ecount >= 20)
                    ? std::max(b >= 17 ? -1.5 : -ENHMAX,
                               std::min(ENHMAX, ENT[(size_t)b] - (10 * std::log10(elt[(size_t)b] + TINY) - ref))) *
                          cf
                    : 0;
            ecr[(size_t)b] = flush(c);
        }

        // smooth across neighboring bands, so the curve has no sharp steps
        for (int b = 0; b < ENB; ++b)
            ecs[(size_t)b] = flush(0.25 * ecr[(size_t)std::max(0, b - 1)] + 0.5 * ecr[(size_t)b] +
                                   0.25 * ecr[(size_t)std::min(ENB - 1, b + 1)]);

        // keep the loudness: what the curve takes from or adds to the voice as a whole is given back (at most 4 dB)
        double c = 0;
        n = 0;
        for (int b = 3; b < ENB; ++b)
        {
            const double x = elt[(size_t)b] * ewid[(size_t)b];
            c += x * std::exp(ecs[(size_t)b] * 0.2302585093);
            n += x;
        }
        c = n > 0 ? std::max(-4.0, std::min(4.0, -10 * std::log10(std::max(c / n, 0.01)))) : 0;
        for (int b = 3; b < ENB; ++b)
            ecs[(size_t)b] = flush(std::min(ENHMAX, ecs[(size_t)b] + c));

        // from bands to bins: straight lines between the band centers
        for (int k = 0; k < nb; ++k)
        {
            const double efq = k * enhz;
            const double bp_ = 3 * std::log(std::max(efq, 1.0) / 80) * 1.442695041; // position in third-octave bands
            double x;
            if (bp_ <= 2)
                x = 0;
            else if (bp_ < 3)
                x = ecs[3] * (bp_ - 2);
            else if (bp_ >= ENB - 1)
                x = ecs[ENB - 1];
            else
            {
                const int i = (int)std::floor(bp_);
                x = ecs[(size_t)i] + (ecs[(size_t)i + 1] - ecs[(size_t)i]) * (bp_ - i);
            }
            // the low cut sits lower than in SFX mode: a close voice keeps its body (proximity) down to about 110 Hz
            enhc[(size_t)k] = flush((efq < 70 ? -12 : efq < 110 ? -12 * ((110 - efq) / 40) : 0) + x);
        }
    }
    emode = mode_fx ? 1 : 0;
}

// =====================================================================================================================
// Smoothing and the room filter
// =====================================================================================================================

// Average over a neighborhood that grows with frequency (rel: its half width as a share of the bin number, wmin: the
// smallest half width). A running sum makes it cost the same for any width.
void AlfredDsp::propSmooth(const double* src, double* dst, double rel, int wmin)
{
    double acc = 0;
    for (int k = 0; k < nb; ++k)
    {
        csum[(size_t)k] = acc;
        acc += src[k];
    }
    csum[(size_t)nb] = acc;
    for (int k = 0; k < nb; ++k)
    {
        const int w = std::max(wmin, (int)std::floor(k * rel)), lo = std::max(0, k - w), hi = std::min(nb - 1, k + w);
        dst[k] = flush((csum[(size_t)hi + 1] - csum[(size_t)lo]) / (hi - lo + 1));
    }
}

// The room filter (Voice mode). For every bin between 80 Hz and 10 kHz a short filter learns to predict the present
// spectrum from spectra 43 ms and more in the past. What it can predict is the room answering to sound that has
// already happened: late reverb. That prediction is taken out of the spectrum and handed to the Reverb part as it is,
// so Signal + Noise + Reverb still add up to the input exactly. It is a plain linear filter per bin (recursive least
// squares, weighted by the level of the dry sound): no gating, so no musical-noise artifacts.

// All filters back to nothing; their matrices start as a small diagonal (WPP).
void AlfredDsp::wpeReset()
{
    std::fill(wgl.begin(), wgl.end(), 0.0);
    std::fill(wgr.begin(), wgr.end(), 0.0);
    std::fill(wpl.begin(), wpl.end(), 0.0);
    std::fill(wpr.begin(), wpr.end(), 0.0);
    std::fill(wvl.begin(), wvl.end(), 0.0);
    std::fill(wvr.begin(), wvr.end(), 0.0);
    std::fill(wtl.begin(), wtl.end(), 0.0);
    std::fill(wtr.begin(), wtr.end(), 0.0);
    for (int b = 0; b < wn; ++b)
        for (int i = 0; i < WPK; ++i)
        {
            wpl[(size_t)((b * WPK + i) * 2 * WPK + i + i)] = WPP;
            wpr[(size_t)((b * WPK + i) * 2 * WPK + i + i)] = WPP;
        }
}

// One channel of one frame.
//  f   spectrum of this frame (the prediction is taken out in place)
//  h   spectrum history of this channel        g   the filters (WPK complex taps per bin)
//  pm  their inverse correlation matrices      lv  smoothed level of the dry sound per bin
//  lt  long-term level per bin                 q   receives the prediction (the late reverb)
//  on  the filter acts (Voice mode)            upd the filters may learn in this frame
void AlfredDsp::wpeChan(double* f, double* h, double* g, double* pm, double* lv, double* lt, double* q, bool on,
                        bool upd)
{
    // the past frames the filter listens to: WPD to WPD + WPK - 1 frames ago
    for (int j = 0; j < WPK; ++j)
        wtp[(size_t)j] = h + ((whp - WPD - j) & (WHN - 1)) * 2 * nb;
    double* hw = h + whp * 2 * nb;
    const double ia = 1 / WPA;
    const int st = WPS - 1;
    int k = wk0;
    for (int b = 0; b < wn; ++b, ++k)
    {
        const int jj = k + k;
        // this frame goes into the history
        const double xr = f[jj], xi = f[jj + 1];
        hw[jj] = xr;
        hw[jj + 1] = xi;
        if (!on)
        {
            q[jj] = 0;
            q[jj + 1] = 0;
            continue;
        }

        // the prediction: the filter applied to the past frames (complex, conjugate taps)
        double* gp = g + b * 2 * WPK;
        double pr = 0, pim = 0, te = 0;
        for (int j = 0; j < WPK; ++j)
        {
            const double* hi = wtp[(size_t)j];
            const double acr = hi[jj], aci = hi[jj + 1];
            wbr[(size_t)j] = acr;
            wbi[(size_t)j] = aci;
            te += acr * acr + aci * aci;
            const double cfr = gp[j + j], cfi = gp[j + j + 1];
            pr += cfr * acr + cfi * aci;
            pim += cfr * aci - cfi * acr;
        }

        // the room cannot answer louder than the sound is: a prediction above the present level is scaled back to it
        double e0 = xr * xr + xi * xi, e1 = pr * pr + pim * pim;
        if (e1 > e0)
        {
            const double a = std::sqrt(e0 / e1);
            pr *= a;
            pim *= a;
        }

        // what remains (the dry sound) stays in the spectrum, the prediction goes to the Reverb part
        const double erx = flush(xr - pr), eix = flush(xi - pim);
        q[jj] = flush(pr);
        q[jj + 1] = flush(pim);
        f[jj] = erx;
        f[jj + 1] = eix;

        // the weight of this frame in the learning: the smoothed level of the dry sound (never far below the long-term
        // level, so a quiet moment cannot make the filter jump)
        lt[b] = flush(lt[b] + (e0 - lt[b]) * 0.002);
        e1 = erx * erx + eix * eix;
        double lam = std::max(e1, WPV * lv[b] + (1 - WPV) * e1);
        lv[b] = flush(lam);
        lam = std::max(lam, 0.0001 * lt[b]);

        // learn only every WPS-th frame per bin, and only where there is sound well above the noise
        if (!(upd && ((b + wph) & st) == 0 && lam > 0 && te > WPK * WPG * 0.5 * wna[(size_t)k]))
            continue;

        // recursive least squares: gain vector k = P x / (lambda + x' P x)
        double den = 0;
        for (int i = 0; i < WPK; ++i)
        {
            const double* row = pm + (b * WPK + i) * 2 * WPK;
            double acr = 0, aci = 0;
            for (int j = 0; j < WPK; ++j)
            {
                const double a = row[j + j], e = row[j + j + 1], cfr = wbr[(size_t)j], cfi = wbi[(size_t)j];
                acr += a * cfr - e * cfi;
                aci += a * cfi + e * cfr;
            }
            wqr[(size_t)i] = flush(acr);
            wqi[(size_t)i] = flush(aci);
            den += wbr[(size_t)i] * acr + wbi[(size_t)i] * aci;
        }
        den = WPA * lam + den;
        if (!(den > 0))
            continue;

        // update the taps with the error and the matrix with the gain
        const double a = 1 / den;
        double gsum = 0;
        for (int i = 0; i < WPK; ++i)
        {
            const double kr = wqr[(size_t)i] * a, ki = wqi[(size_t)i] * a;
            const double cfr = flush(gp[i + i] + kr * erx + ki * eix),
                         cfi = flush(gp[i + i + 1] + (ki * erx - kr * eix));
            gp[i + i] = cfr;
            gp[i + i + 1] = cfi;
            gsum = flush(gsum + (cfr * cfr + cfi * cfi));
            double* row = pm + (b * WPK + i) * 2 * WPK;
            for (int j = 0; j < WPK; ++j)
            {
                const double acr = wqr[(size_t)j], aci = wqi[(size_t)j];
                row[j + j] = flush((row[j + j] - (kr * acr + ki * aci)) * ia);
                row[j + j + 1] = flush((row[j + j + 1] - (ki * acr - kr * aci)) * ia);
            }
        }

        // a filter that has run away (or was fed something broken) starts again from nothing
        if (!(gsum < 4))
        {
            std::fill(gp, gp + 2 * WPK, 0.0);
            std::fill(pm + b * WPK * 2 * WPK, pm + b * WPK * 2 * WPK + 2 * WPK * WPK, 0.0);
            for (int i = 0; i < WPK; ++i)
                pm[(b * WPK + i) * 2 * WPK + i + i] = WPP;
        }
    }
}

// =====================================================================================================================
// One frame
// =====================================================================================================================

// Runs every hop (a quarter of the FFT size). The steps:
//   1. window and FFT both channels
//   2. room filter: take out the late reverb it can predict (Voice mode)
//   3. noise estimate (adaptive tracker or learned print), learning a print while the ear listens
//   4. pass 1: a-priori SNR and the gain under "signal present"
//   5. pass 2: is there signal at all? (smoothed in the cepstrum)
//   6. pass 3: the reverb model follows the room tail
//   7. voice detection, and the frame goes into the look-ahead line
//   8. synthesis of the oldest frame in the line: the three parts at their fader levels, Enhance, meters
//   9. inverse FFT and overlap-add into the output buffer
void AlfredDsp::frame()
{
    // ---- 1. window the last NL input samples of both channels and take their spectra
    const int p = pos, m = NL - 1;
    for (int i = 0; i < NL; ++i)
    {
        const int j = i + i, k = (p + i) & m;
        const double w = win[(size_t)i];
        fL[(size_t)j] = flush(inL[(size_t)k] * w);
        fL[(size_t)j + 1] = 0;
        fR[(size_t)j] = flush(inR[(size_t)k] * w);
        fR[(size_t)j + 1] = 0;
    }
    fftForward(fL.data(), NL, fftTmp);
    fftForward(fR.data(), NL, fftTmp);
    double* L = fL.data();
    double* R = fR.data();

    // ---- 2. room filter, per channel. Two identical channels (mono on a stereo track) are only worked out once.
    double sm = 0, tot = 0;
    for (int k = wk0, n = 0; n < wn; ++n, ++k)
    {
        const int j = k + k;
        const double re = L[j] - R[j], im = L[j + 1] - R[j + 1];
        sm += re * re + im * im;
        tot += L[j] * L[j] + L[j + 1] * L[j + 1];
    }
    wmono = sm <= tot * 0.000000000001;
    const bool learnRoom = fsil > 4 && fcount * conf_inc >= 1;
    wpeChan(L, whl.data(), wgl.data(), wpl.data(), wvl.data(), wtl.data(), wql.data(), !mode_fx, learnRoom);
    if (wmono)
    {
        std::memmove(whr.data() + whp * 2 * nb + 2 * wk0, whl.data() + whp * 2 * nb + 2 * wk0,
                     sizeof(double) * (size_t)(2 * wn));
        std::memmove(R + 2 * wk0, L + 2 * wk0, sizeof(double) * (size_t)(2 * wn));
        std::memmove(wqr2.data() + 2 * wk0, wql.data() + 2 * wk0, sizeof(double) * (size_t)(2 * wn));
    }
    else
        wpeChan(R, whr.data(), wgr.data(), wpr.data(), wvr.data(), wtr.data(), wqr2.data(), !mode_fx, learnRoom);
    whp = (whp + 1) & (WHN - 1);
    wph += 1;

    // ---- 3. noise estimate
    // One mask for both channels: it is built from the summed power, so the stereo image cannot wander.
    // apw has a guard bin on each side (mirrored), so neighbors can be read at the edges.
    tot = 0;
    for (int k = 0; k < nb; ++k)
    {
        const int j = k + k;
        const double pw = L[j] * L[j] + L[j + 1] * L[j + 1] + R[j] * R[j] + R[j + 1] * R[j + 1] + TINY;
        apw[k] = flush(pw);
        tot += pw;
    }
    apw[-1] = apw[1];
    apw[nb] = apw[nb - 2];

    // while the ear listens (pmode 1), the power of every bin is summed up for the noise print
    const bool lrn = pmode == 1, frz = pmode == 2;
    if (lrn)
    {
        for (int k = 0; k < nb; ++k)
        {
            const int j = k + k;
            const double pw = L[j] * L[j] + L[j + 1] * L[j + 1];
            lacc[(size_t)k] = flush(lacc[(size_t)k] + apw[k]);
            lac1[(size_t)k] = flush(lac1[(size_t)k] + pw);
            lac2[(size_t)k] = flush(lac2[(size_t)k] + pw * pw);
        }
        lcount += 1;
    }

    // steadiness of every bin while it sits at its noise floor (see steadyWeight)
    if (wclosed && fsil > 8)
    {
        for (int k = 0; k < nb; ++k)
        {
            const int j = k + k;
            const double pw = L[j] * L[j] + L[j + 1] * L[j + 1];
            if (pw < 2 * BIAS * amin[(size_t)k])
            {
                am1[(size_t)k] = flush(am1[(size_t)k] + (pw - am1[(size_t)k]) * 0.0067);
                am2[(size_t)k] = flush(am2[(size_t)k] + (pw * pw - am2[(size_t)k]) * 0.0067);
                acn[(size_t)k] += 1;
            }
        }
    }

    // the tracker only looks at full frames of real signal: digital silence and the frames right after it
    // (or after a transport start) are left out
    if (tot < (double)NL * NL * 0.0000000000004)
        fsil = 0;
    else
        fsil += 1;
    const bool trk = fsil > 4;
    if (trk)
    {
        if (fcount == 0)
        {
            for (int k = 0; k < nb; ++k)
            {
                const int lo = std::max(0, k - 8), hi = std::min(nb - 1, k + 8);
                double s = 0;
                for (int i = lo; i <= hi; ++i)
                    s += apw[i];
                ars[(size_t)k] = flush(s / (hi - lo + 1));
            }
        }
        for (int k = 0; k < nb; ++k)
        {
            const double s = a_trk * ars[(size_t)k] + (1 - a_trk) * apw[k];
            ars[(size_t)k] = flush(s);
            cur[(size_t)k] = flush(std::min(cur[(size_t)k], s));
        }
    }

    // a hit: the level jumps across most of the spectrum at once (every bin is compared, in a band around it, with
    // its own last 60 ms). A voice starting to speak only jumps in part of the spectrum and does not count.
    propSmooth(apw, tmpb.data(), 0.12, 8);
    if (fsil <= 8)
    {
        for (int k = 0; k < nb; ++k)
        {
            bav[(size_t)k] = tmpb[(size_t)k];
            onk[(size_t)k] = 0;
        }
        ons = 0;
    }
    else
    {
        double ehf = 0;
        for (int k = 0; k < nb; ++k)
        {
            const double x = tmpb[(size_t)k] / (bav[(size_t)k] + TINY);
            if (x > 1.6)
                ehf += 1;
            // per band: a clear jump of this band alone (a kick, a hi-hat) also counts, with Preserve Transients above
            // 50 %
            onk[(size_t)k] =
                flush(std::max(onk[(size_t)k] * 0.6, std::max(0.0, std::min(1.0, (x - 2.5) / 1.5)) * tr_loc));
            bav[(size_t)k] = flush(bav[(size_t)k] + (tmpb[(size_t)k] - bav[(size_t)k]) * c_eavg);
        }
        ons = flush(std::max(ons * 0.6, std::max(0.0, std::min(1.0, (ehf / nb - tr_frac) / 0.3)) * tr_glob));
    }

    // until the tracker has closed its first window, its minimum has no bias to correct, and its estimate fades in
    // over the first 0.35 s
    const double bmc = wclosed ? BIAS : 1;
    const double conf = std::min(1.0, fcount * conf_inc);

    // ---- 4. pass 1: noise estimate per bin, a-priori SNR (decision-directed), gain under "signal present"
    double vsx = 0, vsa = 0, vsp = 0, vsn = 0;
    for (int k = 0; k < nb; ++k)
    {
        const double pw = apw[k];
        // the adaptive estimate glides to its new value instead of stepping (the running minimum takes the same
        // thresholds as the estimate: noise threshold on the floor, tonal on the tones)
        double x = atw[(size_t)k];
        const double c =
            std::min(anz[(size_t)k], bmc * cur[(size_t)k] * (thn * (1 - x) + tht * x) * bwt[(size_t)k]) * conf;
        anzs[(size_t)k] = flush(anzs[(size_t)k] + (c - anzs[(size_t)k]) * c_slew);
        const double na = (frz ? eff[(size_t)k] : anzs[(size_t)k]) * OSUB + TINY;
        wna[(size_t)k] = flush(na);
        const double q = pw / na;
        double xi = a_dd * ghp[(size_t)k] * ghp[(size_t)k] * gmp[(size_t)k] + (1 - a_dd) * std::max(q - 1, 0.0);
        // transient safety: a bin that jumps far above the noise estimate, together with its neighbors, is let
        // through at once instead of waiting for the smoothed estimate
        x = (0.25 * apw[k - 1] + 0.5 * pw + 0.25 * apw[k + 1]) / na;
        if (x > TSL0)
            xi = std::max(xi, std::min(1.0, (x - TSL0) * tsr) * (q - 1));
        xi = std::max(xi, std::max(ons, onk[(size_t)k]) * (q - 1));
        xi = std::max(xi, 0.001);
        const double v = q * (xi / (1 + xi));
        const double gh = std::min(1.0, xi / (1 + xi) * std::exp(LSAK * expint1(std::max(v, 0.00000001))));
        ghp[(size_t)k] = flush(gh);
        gmp[(size_t)k] = flush(std::min(q, 1000.0));
        if (k >= kv0 && k <= kv1)
        {
            const double a = flush(std::sqrt(std::max(pw - na, 0.0)));
            tvx[(size_t)k] = a;
            vsx += a;
            vsa += std::fabs(a);
            vsp += pw;
            vsn += na;
        }
        zfa[(size_t)k] = flush(a_z * zfa[(size_t)k] + (1 - a_z) * xi);
        cb[(size_t)(k + k)] = flush(std::log(std::max(q - 1, 0.00316)));
        cb[(size_t)(k + k + 1)] = 0;
    }

    // ---- 5. pass 2: is there signal here at all? The instantaneous SNR is smoothed in the cepstrum: its coarse shape
    // and a pitch that is present follow quickly, everything else is averaged over about 200 ms. Stray bins of noise
    // disappear in that average, so they are not taken for signal (that is what would chirp).
    double* C = cb.data();
    for (int k = 1; k <= nb - 2; ++k)
    {
        const int j = (NL - k) * 2;
        C[j] = C[k + k];
        C[j + 1] = 0;
    }
    fftForward(C, NL, fftTmp);
    int pk = cq0;
    double x = C[cq0 + cq0];
    for (int k = cq0; k < cq1; ++k)
        if (C[k + k] > x)
        {
            x = C[k + k];
            pk = k;
        }
    const bool clearPitch = x * cnorm > 0.15;
    for (int k = 0; k < nb; ++k)
    {
        const double c = C[k + k] * cnorm;
        const double v = (clearPitch && std::abs(k - pk) <= cpw) ? ca_fast : cac[(size_t)k];
        cal[(size_t)k] = flush(0.96 * cal[(size_t)k] + 0.04 * v);
        cbar[(size_t)k] = flush(cepi ? cbar[(size_t)k] + (1 - cal[(size_t)k]) * (c - cbar[(size_t)k]) : c);
        C[k + k] = cbar[(size_t)k];
        C[k + k + 1] = 0;
    }
    cepi = true;
    for (int k = 1; k <= nb - 2; ++k)
    {
        const int j = (NL - k) * 2;
        C[j] = C[k + k];
        C[j + 1] = 0;
    }
    fftForward(C, NL, fftTmp);

    // signal is only taken as present where the slow, smoothed view and a quick view (30 ms) agree: the slow one
    // keeps stray noise bins out, the quick one closes again right after the sound ends
    double acc = 0;
    for (int k = 0; k < nb; ++k)
    {
        const double v = flush(std::min(std::exp(std::min(30.0, C[k + k])) * 3, zfa[(size_t)k] * ZFK));
        zet[(size_t)k] = v;
        csum[(size_t)k] = flush(acc);
        acc += v;
    }
    csum[(size_t)nb] = flush(acc);
    double ssum = 0;
    for (int k = 0; k < nb; ++k)
    {
        int lo = std::max(0, k - 2), hi = std::min(nb - 1, k + 2);
        const double zl = (csum[(size_t)hi + 1] - csum[(size_t)lo]) / (hi - lo + 1);
        const int w = std::max(8, (int)std::floor(k * 0.12));
        lo = std::max(0, k - w);
        hi = std::min(nb - 1, k + w);
        const double zg = (csum[(size_t)hi + 1] - csum[(size_t)lo]) / (hi - lo + 1);
        const double pl = std::max(0.0, std::min(1.0, std::log(zl / ZMIN + TINY) * zscale));
        const double pg = std::max(0.0, std::min(1.0, std::log(zg / ZMIN + TINY) * zscale));
        const double q = std::min(QMAX, 1 - pl * pg);
        const double xz = zet[(size_t)k], v = gmp[(size_t)k] * (xz / (1 + xz));
        const double pp =
            std::max(std::max(ons, onk[(size_t)k]), 1 / (1 + q / (1 - q) * (1 + xz) * std::exp(-std::min(v, 50.0))));
        const double g = std::exp(pp * std::log(ghp[(size_t)k] + TINY) + (1 - pp) * LOGGMIN);
        // the gain may open at once and closes over about 60 ms
        const double gsv = std::max(g, a_rel * gsm[(size_t)k] + (1 - a_rel) * g);
        gsm[(size_t)k] = flush(gsv);
        const double pw = gsv * gsv * apw[k];
        tmpa[(size_t)k] = flush(pw);
        ssum += pw;
    }

    // Why a model of the tail (2026-11-23, 0.29): it replaced the earlier decay mask with its voiced/after-voice
    // switch. Same reverb reduction in the bench, fewer artifacts and less damage to dry voices.
    // ---- 6. pass 3: reverb. Looks at the smoothed spectrum of what is not noise, learns how slowly the room lets
    // sound die away (per frequency) and how strongly it answers, and from that follows the tail under the sound.
    propSmooth(tmpa.data(), tmpb.data(), 0.08, 2);
    {
        double* hb = hist.data() + hwr * nb;
        double* t = rdh.data() + rdi * nb;
        for (int k = 0; k < nb; ++k)
        {
            const double px = tmpb[(size_t)k];
            const double pp = psr[(size_t)k];
            const double ps = flush(px > pp ? px : a_rv * pp + (1 - a_rv) * px);
            psr[(size_t)k] = ps;
            const double pd = hb[k];
            hb[k] = ps;
            pkr[(size_t)k] = flush(std::max(ps, a_pk * pkr[(size_t)k]));
            const double q = ps / (pd + TINY);
            if (q < 0.95 && q > 0.03 && pd > 0.001 * pkr[(size_t)k])
            {
                kap[(size_t)k] =
                    flush(std::max(kapmin, std::min(kapmax, kap[(size_t)k] + (q > kap[(size_t)k] ? 0.0034 : -0.0006))));
                kph[(size_t)k] = flush(std::exp(std::log(kap[(size_t)k]) * rvdi));
            }
            // the tail in this band is what is left of the tail one frame ago, plus the room's answer to the dry sound
            // of one window ago. It can never be more than the sound that is there.
            double xr = kph[(size_t)k] * rvr[(size_t)k] + rvb[(size_t)k] * t[k];
            // how strongly the room answers is learned while the sound dies away: the estimate may reach the sound
            // itself in only a share of those frames, so sound that ends drier than the room is left alone
            if (ps < pp && ps > 0.001 * pkr[(size_t)k])
                rvb[(size_t)k] = flush(std::max(0.0001, std::min(1.0, rvb[(size_t)k] * (xr > ps ? rvdn : rvup))));
            // and at least what the room's decay leaves of the sound 50 ms ago (a late-reverb estimate of its own: it
            // catches the tail right after a word, before the model above has learned how strongly the room answers)
            xr = std::max(xr, RVLEB * kap[(size_t)k] * pd);
            const double r = flush(std::min(xr, ps));
            rvr[(size_t)k] = r;
            t[k] = flush(ps - r);
            rho[(size_t)k] = flush(std::min(RVMAX, r / (ps + TINY)));
        }
    }
    hwr += 1;
    if (hwr >= rvd)
        hwr = 0;
    rdi += 1;
    if (rdi >= 4)
        rdi = 0;

    // ---- 7. is this frame voiced? The noise-reduced spectrum between 80 Hz and 3.5 kHz is searched for the regular
    // ripple of a pitch (75 - 350 Hz). It counts when the ripple is clear, the band stands above the noise, and the
    // pitch stays put over three frames. Steps, rustle, clicks and hum do not pass.
    x = vsx / std::max(1, kv1 - kv0 + 1);
    for (int k = 0; k < nb; ++k)
    {
        C[k + k] = flush((k >= kv0 && k <= kv1) ? tvx[(size_t)k] - x : 0);
        C[k + k + 1] = 0;
    }
    for (int k = 1; k <= nb - 2; ++k)
    {
        const int j = (NL - k) * 2;
        C[j] = C[k + k];
        C[j + 1] = 0;
    }
    fftForward(C, NL, fftTmp);
    pk = vq0;
    x = C[vq0 + vq0];
    for (int k = vq0; k < vq1; ++k)
        if (C[k + k] > x)
        {
            x = C[k + k];
            pk = k;
        }
    const double voiced = (x / (2 * vsa + TINY) > VTH && vsp > VSNR * vsn) ? 1 : 0;
    vrun = (voiced > 0 && vprev > 0 && std::fabs(pk - vlag) <= 0.08 * pk) ? vrun + 1 : 0;
    vprev = voiced;
    vlag = pk;

    // hand the frame to the look-ahead line: spectra, the two masks and the voiced flag
    {
        double* hb = rgs.data() + rw * nb;
        double* t = rrh.data() + rw * nb;
        double* q = rpw.data() + rw * nb;
        double* c = rgl.data() + rw * 2 * nb;
        double* w = rgr.data() + rw * 2 * nb;
        std::memcpy(rql.data() + rw * 2 * nb, wql.data(), sizeof(double) * (size_t)(2 * nb));
        std::memcpy(rqr.data() + rw * 2 * nb, wqr2.data(), sizeof(double) * (size_t)(2 * nb));
        for (int k = 0; k < nb; ++k)
        {
            const int j = k + k;
            hb[k] = gsm[(size_t)k];
            t[k] = rho[(size_t)k];
            q[k] = apw[k];
            c[j] = L[j];
            c[j + 1] = L[j + 1];
            w[j] = R[j];
            w[j + 1] = R[j + 1];
        }
    }

    // once a voice is there, the gate also stays open through its unvoiced and weaker stretches, as long as the band
    // keeps standing above the noise (for at most 0.6 s without a clear pitch)
    if (vrun >= 2)
        vsince = 0;
    else
        vsince += 1;
    vact = (vrun >= 2 || (vact > 0 && vsince < vsust * rvt && vsp > VSNRH * vsn)) ? 1 : 0;
    rvk[(size_t)rw] = vact;
    rto[(size_t)rw] = ons;
    rw += 1;
    if (rw > lk)
        rw = 0;

    // minimum tracker: close a sub-window
    if (trk)
    {
        fcount += 1;
        subc += 1;
    }
    if (subc >= subv)
    {
        subc = 0;
        double* hb = sub.data() + subi * nb;
        for (int k = 0; k < nb; ++k)
        {
            hb[k] = cur[(size_t)k];
            cur[(size_t)k] = ars[(size_t)k];
        }
        subi += 1;
        if (subi >= SUBW)
            subi = 0;
        for (int k = 0; k < nb; ++k)
        {
            double c = sub[(size_t)k];
            for (int i = 1; i < SUBW; ++i)
                c = std::min(c, sub[(size_t)(i * nb + k)]);
            amin[(size_t)k] = c;
        }
        // the tonal weights of the new minimum follow over the next frames, a slice at a time
        ajob = 0;
        wclosed = true;
    }
    if (ajob < nb)
    {
        tonalSlice(amin.data(), atw.data(), ajob, jstep);
        steadyAdapt(ajob, jstep);
        anzRange(ajob, jstep);
        ajob += jstep;
    }
    if (pjob < nb)
    {
        tonalSlice(prof.data(), ptw.data(), pjob, jstep);
        if (pst_ok)
            steadyPrint(pjob, jstep);
        effRange(pjob, jstep);
        pjob += jstep;
    }

    // ---- 8. synthesis of the oldest frame in the line. In Voice mode the voice decision for it already knows the
    // frames after it, so the gate opens before the first voiced frame and unvoiced starts survive.
    bool anyVoice = false;
    for (int k = 0; k <= lk; ++k)
        if (std::fabs(rvk[(size_t)k]) >= 0.00001)
            anyVoice = true;
    if (anyVoice)
        vdist = 0;
    else
        vdist += 1;
    const double vt = vdist <= vhold * rvt ? 1 : std::max(0.0, 1 - (vdist - vhold * rvt) / std::max(2.0, vrel * rvt));
    vv = flush(vv + std::max(-1.0, std::min(0.5, vt - vv)));
    if (mode_fx)
        vv = 1;

    // a preserved hit passes the gate too; in Voice mode only when Preserve Transients is above 50 %
    const double vg = std::max(vv, rto[(size_t)rw] * (mode_fx ? 1 : tr_loc));
    // Voice mode goes easy on the spectrum while the voice sounds - unless a noise print was learned: then the noise
    // is known exactly and is taken out in full, under the voice too
    const bool ind = mode_fx || pmode == 2;

    // the oldest frame in the line: signal gain, reverb share, power, both spectra and both room predictions
    const double* hb = rgs.data() + rw * nb;
    const double* t = rrh.data() + rw * nb;
    const double* q = rpw.data() + rw * nb;
    const double* c = rgl.data() + rw * 2 * nb;
    const double* w = rgr.data() + rw * 2 * nb;
    const double* ql = rql.data() + rw * 2 * nb;
    const double* qr = rqr.data() + rw * 2 * nb;
    std::fill(eacc.begin(), eacc.end(), 0.0);
    double sS = 0, sA = 0, sR = 0;
    for (int k = 0; k < nb; ++k)
    {
        const double gsv = hb[k], pw = q[k];
        // everything that is not voice is noise in Voice mode; inside the voice the spectral cut is gentler (a bin the
        // noise estimate holds a steady tone in - hum, a whine - is taken out in full under the voice too)
        double sv = vg * (1 - (1 - gsv) * (ind ? 1 : std::max(indc[(size_t)k], atw[(size_t)k])));
        // Why (2026-11-25, 0.35 "cleaner neural voice"): the classic engine no longer looks for noise in the network's
        // voice a second time; with it, the output did not match the reference mix of network voice + rest, now it
        // does.
        // the neural engine has already taken the voice out of the noise: what arrives here is all voice
        if (nvo)
            sv = 1;

        // Why the tail goes to Reverb (2026-11-30, 0.53 "better dereverb"): the tail after a word is room, so it
        // follows the Reverb fader instead of disappearing with the noise. Known side effect: with Reverb at 0 dB the
        // tail stays (0.5-1 dB more in quiet parts of the student files).
        // three masks that always add up to 1: voice (mv), room (mr), noise (ma)
        const double rh = t[k];
        // the room's share: inside the voice and also outside it - the tail after a word is reverb, not noise, so it
        // follows the Reverb fader (before 0.53 it went to the Noise part as soon as the voice gate closed)
        const double rs = 1 - std::sqrt(1 - rh);
        const double mv = sv * (1 - rs);
        const double mr = rs;
        const double ma = (1 - sv) * (1 - rs);

        // the gain of this bin: the Signal part with Enhance on top, plus the Reverb and Noise parts at their levels
        double xe = std::exp((enhc[(size_t)k] * enh_amt + glev) * 0.1151292546);
        const double g = (gSd ? 1 - (1 - gS) * xe : gS * xe) * mv;
        const double gn = g + gR * mr + gA * ma;
        const int j = k + k;
        // what the room filter predicted belongs to the Reverb part - except for the share of the bin that is noise
        const double gq = gR + (gA - gR) * ma;

        // apply it to both channels; the upper half of the spectrum mirrors the lower one (real signal)
        double re = flush(c[j] * gn + gq * ql[j]), im = flush(c[j + 1] * gn + gq * ql[j + 1]);
        L[j] = re;
        L[j + 1] = im;
        if (k > 0 && k < nb - 1)
        {
            const int i = (NL - k) * 2;
            L[i] = re;
            L[i + 1] = flush(-im);
        }
        re = flush(w[j] * gn + gq * qr[j]);
        im = flush(w[j + 1] * gn + gq * qr[j + 1]);
        R[j] = re;
        R[j + 1] = im;
        if (k > 0 && k < nb - 1)
        {
            const int i = (NL - k) * 2;
            R[i] = re;
            R[i + 1] = flush(-im);
        }

        // what each part carries, for the meters and (if shown) the analyzer
        double v = g * g * pw;
        if (ana)
            dS[(size_t)k] = flush(dS[(size_t)k] + (v - dS[(size_t)k]) * 0.25);
        sS += v;
        eacc[(size_t)ebi[(size_t)k]] = flush(eacc[(size_t)ebi[(size_t)k]] + mv * mv * pw);
        xe = ql[j] * ql[j] + ql[j + 1] * ql[j + 1] + qr[j] * qr[j] + qr[j + 1] * qr[j + 1];
        v = gA * ma;
        v = v * v * (pw + xe);
        if (ana)
            dA[(size_t)k] = flush(dA[(size_t)k] + (v - dA[(size_t)k]) * 0.25);
        sA += v;
        v = gR * mr;
        v = v * v * pw + gR * gR * (1 - ma) * (1 - ma) * xe;
        if (ana)
            dR[(size_t)k] = flush(dR[(size_t)k] + (v - dR[(size_t)k]) * 0.25);
        sR += v;
        if (ana)
            dI[(size_t)k] = flush(dI[(size_t)k] + (pw + (xe - dI[(size_t)k])) * 0.25);
    }
    lvS = flush(lvS + (sS - lvS) * 0.3);
    lvA = flush(lvA + (sA - lvA) * 0.3);
    lvR = flush(lvR + (sR - lvR) * 0.3);

    // Enhance: the long-term tone of the Signal part, taken only while the voice gate is open
    x = 0;
    for (int k = 0; k < ENB; ++k)
        x += eacc[(size_t)k];
    if (!mode_fx && vg > 0.5 && x > 0)
    {
        ecount += 1;
        double v = std::max(1.0 / ecount, 0.002);
        for (int k = 0; k < ENB; ++k)
            elt[(size_t)k] = flush(elt[(size_t)k] + (eacc[(size_t)k] / ewid[(size_t)k] - elt[(size_t)k]) * v);
        // level of the words: a quick view (60 ms) against the long-term average of the voice (in dB)
        lsh = flush(lsh + (x - lsh) * 0.16);
        v = 10 * std::log10(lsh + TINY);
        llg = flush(ecount <= 1 ? v : llg + (v - llg) * std::max(1.0 / ecount, 0.0035));
        v -= llg;
        // louder words come down a little, quieter ones up; what lies far below the voice (breaths, tails) is left
        // alone
        v = (v < -15 || ecount < 40) ? 0 : std::max(-ENLMAX, std::min(ENLMAX, -ENLR * v));
        glev = flush(glev + (v * enh_amt - glev) * 0.2);
    }
    else
        glev = flush(glev * 0.9);
    // the curve follows every 16 frames (about 0.17 s), and at once when the mode changes
    if ((fcount & 15) == 0 || emode != (mode_fx ? 1 : 0))
        enhRebuild();

    // ---- 9. back to sound: inverse FFT, window again and add into the output (overlap-add)
    fftInverse(L, NL, fftTmp);
    fftInverse(R, NL, fftTmp);
    for (int i = 0; i < NL; ++i)
    {
        const int j = (p + i) & m;
        const double wn_ = win[(size_t)i] * onorm;
        outL[(size_t)j] = flush(outL[(size_t)j] + L[i + i] * wn_);
        outR[(size_t)j] = flush(outR[(size_t)j] + R[i + i] * wn_);
    }
}

// =====================================================================================================================
// Setup, parameters and the audio loop
// =====================================================================================================================

void AlfredDsp::prepare(double sampleRate)
{
    srate = sampleRate;
    setup();
}

// Sizes every buffer for the sample rate and sets everything back to its starting state. The FFT size grows with the
// rate, so a frame always covers about 43 ms.
void AlfredDsp::setup()
{
    NL = srate < 50000 ? 2048 : srate < 100000 ? 4096 : 8192;
    nb = NL / 2 + 1;
    hop = NL / 4;
    const double ht = hop / srate, frt = srate / hop, hz = srate / NL;
    const size_t N = (size_t)NL, B = (size_t)nb;

    // ---- signal buffers and spectra
    zero(qtmp, 512);
    zero(inL, N);
    zero(inR, N);
    zero(outL, N);
    zero(outR, N);
    zero(win, N);
    zero(fL, 2 * N);
    zero(fR, 2 * N);
    zero(cb, 2 * N);
    zero(cbar, B);
    zero(cal, B);
    zero(cac, B);
    zero(zfa, B);
    zero(apwBuf, B + 2);
    apw = apwBuf.data() + 1;

    // ---- noise estimate: minimum tracker, adaptive estimate, learned print, steadiness
    zero(ars, B);
    zero(cur, B);
    zero(amin, B);
    zero(sub, B * SUBW);
    zero(anz, B);
    zero(anzs, B);
    zero(prof, B);
    zero(lacc, B);
    zero(eff, B);
    zero(bwt, B);
    zero(atw, B);
    zero(ptw, B);
    zero(lac1, B);
    zero(lac2, B);
    zero(pst, B);
    pst_ok = false;
    zero(am1, B);
    zero(am2, B);
    zero(acn, B);

    // ---- signal gain and transient detection
    zero(ghp, B);
    zero(gmp, B);
    zero(zet, B);
    zero(csum, B + 2);
    zero(gsm, B);
    zero(tmpa, B);
    zero(tmpb, B);
    zero(bav, B);
    zero(onk, B);

    // ---- reverb model (rvd frames = 50 ms)
    rvd = std::max(1, (int)std::floor(0.05 * frt + 0.5));
    zero(psr, B);
    zero(hist, B * (size_t)rvd);
    zero(kap, B);
    zero(rho, B);
    zero(pkr, B);
    zero(kph, B);
    zero(rvr, B);
    zero(rvb, B);
    zero(rdh, B * 4);
    rdi = 0;

    // ---- Enhance: which third-octave band each bin belongs to, and the target tone
    enhz = hz;
    ebi.assign(B, 0);
    zero(eacc, ENB + 1);
    zero(elt, ENB);
    zero(ewid, ENB);
    zero(ecr, ENB);
    zero(ecs, ENB);
    // The average tone of clean, close-miked speech per third-octave band from 80 Hz (dB, mean power per Hz, relative
    // to its mean between 200 Hz and 4 kHz). Close-miked: more body at 160 Hz than a voice at a distance.
    ENT = { 0,    0,    0,    5.5,   7.5,   7.5,   6.5,   8.5,   7.5,   5.5,   2.3,  -0.5,
            -3.8, -5.5, -9.3, -11.8, -14.2, -16.2, -19.3, -22.0, -25.0, -28.5, -33.0 };
    for (int i = 0; i < nb; ++i)
    {
        int j = (int)std::floor(3 * std::log(std::max(i * hz, 1.0) / 80) * 1.442695041 + 0.5);
        j = (j >= 0 && j < ENB) ? j : ENB;
        ebi[(size_t)i] = j;
        if (j < ENB)
            ewid[(size_t)j] += 1;
    }
    for (int i = 0; i < ENB; ++i)
        ewid[(size_t)i] = std::max(1.0, ewid[(size_t)i]);
    ecount = 0;
    emode = -1;
    lsh = 0;
    llg = 0;
    glev = 0;
    zero(enhc, B);
    zero(tvx, B);
    zero(indc, B);

    // ---- voice gate and its look-ahead line (lk frames); the dry signal is delayed to match
    lk = std::max(1, (int)std::floor(LOOKT * frt + 0.5));
    vhold = (int)std::floor(VHOLDT * frt + 0.5);
    vrel = std::max(1, (int)std::floor(VRELT * frt + 0.5));
    const size_t LK = (size_t)lk + 1;
    zero(rgs, B * LK);
    zero(rrh, B * LK);
    zero(rpw, B * LK);
    zero(rgl, 2 * B * LK);
    zero(rgr, 2 * B * LK);
    zero(rvk, LK + 1);
    zero(rto, LK + 1);
    xlen = lk * hop;
    zero(xdl, (size_t)xlen);
    zero(xdr, (size_t)xlen);
    xp = 0;

    // the voice band (80 Hz - 3.5 kHz) and the pitch range (75 - 350 Hz) the voice detection looks at
    kv0 = std::max(1, (int)std::ceil(80 / hz));
    kv1 = std::min(nb - 2, (int)std::floor(3500 / hz));
    vq0 = (int)std::floor(srate / 350);
    vq1 = std::min(nb - 1, (int)std::floor(srate / 75));
    rw = 0;
    vdist = 100000;
    vv = 0;
    vrun = 0;
    vprev = 0;
    vlag = 0;
    vact = 0;
    vsince = 100000;
    vsust = (int)std::floor(0.6 * frt);

    // ---- room filter: bins from 80 Hz to 10 kHz
    wk0 = std::max(2, (int)std::ceil(80 / hz));
    wk1 = std::min(nb - 2, (int)std::floor(10000 / hz));
    wn = wk1 - wk0 + 1;
    const size_t W = (size_t)wn;
    zero(whl, WHN * 2 * B);
    zero(whr, WHN * 2 * B);
    whp = 0;
    wph = 0;
    zero(wgl, W * 2 * WPK);
    zero(wgr, W * 2 * WPK);
    zero(wpl, W * 2 * WPK * WPK);
    zero(wpr, W * 2 * WPK * WPK);
    zero(wvl, W);
    zero(wvr, W);
    zero(wtl, W);
    zero(wtr, W);
    wtp.assign(WPK, nullptr);
    zero(wbr, WPK);
    zero(wbi, WPK);
    zero(wqr, WPK);
    zero(wqi, WPK);
    zero(wna, B);
    zero(wql, 2 * B);
    zero(wqr2, 2 * B);
    zero(rql, 2 * B * LK);
    zero(rqr, 2 * B * LK);
    wpeReset();

    // ---- analyzer spectra
    zero(dI, B);
    zero(dS, B);
    zero(dA, B);
    zero(dR, B);

    // ---- starting values
    // Hann window (with 4x overlap, analysis and synthesis windows add up to 1.5 * NL; onorm takes that out)
    for (int i = 0; i < NL; ++i)
        win[(size_t)i] = 0.5 - 0.5 * std::cos(2 * PI * ((double)i / NL));

    // no noise estimate yet (BIG), gains open, the SFX Enhance curve, and how much of the steady-noise cut works
    // inside the voice per bin (indc)
    for (int i = 0; i < nb; ++i)
    {
        cur[(size_t)i] = BIG;
        amin[(size_t)i] = BIG;
        anz[(size_t)i] = BIG;
        bwt[(size_t)i] = 1;
        ghp[(size_t)i] = 1;
        gmp[(size_t)i] = 1;
        gsm[(size_t)i] = 1;
        zet[(size_t)i] = 1;
        enhc[(size_t)i] = flush(enhanceDbSfx(i * hz));
        indc[(size_t)i] =
            INDLO +
            (INDHI - INDLO) * std::max(0.0, std::min(1.0, std::log(std::max(i * hz, 1.0) / 1000) / std::log(3.0)));
    }
    std::fill(sub.begin(), sub.end(), BIG);

    // reverb decay per rvd frames: allowed between a reverb time of 0.35 s and 3 s, starting at 0.7 s
    kapmin = std::exp(-2 * (6.908 / 0.35) * rvd * ht);
    kapmax = std::exp(-2 * (6.908 / 3) * rvd * ht);
    rvdi = 1.0 / rvd;
    rvup = 1 + RVLR;
    rvdn = 1 - RVLR * ((1 - RVQ) / RVQ);
    for (int i = 0; i < nb; ++i)
    {
        kap[(size_t)i] = std::exp(-2 * (6.908 / 0.7) * rvd * ht);
        kph[(size_t)i] = std::exp(std::log(kap[(size_t)i]) * rvdi);
        rvb[(size_t)i] = RVB0;
    }

    // ---- time constants (per frame) of the trackers and smoothers
    onorm = 1 / (1.5 * NL);
    a_trk = std::exp(-ht / 0.05);
    subv = std::max(2, (int)std::floor(0.25 * frt + 0.5));
    conf_inc = 1 / (0.35 * frt);
    c_slew = 1 - std::exp(-ht / 0.12);
    c_eavg = 1 - std::exp(-ht / 0.06);
    ons = 0;
    a_dd = std::exp(-ht / DDT);
    a_rel = std::exp(-ht / RELT);
    a_z = std::exp(-ht / 0.03);
    // cepstral smoothing: envelope (below 0.375 ms) and pitch fast, the middle medium, the fine structure slow
    ca_fast = std::exp(std::log(0.2) * (ht / 0.016));
    for (int i = 0; i < nb; ++i)
    {
        cac[(size_t)i] = i / srate < 0.000375 ? ca_fast
                         : i / srate < 0.0024 ? std::exp(std::log(0.4) * (ht / 0.016))
                                              : std::exp(std::log(0.92) * (ht / 0.016));
        cal[(size_t)i] = cac[(size_t)i];
    }

    // the pitch range the cepstral smoothing keeps fast (70 - 400 Hz)
    cq0 = (int)std::floor(srate / 400);
    cq1 = std::min(nb - 1, (int)std::floor(srate / 70));
    cpw = std::max(1, (int)std::floor(4 * (srate / 48000) + 0.5));
    cnorm = 1.0 / NL;
    cepi = false;
    zscale = 1 / std::log(ZMAX / ZMIN);
    tsr = 1 / (TSL1 - TSL0);
    a_rv = std::exp(-ht / 0.02);
    a_pk = std::exp(-ht / 2);

    // tonal test: neighborhood of +-280 Hz; the slices of work are sized to finish within one tracker window
    nbw = std::max(2, (int)std::floor(280.0 * (NL / srate) + 0.5));
    jstep = (int)std::ceil(nb / (double)std::max(1, subv - 4));
    ajob = nb;
    pjob = nb;

    // ---- counters, meters, power crossfade (10 ms) and the latency the host has to compensate
    pos = 0;
    hopc = 0;
    fcount = 0;
    fsil = 0;
    subc = 0;
    subi = 0;
    hwr = 0;
    wclosed = false;
    lcount = 0;
    lvS = 0;
    lvA = 0;
    lvR = 0;
    bpc = 1 - std::exp(-1 / (0.01 * srate));
    bp = par.power ? 1 : 0;
    pdcDelay = NL + lk * hop;
    pmode = 0;
    lastKey = -9999;
}

// Why (2026-11-25, 0.32 "every playback starts from a clean state"): the same audio rendered from the same place should
// give exactly the same samples every time, which it did not while the engine remembered what it heard before. The
// learned noise print stays because the user set it on purpose.
// Playback starts: everything picked up by listening (noise floor, room, voice, tone) is forgotten, so the same
// audio played or rendered from the same place always gives exactly the same result. Only what the user set on
// purpose stays: the learned noise print.
void AlfredDsp::freshStart()
{
    // keep the noise print and its steadiness, start everything else afresh
    const int pm = pmode;
    const bool ok = pst_ok;
    const std::vector<double> keepProf = prof, keepPst = pst;

    setup();

    prof = keepProf;
    pst = keepPst;
    pmode = pm;
    pst_ok = ok;

    // the thresholds are applied to the print again on the next block
    needBuild = true;
    pjob = 0;
}

// Everything the audio side derives from the parameters: the gains of the three parts (with solo, mute and delta),
// Enhance, the mode, how long the gate holds, Preserve Transients, and - when a threshold moved - the noise estimates.
void AlfredDsp::updateParams(const Params& p)
{
    par = p;
    const int so = p.solo, dl = p.delta;

    // ---- gains of the three parts
    if (dl > 0)
    {
        // Delta: only what this fader takes away from (or adds to) its part. Output + delta = the untouched part.
        gS = dl == 1 ? 1 - (p.muteSignal ? 0 : db2g(p.signalDb)) : 0;
        gA = dl == 2 ? 1 - (p.muteNoise ? 0 : db2g(p.noiseDb)) : 0;
        gR = dl == 3 ? 1 - (p.muteReverb ? 0 : db2g(p.reverbDb)) : 0;
        gSd = dl == 1;
    }
    else
    {
        gS = (so & 1) ? 1 : (so > 0 || p.muteSignal) ? 0 : db2g(p.signalDb);
        gA = (so & 2) ? 1 : (so > 0 || p.muteNoise) ? 0 : db2g(p.noiseDb);
        gR = (so & 4) ? 1 : (so > 0 || p.muteReverb) ? 0 : db2g(p.reverbDb);
        gSd = false;

        // Enhance brings the voice closer: in Voice mode it also takes the room down, up to ENHDRY dB at 100 %
        if (so == 0 && !p.sfx && !enhByNetwork)
            gR *= std::exp(-ENHDRY * p.enhance * 0.01 * 0.11512925464970229);
    }

    // ---- power, Enhance, mode
    bpt = p.power ? 1 : 0;

    // Why Restore/Sidon are gone (2026-12-13, 0.55, Bernd's decision): Alfred works in real time only, and Restore was
    // not good enough. The switch is left in place and always false.
    // until 0.54 a network (Restore or Sidon) could do the enhancing, and the classic Enhance stepped aside; since
    // 0.55 the plug-in always passes false here
    enh_amt = enhByNetwork ? 0 : p.enhance * 0.01;
    mode_fx = p.sfx;

    // how much shorter the gate holds on after the voice when Reverb is turned down: 1 at 0 dB, 0.56 at -10 dB, 0.25 at
    // the bottom
    rvt = std::max(0.25, std::min(1.0, std::sqrt(p.muteReverb ? 0 : db2g(std::min(p.reverbDb, 0.0)))));

    // Preserve Transients: up to 50 % the broadband hit detector comes in, above 50 % also single bands and a lower
    // trigger
    tr_glob = std::min(1.0, p.preserve * 0.02);
    tr_loc = std::max(0.0, p.preserve * 0.02 - 1);
    tr_frac = 0.5 - 0.2 * tr_loc;

    // ---- thresholds: a change is noticed through one number built from all seven, then the estimates are rebuilt
    const double* b = p.bandThrDb;
    const double key = p.noiseThrDb + p.tonalThrDb * 29 + b[0] * 841 + b[1] * 24389 + b[2] * 707281 + b[3] * 20511149 +
                       b[4] * 594823321;
    if (!same(key, lastKey) || needBuild)
    {
        lastKey = key;
        needBuild = false;
        thn = std::exp(p.noiseThrDb * 0.2302585093);
        tht = std::exp(p.tonalThrDb * 0.2302585093);
        buildProfile();
    }
}

// Learn / clear, asked for by the interface and carried out here on the audio side (so the buffers are never touched
// from two threads). Learn the first time: the ear starts listening (pmode 1). Learn again: the average of what it
// heard becomes the noise print (pmode 2) - or, after less than 4 frames, nothing changes and it goes back to adaptive.
void AlfredDsp::serveRequests()
{
    if (requestLearn.exchange(false))
    {
        if (pmode == 1)
        {
            if (lcount >= 4)
            {
                for (int k = 0; k < nb; ++k)
                {
                    prof[(size_t)k] = flush(lacc[(size_t)k] / lcount);
                    ptw[(size_t)k] = 0;
                    pst[(size_t)k] = flush(steadyWeight(lac1[(size_t)k] / lcount, lac2[(size_t)k] / lcount,
                                                        0.8 - 1.5 / std::sqrt((double)lcount)));
                }
                pst_ok = lcount >= 30; // a third of a second or more: enough frames to tell steady from jumping
                needBuild = true;
                pjob = 0;
                pmode = 2;
            }
            else
                pmode = 0;
        }
        else
        {
            // start listening with empty sums
            std::fill(lacc.begin(), lacc.end(), 0.0);
            std::fill(lac1.begin(), lac1.end(), 0.0);
            std::fill(lac2.begin(), lac2.end(), 0.0);
            lcount = 0;
            pmode = 1;
        }
    }

    // clear: back to the adaptive estimate (the print itself stays until the next learn overwrites it)
    if (requestClear.exchange(false))
        pmode = 0;
}

// Once per audio block, before its samples.
void AlfredDsp::block(const Params& p, bool playing, bool enhanceByNetwork, bool neuralVoice)
{
    // the analyzer averages its spectra only while the interface shows them
    ana = p.analyzer;
    nvo = neuralVoice && !p.sfx;
    enhByNetwork = enhanceByNetwork;

    serveRequests();
    updateParams(p);

    // a new playback or render starts from the same state every time (see freshStart)
    if (playing && !lastPlay)
        freshStart();
    lastPlay = playing;
}

// One stereo sample in, one out (delayed by latency()). The input goes into the analysis buffer; every hop a frame is
// worked out. The dry input is delayed by the same amount, so the power switch can crossfade between the two.
void AlfredDsp::processSample(double& left, double& right)
{
    // the dry signal, delayed by the look-ahead (the analysis buffer adds the rest of the latency)
    const double d0 = xdl[(size_t)xp], d1 = xdr[(size_t)xp];
    xdl[(size_t)xp] = inL[(size_t)pos];
    xdr[(size_t)xp] = inR[(size_t)pos];
    xp += 1;
    if (xp >= xlen)
        xp = 0;

    // the new sample in, the finished output sample out of the overlap-add buffer
    inL[(size_t)pos] = flush(left);
    inR[(size_t)pos] = flush(right);
    const double w0 = outL[(size_t)pos], w1 = outR[(size_t)pos];
    outL[(size_t)pos] = 0;
    outR[(size_t)pos] = 0;
    pos = (pos + 1) & (NL - 1);
    hopc += 1;
    if (hopc >= hop)
    {
        hopc = 0;
        frame();
    }

    // power: a 10 ms crossfade between the delayed dry signal and the processed one
    bp = flush(bp + (bpt - bp) * bpc);
    left = flush(d0 + (w0 - d0) * bp);
    right = flush(d1 + (w1 - d1) * bp);
}

// =====================================================================================================================
// Project state
// =====================================================================================================================

// The float stream every Alfred version has written, so older projects load unchanged:
//   FFT size, print mode, [the learned print], room filter size, [room filters, Enhance tone], [steadiness of the
//   print]
// Parts in brackets are only there when they apply. Saving also makes the Enhance curve rebuild on the next frame.
void AlfredDsp::saveState(std::vector<float>& out)
{
    out.clear();
    out.push_back((float)NL);
    const bool learned = pmode == 2;
    out.push_back(learned ? 2.0f : 0.0f);
    if (learned)
        for (int k = 0; k < nb; ++k)
            out.push_back((float)prof[(size_t)k]);
    // what was learned about the room and the voice travels with the project: the room filters and the long-term
    // tone Enhance works from. A project then starts with them instead of learning again for some seconds.
    out.push_back((float)wn);
    out.push_back((float)WPK);
    for (double v : wgl)
        out.push_back((float)v);
    for (double v : wgr)
        out.push_back((float)v);
    out.push_back((float)ecount);
    for (double v : elt)
        out.push_back((float)v);
    emode = -1;
    // the steadiness of the learned print (which bins are tones)
    out.push_back(pst_ok ? (float)NL : -1.0f);
    if (pst_ok)
        for (int k = 0; k < nb; ++k)
            out.push_back((float)pst[(size_t)k]);
}

// Reads what saveState wrote. Whatever is missing (an older project) or does not fit this sample rate is left as it
// is; the print is only taken when it was made at the same FFT size.
void AlfredDsp::loadState(const float* data, size_t n)
{
    size_t at = 0;
    auto next = [&](double& v)
    {
        if (at < n)
        {
            v = (double)data[at++];
            return true;
        }
        v = 0;
        return false;
    };
    auto mem = [&](std::vector<double>& v, size_t count)
    {
        for (size_t i = 0; i < count && at < n; ++i)
            v[i] = (double)data[at++];
    };

    // the learned print
    double sn = 0, smode = 0;
    next(sn);
    next(smode);
    const bool learned = same(sn, NL) && same(smode, 2);
    if (learned)
        mem(prof, (size_t)nb);

    // room filters and the voice's long-term tone
    double sw = 0, sk = 0;
    next(sw);
    next(sk);
    if (same(sw, wn) && same(sk, WPK))
    {
        mem(wgl, wgl.size());
        mem(wgr, wgr.size());
        double ec = 0;
        next(ec);
        ecount = (int)ec;
        mem(elt, (size_t)ENB);
        emode = -1;
    }

    // steadiness of the print
    double sp = 0;
    next(sp);
    if (same(sp, NL))
    {
        mem(pst, (size_t)nb);
        pst_ok = true;
    }
    else
        pst_ok = false;

    pmode = learned ? 2 : 0;
    needBuild = true;
    pjob = 0;
}
