// Guards the sound engine against unnoticed changes: renders a fixed synthetic test signal (a voice-like tone with
// pauses, hiss, hum and a room tail) with a set of settings and prints a checksum of every render. The GitHub build
// compares them with tests/dsp_regress.txt (Linux, gcc). Any change in the arithmetic changes a checksum.
// usage: dsp_regress            prints "name checksum" lines

#include "../src/dsp/AlfredDsp.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace
{
    struct Rng
    {
        uint64_t s = 0x9E3779B97F4A7C15ull;
        double next()
        {
            s = s * 6364136223846793005ull + 1442695040888963407ull;
            return (double)(s >> 11) / 9007199254740992.0 * 2 - 1;
        }
    };

    // The test signal, n stereo frames: a voice-like tone (140 Hz +-30, 12 harmonics) that talks for 0.8 s in every
    // 1.3 s, a room tail behind it, 50 Hz hum and a little hiss. Left and right differ slightly.
    std::vector<double> signal(double sr, int n)
    {
        std::vector<double> x((size_t)n * 2);
        Rng rng;
        double tail = 0, ph = 0;
        for (int i = 0; i < n; ++i)
        {
            const double t = i / sr;
            const bool talk = std::fmod(t, 1.3) < 0.8;
            const double f0 = 140 + 30 * std::sin(2 * 3.141592653589793 * 0.7 * t);
            ph += 2 * 3.141592653589793 * f0 / sr;
            double v = 0;
            if (talk)
                for (int h = 1; h <= 12; ++h)
                    v += std::sin(ph * h) / h * 0.12;
            tail = tail * 0.9995 + v * 0.02; // a simple room tail
            const double hum = 0.01 * std::sin(2 * 3.141592653589793 * 50 * t);
            const double l = v + tail + hum + 0.004 * rng.next(), r = v * 0.9 + tail * 1.1 + hum + 0.004 * rng.next();
            x[(size_t)i * 2] = l;
            x[(size_t)i * 2 + 1] = r;
        }
        return x;
    }

    // A checksum (FNV-1a) over the exact bits of every sample, so even the smallest change shows.
    uint64_t fnv(const std::vector<double>& y)
    {
        uint64_t h = 1469598103934665603ull;
        for (double v : y)
        {
            uint64_t w;
            std::memcpy(&w, &v, 8);
            for (int b = 0; b < 8; ++b)
            {
                h ^= (w >> (b * 8)) & 255;
                h *= 1099511628211ull;
            }
        }
        return h;
    }
} // namespace

int main()
{
    struct Case
    {
        const char* name;
        double sr;
        int bs;
        AlfredDsp::Params p;
        int learnAt;
    };
    std::vector<Case> cases;
    auto add = [&](const char* name, double sr, int bs, auto set, int learnAt = -1)
    {
        AlfredDsp::Params p;
        set(p);
        cases.push_back({ name, sr, bs, p, learnAt });
    };
    add("defaults", 48000, 512, [](AlfredDsp::Params&) {});
    add("noise-20_reverb-10", 48000, 512,
        [](AlfredDsp::Params& p)
        {
            p.noiseDb = -20;
            p.reverbDb = -10;
        });
    add("voice_enhance80", 48000, 64,
        [](AlfredDsp::Params& p)
        {
            p.signalDb = 6;
            p.noiseDb = -30;
            p.reverbDb = -30;
            p.enhance = 80;
            p.analyzer = true;
        });
    add("sfx_enhance100", 44100, 1000,
        [](AlfredDsp::Params& p)
        {
            p.sfx = true;
            p.noiseDb = -25;
            p.enhance = 100;
        });
    add("thresholds", 96000, 4096,
        [](AlfredDsp::Params& p)
        {
            p.noiseDb = -25;
            p.noiseThrDb = 6;
            p.tonalThrDb = -6;
            double b[5] = { 3, -3, 2, -2, 4 };
            for (int i = 0; i < 5; ++i)
                p.bandThrDb[i] = b[i];
        });
    add("solo_delta", 48000, 333,
        [](AlfredDsp::Params& p)
        {
            p.solo = 5;
            p.delta = 2;
            p.noiseDb = -15;
        });
    add("preserve0_100", 48000, 512,
        [](AlfredDsp::Params& p)
        {
            p.preserve = 100;
            p.noiseDb = -40;
        });
    add("learned_print", 48000, 512, [](AlfredDsp::Params& p) { p.noiseDb = -30; }, 48000);
    for (const auto& c : cases)
    {
        const int n = (int)(c.sr * 6);
        const std::vector<double> x = signal(c.sr, n);
        std::vector<double> y(x.size());
        AlfredDsp dsp;
        dsp.prepare(c.sr);
        bool learning = false;
        for (int pos = 0; pos < n; pos += c.bs)
        {
            if (c.learnAt >= 0 && !learning && pos >= c.learnAt)
            {
                dsp.requestLearn = true;
                learning = true;
            }
            if (c.learnAt >= 0 && learning && pos >= c.learnAt * 2 && dsp.printMode() == 1)
                dsp.requestLearn = true;
            dsp.block(c.p, true, false, false);
            const int m = std::min(c.bs, n - pos);
            for (int i = 0; i < m; ++i)
            {
                double l = x[(size_t)(pos + i) * 2], r = x[(size_t)(pos + i) * 2 + 1];
                dsp.processSample(l, r);
                y[(size_t)(pos + i) * 2] = l;
                y[(size_t)(pos + i) * 2 + 1] = r;
            }
        }
        std::printf("%s %016llx\n", c.name, (unsigned long long)fnv(y));
    }
    return 0;
}
