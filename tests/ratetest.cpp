// Checks the sample-rate bridge for the networks (src/neural/RateBridge.h) without a host or a model.
// ratetest            prints one line per rate and check, and exits with 1 if any check fails.
//
// The engine here is a stand-in with DfnVoice's interface and delay. It either changes nothing, or takes away
// everything (its voice is silence), so what comes out shows how exactly the conversions line up:
//   pass      engine changes nothing: the voice is the input, delayed, bit for bit
//   cancel    engine takes everything: a 1 kHz tone must cancel (the voice is input minus the converted rest)
//   blocks    the same render with changing block sizes gives the same samples
//   enhance   a block converted to 48 kHz and back stays the same below the cutoff

#include "../src/neural/RateBridge.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
    // a stand-in for DfnVoice: the dry signal delayed by kLatency, and the voice either the same or silence
    struct FakeEngine
    {
        static constexpr int kLatency = 1920;
        bool takeAll = false;
        int nch = 1;
        std::vector<float> line[2];
        int pos = 0;

        void prepare(int c)
        {
            nch = c;
            for (auto& l : line)
                l.assign(kLatency, 0.0f);
            pos = 0;
        }
        void reset() { prepare(nch); }
        void process(const float* const* in, float* const* speech, float* const* dry, int n, bool active)
        {
            for (int i = 0; i < n; ++i)
            {
                for (int c = 0; c < nch; ++c)
                {
                    const float d = line[c][(size_t)pos];
                    line[c][(size_t)pos] = in[c][i];
                    dry[c][i] = d;
                    speech[c][i] = active && takeAll ? 0.0f : d;
                }
                pos = (pos + 1) % kLatency;
            }
        }
    };

    // renders x through the bridge at a rate; bs = 0 uses changing block sizes
    std::vector<float> render(const std::vector<float>& x, double rate, bool takeAll, int bs, int& latency)
    {
        FakeEngine e;
        e.takeAll = takeAll;
        VoiceAtRate<FakeEngine> v(e);
        v.setRate(rate);
        v.prepare(1);
        latency = v.latency();
        std::vector<float> sp(x.size()), dr(x.size());
        const int sizes[6] = { 64, 1024, 333, 2048, 7, 480 };
        for (size_t p = 0, k = 0; p < x.size(); ++k)
        {
            const int want = bs > 0 ? bs : sizes[k % 6];
            const int m = (int)std::min<size_t>((size_t)want, x.size() - p);
            const float* ip[2] = { x.data() + p, x.data() + p };
            float* s[2] = { sp.data() + p, sp.data() + p };
            float* d[2] = { dr.data() + p, dr.data() + p };
            v.process(ip, s, d, m, true);
            p += (size_t)m;
        }
        return sp;
    }

    int failures = 0;
    void report(const char* what, double rate, bool ok, const char* detail)
    {
        std::printf("%-8s %6.0f Hz  %s  %s\n", what, rate, ok ? "ok  " : "FAIL", detail);
        if (!ok)
            ++failures;
    }
} // namespace

int main()
{
    const double rates[] = { 22050, 32000, 44100, 48000, 88200, 96000, 176400, 192000 };
    for (double rate : rates)
    {
        // two seconds: a 1 kHz tone, then noise
        const int n = (int)(2 * rate);
        std::vector<float> x((size_t)n);
        unsigned s = 1;
        for (int i = 0; i < n; ++i)
        {
            s = s * 1664525u + 1013904223u;
            const double noise = ((double)(s >> 8) / 16777216.0 - 0.5) * 0.2;
            x[(size_t)i] = (float)(i < n / 2 ? 0.5 * std::sin(2 * 3.14159265358979 * 1000.0 * i / rate) : noise);
        }
        char buf[200];

        // pass: bit for bit the delayed input
        int lat = 0;
        const auto pass = render(x, rate, false, 512, lat);
        bool same = true;
        for (int i = 0; i < n; ++i)
            if (pass[(size_t)i] != (i >= lat ? x[(size_t)(i - lat)] : 0.0f))
                same = false;
        std::snprintf(buf, sizeof buf, "latency %d samples (%.2f ms)", lat, 1000.0 * lat / rate);
        report("pass", rate, same, buf);

        // cancel: the tone (after the start, before the noise) must disappear
        const auto cancel = render(x, rate, true, 512, lat);
        double e = 0, r = 0;
        for (int i = lat + (int)(0.1 * rate); i < lat + n / 2 - (int)(0.1 * rate); ++i)
        {
            e += (double)cancel[(size_t)i] * cancel[(size_t)i];
            r += (double)x[(size_t)(i - lat)] * x[(size_t)(i - lat)];
        }
        const double db = 10.0 * std::log10(e / r + 1e-30);
        std::snprintf(buf, sizeof buf, "1 kHz tone left over: %.1f dB", db);
        report("cancel", rate, db < -80.0, buf);

        // blocks: changing block sizes give the same result
        const auto varied = render(x, rate, true, 0, lat);
        report("blocks", rate, varied == cancel, "");

        // enhance: a window to 48 kHz and back
        const int n48 = resampledLength(n, rate, 48000.0);
        std::vector<float> w48((size_t)n48), back((size_t)n);
        resampleBlock(x.data(), n, rate, w48.data(), n48, 48000.0);
        resampleBlock(w48.data(), n48, 48000.0, back.data(), n, rate);
        e = 0;
        r = 0;
        for (int i = (int)(0.1 * rate); i < n / 2 - (int)(0.1 * rate); ++i)
        {
            e += (double)(back[(size_t)i] - x[(size_t)i]) * (back[(size_t)i] - x[(size_t)i]);
            r += (double)x[(size_t)i] * x[(size_t)i];
        }
        const double edb = 10.0 * std::log10(e / r + 1e-30);
        std::snprintf(buf, sizeof buf, "1 kHz tone there and back, error %.1f dB", edb);
        report("enhance", rate, rate == 48000.0 || edb < -80.0, buf);
    }
    return failures > 0 ? 1 : 0;
}
