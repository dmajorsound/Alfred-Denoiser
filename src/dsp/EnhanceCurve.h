// Enhance: the tone curve and the level of the words.
//
//   SFX mode    a fixed curve - a low cut below about 140 Hz and a little more body around 200 Hz.
//   Voice mode  listens to the Signal part while a voice sounds (23 third-octave bands, 80 Hz to 13 kHz) and compares
//               its long-term tone with the average tone of clean, closely miked studio speech. At 100 % the voice
//               moves onto that tone, by at most 9 dB per band, with a low cut below 110 Hz. It also evens the words:
//               louder ones come down a little, quieter ones up.
//
// Per frame the engine calls beginFrame(), addVoice() for every bin, endFrame(), and refresh().

// Why its own class (2026-12-23, Bernd's request to clean up): what Enhance has learned about a voice belongs together;
// before, its 14 members sat between those of the noise reduction in AlfredDsp.

#pragma once

#include "DspMath.h"

#include <vector>

class EnhanceCurve
{
public:
    static constexpr int kBands = 23; // third-octave bands from 80 Hz

    // Sizes everything for nb bins of hz each and forgets the voice. The curve starts as the SFX one.
    void prepare(int nb, double hz);

    // ---- one frame

    void beginFrame() { std::fill(power.begin(), power.end(), 0.0); }

    // the power of the voice in bin k
    void addVoice(int k, double p)
    {
        double& sum = power[(size_t)bandOf[(size_t)k]];
        sum = alfred_dsp::flush(sum + p);
    }

    // The frame is complete. voice: a voice sounds (Voice mode only). amount: the Enhance fader, 0..1
    void endFrame(bool voice, double amount);

    // Rebuilds the curve when it is due (every 16 frames), when the mode has changed, or after a project was loaded.
    void refresh(bool due, bool sfx);

    // ---- the result

    const std::vector<double>& curve() const { return db; } // the curve per bin (dB)
    double level() const { return wordDb; }                 // the level correction of the words (dB)

    // ---- project state: how many voiced frames were heard, and the long-term tone

    int framesHeard() const { return heard; }
    void setFramesHeard(int n) { heard = n; }
    std::vector<double>& longTermTone() { return tone; }
    void rebuildSoon() { builtFor = -1; }

private:
    void buildSfx();
    void buildVoice();

    double binHz = 0;                  // Hz per bin
    std::vector<int> bandOf;           // band of each bin (kBands: outside of all bands)
    std::vector<double> width;         // bins per band
    std::vector<double> power, tone;   // voice power per band in this frame, and long-term
    std::vector<double> raw, smooth;   // correction per band, before and after smoothing across bands
    std::vector<double> db;            // the curve per bin
    int heard = 0;                     // voiced frames heard
    int builtFor = -1;                 // mode the curve was built for (0 Voice, 1 SFX, -1 none)
    double shortPower = 0, longDb = 0; // level of the words: short-term power, long-term (dB)
    double wordDb = 0;                 // the level correction (dB)
};
