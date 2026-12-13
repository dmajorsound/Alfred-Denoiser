// Alfred's sound engine: splits stereo audio into Signal, Noise (steady background) and Reverb (room tail)
// and mixes them back at the levels the user sets. With all three at 0 dB (and Enhance at 0) the output is the
// delayed input, and the three solos add up to it.
//
// Short-time spectra (Hann window, 4x overlap). Per frame:
//   room filter     a linear predictor per bin (RLS) takes out late reverb it can predict from the past (Voice mode)
//   noise estimate  a minimum tracker (adaptive) or a learned noise print, with noise/tonal/band thresholds
//   signal gain     log-spectral amplitude gain, signal presence smoothed in the cepstrum
//   reverb          a decay model per band that follows the tail under the sound
//   voice gate      pitch detection with look-ahead (Voice mode)
//   Enhance         a tone curve towards clean studio speech (Voice) or a fixed curve (SFX)
//
// The arithmetic is fixed: tests/dsp_regress checks every build against stored checksums, so renders stay bit-identical
// across versions.

#pragma once

#include <atomic>
#include <cstdint>
#include <vector>

class AlfredDsp
{
public:
    // Everything the user sets (the host parameters). the user sets (the host parameters)
    struct Params
    {
        double signalDb = 0, noiseDb = 0, reverbDb = 0; // -60 .. +24
        bool power = true;
        int solo = 0; // bits: 1 Signal, 2 Noise, 4 Reverb
        bool muteSignal = false, muteNoise = false, muteReverb = false;
        double noiseThrDb = 0, tonalThrDb = 0;   // -12 .. +12
        double bandThrDb[5] = { 0, 0, 0, 0, 0 }; // 20-120, 120-500, 500-2k, 2k-6k, 6k-20k Hz
        double enhance = 0;                      // 0 .. 100 %
        int delta = 0;                           // 0 none, 1 Signal, 2 Noise, 3 Reverb
        bool sfx = false;                        // Voice / SFX mode
        double preserve = 50;                    // Preserve Transients, 0 .. 100 %
        bool analyzer = false;                   // the interface wants the per-bin spectra
    };

    AlfredDsp();

    // ---- audio

    // (Re)builds everything for a sample rate; also what a new playback start does (see block)
    void prepare(double sampleRate);
    double sampleRate() const { return srate; }

    // Once per audio block, before the samples.
    //   playing           the host's transport is running
    //   enhanceByNetwork  a network does the enhancing, so the classic Enhance steps aside (always false since
    //                     0.55, when Restore and Sidon were removed)
    //   neuralVoice       the neural engine already delivers the voice
    void block(const Params& p, bool playing, bool enhanceByNetwork, bool neuralVoice);

    // One stereo sample in, one out (delayed by latency()).
    void processSample(double& left, double& right);

    // The delay in samples, reported to the host.
    int latency() const { return pdcDelay; }

    // The linear gain of the Noise part (the neural front uses it for what it took away)
    double noiseGain() const { return gA; }

    // ---- project state

    // The state as a list of floats. Loading keeps whatever an older project does not contain.
    void saveState(std::vector<float>& out);
    void loadState(const float* data, size_t n);

    // ---- shared with the interface
    // The interface reads these without a lock. They are only ever whole doubles, so the worst it sees is a value
    // from one frame earlier.

    // Set by the interface, picked up by the audio thread: learn a noise print, or drop it.
    std::atomic<bool> requestLearn{ false }, requestClear{ false };

    int printMode() const { return pmode; } // 0 adaptive, 1 listening, 2 learned print
    double voiceGate() const { return vv; } // 0..1, the voice gate
    double levelSignal() const { return lvS; }
    double levelNoise() const { return lvA; }
    double levelReverb() const { return lvR; }

    int bins() const { return nb; }
    int fftSize() const { return NL; }

    // Per bin: input, Signal, Noise, Reverb (smoothed power), the learned print, the Enhance curve (dB)
    const double* specIn() const { return dI.data(); }
    const double* specSignal() const { return dS.data(); }
    const double* specNoise() const { return dA.data(); }
    const double* specReverb() const { return dR.data(); }
    const double* noisePrint() const { return eff.data(); }
    const double* enhanceCurve() const { return enhc.data(); }
    double enhanceAmount() const { return enh_amt; }
    double enhanceLevel() const { return glev; }

    // How far the noise estimate is pushed above its mean (the interface uses it to draw the print).
    static constexpr double OSUB = 1.2;

private:
    // ---- the steps (see AlfredDsp.cpp for what each one does)
    void setup();
    void freshStart();
    void updateParams(const Params& p);
    void serveRequests();
    void frame();

    // ---- helpers for the noise estimate, Enhance and the room filter
    void tonalSlice(const double* src, double* dst, int k0, int cnt);
    double bandDb(double f) const;
    void steadyPrint(int k0, int cnt);
    void steadyAdapt(int k0, int cnt);
    void effRange(int k0, int cnt);
    void anzRange(int k0, int cnt);
    void buildProfile();
    void enhRebuild();
    void propSmooth(const double* src, double* dst, double rel, int wmin);
    void wpeReset();
    void wpeChan(double* f, double* h, double* g, double* pm, double* lv, double* lt, double* q, bool on, bool upd);

    // ---- settings
    Params par;                          // the parameters of the last block
    double srate = 48000;                // sample rate
    int NL = 2048, nb = 1025, hop = 512; // frame length (FFT size), number of bins, hop (NL / 4)
    double enhz = 0;                     // Hz per bin

    // ---- signal buffers (ring buffers of NL samples, spectra as interleaved re/im)
    std::vector<double> inL, inR;   // analysis input
    std::vector<double> outL, outR; // overlap-add output
    std::vector<double> win;        // Hann window
    std::vector<double> fL, fR;     // spectra of the current frame
    std::vector<double> cb;         // scratch spectrum for the cepstrum and the pitch search
    std::vector<double> qtmp;       // scratch for sorting a neighborhood (tonalSlice)
    std::vector<double> apwBuf;     // power per bin, summed over both channels ...
    double* apw = nullptr;          // ... seen through this pointer, with one mirrored guard bin on each side
    int pos = 0, hopc = 0;          // position in the ring buffers, samples since the last frame

    // ---- noise estimate
    std::vector<double> ars, cur, amin, sub;    // minimum tracker: smoothed power, minimum of this sub-window, of all
                                                // sub-windows, and the sub-window minima (SUBW x nb)
    std::vector<double> anz, anzs;              // adaptive estimate with thresholds, and the gliding copy that is used
    std::vector<double> prof, eff;              // learned noise print (average power), and with thresholds applied
    std::vector<double> lacc, lac1, lac2;       // while learning: sums of power, of one channel's power and its square
    std::vector<double> bwt;                    // band-threshold weight per bin
    std::vector<double> atw, ptw;               // how tonal each bin is (0..1): adaptive estimate, learned print
    std::vector<double> pst;                    // steadiness of the learned print per bin
    std::vector<double> am1, am2, acn;          // at the noise floor: mean power, mean square, number of frames
    bool pst_ok = false;                        // the print was long enough to judge steadiness
    int subv = 2, subc = 0, subi = 0;           // frames per sub-window, frames in this one, which sub-window
    int fcount = 0, fsil = 0, lcount = 0;       // frames tracked, frames since digital silence, frames learned
    bool wclosed = false;                       // the tracker has closed its first window
    int nbw = 2, jstep = 1, ajob = 0, pjob = 0; // tonal test: neighborhood, slice size, next slices (adaptive, print)
    double a_trk = 0, conf_inc = 0, c_slew = 0; // tracker smoothing, confidence gained per frame, glide of the estimate
    int pmode = 0;                              // 0 adaptive, 1 listening (learning), 2 learned print in use
    double lastKey = -9999;                     // the thresholds the estimates were built for
    bool needBuild = false;                     // rebuild the estimates on the next block

    // ---- signal gain (passes 1 and 2) and transients
    std::vector<double> ghp, gmp;         // last gain and last a-posteriori SNR, the memory of the a-priori SNR
    std::vector<double> zfa, zet;         // quick view of the a-priori SNR, combined view
    std::vector<double> cbar, cal, cac;   // smoothed cepstrum, its smoothing per quefrency now and at rest
    std::vector<double> gsm;              // signal gain per bin, after the release
    std::vector<double> csum, tmpa, tmpb; // running sums and scratch
    std::vector<double> bav, onk;         // hit detection: 60 ms average per band, hit strength per bin
    double ons = 0;                       // broadband hit strength
    double a_dd = 0, a_rel = 0, a_z = 0, c_eavg = 0; // per-frame smoothing: SNR memory, release, quick view, hits
    double ca_fast = 0, cnorm = 1;                   // fast cepstral smoothing, cepstrum scale (1 / NL)
    int cq0 = 1, cq1 = 1, cpw = 1;                   // pitch range in the cepstrum, width kept fast around the pitch
    bool cepi = false;                               // the smoothed cepstrum has a first value
    double zscale = 1, tsr = 1;                      // scale of the presence test, of the transient safety

    // ---- reverb model (pass 3)
    std::vector<double> psr, hist;     // smoothed spectrum of what is not noise, and its history (rvd frames)
    std::vector<double> kap, kph;      // decay per 50 ms and per frame, per bin
    std::vector<double> rvr, rvb, rho; // tail estimate, how strongly the room answers, reverb share (0..1)
    std::vector<double> pkr, rdh;      // peak hold, dry part of the last 4 frames
    int rvd = 1, rdi = 0, hwr = 0;     // frames per 50 ms, positions in rdh and hist
    double kapmin = 0, kapmax = 0, rvdi = 1, rvup = 1, rvdn = 1; // decay limits, 1 / rvd, learning steps
    double a_rv = 0, a_pk = 0; // release of the smoothed spectrum, decay of the peak hold

    // ---- room filter (WPE)
    std::vector<double> whl, whr;           // spectrum history per channel (WHN frames)
    std::vector<double> wgl, wgr;           // filter taps per bin
    std::vector<double> wpl, wpr;           // their inverse correlation matrices
    std::vector<double> wvl, wvr, wtl, wtr; // smoothed and long-term level of the dry sound
    std::vector<double> wql, wqr2;          // prediction of this frame (the late reverb), per channel
    std::vector<double> wbr, wbi, wqr, wqi; // scratch: past values, gain vector
    std::vector<double*> wtp;               // the past frames the filter listens to
    std::vector<double> wna;                // noise estimate per bin (the filter learns only well above it)
    int wk0 = 2, wk1 = 2, wn = 1;           // first and last bin, number of bins
    int whp = 0, wph = 0;                   // position in the history, update phase
    bool wmono = false;                     // both channels are the same (worked out once)

    // ---- voice detection, gate and look-ahead line (lk + 1 frames)
    std::vector<double> rgs, rrh, rpw;      // line: signal gain, reverb share, power
    std::vector<double> rgl, rgr, rql, rqr; // line: spectra and room predictions per channel
    std::vector<double> rvk, rto;           // line: voice active, hit strength
    std::vector<double> xdl, xdr;           // dry signal, delayed to match the output (for the Power switch)
    std::vector<double> tvx;                // voice-band amplitudes for the pitch search
    std::vector<double> indc;               // share of the steady-noise cut that works inside the voice, per bin
    int lk = 1, rw = 0, xlen = 0, xp = 0;   // line length and position, dry delay length and position
    int vhold = 0, vrel = 1;                // frames the gate holds and takes to close
    int kv0 = 1, kv1 = 1, vq0 = 1, vq1 = 1; // voice band (bins), pitch range (quefrency)
    int vdist = 100000, vrun = 0;           // frames since a voiced frame in the line, voiced frames in a row
    int vsince = 100000, vsust = 0;         // frames since a clear pitch, how long a voice may carry on without one
    double vv = 0;                          // the gate, 0..1
    double vprev = 0, vlag = 0, vact = 0;   // last frame voiced, its pitch lag, a voice is active

    // ---- Enhance (Voice mode works in ENB third-octave bands)
    std::vector<int> ebi;                // band of each bin
    std::vector<double> eacc, elt, ewid; // voice power per band this frame, long-term tone, bins per band
    std::vector<double> ecr, ecs, ENT;   // correction per band (raw, smoothed), target tone
    std::vector<double> enhc;            // the Enhance curve per bin (dB)
    int ecount = 0, emode = -1;          // voiced frames heard, mode the curve was built for
    double lsh = 0, llg = 0, glev = 0;   // level of the words: short-term power, long-term (dB), level correction (dB)

    // ---- output, meters, analyzer
    std::vector<double> dI, dS, dA, dR; // analyzer: input, Signal, Noise, Reverb (smoothed power per bin)
    double lvS = 0, lvA = 0, lvR = 0;   // meter levels of the three parts
    double onorm = 1;                   // overlap-add scale
    double bpc = 0, bp = 1, bpt = 1;    // Power switch, a 10 ms crossfade to the dry signal: speed, position, target
    int pdcDelay = 0;                   // latency in samples
    bool lastPlay = false;              // the host was playing in the last block
    bool ana = false, nvo = false;      // the analyzer is shown; the neural engine delivers the voice

    // ---- derived from the parameters
    double gS = 1, gA = 1, gR = 1;  // linear gains of Signal, Noise and Reverb (solo, mute and delta applied)
    bool gSd = false;               // Delta on Signal: the output is what the Signal gain takes away
    double enh_amt = 0;             // Enhance, 0..1
    bool mode_fx = false;           // SFX mode
    double rvt = 1;                 // voice gate hold, 0.25..1: the lower Reverb is set, the shorter it holds
    double tr_glob = 1, tr_loc = 0; // Preserve Transients: 0..100 % and 100..200 % of the knob, as 0..1
    double tr_frac = 0.5;           // how much of a hit is kept, from Preserve Transients
    double thn = 1, tht = 1;        // noise and tonal threshold as power factors
    bool enhByNetwork = false;      // a network does the enhancing (unused since 0.55)
};
