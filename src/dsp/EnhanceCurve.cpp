// Enhance: the tone curve and the level of the words. See EnhanceCurve.h; the arithmetic is fixed (see AlfredDsp.cpp).

#include "EnhanceCurve.h"

using namespace alfred_dsp;

namespace
{
    constexpr int kBands = EnhanceCurve::kBands;
    constexpr double kMaxDb = 9;       // the most it moves a band at 100 % (dB)
    constexpr double kWordShare = 0.5; // share of a level difference between words it takes back
    constexpr double kWordMaxDb = 6;   // ... by at most this many dB up or down at 100 %

    // The average tone of clean, close-miked speech per third-octave band from 80 Hz (dB, mean power per Hz, relative
    // to its mean between 200 Hz and 4 kHz). Close-miked: more body at 160 Hz than a voice at a distance.
    constexpr double kStudioTone[kBands] = { 0,     0,     0,     5.5,   7.5,   7.5,   6.5,  8.5,
                                             7.5,   5.5,   2.3,   -0.5,  -3.8,  -5.5,  -9.3, -11.8,
                                             -14.2, -16.2, -19.3, -22.0, -25.0, -28.5, -33.0 };

    // The fixed curve of SFX mode (dB at frequency f): a low cut below about 140 Hz and a little more body around
    // 200 Hz.
    double sfxDb(double f)
    {
        const double x = std::log(std::max(f, 10.0) / 210) * (1.442695 / 0.55);
        return (f < 100 ? -12 : f < 150 ? -12 * ((150 - f) / 50) : 0) + 3 * std::exp(-x * x);
    }
} // namespace

void EnhanceCurve::prepare(int nb, double hz)
{
    binHz = hz;

    // which band each bin belongs to, and how many bins a band has
    bandOf.assign((size_t)nb, 0);
    zero(width, kBands);
    for (int k = 0; k < nb; ++k)
    {
        const int b = (int)std::floor(3 * std::log(std::max(k * hz, 1.0) / 80) * 1.442695041 + 0.5);
        const bool inside = b >= 0 && b < kBands;
        bandOf[(size_t)k] = inside ? b : kBands;
        if (inside)
            width[(size_t)b] += 1;
    }
    for (double& w : width)
        w = std::max(1.0, w);

    zero(power, kBands + 1); // one more for the bins outside of all bands
    zero(tone, kBands);
    zero(raw, kBands);
    zero(smooth, kBands);
    zero(db, (size_t)nb);
    buildSfx();

    heard = 0;
    builtFor = -1;
    shortPower = 0;
    longDb = 0;
    wordDb = 0;
}

void EnhanceCurve::endFrame(bool voice, double amount)
{
    double total = 0;
    for (int b = 0; b < kBands; ++b)
        total += power[(size_t)b];

    if (!voice || !(total > 0))
    {
        wordDb = flush(wordDb * 0.9);
        return;
    }

    // the long-term tone: a plain average at first, later a slow one
    heard += 1;
    const double speed = std::max(1.0 / heard, 0.002);
    for (size_t b = 0; b < (size_t)kBands; ++b)
        tone[b] = flush(tone[b] + (power[b] / width[b] - tone[b]) * speed);

    // level of the words: a quick view (60 ms) against the long-term average of the voice (in dB)
    shortPower = flush(shortPower + (total - shortPower) * 0.16);
    const double nowDb = 10 * std::log10(shortPower + TINY);
    longDb = flush(heard <= 1 ? nowDb : longDb + (nowDb - longDb) * std::max(1.0 / heard, 0.0035));
    const double off = nowDb - longDb;

    // louder words come down a little, quieter ones up; what lies far below the voice (breaths, tails) is left alone
    const double want = (off < -15 || heard < 40) ? 0 : std::max(-kWordMaxDb, std::min(kWordMaxDb, -kWordShare * off));
    wordDb = flush(wordDb + (want * amount - wordDb) * 0.2);
}

void EnhanceCurve::refresh(bool due, bool sfx)
{
    const int mode = sfx ? 1 : 0;
    if (!due && builtFor == mode)
        return;
    if (sfx)
        buildSfx();
    else
        buildVoice();
    builtFor = mode;
}

void EnhanceCurve::buildSfx()
{
    for (size_t k = 0; k < db.size(); ++k)
        db[k] = flush(sfxDb((double)k * binHz));
}

void EnhanceCurve::buildVoice()
{
    // the voice's own level between 200 Hz and 4 kHz is the reference the target tone is placed on
    double ref = 0, n = 0;
    for (int b = 4; b <= 17; ++b)
    {
        ref += 10 * std::log10(tone[(size_t)b] + TINY);
        n += 1;
    }
    ref /= n;

    // the correction per band; it fades in over the first 100 voiced frames, while the tone is still uncertain
    const double cf = std::min(1.0, heard / 100.0);
    for (int b = 0; b < kBands; ++b)
    {
        // above 4 kHz it only ever adds (it must not make a voice duller)
        const double c =
            (b >= 3 && heard >= 20)
                ? std::max(b >= 17 ? -1.5 : -kMaxDb,
                           std::min(kMaxDb, kStudioTone[b] - (10 * std::log10(tone[(size_t)b] + TINY) - ref))) *
                      cf
                : 0;
        raw[(size_t)b] = flush(c);
    }

    // smooth across neighboring bands, so the curve has no sharp steps
    for (int b = 0; b < kBands; ++b)
        smooth[(size_t)b] = flush(0.25 * raw[(size_t)std::max(0, b - 1)] + 0.5 * raw[(size_t)b] +
                                  0.25 * raw[(size_t)std::min(kBands - 1, b + 1)]);

    // keep the loudness: what the curve takes from or adds to the voice as a whole is given back (at most 4 dB)
    double c = 0;
    n = 0;
    for (int b = 3; b < kBands; ++b)
    {
        const double x = tone[(size_t)b] * width[(size_t)b];
        c += x * std::exp(smooth[(size_t)b] * 0.2302585093);
        n += x;
    }
    c = n > 0 ? std::max(-4.0, std::min(4.0, -10 * std::log10(std::max(c / n, 0.01)))) : 0;
    for (int b = 3; b < kBands; ++b)
        smooth[(size_t)b] = flush(std::min(kMaxDb, smooth[(size_t)b] + c));

    // from bands to bins: straight lines between the band centers
    for (int k = 0; k < (int)db.size(); ++k)
    {
        const double efq = k * binHz;
        const double pos = 3 * std::log(std::max(efq, 1.0) / 80) * 1.442695041; // position in third-octave bands
        double x;
        if (pos <= 2)
            x = 0;
        else if (pos < 3)
            x = smooth[3] * (pos - 2);
        else if (pos >= kBands - 1)
            x = smooth[kBands - 1];
        else
        {
            const int i = (int)std::floor(pos);
            x = smooth[(size_t)i] + (smooth[(size_t)i + 1] - smooth[(size_t)i]) * (pos - i);
        }
        // the low cut sits lower than in SFX mode: a close voice keeps its body (proximity) down to about 110 Hz
        db[(size_t)k] = flush((efq < 70 ? -12 : efq < 110 ? -12 * ((110 - efq) / 40) : 0) + x);
    }
}
