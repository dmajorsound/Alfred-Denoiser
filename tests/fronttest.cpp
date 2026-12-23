// End-to-end test of the neural voice engine in front of the classic engine, without a host.
// fronttest <unused> <deepfilternet3_48k.bin> <in.f32 mono> <out.f32> [name=value ...]
// (The first argument was the ONNX Runtime library until 0.54; it is kept so existing calls still work.)
//   names: pN=value (parameter N, numbered as the host knows them), e.g. p2=-21 p19=2
//   classic: the classic engine alone, as the plug-in runs it when the network's files are missing
// env ALFRED_RATE: the sample rate of in.f32 and out.f32 (default 48000); the network is converted to and from
// 48 kHz as in the plug-in (RateBridge.h).

#include "../src/common/AlfredParams.h"
#include "../src/dsp/AlfredDsp.h"
#include "../src/neural/VoiceFront.h"
#include "../src/neural/RateBridge.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

// Renders the input through the neural front and the classic engine, block by block, as the plug-in does.
template <class Engine>
int run(Engine& nv, int argc, char** argv)
{
    VoiceFront<Engine> front(nv);
    AlfredDsp fx;
    AlfredParams::Values values;
    for (int i = 5; i < argc; ++i)
    {
        int k = 0;
        double v = 0;
        if (std::sscanf(argv[i], "p%d=%lf", &k, &v) == 2 && AlfredParams::Values::valid(k))
            values[k] = v;
    }
    const AlfredDsp::Params settings = values.forEngine();
    const double rate = std::getenv("ALFRED_RATE") ? std::atof(std::getenv("ALFRED_RATE")) : 48000.0;
    fx.prepare(rate);
    FILE* f = std::fopen(argv[3], "rb");
    std::vector<float> x;
    float buf[4096];
    size_t r;
    while ((r = std::fread(buf, 4, 4096, f)) > 0)
        x.insert(x.end(), buf, buf + r);
    std::fclose(f);
    // bs=N sets the block size (0: changing sizes), passes=N renders the file N times in the same instance, with a
    // stop and a start of playback in between (the output of the last pass is written)
    int bsArg = 512, passes = 1;
    bool classic = false;
    for (int i = 5; i < argc; ++i)
    {
        if (!std::strncmp(argv[i], "bs=", 3))
            bsArg = std::atoi(argv[i] + 3);
        if (!std::strncmp(argv[i], "passes=", 7))
            passes = std::atoi(argv[i] + 7);
        if (!std::strcmp(argv[i], "classic"))
            classic = true;
    }
    const int n = (int)x.size(), cap = 4096;
    nv.setRate(rate);
    front.prepare(rate, 1, cap);
    std::vector<float> out((size_t)n);
    std::vector<double> core((size_t)cap);
    const int sizes[6] = { 64, 1024, 333, 2048, 7, 480 };
    for (int pass = 0; pass < passes; ++pass)
    {
        if (pass > 0)
        {
            // playback stops (a little silence runs through), then starts again
            for (int b = 0; b < 20; ++b)
            {
                fx.block(settings, false, false);
                for (int i = 0; i < 256; ++i)
                {
                    double a = 0, c = 0;
                    fx.processSample(a, c);
                }
            }
            front.reset();
        }
        for (int p = 0, k = 0; p < n; ++k)
        {
            const int want_bs = bsArg > 0 ? bsArg : sizes[k % 6];
            const int m = n - p < want_bs ? n - p : want_bs;
            // as the plug-in does it (since 0.55): Voice mode always uses the network, SFX mode never
            const bool want = !classic && settings.power && !settings.sfx;
            fx.block(settings, true, want);
            if (classic)
            {
                for (int i = 0; i < m; ++i)
                {
                    double a = x[(size_t)(p + i)], c = a;
                    fx.processSample(a, c);
                    core[(size_t)i] = a;
                }
            }
            else
            {
                double hi, lo;
                VoiceFront<Engine>::levels(fx.noiseGain(), (int)(values[pDelta] + 0.5), settings.power, hi, lo);
                const float* ip[2] = { x.data() + p, x.data() + p };
                double* cp[2] = { core.data(), core.data() };
                front.pre(ip, cp, m, want);
                for (int i = 0; i < m; ++i)
                {
                    double a = core[(size_t)i], c = core[(size_t)i];
                    fx.processSample(a, c);
                    core[(size_t)i] = a;
                }
                front.post(cp, m, hi, lo, fx.latency());
            }
            for (int i = 0; i < m; ++i)
                out[(size_t)(p + i)] = (float)core[(size_t)i];
            p += m;
        }
    }
    std::fprintf(stderr, "latency %d\n", fx.latency() + (classic ? 0 : nv.latency()));
    FILE* o = std::fopen(argv[4], "wb");
    std::fwrite(out.data(), 4, out.size(), o);
    std::fclose(o);
    return 0;
}

int main(int argc, char** argv)
{
    if (argc < 5)
        return 1;
    std::string err;
    auto m = DfnModel::load(argv[2], err);
    if (!m)
    {
        std::fprintf(stderr, "load failed: %s\n", err.c_str());
        return 2;
    }
    DfnVoice dfn(m);
    VoiceAtRate<DfnVoice> nv(dfn);
    return run(nv, argc, argv);
}
