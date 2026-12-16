// Puts the neural voice engine in front of the classic engine.
//
//   pre():  input -> the voice (goes on to the classic engine); what the network took away ("the rest") is kept
//   post(): adds the rest to the classic engine's output, at the level of the Noise fader,
//           delayed by the classic engine's latency so both line up
//
// Below 350 Hz the rest is turned down more gently than above, which keeps the lows of a voice full. For that the
// rest is split at 350 Hz (a 2nd-order low-pass; the high part is what the low-pass leaves) and both parts wait in
// ring buffers until post() mixes them back.
//
// Why the gentler cut below 350 Hz (2026-11-25, 0.31, the first neural engine): so the lows of a voice stay full.
//
// Switching the network on or off fades over 5 ms; level changes of the rest glide over 10 ms.

#pragma once

#include "DfnVoice.h"

#include <algorithm>
#include <cmath>
#include <vector>

// Engine: DfnVoice (DeepFilterNet3, the plug-in's real-time engine), or any class with the same interface.
template <class Engine>
class VoiceFront
{
public:
    explicit VoiceFront(Engine& n)
        : nv(n)
    {
    }

    // Sets up for a sample rate, 1 or 2 channels, and the largest block (at least 4096 samples are allowed).
    void prepare(double sampleRate, int numChannels, int maxBlock)
    {
        sr = sampleRate;
        nch = numChannels < 2 ? 1 : 2;
        nv.prepare(nch);
        cap = maxBlock < 4096 ? 4096 : maxBlock;

        for (int c = 0; c < 2; ++c)
        {
            speech[c].assign((size_t)cap, 0.0f);
            dry[c].assign((size_t)cap, 0.0f);
            ch[c].lo.assign((size_t)kLen, 0.0f);
            ch[c].hi.assign((size_t)kLen, 0.0f);
            ch[c].pos = 0;
            ch[c].z1 = ch[c].z2 = 0;
        }

        // the 350 Hz low-pass (RBJ cookbook, Q = 0.707)
        const double pi = 3.14159265358979323846;
        const double w0 = 2.0 * pi * 350.0 / sr, cs = std::cos(w0), al = std::sin(w0) / (2.0 * 0.7071), a0 = 1.0 + al;
        b0 = (1.0 - cs) * 0.5 / a0;
        b1 = (1.0 - cs) / a0;
        b2 = b0;
        a1 = -2.0 * cs / a0;
        a2 = (1.0 - al) / a0;

        // smoothing: 5 ms for switching the network, 10 ms for the levels
        kMix = 1.0 - std::exp(-1.0 / (0.005 * sr));
        kGain = 1.0 - std::exp(-1.0 / (0.010 * sr));
        mixOn = 0;
        gHi = 1;
        gLo = 1;
    }

    // the largest block pre() and post() take
    int capacity() const { return cap; }

    // back to the state right after prepare(): called when playback starts, so every render begins the same way
    void reset()
    {
        nv.reset();
        for (int c = 0; c < 2; ++c)
        {
            std::fill(ch[c].lo.begin(), ch[c].lo.end(), 0.0f);
            std::fill(ch[c].hi.begin(), ch[c].hi.end(), 0.0f);
            ch[c].pos = 0;
            ch[c].z1 = ch[c].z2 = 0;
        }
        mixOn = 0;
        gHi = 1;
        gLo = 1;
    }

    // Levels for the rest, from the classic engine's own noise gain (which already knows solo, mute and delta).
    static void levels(double noiseGain, int delta, bool powerOn, double& hi, double& lo)
    {
        const double g = noiseGain < 0.0 ? 0.0 : noiseGain;

        // power off: voice + rest = the input again
        if (!powerOn)
        {
            hi = 1.0;
            lo = 1.0;
            return;
        }

        // delta on Noise: what the Noise fader removes
        if (delta == 2)
        {
            hi = g;
            lo = 1.0 - lows(g > 1.0 ? 0.0 : 1.0 - g);
            return;
        }

        // normal: the rest at the Noise fader's level, the lows more gently
        hi = g;
        lo = lows(g);
    }

    // n <= capacity(). x: [channels][n] input; coreIn: [channels][n] receives the voice.
    // want: the network should be in use (it fades in and out, and keeps running until it has faded out).
    void pre(const float* const* x, double* const* coreIn, int n, bool want)
    {
        float* sp[2] = { speech[0].data(), speech[1].data() };
        float* dp[2] = { dry[0].data(), dry[1].data() };
        nv.process(x, sp, dp, n, want || mixOn > 1.0e-3); // the network keeps running until its part has faded out

        for (int i = 0; i < n; ++i)
        {
            mixOn += ((want ? 1.0 : 0.0) - mixOn) * kMix;
            for (int c = 0; c < nch; ++c)
            {
                Channel& k = ch[c];

                // the rest is what the network took away (faded with the switch); the voice is the input minus it
                const double d = (double)dry[c][(size_t)i];
                const double rest = (d - (double)speech[c][(size_t)i]) * mixOn;
                coreIn[c][i] = d - rest;

                // split the rest at 350 Hz and keep both parts for post()
                const double lo = b0 * rest + k.z1;
                k.z1 = b1 * rest - a1 * lo + k.z2;
                k.z2 = b2 * rest - a2 * lo;
                k.lo[(size_t)k.pos] = (float)lo;
                k.hi[(size_t)k.pos] = (float)(rest - lo);
                k.pos = (k.pos + 1) & (kLen - 1);
            }
        }
    }

    // io: [channels][n], the classic engine's output for the same n samples; coreLatency in samples.
    // Adds the rest, read from the ring buffers coreLatency samples back so it lines up with the processed voice.
    void post(double* const* io, int n, double levelHi, double levelLo, int coreLatency)
    {
        const int lat = coreLatency < 0 ? 0 : (coreLatency > kLen - cap - 1 ? kLen - cap - 1 : coreLatency);

        for (int i = 0; i < n; ++i)
        {
            gHi += (levelHi - gHi) * kGain;
            gLo += (levelLo - gLo) * kGain;
            for (int c = 0; c < nch; ++c)
            {
                const Channel& k = ch[c];
                const int rd = (k.pos - n + i - lat) & (kLen - 1);
                io[c][i] += gHi * (double)k.hi[(size_t)rd] + gLo * (double)k.lo[(size_t)rd];
            }
        }
    }

private:
    // the gentler level below 350 Hz: a turned-down rest keeps more of its lows (gain^0.4)
    static double lows(double g) { return g < 1.0 ? std::pow(g, 0.4) : g; }

    // ring buffer length (a power of two, longer than any latency plus a block)
    static constexpr int kLen = 1 << 16;

    // per channel: the low-pass state and the two parts of the rest
    struct Channel
    {
        double z1 = 0, z2 = 0;
        std::vector<float> lo, hi;
        int pos = 0; // write position in lo and hi
    };

    Engine& nv;
    double sr = 48000.0;
    int nch = 1, cap = 4096;
    std::vector<float> speech[2], dry[2]; // the network's two outputs for one block
    Channel ch[2];

    double b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0; // the low-pass
    double kMix = 0, kGain = 0;                    // smoothing coefficients
    double mixOn = 0;                              // the network's share, 0..1 (fades with the switch)
    double gHi = 1, gLo = 1;                       // the rest's current levels above and below 350 Hz
};
