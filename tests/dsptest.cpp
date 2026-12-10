// Runs Alfred's sound engine on raw stereo float32 audio, block by block, the way the plug-in does.
// usage: dsptest in.f32 out.f32 samplerate blocksize [the 25 parameter values, in parameter order]
//   1 Signal dB, 2 Noise dB, 3 Reverb dB, 4 Power, 5 Solo, 6-8 Mute S/N/R, 9 View, 10 Noise thr, 11 Tonal thr,
//   12-16 band thr, 17 Enhance %, 18 Theme, 19 Delta, 20 Mode (1 = SFX), 21 Preserve %, 22 Analyzer, 23 Spectrum,
//   24 Engine, 25 Enhance model
// env:   STATE_OUT=f / STATE_IN=f   write / read the project state after / before processing
//        LEARN=a,b                  press Learn at these sample positions

#include "../src/dsp/AlfredDsp.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

int main(int argc, char** argv)
{
    if (argc < 5)
    {
        std::fprintf(stderr, "usage\n");
        return 1;
    }
    const double sr = std::atof(argv[3]);
    const int bs = std::atoi(argv[4]);
    double s[26] = { 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 50, 0, 0, 0, 0 };
    for (int i = 5; i < argc && i - 4 <= 25; ++i)
        s[i - 4] = std::atof(argv[i]);
    AlfredDsp::Params p;
    p.signalDb = s[1];
    p.noiseDb = s[2];
    p.reverbDb = s[3];
    p.power = s[4] >= 0.5;
    p.solo = (int)s[5];
    p.muteSignal = s[6] >= 0.5;
    p.muteNoise = s[7] >= 0.5;
    p.muteReverb = s[8] >= 0.5;
    p.noiseThrDb = s[10];
    p.tonalThrDb = s[11];
    for (int b = 0; b < 5; ++b)
        p.bandThrDb[b] = s[12 + b];
    p.enhance = s[17];
    p.delta = (int)s[19];
    p.sfx = s[20] >= 0.5;
    p.preserve = s[21];
    p.analyzer = s[22] >= 0.5 && s[23] >= 0.5;

    AlfredDsp dsp;
    dsp.prepare(sr);
    if (const char* fi = std::getenv("STATE_IN"))
        if (FILE* f = std::fopen(fi, "rb"))
        {
            std::vector<float> d;
            float x;
            while (std::fread(&x, 4, 1, f) == 1)
                d.push_back(x);
            std::fclose(f);
            dsp.loadState(d.data(), d.size());
            std::fprintf(stderr, "state loaded: %zu values\n", d.size());
        }
    FILE* f = std::fopen(argv[1], "rb");
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f) / 8;
    std::fseek(f, 0, SEEK_SET);
    std::vector<float> in((size_t)n * 2), out((size_t)n * 2);
    if (std::fread(in.data(), 4, (size_t)n * 2, f) != (size_t)n * 2)
        return 2;
    std::fclose(f);
    long l0 = -1, l1 = -1;
    if (const char* le = std::getenv("LEARN"))
        std::sscanf(le, "%ld,%ld", &l0, &l1);
    for (long pos = 0; pos < n; pos += bs)
    {
        if (l0 >= 0 && pos >= l0)
        {
            dsp.requestLearn = true;
            l0 = -1;
        }
        if (l1 >= 0 && pos >= l1)
        {
            dsp.requestLearn = true;
            l1 = -1;
        }
        const int m = (int)((n - pos < bs) ? (n - pos) : bs);
        dsp.block(p, true, false, false);
        for (int i = 0; i < m; ++i)
        {
            double l = (double)in[(size_t)(pos + i) * 2], r = (double)in[(size_t)(pos + i) * 2 + 1];
            dsp.processSample(l, r);
            out[(size_t)(pos + i) * 2] = (float)l;
            out[(size_t)(pos + i) * 2 + 1] = (float)r;
        }
    }
    f = std::fopen(argv[2], "wb");
    std::fwrite(out.data(), 4, (size_t)n * 2, f);
    std::fclose(f);
    std::fprintf(stderr, "pdc=%d\n", dsp.latency());
    if (const char* fo = std::getenv("STATE_OUT"))
    {
        std::vector<float> d;
        dsp.saveState(d);
        FILE* g = std::fopen(fo, "wb");
        std::fwrite(d.data(), 4, d.size(), g);
        std::fclose(g);
        std::fprintf(stderr, "state saved: %zu values\n", d.size());
    }
    return 0;
}
