// The room filter (Voice mode): takes the late reverb it can predict out of the spectrum.
//
// For every bin between 80 Hz and 10 kHz a short filter learns to predict the present spectrum from spectra 43 ms and
// more in the past. What it can predict is the room answering to sound that has already happened: late reverb. That
// prediction is taken out of the spectrum and handed to the Reverb part as it is, so Signal + Noise + Reverb still add
// up to the input exactly. It is a plain linear filter per bin (WPE, recursive least squares, weighted by the level of
// the dry sound): no gating, so no musical-noise artifacts.

// Why its own class (2026-12-23, Bernd's request to clean up): inside AlfredDsp it needed 24 members, each twice (left
// and right). Here one Channel holds what belongs to one channel, and the engine only calls process().

#pragma once

#include <vector>

class RoomFilter
{
public:
    static constexpr int kTaps = 16; // frames of the past the filter listens to

    // Sizes the filter for frames of fftSize samples and forgets everything.
    void prepare(double sampleRate, int fftSize);

    // One frame, in place: left and right are spectra (re, im per bin).
    //   noise   noise estimate per bin (it only learns well above it)
    //   active  the filter acts (Voice mode); otherwise it only keeps its history
    //   learn   the filters may learn in this frame
    void process(double* left, double* right, const double* noise, bool active, bool learn);

    // The late reverb taken out of the last frame, per channel (0 left, 1 right; re, im per bin)
    const std::vector<double>& prediction(int channel) const { return ch[channel].prediction; }

    // For the project state: the number of bins it works on, and the filters of a channel
    int bins() const { return numBins; }
    std::vector<double>& taps(int channel) { return ch[channel].taps; }

private:
    struct Channel
    {
        std::vector<double> history;    // the last kHistory spectra
        std::vector<double> taps;       // kTaps complex taps per bin
        std::vector<double> corr;       // inverse correlation matrix per bin (kTaps x kTaps, complex)
        std::vector<double> level;      // smoothed level of the dry sound per bin
        std::vector<double> longLevel;  // long-term level per bin
        std::vector<double> prediction; // the late reverb of this frame
    };

    void filterChannel(Channel& c, double* f, const double* noise, bool active, bool learn);
    void learnBin(Channel& c, int b, double lam, double errRe, double errIm);
    static void resetMatrix(double* m);

    static constexpr int kHistory = 32; // spectra kept (a power of two, at least kDelay + kTaps)

    Channel ch[2];
    double pastRe[kTaps] = {}, pastIm[kTaps] = {}; // scratch: the past values of one bin
    double gainRe[kTaps] = {}, gainIm[kTaps] = {}; // scratch: its gain vector
    int specBins = 0;                              // bins of a spectrum
    int firstBin = 2, numBins = 1;                 // the bins the filter works on
    int historyPos = 0;                            // where the present frame goes in the history
    int phase = 0;                                 // counts frames: which bins learn in this one
};
