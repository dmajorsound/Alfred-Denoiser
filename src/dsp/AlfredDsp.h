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
    // everything the user sets (the host parameters)
    struct Params
    {
        double signalDb = 0, noiseDb = 0, reverbDb = 0;      // -60 .. +24
        bool power = true;
        int solo = 0;                                        // bits: 1 Signal, 2 Noise, 4 Reverb
        bool muteSignal = false, muteNoise = false, muteReverb = false;
        double noiseThrDb = 0, tonalThrDb = 0;               // -12 .. +12
        double bandThrDb[5] = { 0, 0, 0, 0, 0 };             // 20-120, 120-500, 500-2k, 2k-6k, 6k-20k Hz
        double enhance = 0;                                  // 0 .. 100 %
        int delta = 0;                                       // 0 none, 1 Signal, 2 Noise, 3 Reverb
        bool sfx = false;                                    // Voice / SFX mode
        double preserve = 50;                                // Preserve Transients, 0 .. 100 %
        bool analyzer = false;                               // the interface wants the per-bin spectra
    };

    AlfredDsp();

    // (re)builds everything for a sample rate; also what a new playback start does (see block)
    void prepare(double sampleRate);
    double sampleRate() const { return srate; }

    // once per audio block, before the samples. playing: the host's transport; enhanceByNetwork: Restore/Sidon
    // does the enhancing (the classic Enhance steps aside); neuralVoice: the neural engine already delivers the voice
    void block(const Params& p, bool playing, bool enhanceByNetwork, bool neuralVoice);
    void processSample(double& left, double& right);

    int latency() const { return pdcDelay; }

    // the linear gain of the Noise part (the neural front uses it for what it took away)
    double noiseGain() const { return gA; }

    // project state as a list of floats; loading keeps what older projects do not contain
    void saveState(std::vector<float>& out);
    void loadState(const float* data, size_t n);

    // ---- shared with the interface (it reads these without a lock; they are only ever whole doubles)
    std::atomic<bool> requestLearn { false }, requestClear { false };
    int printMode() const { return pmode; }          // 0 adaptive, 1 listening, 2 learned print
    double voiceGate() const { return vv; }          // 0..1, the voice gate
    double levelSignal() const { return lvS; }
    double levelNoise() const { return lvA; }
    double levelReverb() const { return lvR; }
    int bins() const { return nb; }
    int fftSize() const { return NL; }
    // per bin: input, Signal, Noise, Reverb (smoothed power), the learned print, the Enhance curve (dB)
    const double* specIn() const { return dI.data(); }
    const double* specSignal() const { return dS.data(); }
    const double* specNoise() const { return dA.data(); }
    const double* specReverb() const { return dR.data(); }
    const double* noisePrint() const { return eff.data(); }
    const double* enhanceCurve() const { return enhc.data(); }
    double enhanceAmount() const { return enh_amt; }
    double enhanceLevel() const { return glev; }

    static constexpr double OSUB = 1.2;   // how far the noise estimate is pushed above its mean (the interface uses it)

private:
    void setup();
    void clearAudio();
    void freshStart();
    void updateParams(const Params& p);
    void serveRequests();
    void frame();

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
    Params par;
    double srate = 48000;
    int NL = 2048, nb = 1025, hop = 512;
    double enhz = 0;

    // ---- per-frame state and buffers (names as in the original script; see the comments where they are used)
    std::vector<double> qtmp, inL, inR, outL, outR, win, fL, fR, cb;
    std::vector<double> cbar, cal, cac, zfa;
    std::vector<double> apwBuf; double* apw = nullptr;      // power per bin, with one guard bin on each side
    std::vector<double> ars, cur, amin, sub, anz, anzs, prof, lacc, eff, bwt, atw, ptw;
    std::vector<double> lac1, lac2, pst, am1, am2, acn;
    std::vector<double> ghp, gmp, zet, csum, gsm, txi, tvv, tmpa, tmpb, bav, onk;
    std::vector<double> psr, hist, kap, rho, pkr, kph, rvr, rvb, rdh;
    std::vector<int> ebi;
    std::vector<double> eacc, elt, ewid, ecr, ecs, ENT, enhc, tvx, indc;
    std::vector<double> rgs, rrh, rpw, rgl, rgr, rvk, rto, rvs, xdl, xdr;
    std::vector<double> whl, whr, wgl, wgr, wpl, wpr, wvl, wvr, wtl, wtr;
    std::vector<double*> wtp; std::vector<double> wbr, wbi, wqr, wqi;
    std::vector<double> wna, wql, wqr2, rql, rqr;
    std::vector<double> dI, dS, dA, dR;

    bool pst_ok = false;
    int rvd = 1, rdi = 0, ecount = 0, emode = -1;
    double lsh = 0, llg = 0, glev = 0;
    int lk = 1, vhold = 0, vrel = 1, xlen = 0, xp = 0;
    int kv0 = 1, kv1 = 1, vq0 = 1, vq1 = 1;
    int rw = 0, vdist = 100000, vrun = 0, vsince = 100000, vsust = 0;
    double vv = 0, vprev = 0, vlag = 0, vact = 0;
    int wk0 = 2, wk1 = 2, wn = 1, whp = 0, wph = 0;
    bool wmono = false;
    double kapmin = 0, kapmax = 0, rvdi = 1, rvup = 1, rvdn = 1, onorm = 1;
    double a_trk = 0, conf_inc = 0, c_slew = 0, c_eavg = 0, ons = 0;
    int subv = 2;
    double a_dd = 0, a_rel = 0, a_z = 0, ca_fast = 0;
    int cq0 = 1, cq1 = 1, cpw = 1; double cnorm = 1; bool cepi = false;
    double zscale = 1, tsr = 1, a_rv = 0, a_rise = 0, a_pk = 0;
    int nbw = 2, jstep = 1, ajob = 0, pjob = 0;
    int pos = 0, hopc = 0, fcount = 0, fsil = 0, subc = 0, subi = 0, hwr = 0, lcount = 0;
    bool wclosed = false;
    double lvS = 0, lvA = 0, lvR = 0;
    double bpc = 0, bp = 1, bpt = 1;
    int pdcDelay = 0;
    int pmode = 0;
    double lastKey = -9999;
    bool needBuild = false;
    bool lastPlay = false;
    bool ana = false, nvo = false;

    // derived from the parameters
    double gS = 1, gA = 1, gR = 1; bool gSd = false;
    double enh_amt = 0; bool mode_fx = false; double rvt = 1;
    double tr_glob = 1, tr_loc = 0, tr_frac = 0.5, thn = 1, tht = 1;
    bool enhByNetwork = false;
};
