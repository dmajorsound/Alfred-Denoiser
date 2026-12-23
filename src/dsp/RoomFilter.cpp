// The room filter. See RoomFilter.h for what it does; the arithmetic is fixed (see AlfredDsp.cpp).

#include "RoomFilter.h"

#include "DspMath.h"

#include <cstring>

using namespace alfred_dsp;

namespace
{
    // Why 16 taps and an update every 4th frame (handoff, Dec 2026, reverb tests): updating every 2nd frame or 24 taps
    // each gave only +0.05 dB on the test set at more CPU, so they were left out.
    constexpr int kDelay = 4;            // frames it stays away from the present (so it never touches the direct sound)
    constexpr double kMemory = 0.9995;   // its memory, per update
    constexpr double kLevelSmooth = 0.6; // smoothing of the level it weights its learning with
    constexpr double kReadiness = 0.1;   // how readily a fresh filter starts to act
    constexpr double kLearnAbove = 4;    // it only learns where the last frames stood this far above the noise (power)
    constexpr int kEvery = 4;            // every bin learns on every 4th frame (a power of two; spreads the cost)

    constexpr int kRow = 2 * RoomFilter::kTaps;       // doubles per row of a matrix (complex)
    constexpr int kMatrix = kRow * RoomFilter::kTaps; // doubles per matrix
} // namespace

// A fresh matrix: a small diagonal.
void RoomFilter::resetMatrix(double* m)
{
    std::fill(m, m + kMatrix, 0.0);
    for (int i = 0; i < kTaps; ++i)
        m[i * kRow + 2 * i] = kReadiness;
}

void RoomFilter::prepare(double sampleRate, int fftSize)
{
    static_assert(kHistory >= kDelay + kTaps, "the history must reach back to the filter's oldest frame");

    // bins from 80 Hz to 10 kHz
    const double hz = sampleRate / fftSize;
    specBins = fftSize / 2 + 1;
    firstBin = std::max(2, (int)std::ceil(80 / hz));
    numBins = std::min(specBins - 2, (int)std::floor(10000 / hz)) - firstBin + 1;
    historyPos = 0;
    phase = 0;

    const size_t spectrum = 2 * (size_t)specBins, n = (size_t)numBins;
    for (Channel& c : ch)
    {
        zero(c.history, kHistory * spectrum);
        zero(c.taps, n * kRow);
        c.corr.resize(n * kMatrix);
        for (int b = 0; b < numBins; ++b)
            resetMatrix(c.corr.data() + b * kMatrix);
        zero(c.level, n);
        zero(c.longLevel, n);
        zero(c.prediction, spectrum);
    }
}

void RoomFilter::process(double* left, double* right, const double* noise, bool active, bool learn)
{
    // Two identical channels (mono on a stereo track) are only worked out once.
    double diff = 0, total = 0;
    for (int n = 0, j = 2 * firstBin; n < numBins; ++n, j += 2)
    {
        const double re = left[j] - right[j], im = left[j + 1] - right[j + 1];
        diff += re * re + im * im;
        total += left[j] * left[j] + left[j + 1] * left[j + 1];
    }
    const bool mono = diff <= total * 0.000000000001;

    filterChannel(ch[0], left, noise, active, learn);
    if (mono)
    {
        const size_t first = 2 * (size_t)firstBin, bytes = sizeof(double) * 2 * (size_t)numBins;
        const size_t now = (size_t)historyPos * 2 * (size_t)specBins + first;
        std::memcpy(ch[1].history.data() + now, ch[0].history.data() + now, bytes);
        std::memcpy(right + first, left + first, bytes);
        std::memcpy(ch[1].prediction.data() + first, ch[0].prediction.data() + first, bytes);
    }
    else
        filterChannel(ch[1], right, noise, active, learn);

    historyPos = (historyPos + 1) & (kHistory - 1);
    phase += 1;
}

// One channel of one frame. f: its spectrum (the prediction is taken out in place).
void RoomFilter::filterChannel(Channel& c, double* f, const double* noise, bool active, bool learn)
{
    // the past frames the filter listens to: kDelay to kDelay + kTaps - 1 frames ago
    const double* past[kTaps];
    for (int j = 0; j < kTaps; ++j)
        past[j] = c.history.data() + ((historyPos - kDelay - j) & (kHistory - 1)) * 2 * specBins;
    double* now = c.history.data() + historyPos * 2 * specBins;
    double* pred = c.prediction.data();

    // this frame goes into the history
    const size_t first = 2 * (size_t)firstBin, count = 2 * (size_t)numBins;
    std::copy(f + first, f + first + count, now + first);
    if (!active)
    {
        std::fill(pred + first, pred + first + count, 0.0);
        return;
    }

    for (int b = 0, k = firstBin; b < numBins; ++b, ++k)
    {
        const int jj = 2 * k;
        const double xr = f[jj], xi = f[jj + 1];

        // the prediction: the filter applied to the past frames (complex, conjugate taps)
        const double* taps = c.taps.data() + b * kRow;
        double pr = 0, pim = 0, heard = 0;
        for (int j = 0; j < kTaps; ++j)
        {
            const double re = past[j][jj], im = past[j][jj + 1];
            pastRe[j] = re;
            pastIm[j] = im;
            heard += re * re + im * im;
            const double tr = taps[2 * j], ti = taps[2 * j + 1];
            pr += tr * re + ti * im;
            pim += tr * im - ti * re;
        }

        // the room cannot answer louder than the sound is: a prediction above the present level is scaled back to it
        const double e0 = xr * xr + xi * xi, e1 = pr * pr + pim * pim;
        if (e1 > e0)
        {
            const double a = std::sqrt(e0 / e1);
            pr *= a;
            pim *= a;
        }

        // what remains (the dry sound) stays in the spectrum, the prediction goes to the Reverb part
        const double dryRe = flush(xr - pr), dryIm = flush(xi - pim);
        pred[jj] = flush(pr);
        pred[jj + 1] = flush(pim);
        f[jj] = dryRe;
        f[jj + 1] = dryIm;

        // the weight of this frame in the learning: the smoothed level of the dry sound (never far below the long-term
        // level, so a quiet moment cannot make the filter jump)
        double& longLevel = c.longLevel[(size_t)b];
        double& level = c.level[(size_t)b];
        longLevel = flush(longLevel + (e0 - longLevel) * 0.002);
        const double dry = dryRe * dryRe + dryIm * dryIm;
        double lam = std::max(dry, kLevelSmooth * level + (1 - kLevelSmooth) * dry);
        level = flush(lam);
        lam = std::max(lam, 0.0001 * longLevel);

        // learn only every kEvery-th frame per bin, and only where there is sound well above the noise
        if (learn && ((b + phase) & (kEvery - 1)) == 0 && lam > 0 && heard > kTaps * kLearnAbove * 0.5 * noise[k])
            learnBin(c, b, lam, dryRe, dryIm);
    }
}

// Recursive least squares for bin b, with the past values in pastRe / pastIm.
//   lam            the weight of this frame (level of the dry sound)
//   errRe, errIm   what the prediction missed (the dry sound)
void RoomFilter::learnBin(Channel& c, int b, double lam, double errRe, double errIm)
{
    double* taps = c.taps.data() + b * kRow;
    double* corr = c.corr.data() + b * kMatrix;

    // the gain vector k = P x / (lambda + x' P x)
    double den = 0;
    for (int i = 0; i < kTaps; ++i)
    {
        const double* row = corr + i * kRow;
        double re = 0, im = 0;
        for (int j = 0; j < kTaps; ++j)
        {
            const double a = row[2 * j], e = row[2 * j + 1];
            re += a * pastRe[j] - e * pastIm[j];
            im += a * pastIm[j] + e * pastRe[j];
        }
        gainRe[i] = flush(re);
        gainIm[i] = flush(im);
        den += pastRe[i] * re + pastIm[i] * im;
    }
    den = kMemory * lam + den;
    if (!(den > 0))
        return;

    // update the taps with the error and the matrix with the gain
    const double a = 1 / den, grow = 1 / kMemory;
    double size = 0;
    for (int i = 0; i < kTaps; ++i)
    {
        const double kr = gainRe[i] * a, ki = gainIm[i] * a;
        const double tr = flush(taps[2 * i] + kr * errRe + ki * errIm);
        const double ti = flush(taps[2 * i + 1] + (ki * errRe - kr * errIm));
        taps[2 * i] = tr;
        taps[2 * i + 1] = ti;
        size = flush(size + (tr * tr + ti * ti));
        double* row = corr + i * kRow;
        for (int j = 0; j < kTaps; ++j)
        {
            const double re = gainRe[j], im = gainIm[j];
            row[2 * j] = flush((row[2 * j] - (kr * re + ki * im)) * grow);
            row[2 * j + 1] = flush((row[2 * j + 1] - (ki * re - kr * im)) * grow);
        }
    }

    // a filter that has run away (or was fed something broken) starts again from nothing
    if (!(size < 4))
    {
        std::fill(taps, taps + kRow, 0.0);
        resetMatrix(corr);
    }
}
