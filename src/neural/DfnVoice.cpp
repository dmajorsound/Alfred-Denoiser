// DeepFilterNet3 in plain C++. See DfnVoice.h for the overview.
//
// The file has four parts:
//   layers   the few building blocks the network uses (grouped linear, GRU, depthwise and pointwise convolutions)
//   model    reading the weight file
//   net      one frame through the network (encoder, ERB decoder, deep-filter decoder)
//   voice    the signal side: STFT, features, applying the network's answer, overlap-add
//
// The layer names in the weight file (for example "enc.erb_conv1_pw.w") follow the original PyTorch model, so each
// step can be compared with it. Shapes are noted as [channels][frequency].

#include "DfnVoice.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

// =====================================================================================================================
// Layers
// =====================================================================================================================

namespace
{
    const double kPi = 3.14159265358979323846;

    // the logistic sigmoid and the rectifier
    inline float sig(float x)
    {
        return 1.0f / (1.0f + std::exp(-x));
    }
    inline float relu(float x)
    {
        return x > 0.0f ? x : 0.0f;
    }

    // out[k] += v[0] * row(0)[k] + v[1] * row(1)[k] + ..., for k < n: the sum every layer below is made of.
    // Why four rows at a time (2026-12-23, performance): the running sums are read and written a quarter as often. The
    // order of the additions is the same as one row after the other, so the result is too, to the last bit.
    template <class Row>
    inline void addRows(float* __restrict out, int n, const float* v, int count, Row row)
    {
        int j = 0;
        for (; j + 4 <= count; j += 4)
        {
            const float *r0 = row(j), *r1 = row(j + 1), *r2 = row(j + 2), *r3 = row(j + 3);
            const float v0 = v[j], v1 = v[j + 1], v2 = v[j + 2], v3 = v[j + 3];
            for (int k = 0; k < n; ++k)
                out[k] = out[k] + v0 * r0[k] + v1 * r1[k] + v2 * r2[k] + v3 * r3[k];
        }
        for (; j < count; ++j)
        {
            const float* r = row(j);
            const float vj = v[j];
            for (int k = 0; k < n; ++k)
                out[k] += vj * r[k];
        }
    }

    // grouped linear: x [g * i] with w [g][i][h] -> y [g * h]
    void glin(const float* x, const float* w, int g, int i, int h, float* y)
    {
        std::fill(y, y + g * h, 0.0f);
        for (int a = 0; a < g; ++a)
        {
            const float* wa = w + a * i * h;
            addRows(y + a * h, h, x + a * i, i, [&](int j) { return wa + j * h; });
        }
    }

    // the same with a rectifier behind it
    void glinRelu(const float* x, const float* w, int g, int i, int h, float* y)
    {
        glin(x, w, g, i, h, y);
        for (int k = 0; k < g * h; ++k)
            y[k] = relu(y[k]);
    }

    // GRU with ONNX gate order z, r, h (linear_before_reset): x [256], its state h [256]. The weights are transposed
    // when the model is loaded, W [256][3H] and R [H][3H], so both products run along memory; B [6H]; tmp [6H]
    void gru(const float* x, float* h, const DfnNet::Gru& g, float* tmp)
    {
        const int H = 256, G = 3 * H;
        float* a = tmp;
        float* b = tmp + G;
        std::copy(g.b, g.b + 2 * G, tmp);
        addRows(a, G, x, 256, [&](int j) { return g.w + (std::ptrdiff_t)j * G; });
        addRows(b, G, h, H, [&](int j) { return g.r + (std::ptrdiff_t)j * G; });
        for (int k = 0; k < H; ++k)
        {
            const float z = sig(a[k] + b[k]), rg = sig(a[H + k] + b[H + k]);
            const float n = std::tanh(a[2 * H + k] + rg * b[2 * H + k]);
            h[k] = (1.0f - z) * n + z * h[k];
        }
    }

    // depthwise 1x3 over frequency, padding 1: x [C][F] -> y [C][Fo], Fo = F / stride. Returns Fo.
    int dw3(const float* x, int C, int F, const float* w, int stride, float* y)
    {
        const int Fo = (F - 1) / stride + 1;
        for (int c = 0; c < C; ++c)
        {
            const float k0 = w[c * 3], k1 = w[c * 3 + 1], k2 = w[c * 3 + 2];
            const float* xc = x + c * F;
            float* yc = y + c * Fo;

            // the first value has no left neighbor, and the last one may have no right one
            yc[0] = 0.0f + k1 * xc[0] + k2 * xc[1];
            for (int f = 1; f < Fo - 1; ++f)
            {
                const float* s = xc + f * stride;
                yc[f] = 0.0f + k0 * s[-1] + k1 * s[0] + k2 * s[1];
            }
            const int s = (Fo - 1) * stride;
            float v = 0.0f + k0 * xc[s - 1] + k1 * xc[s];
            if (s + 1 < F)
                v += k2 * xc[s + 1];
            yc[Fo - 1] = v;
        }
        return Fo;
    }

    // depthwise transposed 1x3, stride 2, padding 1, output padding 1: [C][F] -> [C][2F]
    void dwt3(const float* x, int C, int F, const float* w, float* y)
    {
        for (int c = 0; c < C; ++c)
        {
            const float *k = w + c * 3, *xc = x + c * F;
            float* yc = y + c * 2 * F;
            // even places get the middle tap, odd ones the last tap of the value before and the first of the next
            for (int f = 0; f < F; ++f)
            {
                yc[2 * f] = 0.0f + xc[f] * k[1];
                float v = 0.0f + xc[f] * k[2];
                if (f + 1 < F)
                    v += xc[f + 1] * k[0];
                yc[2 * f + 1] = v;
            }
        }
    }

    // pointwise, with a rectifier behind it: w [O][C], b [O] (or none): x [C][F] -> y [O][F]
    void pw(const float* x, int C, int F, const float* w, const float* b, int O, float* y)
    {
        for (int o = 0; o < O; ++o)
        {
            float* yo = y + o * F;
            std::fill(yo, yo + F, b ? b[o] : 0.0f);
            addRows(yo, F, w + o * C, C, [&](int c) { return x + c * F; });
            for (int f = 0; f < F; ++f)
                yo[f] = relu(yo[f]);
        }
    }

    // y += x, n values
    void add(float* y, const float* x, int n)
    {
        for (int k = 0; k < n; ++k)
            y[k] += x[k];
    }
} // namespace

// =====================================================================================================================
// Model
// =====================================================================================================================

// the empty tensor a missing name returns
const std::vector<float> DfnModel::none;

// Reads the weight file written by tools/export_dfn3.py:
//   "DFN3W001", count, then per tensor: name length, name, rank, the dimensions, the float32 values.
// The GRU weights ([768][256]) are transposed on loading, so the GRU reads them along memory.
// Anything unexpected (wrong header, wrong number of tensors, wrong sizes) rejects the file.
std::shared_ptr<DfnModel> DfnModel::load(const std::string& path, std::string& error)
{
    // open the file (on Windows through the wide-character name, so any path works)
#if defined(_WIN32)
    const int wn = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), (int)path.size(), nullptr, 0);
    std::wstring wp((size_t)wn, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), (int)path.size(), &wp[0], wn);
    FILE* f = _wfopen(wp.c_str(), L"rb");
#else
    FILE* f = std::fopen(path.c_str(), "rb");
#endif
    if (!f)
    {
        error = "cannot open " + path;
        return nullptr;
    }

    // the tensors
    auto m = std::shared_ptr<DfnModel>(new DfnModel());
    char magic[8];
    unsigned count = 0;
    bool ok =
        std::fread(magic, 1, 8, f) == 8 && std::memcmp(magic, "DFN3W001", 8) == 0 && std::fread(&count, 4, 1, f) == 1;
    for (unsigned i = 0; ok && i < count; ++i)
    {
        unsigned len = 0, rank = 0;
        ok = std::fread(&len, 4, 1, f) == 1 && len < 256;
        std::string name(len, '\0');
        ok = ok && std::fread(&name[0], 1, len, f) == len && std::fread(&rank, 4, 1, f) == 1 && rank <= 4;
        size_t n = 1;
        for (unsigned r = 0; ok && r < rank; ++r)
        {
            unsigned d = 0;
            ok = std::fread(&d, 4, 1, f) == 1;
            n *= d;
        }
        if (!ok)
            break;
        std::vector<float> v(n);
        ok = std::fread(v.data(), 4, n, f) == n;
        m->t[name] = std::move(v);
    }
    std::fclose(f);

    // transpose the GRU weights to [in][3H]
    if (ok)
        for (auto& kv : m->t)
        {
            const std::string& k = kv.first;
            if (k.size() < 2 || (k.compare(k.size() - 2, 2, ".W") != 0 && k.compare(k.size() - 2, 2, ".R") != 0) ||
                kv.second.size() != 768u * 256u)
                continue;
            std::vector<float> tr(kv.second.size());
            for (int r = 0; r < 768; ++r)
                for (int c = 0; c < 256; ++c)
                    tr[(size_t)c * 768 + (size_t)r] = kv.second[(size_t)r * 256 + (size_t)c];
            kv.second.swap(tr); // from here on [in][3H]
        }

    if (!ok || m->t.size() != 62 || (*m)["enc.gru.W"].size() != 768u * 256u)
    {
        error = "not the expected DeepFilterNet3 weight file";
        return nullptr;
    }
    return m;
}

// A tensor by name, or an empty one when there is none.
const std::vector<float>& DfnModel::operator[](const std::string& name) const
{
    const auto it = t.find(name);
    return it == t.end() ? none : it->second;
}

// =====================================================================================================================
// Net
// =====================================================================================================================

// Why the weights are looked up here (2026-12-23, performance): step() used to look up about 60 tensors by name in
// every frame, building a string for each - memory allocations in the audio thread, 100 times a second. Now each layer
// keeps pointers to its weights; the names below still say which layer of the original model it is.
//
// The network's memory: the last frames of each input path (pe, ps), the last four outputs of the first complex
// convolution (pc), and the five GRU states. The scratch buffers are sized for the largest layer that uses them.
DfnNet::DfnNet(std::shared_ptr<DfnModel> m)
    : M(std::move(m))
{
    // a tensor's values, or nullptr when the model has none by that name (a layer without bias)
    auto tensor = [this](const std::string& name) -> const float*
    {
        const auto& v = (*M)[name];
        return v.empty() ? nullptr : v.data();
    };
    auto conv = [&](const std::string& n)
    {
        return Conv{ tensor(n + "_dw.w"), tensor(n + "_pw.w"), tensor(n + "_pw.b") };
    };
    auto recurrent = [&](const std::string& n)
    {
        return Gru{ tensor(n + ".W"), tensor(n + ".R"), tensor(n + ".B") };
    };
    auto skip = [&](const std::string& n)
    {
        return Skip{ tensor(n + ".w"), tensor(n + ".b") };
    };

    // encoder
    erbConv0 = skip("enc.erb_conv0");
    erbConv1 = conv("enc.erb_conv1");
    erbConv2 = conv("enc.erb_conv2");
    erbConv3 = conv("enc.erb_conv3");
    dfConv0 = conv("enc.df_conv0");
    dfConv1 = conv("enc.df_conv1");
    dfFcEmb = tensor("enc.df_fc_emb");
    encIn = tensor("enc.lin_in");
    encOut = tensor("enc.lin_out");
    encGru = recurrent("enc.gru");

    // ERB decoder
    erbIn = tensor("erb.lin_in");
    erbOut = tensor("erb.lin_out");
    erbGru0 = recurrent("erb.gru0");
    erbGru1 = recurrent("erb.gru1");
    skip3 = skip("erb.conv3p");
    skip2 = skip("erb.conv2p");
    skip1 = skip("erb.conv1p");
    skip0 = skip("erb.conv0p");
    up3 = conv("erb.convt3");
    up2 = conv("erb.convt2");
    up1 = conv("erb.convt1");
    maskOut = skip("erb.conv0_out");

    // deep-filter decoder
    dfIn = tensor("df.lin_in");
    dfSkip = tensor("df.skip");
    dfOut = tensor("df.out");
    dfGru0 = recurrent("df.gru0");
    dfGru1 = recurrent("df.gru1");
    dfConvp = conv("df.convp");

    pe.assign(2 * 32, 0.0f);
    ps.assign(2 * 2 * 96, 0.0f);
    pc.assign(4 * 64 * 96, 0.0f);
    for (auto& v : h)
        v.assign(256, 0.0f);
    e0.resize(64 * 32);
    e1.resize(64 * 16);
    e2.resize(64 * 8);
    e3.resize(64 * 8);
    t0.resize(64 * 96);
    t1.resize(64 * 96);
    d.resize(64 * 96);
    c0.resize(64 * 96);
    c1.resize(64 * 48);
    emb.resize(512);
    x.resize(3072);
    y.resize(512);
    tmp.resize(6 * 256);
    co.resize(960);
    dd.resize(10 * 96);
}

// Forgets everything heard so far.
void DfnNet::reset()
{
    std::fill(pe.begin(), pe.end(), 0.0f);
    std::fill(ps.begin(), ps.end(), 0.0f);
    std::fill(pc.begin(), pc.end(), 0.0f);
    for (auto& v : h)
        std::fill(v.begin(), v.end(), 0.0f);
}

// One frame through the network. The encoder looks at both inputs and builds an embedding; two decoders turn it
// into the gain per ERB band (mask) and the deep-filter taps for the lowest 96 bins (coef).
void DfnNet::step(const float* fe, const std::complex<float>* fs, float* mask, std::complex<float>* coef)
{
    encodeErb(fe);
    encodeComplex(fs);
    embed();
    decodeMask(mask);
    decodeFilter(coef);
}

// Encoder, ERB path: the last 3 frames x 32 bands go through four convolutions (e0 .. e3).
void DfnNet::encodeErb(const float* fe)
{
    // 3 frames, the newest last, with a zero on each side
    float in[3][34] = {};
    std::copy(pe.data(), pe.data() + 32, in[0] + 1);
    std::copy(pe.data() + 32, pe.data() + 64, in[1] + 1);
    std::copy(fe, fe + 32, in[2] + 1);
    std::copy(pe.data() + 32, pe.data() + 64, pe.data());
    std::copy(fe, fe + 32, pe.data() + 32);

    for (int o = 0; o < 64; ++o) // a full 3 x 3 convolution
    {
        float* out = e0.data() + o * 32;
        std::fill(out, out + 32, erbConv0.b[o]);
        addRows(out, 32, erbConv0.w + o * 9, 9, [&](int i) { return in[i / 3] + i % 3; });
        for (int f = 0; f < 32; ++f)
            out[f] = relu(out[f]);
    }
    int F = dw3(e0.data(), 64, 32, erbConv1.depth, 2, t0.data());
    pw(t0.data(), 64, F, erbConv1.w, erbConv1.b, 64, e1.data()); // [64][16]
    F = dw3(e1.data(), 64, 16, erbConv2.depth, 2, t0.data());
    pw(t0.data(), 64, F, erbConv2.w, erbConv2.b, 64, e2.data()); // [64][8]
    F = dw3(e2.data(), 64, 8, erbConv3.depth, 1, t0.data());
    pw(t0.data(), 64, F, erbConv3.w, erbConv3.b, 64, e3.data()); // [64][8]
}

// Encoder, complex path: the last 3 frames x (re, im) x 96 bins go through two convolutions (c0, c1).
void DfnNet::encodeComplex(const std::complex<float>* fs)
{
    // 3 frames, the newest last, real and imaginary parts apart, with a zero on each side
    float in[3][2][98] = {};
    for (int part = 0; part < 2; ++part)
    {
        std::copy(ps.data() + part * 96, ps.data() + (part + 1) * 96, in[0][part] + 1);
        std::copy(ps.data() + (part + 2) * 96, ps.data() + (part + 3) * 96, in[1][part] + 1);
    }
    for (int k = 0; k < 96; ++k)
    {
        in[2][0][k + 1] = fs[k].real();
        in[2][1][k + 1] = fs[k].imag();
    }
    std::copy(ps.data() + 192, ps.data() + 384, ps.data());
    for (int part = 0; part < 2; ++part)
        std::copy(in[2][part] + 1, in[2][part] + 97, ps.data() + (part + 2) * 96);

    for (int o = 0; o < 64; ++o) // [64][1][3][3], two groups of 32: real, imaginary
    {
        float* out = d.data() + o * 96;
        std::fill(out, out + 96, 0.0f);
        addRows(out, 96, dfConv0.depth + o * 9, 9, [&](int i) { return in[i / 3][o / 32] + i % 3; });
    }
    pw(d.data(), 64, 96, dfConv0.w, dfConv0.b, 64, c0.data()); // [64][96]
    const int F = dw3(c0.data(), 64, 96, dfConv1.depth, 2, t0.data());
    pw(t0.data(), 64, F, dfConv1.w, dfConv1.b, 64, c1.data()); // [64][48]
}

// Encoder, the end: both paths together, through a GRU, become the embedding (emb [512]).
void DfnNet::embed()
{
    for (int f = 0; f < 48; ++f)
        for (int c = 0; c < 64; ++c)
            x[(size_t)(f * 64 + c)] = c1[(size_t)(c * 48 + f)];
    glinRelu(x.data(), dfFcEmb, 32, 96, 16, y.data()); // 512
    for (int f = 0; f < 8; ++f)
        for (int c = 0; c < 64; ++c)
            emb[(size_t)(f * 64 + c)] = e3[(size_t)(c * 8 + f)] + y[(size_t)(f * 64 + c)];
    glinRelu(emb.data(), encIn, 16, 32, 16, y.data()); // 256
    gru(y.data(), h[0].data(), encGru, tmp.data());
    glinRelu(h[0].data(), encOut, 16, 16, 32, emb.data());
}

// ERB decoder: from the embedding back up to 32 bands, with the encoder's layers mixed in on the way (the "skips").
void DfnNet::decodeMask(float* mask)
{
    glinRelu(emb.data(), erbIn, 16, 32, 16, y.data()); // 256
    gru(y.data(), h[1].data(), erbGru0, tmp.data());
    gru(h[1].data(), h[2].data(), erbGru1, tmp.data());
    glinRelu(h[2].data(), erbOut, 16, 16, 32, y.data()); // [8][64]

    // an encoder layer e [64][F], scaled per channel and rectified, into t0
    auto skip = [&](const std::vector<float>& e, int F, const Skip& s)
    {
        for (int c = 0; c < 64; ++c)
            for (int f = 0; f < F; ++f)
                t0[(size_t)(c * F + f)] = relu(e[(size_t)(c * F + f)] * s.w[c] + s.b[c]);
    };

    skip(e3, 8, skip3);
    for (int c = 0; c < 64; ++c)
        for (int f = 0; f < 8; ++f)
            t0[(size_t)(c * 8 + f)] += y[(size_t)(f * 64 + c)];
    dw3(t0.data(), 64, 8, up3.depth, 1, t1.data());
    pw(t1.data(), 64, 8, up3.w, up3.b, 64, d.data()); // [64][8]

    skip(e2, 8, skip2);
    add(t0.data(), d.data(), 64 * 8);
    dwt3(t0.data(), 64, 8, up2.depth, t1.data());
    pw(t1.data(), 64, 16, up2.w, up2.b, 64, d.data()); // [64][16]

    skip(e1, 16, skip1);
    add(t0.data(), d.data(), 64 * 16);
    dwt3(t0.data(), 64, 16, up1.depth, t1.data());
    pw(t1.data(), 64, 32, up1.w, up1.b, 64, d.data()); // [64][32]

    skip(e0, 32, skip0);
    add(t0.data(), d.data(), 64 * 32);

    // the last convolution [1][64][1][3]: the channels with a zero on each side (in t1), summed to one gain per band
    for (int c = 0; c < 64; ++c)
    {
        float* row = t1.data() + c * 34;
        row[0] = row[33] = 0.0f;
        std::copy(t0.data() + c * 32, t0.data() + (c + 1) * 32, row + 1);
    }
    std::fill(mask, mask + 32, maskOut.b[0]);
    addRows(mask, 32, maskOut.w, 64 * 3, [&](int i) { return t1.data() + (i / 3) * 34 + i % 3; });
    for (int f = 0; f < 32; ++f)
        mask[f] = sig(mask[f]);
}

// Deep-filter decoder: the embedding gives one set of taps, a convolution over the last five frames of c0 another;
// their sum is the answer.
void DfnNet::decodeFilter(std::complex<float>* coef)
{
    glinRelu(emb.data(), dfIn, 8, 64, 32, y.data()); // 256
    gru(y.data(), h[3].data(), dfGru0, tmp.data());
    gru(h[3].data(), h[4].data(), dfGru1, tmp.data());
    glin(emb.data(), dfSkip, 16, 32, 16, y.data());
    add(y.data(), h[4].data(), 256);
    glin(y.data(), dfOut, 16, 16, 60, co.data()); // [96][10]
    for (float& v : co)
        v = std::tanh(v);

    // the convolution [10][32][5][1]: 32 channels, five frames each (pc holds the four before c0, oldest first)
    for (int o = 0; o < 10; ++o)
    {
        const int group = (o / 5) * 32;
        float* out = d.data() + o * 96;
        std::fill(out, out + 96, 0.0f);
        addRows(out, 96, dfConvp.depth + o * 32 * 5, 32 * 5,
                [&](int i)
                {
                    const int c = group + i / 5, t = i % 5;
                    return t < 4 ? pc.data() + (t * 64 + c) * 96 : c0.data() + c * 96;
                });
    }
    std::copy(pc.begin() + 64 * 96, pc.end(), pc.begin());
    std::copy(c0.begin(), c0.end(), pc.begin() + 3 * 64 * 96);
    pw(d.data(), 10, 96, dfConvp.w, dfConvp.b, 10, dd.data());

    for (int f = 0; f < 96; ++f)
        for (int n = 0; n < 5; ++n)
        {
            const int re = 2 * n, im = 2 * n + 1;
            coef[f * 5 + n] = { co[(size_t)(f * 10 + re)] + dd[(size_t)(re * 96 + f)],
                                co[(size_t)(f * 10 + im)] + dd[(size_t)(im * 96 + f)] };
        }
}

// =====================================================================================================================
// Voice
// =====================================================================================================================

DfnVoice::DfnVoice(std::shared_ptr<DfnModel> m)
    : net(std::move(m))
{
    // the Vorbis window (its squares add up to 1 at 50 % overlap) and the FFT twiddles
    window.resize(kN);
    for (int i = 0; i < kN; ++i)
    {
        const double s = std::sin(0.5 * kPi * (i + 0.5) / (kN / 2));
        window[(size_t)i] = (float)std::sin(0.5 * kPi * s * s);
    }
    roots.resize(kN);
    rootsInverse.resize(kN);
    for (int i = 0; i < kN; ++i)
    {
        roots[(size_t)i] = std::complex<float>((float)std::cos(2 * kPi * i / kN), (float)-std::sin(2 * kPi * i / kN));
        rootsInverse[(size_t)i] = std::conj(roots[(size_t)i]);
    }
    work.resize(kN);
    workOut.resize(kN);

    // the ERB bands of libDF: 32 bands over 481 bins, at least two bins each
    auto f2e = [](double f)
    {
        return 9.265 * std::log1p(f / (24.7 * 9.265));
    };
    auto e2f = [](double e)
    {
        return 24.7 * 9.265 * (std::exp(e / 9.265) - 1.0);
    };
    const double step = (f2e(24000.0) - f2e(0.0)) / kErb;
    std::vector<int> erb;
    int prev = 0, over = 0;
    for (int i = 1; i <= kErb; ++i)
    {
        const int fb = (int)std::floor(e2f(i * step) / (48000.0 / kN) + 0.5);
        int nf = fb - prev - over;
        if (nf < 2)
        {
            over = 2 - nf;
            nf = 2;
        }
        else
            over = 0;
        erb.push_back(nf);
        prev = fb;
    }
    erb.back() += 1;
    int sum = 0;
    for (int v : erb)
        sum += v;
    erb.back() -= sum - kBins;
    bandEdge.assign(1, 0);
    for (int v : erb)
        bandEdge.push_back(bandEdge.back() + v);
    bandOf.resize(kBins);
    for (int b = 0; b < kErb; ++b)
        for (int k = bandEdge[(size_t)b]; k < bandEdge[(size_t)b + 1]; ++k)
            bandOf[(size_t)k] = b;
    prepare(1);
}

// Buffers for 1 or 2 channels; starts from silence.
void DfnVoice::prepare(int numChannels)
{
    channels = std::max(1, std::min(2, numChannels));
    ch.assign((size_t)channels, Channel());
    for (auto& c : ch)
    {
        c.hist.assign(kN, 0.0f);
        c.ola.assign(kHop, 0.0f);
        c.inFifo.assign(kHop, 0.0f);
        c.speechFifo.assign(kHop, 0.0f);
        c.dryDelay.assign((size_t)kLatency, 0.0f);
        c.X.assign(kBins, {});
    }
    past.assign((size_t)channels + 1, std::vector<std::complex<float>>((size_t)kBins * kOrder));
    Xm.assign(kBins, {});
    Ym.assign(kBins, {});
    Yc.assign(kBins, {});
    change.assign(kBins, {});
    coef.assign((size_t)kDf * kOrder, {});
    fe.assign(kErb, 0.0f);
    mask.assign(kErb, 1.0f);
    frame.assign(kN, 0.0f);
    fs.assign(kDf, {});
    erbMean.resize(kErb);
    dfUnit.resize(kDf);
    reset();
}

// Back to silence: empty buffers and a fresh network.
void DfnVoice::reset()
{
    for (auto& c : ch)
    {
        std::fill(c.hist.begin(), c.hist.end(), 0.0f);
        std::fill(c.inFifo.begin(), c.inFifo.end(), 0.0f);
        std::fill(c.speechFifo.begin(), c.speechFifo.end(), 0.0f);
        std::fill(c.dryDelay.begin(), c.dryDelay.end(), 0.0f);
        c.dryPos = 0;
    }
    pastPos = 0;
    fifoFill = 0;
    resetNetwork();
}

// The network forgets what it heard: its memory, the last spectra, the overlap-add, and the feature averages go back to
// their starting values.
void DfnVoice::resetNetwork()
{
    warm = 0;
    for (auto& c : ch)
        std::fill(c.ola.begin(), c.ola.end(), 0.0f);
    for (auto& p : past)
        std::fill(p.begin(), p.end(), std::complex<float>());

    // the starting values of the feature normalization, as in libDF
    for (int b = 0; b < kErb; ++b)
        erbMean[(size_t)b] = (float)(-60.0 - 30.0 * b / (kErb - 1));
    for (int k = 0; k < kDf; ++k)
        dfUnit[(size_t)k] = (float)(0.001 - 0.0009 * k / (kDf - 1));

    net.reset();
}

// One stage of the FFT: joins P transforms of m points each into one of P * m. w: the twiddles; step: their stride.
// Products written out by hand: std::complex multiplication checks for infinities and is several times slower.
template <int P>
static void joinFft(std::complex<float>* out, int m, int step, const std::complex<float>* w)
{
    constexpr int kN = DfnVoice::kN;
    for (int k = 0; k < m; ++k)
    {
        float tr[(size_t)P], ti[(size_t)P];
        for (int r = 0; r < P; ++r)
        {
            tr[r] = out[r * m + k].real();
            ti[r] = out[r * m + k].imag();
        }
        for (int q = 0; q < P; ++q)
        {
            const int kk = k + q * m, inc = kk * step; // inc < kN
            float ar = tr[0], ai = ti[0];
            for (int r = 1, idx = inc; r < P; ++r)
            {
                const float wr = w[idx].real(), wi = w[idx].imag();
                ar += tr[r] * wr - ti[r] * wi;
                ai += tr[r] * wi + ti[r] * wr;
                idx += inc;
                if (idx >= kN)
                    idx -= kN;
            }
            out[kk] = { ar, ai };
        }
    }
}

// Mixed-radix FFT (960 = 2^6 * 3 * 5), decimation in time, not scaled. w: roots (forward) or rootsInverse.
// Why one function per radix (2026-12-23, performance): with the radix known when compiling, the inner loops are
// unrolled. The arithmetic is the same.
void DfnVoice::fft(const std::complex<float>* x, int n, int stride, std::complex<float>* out,
                   const std::complex<float>* w)
{
    const int p = (n % 2 == 0) ? 2 : (n % 3 == 0) ? 3 : 5;
    const int m = n / p;
    for (int r = 0; r < p; ++r)
    {
        if (m == 1)
            out[r] = x[r * stride];
        else
            fft(x + r * stride, m, stride * p, out + r * m, w);
    }
    if (p == 2)
        joinFft<2>(out, m, kN / n, w);
    else if (p == 3)
        joinFft<3>(out, m, kN / n, w);
    else
        joinFft<5>(out, m, kN / n, w);
}

// One windowed frame to its spectrum (481 bins), scaled as libDF does.
void DfnVoice::forward(const float* f, std::complex<float>* spec)
{
    // libDF scales the analysis by 1 / (N^2 / (2 hop)) = 1 / 960
    const float sc = 2.0f * kHop / ((float)kN * (float)kN);
    for (int i = 0; i < kN; ++i)
        work[(size_t)i] = std::complex<float>(f[i] * window[(size_t)i], 0.0f);
    fft(work.data(), kN, 1, workOut.data(), roots.data());
    for (int k = 0; k < kBins; ++k)
        spec[k] = workOut[(size_t)k] * sc;
}

// A spectrum back to a windowed frame (the mirror half is filled in from the conjugates).
void DfnVoice::inverse(const std::complex<float>* spec, float* f)
{
    work[0] = spec[0];
    for (int k = 1; k < kBins - 1; ++k)
    {
        work[(size_t)k] = spec[k];
        work[(size_t)(kN - k)] = std::conj(spec[k]);
    }
    work[(size_t)(kBins - 1)] = spec[kBins - 1];
    fft(work.data(), kN, 1, workOut.data(), rootsInverse.data());
    // irfft (1/N) times N, times the window
    for (int i = 0; i < kN; ++i)
        f[i] = workOut[(size_t)i].real() * window[(size_t)i];
}

// One hop (480 samples): the next frame is analyzed, run through the network, and its result is added to the
// overlap-add buffer. active = false only keeps the history moving (and resets the network once, so it starts
// clean the next time it is needed).
void DfnVoice::hop(bool active)
{
    // slide the analysis history by one hop
    for (auto& c : ch)
    {
        std::memmove(c.hist.data(), c.hist.data() + kHop, sizeof(float) * kHop);
        std::memcpy(c.hist.data() + kHop, c.inFifo.data(), sizeof(float) * kHop);
    }

    if (!active)
    {
        if (warm != 0)
            resetNetwork();
        return;
    }

    analyze();
    net.step(fe.data(), fs.data(), mask.data(), coef.data());
    applyAnswer();
    synthesize();

    pastPos = (pastPos + 1) % kOrder;
    if (warm < kWarmHops + 1) // one more than needed: the fade-in belongs to exactly one hop
        ++warm;
}

// A channel's spectrum (channels = the middle), age frames back.
const std::complex<float>* DfnVoice::pastSpectrum(int c, int age) const
{
    return past[(size_t)c].data() + (std::ptrdiff_t)((pastPos - age + kOrder) % kOrder) * kBins;
}

// The newest frame: its spectra, and the features the network looks at.
void DfnVoice::analyze()
{
    // the spectra of each channel, and of the middle (the network hears the middle of a stereo signal)
    for (int c = 0; c < channels; ++c)
        forward(ch[(size_t)c].hist.data(), ch[(size_t)c].X.data());
    if (channels == 1)
        std::copy(ch[0].X.begin(), ch[0].X.end(), Xm.begin());
    else
        for (int k = 0; k < kBins; ++k)
            Xm[(size_t)k] = 0.5f * (ch[0].X[(size_t)k] + ch[1].X[(size_t)k]);

    // Features of the newest frame, normalized by slow running averages (as libDF):
    //   fe  per ERB band: level in dB minus its average, / 40
    //   fs  the lowest 96 bins: the complex value divided by the square root of its average magnitude
    const float a = 0.99f;
    for (int b = 0; b < kErb; ++b)
    {
        double p = 0.0;
        for (int k = bandEdge[(size_t)b]; k < bandEdge[(size_t)b + 1]; ++k)
            p += std::norm(Xm[(size_t)k]);
        const float e = (float)(10.0 * std::log10(p / (bandEdge[(size_t)b + 1] - bandEdge[(size_t)b]) + 1.0e-10));
        erbMean[(size_t)b] = e * (1.0f - a) + erbMean[(size_t)b] * a;
        fe[(size_t)b] = (e - erbMean[(size_t)b]) / 40.0f;
    }
    for (int k = 0; k < kDf; ++k)
    {
        dfUnit[(size_t)k] = std::abs(Xm[(size_t)k]) * (1.0f - a) + dfUnit[(size_t)k] * a;
        fs[(size_t)k] = Xm[(size_t)k] / std::sqrt(dfUnit[(size_t)k]);
    }
    // keep the last five spectra; the network's answer belongs to the frame two hops back
    for (int c = 0; c <= channels; ++c)
    {
        const std::complex<float>* src = c < channels ? ch[(size_t)c].X.data() : Xm.data();
        std::copy(src, src + kBins, past[(size_t)c].begin() + (std::ptrdiff_t)pastPos * kBins);
    }
}

// The network's answer turned into the middle's clean spectrum (Ym), and for stereo into the change it made (change).
// Y = X(t) * mask above the deep-filter range, the deep filter over X(t-2 .. t+2) below it (t = newest - 2).
void DfnVoice::applyAnswer()
{
    const std::complex<float>* xt = pastSpectrum(channels, kAhead);
    for (int k = kDf; k < kBins; ++k)
        Ym[(size_t)k] = xt[k] * mask[(size_t)bandOf[(size_t)k]];

    const std::complex<float>* frames[kOrder]; // oldest first, as the taps
    for (int n = 0; n < kOrder; ++n)
        frames[n] = pastSpectrum(channels, kOrder - 1 - n);
    for (int k = 0; k < kDf; ++k)
    {
        float sr = 0.0f, si = 0.0f;
        for (int n = 0; n < kOrder; ++n)
        {
            const std::complex<float> a = frames[n][k], b = coef[(size_t)(k * kOrder + n)];
            sr += a.real() * b.real() - a.imag() * b.imag();
            si += a.real() * b.imag() + a.imag() * b.real();
        }
        Ym[(size_t)k] = std::complex<float>(sr, si);
    }

    // Why worked out once (2026-12-23, performance): left and right get the same change; it used to be worked out for
    // each of them.
    if (channels > 1)
        for (int k = 0; k < kBins; ++k)
        {
            const float p = std::norm(xt[k]);
            std::complex<float> g = p > 1.0e-18f ? Ym[(size_t)k] * std::conj(xt[k]) / p : std::complex<float>();
            const float ga = std::abs(g);
            if (ga > 2.0f)
                g *= 2.0f / ga;
            change[(size_t)k] = g;
        }
}

// Back to sound, per channel, and overlap-add.
void DfnVoice::synthesize()
{
    for (int c = 0; c < channels; ++c)
    {
        Channel& cc = ch[(size_t)c];
        if (channels == 1)
            inverse(Ym.data(), frame.data());
        else
        {
            // stereo: the change the network made to the middle, applied to left and right alike
            const std::complex<float>* xc = pastSpectrum(c, kAhead);
            for (int k = 0; k < kBins; ++k)
                Yc[(size_t)k] = change[(size_t)k] * xc[k];
            inverse(Yc.data(), frame.data());
        }

        for (int i = 0; i < kHop; ++i)
        {
            cc.speechFifo[(size_t)i] = cc.ola[(size_t)i] + frame[(size_t)i];
            cc.ola[(size_t)i] = frame[(size_t)(i + kHop)];
        }
    }
}

// Sample by sample: each input sample goes into the hop buffer and the dry delay line, and the matching speech
// sample comes out. The network's voice is used once it has run for kWarmHops hops; during that first hop it is
// faded in, so switching the network on never clicks.
void DfnVoice::process(const float* const* in, float* const* speech, float* const* dry, int n, bool active)
{
    for (int i = 0; i < n; ++i)
    {
        const bool useNet = active && warm >= kWarmHops;
        const float fade = (warm == kWarmHops) ? (float)fifoFill / (float)kHop : 1.0f;
        for (int c = 0; c < channels; ++c)
        {
            Channel& cc = ch[(size_t)c];

            const float x = in[c][i];
            cc.inFifo[(size_t)fifoFill] = x;
            const float dv = cc.dryDelay[(size_t)cc.dryPos];
            cc.dryDelay[(size_t)cc.dryPos] = x;
            if (++cc.dryPos >= kLatency)
                cc.dryPos = 0;

            dry[c][i] = dv;
            speech[c][i] = useNet ? dv + fade * (cc.speechFifo[(size_t)fifoFill] - dv) : dv;
        }

        // a full hop: analyze the next frame
        if (++fifoFill >= kHop)
        {
            fifoFill = 0;
            hop(active);
        }
    }
}
