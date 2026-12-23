// Lets the 48 kHz neural voice engine run in a session at any other sample rate.
//
// The network only knows 48 kHz. At any other rate its input is converted to 48 kHz, and only what it changes is
// converted back: the original signal itself never goes through a conversion. When the network changes nothing
// (switched off, warming up), the output is the input, bit for bit, delayed. Above what 48 kHz can hold (24 kHz)
// the network changes nothing; that part of the sound stays with the classic engine.
//
//   SincKernel     a windowed-sinc low-pass (Kaiser), read from a table; the basis of both conversions
//   VoiceAtRate    the neural voice engine at the session's rate, as a stream with a fixed delay. At 48 kHz it is the
//                  engine itself, untouched.
//
// The conversions cut at 47 % of the lower rate (20.7 kHz at 44.1 kHz, 22.6 kHz at 48 kHz and above), with
// 32 zero crossings on each side and a Kaiser window: about 90 dB below the band edge.

// Why (2026-12-10, 0.54): until then the networks ran only at 48 kHz, so at any other rate Voice mode fell back to the
// classic engine. Converting only what the network changes keeps unchanged audio bit-exact and leaves 48 kHz sessions
// bit-identical to 0.53. tests/ratetest.cpp (CI) checks alignment and block-size independence at 22.05-192 kHz. Only
// tested on Linux/CI, not yet by Bernd at 44.1 or 96 kHz in REAPER/Nuendo.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// The low-pass kernel, shared by every conversion. h(u) = sinc(u) * kaiser(u / kZero), for u in zero crossings.
class SincKernel
{
public:
    static constexpr int kZero = 32;      // zero crossings on each side
    static constexpr int kSteps = 512;    // table points per zero crossing (read with linear interpolation)
    static constexpr double kEdge = 0.94; // the cutoff as a share of the lower rate's Nyquist frequency

    // the one table (built on first use; thread-safe in C++11 and later)
    static const SincKernel& get()
    {
        static const SincKernel k;
        return k;
    }

    // the kernel at u zero crossings from its center (0 beyond kZero)
    double at(double u) const
    {
        u = std::abs(u) * kSteps;
        const int i = (int)u;
        if (i >= kZero * kSteps)
            return 0.0;
        const double f = u - i;
        return table[(size_t)i] + f * (table[(size_t)i + 1] - table[(size_t)i]);
    }

    // The weights that give a signal's value between its samples, for the source samples first .. last. pos is the
    // place in source samples; scale is the cutoff as a share of the source's Nyquist frequency (at most 1).
    void weights(double pos, double scale, long long first, long long last, double* w) const
    {
        for (long long i = first; i <= last; ++i)
            *w++ = at((pos - (double)i) * scale);
    }

    // the half width of the kernel in source samples, for a given scale
    static double reach(double scale) { return kZero / scale; }

private:
    SincKernel()
    {
        table.resize((size_t)kZero * kSteps + 2, 0.0);
        const double pi = 3.14159265358979323846, beta = 9.0;
        for (int i = 0; i <= kZero * kSteps; ++i)
        {
            const double u = (double)i / kSteps, r = u / kZero;
            const double sinc = i == 0 ? 1.0 : std::sin(pi * u) / (pi * u);
            table[(size_t)i] = sinc * bessel0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / bessel0(beta);
        }
    }

    // the modified Bessel function of the first kind, order 0 (for the Kaiser window)
    static double bessel0(double x)
    {
        double sum = 1.0, term = 1.0;
        for (int k = 1; k < 50; ++k)
        {
            term *= (x / (2.0 * k)) * (x / (2.0 * k));
            sum += term;
            if (term < 1.0e-12 * sum)
                break;
        }
        return sum;
    }

    std::vector<double> table;
};

// The neural voice engine (DfnVoice, or any class with its interface) at the session's sample rate.
//
// It has the engine's interface, so VoiceFront takes it as its engine: process() gives the voice and the dry
// signal, both delayed by latency() samples. At 48 kHz every call goes straight to the engine.
//
// At any other rate, per block:
//   1. the input is converted to 48 kHz (each 48 kHz sample is worked out as soon as the input it needs is there)
//   2. the engine runs on that; what it took away ("the rest", dry minus voice) is kept at 48 kHz
//   3. the rest is converted back, and the voice is the input, delayed exactly, minus the rest
// All positions count from reset(), so the result does not depend on the block size.
template <class Engine>
class VoiceAtRate
{
public:
    explicit VoiceAtRate(Engine& e)
        : eng(e)
    {
    }

    // The session's rate. Call before prepare().
    void setRate(double sampleRate)
    {
        hostRate = (long long)std::floor(sampleRate + 0.5);
        native = hostRate == kNet;
    }

    // the delay of the voice and the dry signal, in samples at the session's rate
    int latency() const { return native ? Engine::kLatency : lat; }

    void prepare(int numChannels)
    {
        nch = numChannels < 2 ? 1 : 2;
        eng.prepare(nch);
        if (native)
            return;

        // the cutoffs, as shares of the Nyquist frequency of each conversion's source
        upScale = SincKernel::kEdge * std::min(1.0, (double)kNet / (double)hostRate);
        downScale = SincKernel::kEdge * std::min(1.0, (double)hostRate / (double)kNet);

        // whole samples of margin for each conversion: the input needed by the first, the rest by the second
        upMargin = (long long)std::ceil(SincKernel::reach(upScale));
        const double downMargin = std::ceil(SincKernel::reach(downScale)) + 1.0;

        // the whole delay in session samples: the conversion to 48 kHz, the engine, the conversion back
        lat = (int)std::ceil((double)upMargin + (downMargin + Engine::kLatency) * (double)hostRate / kNet);

        // ring buffers, longer than anything that is read back
        xLen = pow2((int)(2 * upMargin) + 16);
        const int chunkNet = (int)((double)kChunk * kNet / (double)hostRate) + 4; // 48 kHz samples per chunk
        rLen = pow2((int)(2 * downMargin + 2.0 * kNet / (double)hostRate) + chunkNet + 16);
        dLen = pow2(lat + 1);
        weight.resize(2 * (size_t)std::max((double)upMargin, downMargin) + 4);
        for (int c = 0; c < 2; ++c)
        {
            xRing[c].assign((size_t)xLen, 0.0f);
            rRing[c].assign((size_t)rLen, 0.0f);
            dRing[c].assign((size_t)dLen, 0.0f);
            netIn[c].assign((size_t)chunkNet, 0.0f);
            netSpeech[c].assign((size_t)chunkNet, 0.0f);
            netDry[c].assign((size_t)chunkNet, 0.0f);
        }
        reset();
    }

    // forget everything heard so far (called when playback starts)
    void reset()
    {
        eng.reset();
        if (native)
            return;
        for (int c = 0; c < 2; ++c)
        {
            std::fill(xRing[c].begin(), xRing[c].end(), 0.0f);
            std::fill(rRing[c].begin(), rRing[c].end(), 0.0f);
            std::fill(dRing[c].begin(), dRing[c].end(), 0.0f);
        }
        hostCount = 0;
        netCount = 0;
        lastRest = -1;
    }

    // in: [channels][n]; speech and dry receive [channels][n], delayed by latency().
    // active = false: the engine changes nothing (and spends nothing on the network).
    void process(const float* const* in, float* const* speech, float* const* dry, int n, bool active)
    {
        if (native)
        {
            eng.process(in, speech, dry, n, active);
            return;
        }

        // in chunks, so the rings never have to hold more than one chunk ahead
        for (int start = 0; start < n; start += kChunk)
        {
            const int len = std::min(kChunk, n - start);
            const float* ip[2] = { in[0] + start, in[nch > 1 ? 1 : 0] + start };
            float* sp[2] = { speech[0] + start, speech[nch > 1 ? 1 : 0] + start };
            float* dp[2] = { dry[0] + start, dry[nch > 1 ? 1 : 0] + start };
            chunk(ip, sp, dp, len, active);
        }
    }

private:
    static constexpr long long kNet = 48000; // the rate the engine works at
    static constexpr int kChunk = 256;       // session samples per step

    // Reads both channels of a ring between its samples, into out [2]. pos, scale: as in SincKernel; newest: the last
    // sample the ring holds. Samples before 0 and after newest count as silence.
    //
    // Why both channels together (2026-12-23, performance): the weights depend only on the place, and working them out
    // is most of the effort; they used to be worked out again for the second channel. Why the weights are not kept in a
    // table per phase: it would be faster still, but round differently in the last bit, and this change was to leave
    // the sound exactly as it is.
    void read(const std::vector<float>* ring, long long length, long long newest, double pos, double scale, double* out)
    {
        const double reach = SincKernel::reach(scale); // the kernel's half width in source samples
        const long long first = std::max((long long)std::ceil(pos - reach), 0LL);
        const long long last = std::min((long long)std::floor(pos + reach), newest);
        SincKernel::get().weights(pos, scale, first, last, weight.data());
        for (int c = 0; c < nch; ++c)
        {
            const float* r = ring[c].data();
            double sum = 0.0;
            for (long long i = first; i <= last; ++i)
                sum += (double)r[(size_t)(i & (length - 1))] * weight[(size_t)(i - first)];
            out[c] = sum * scale;
        }
    }

    // One chunk of at most kChunk samples, in the three steps described above.
    void chunk(const float* const* in, float* const* speech, float* const* dry, int n, bool active)
    {
        // ---- 1. the input into its ring, and every 48 kHz sample that it completes into a block for the engine
        int m = 0;
        for (int i = 0; i < n; ++i)
        {
            const long long h = hostCount + i;
            for (int c = 0; c < nch; ++c)
                xRing[c][(size_t)(h & (xLen - 1))] = in[c][i];

            // 48 kHz sample j stands for the input at j * rate / 48000 - upMargin; it needs the input up to
            // floor(j * rate / 48000), which is here once that is at most h
            while ((netCount * hostRate) / kNet <= h)
            {
                const long long q = netCount * hostRate;
                const double pos = (double)(q / kNet - upMargin) + (double)(q % kNet) / (double)kNet;
                double value[2];
                read(xRing, xLen, h, pos, upScale, value);
                for (int c = 0; c < nch; ++c)
                    netIn[c][(size_t)m] = (float)value[c];
                ++m;
                ++netCount;
            }
        }

        // ---- 2. the engine at 48 kHz; the rest (what it took away) goes into its ring
        if (m > 0)
        {
            const float* ip[2] = { netIn[0].data(), nch > 1 ? netIn[1].data() : netIn[0].data() };
            float* sp[2] = { netSpeech[0].data(), nch > 1 ? netSpeech[1].data() : netSpeech[0].data() };
            float* dp[2] = { netDry[0].data(), nch > 1 ? netDry[1].data() : netDry[0].data() };
            eng.process(ip, sp, dp, m, active);
            const long long first = netCount - m;
            for (int j = 0; j < m; ++j)
                for (int c = 0; c < nch; ++c)
                {
                    const float rest = netDry[c][(size_t)j] - netSpeech[c][(size_t)j];
                    rRing[c][(size_t)((first + j) & (rLen - 1))] = rest;
                    if (rest != 0.0f)
                        lastRest = first + j;
                }
        }

        // ---- 3. back to the session's rate: the voice is the delayed input minus the rest
        const double restReach = SincKernel::reach(downScale);
        for (int i = 0; i < n; ++i)
        {
            const long long h = hostCount + i;

            // the rest at 48 kHz position (h - lat + upMargin) * 48000 / rate + the engine's delay
            const long long q = (h - lat + upMargin) * kNet;
            const long long whole = floorDiv(q, hostRate);
            const double pos = (double)(whole + Engine::kLatency) + (double)(q - whole * hostRate) / (double)hostRate;

            // Why it is skipped while the rest is silent (2026-12-23, performance): in SFX mode the network is off and
            // takes nothing away, and this conversion was half of the work of the whole plug-in at 44.1 kHz.
            double rest[2] = { 0.0, 0.0 };
            if (pos >= 0.0 && pos - restReach <= (double)lastRest)
                read(rRing, rLen, netCount - 1, pos, downScale, rest);

            for (int c = 0; c < nch; ++c)
            {
                // the dry input, delayed by exactly lat samples
                float* d = dRing[c].data();
                const float x = in[c][i];
                const float old = d[(size_t)((h - lat) & (dLen - 1))];
                d[(size_t)(h & (dLen - 1))] = x;
                const float dv = h >= lat ? old : 0.0f;

                dry[c][i] = dv;
                speech[c][i] = rest[c] == 0.0 ? dv : (float)((double)dv - rest[c]);
            }
        }
        hostCount += n;
    }

    static int pow2(int n)
    {
        int p = 1;
        while (p < n)
            p <<= 1;
        return p;
    }

    // floor(a / b) for b > 0, also for negative a
    static long long floorDiv(long long a, long long b)
    {
        const long long d = a / b;
        return (a % b != 0 && a < 0) ? d - 1 : d;
    }

    Engine& eng;
    long long hostRate = kNet;
    bool native = true;
    int nch = 1;

    double upScale = 1, downScale = 1; // the two cutoffs
    long long upMargin = 0;            // input samples the conversion to 48 kHz waits for
    int lat = 0;                       // the whole delay, in session samples

    // rings: the input (session rate), the rest (48 kHz), the dry input for the exact delay (session rate)
    std::vector<float> xRing[2], rRing[2], dRing[2];
    long long xLen = 1, rLen = 1, dLen = 1;
    long long hostCount = 0, netCount = 0; // session samples and 48 kHz samples since reset()
    long long lastRest = -1;               // the last 48 kHz sample where the network took something away
    std::vector<double> weight;            // the kernel's weights for one place

    // one block for the engine
    std::vector<float> netIn[2], netSpeech[2], netDry[2];
};
