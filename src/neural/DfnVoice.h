// Real-time neural voice engine: DeepFilterNet3 (Hendrik Schröter et al., MIT / Apache-2.0) at 48 kHz, written
// out in plain C++ - no runtime library, the weights come from one file (tools/export_dfn3.py).
//
// The network looks at an ERB envelope of 32 bands and the lowest 96 bins in full. It answers with a gain per
// band and, for the lowest 96 bins, a deep filter over five frames (two of them ahead). Frame by frame with its
// own memory, so it runs on any block size and gives the same result every time.
//
// It returns two signals, time-aligned with each other and delayed by kLatency samples:
//   speech  the voice as the network hears it
//   dry     the unprocessed input

// Why DeepFilterNet3 in plain C++ (2026-11-26, 0.48): rebuilt from the official weights without a runtime library;
// about 12 times faster than real time on one core, 40 ms delay instead of 60, identical results for any block size. It
// replaced DPDFNet (0.31, run through ONNX Runtime), which was removed for good on 2026-12-10.
// Why it is the only engine in Voice mode (2026-12-13, 0.55, Bernd's decision): he found Voice mode without it unusable
// (strong artifacts). SFX keeps the classic engine because the network only knows speech.

#pragma once

#include <complex>
#include <map>
#include <memory>
#include <string>
#include <vector>

// The weights, shared by all instances.
class DfnModel
{
public:
    // reads a weight file; nullptr (and a message in error) when it is missing or not the expected file
    static std::shared_ptr<DfnModel> load(const std::string& path, std::string& error);

    // a tensor by its name in the original model, or an empty one
    const std::vector<float>& operator[](const std::string& name) const;

private:
    std::map<std::string, std::vector<float>> t; // name -> values
    static const std::vector<float> none;
};

// The network's state for one stream, one call per frame.
class DfnNet
{
public:
    explicit DfnNet(std::shared_ptr<DfnModel> m);
    void reset(); // forget everything heard so far

    // fe [32] ERB feature, fs [96] complex feature -> mask [32], coef [96 * 5] (deep filter, oldest tap first)
    void step(const float* fe, const std::complex<float>* fs, float* mask, std::complex<float>* coef);

    // ---- the layers' weights: pointers into the model, looked up once
    struct Conv // a depthwise convolution and a pointwise one behind it
    {
        const float *depth, *w, *b;
    };
    struct Gru
    {
        const float *w, *r, *b;
    };
    struct Skip // weights and bias (a scale per channel, or a plain convolution)
    {
        const float *w, *b;
    };

private:
    // the parts of a step, in their order
    void encodeErb(const float* fe);
    void encodeComplex(const std::complex<float>* fs);
    void embed();
    void decodeMask(float* mask);
    void decodeFilter(std::complex<float>* coef);

    std::shared_ptr<DfnModel> M; // keeps the weights alive

    Skip erbConv0{}, skip3{}, skip2{}, skip1{}, skip0{}, maskOut{};
    Conv erbConv1{}, erbConv2{}, erbConv3{}, dfConv0{}, dfConv1{}, up3{}, up2{}, up1{}, dfConvp{};
    Gru encGru{}, erbGru0{}, erbGru1{}, dfGru0{}, dfGru1{};
    const float *dfFcEmb = nullptr, *encIn = nullptr, *encOut = nullptr; // grouped linear layers
    const float *erbIn = nullptr, *erbOut = nullptr;
    const float *dfIn = nullptr, *dfSkip = nullptr, *dfOut = nullptr;

    // memory: the last two ERB frames, the last two complex frames, the last four outputs of the first complex
    // convolution, and the five GRU states (encoder, ERB decoder x2, deep-filter decoder x2)
    std::vector<float> pe, ps, pc, h[5];

    // scratch
    std::vector<float> e0, e1, e2, e3, t0, t1, d, c0, c1, emb, x, y, tmp, co, dd;
};

// The engine around the network: STFT, features, applying the answer, and the dry signal delayed to match.
class DfnVoice
{
public:
    // frame 20 ms, hop 10 ms, 481 bins, 32 ERB bands, deep filter on 96 bins with 5 taps, 2 of them ahead
    static constexpr int kN = 960, kHop = 480, kBins = 481, kErb = 32, kDf = 96, kOrder = 5, kAhead = 2;
    static constexpr int kLatency = 4 * kHop; // 40 ms at 48 kHz

    explicit DfnVoice(std::shared_ptr<DfnModel> m);
    void prepare(int numChannels); // 1 or 2
    void reset();

    // in: [channels][n]; speech and dry receive [channels][n]. active = false passes the dry signal as speech
    // (and spends nothing on the network).
    void process(const float* const* in, float* const* speech, float* const* dry, int n, bool active);

private:
    // one hop: slide the history, then (when active) its parts in their order
    void hop(bool active);
    void analyze();
    void applyAnswer();
    void synthesize();
    void resetNetwork();
    const std::complex<float>* pastSpectrum(int c, int age) const;

    // the 960-point FFT and the STFT steps around it
    static void fft(const std::complex<float>* x, int n, int stride, std::complex<float>* out,
                    const std::complex<float>* w);
    void forward(const float* frame, std::complex<float>* spec);
    void inverse(const std::complex<float>* spec, float* frame);

    DfnNet net;

    int channels = 1;
    int warm = 0;                       // hops the network has run since it came in
    static constexpr int kWarmHops = 6; // its voice is used after this many (its memory has filled by then)

    // STFT
    std::vector<float> window;                            // Vorbis window, as libDF
    std::vector<std::complex<float>> roots, rootsInverse; // FFT twiddles, forward and inverse
    std::vector<std::complex<float>> work, workOut;       // FFT scratch

    // ERB bands: the band of each bin, and the first bin of each band (plus the end)
    std::vector<int> bandOf;
    std::vector<int> bandEdge;

    // feature normalization: running mean level per band (dB), running mean magnitude per deep-filter bin
    std::vector<float> erbMean, dfUnit;

    struct Channel
    {
        std::vector<float> hist;       // the last frame of input (kN samples)
        std::vector<float> ola;        // overlap-add: the second half of the last output frame
        std::vector<float> inFifo;     // the hop being collected
        std::vector<float> speechFifo; // the hop being played out
        std::vector<float> dryDelay;   // the input delayed by kLatency
        int dryPos = 0;
        std::vector<std::complex<float>> X; // the newest spectrum
    };
    std::vector<Channel> ch;
    int fifoFill = 0; // position in the current hop

    // the last five spectra of each channel and of the middle (index channels)
    std::vector<std::vector<std::complex<float>>> past;
    int pastPos = 0;

    // per frame: the middle's spectrum, its cleaned version, the change between them, a channel's cleaned version, the
    // deep-filter taps
    std::vector<std::complex<float>> Xm, Ym, change, Yc, coef;
    std::vector<float> fe, mask, frame;  // ERB features, the network's band gains, an output frame
    std::vector<std::complex<float>> fs; // complex features
};
