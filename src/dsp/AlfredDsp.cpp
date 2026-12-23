// Alfred's sound engine - see AlfredDsp.h for what it does and in which order.
//
// A note on the arithmetic: every step is written in a fixed order, so renders stay identical to the last bit from
// version to version (tests/dsp_regress.cpp checks this on every build). Where a line has brackets that look
// unneeded, such as a + (b - c) or a * (b / c), they keep that order and must stay. Two further habits are kept on
// purpose:
//  - values that are stored drop denormals and inf/NaN (see flush), so silence never slows the processor down and a
//    broken value cannot spread;
//  - "equal" compares with a tolerance of 0.00001.
// Why the fixed order (2026-11-23, 0.27 port; 2026-11-28, 0.51 rewrite): the engine began as a JSFX and was ported so
// that it renders bit-identical to it (0.51: 416 of 416 test renders, 44.1/48/96 kHz, block sizes 64-4096). Keeping
// that order is what lets CI prove that a code change did not change the sound (job "Sound engine unchanged"). An
// intended sound change regenerates tests/dsp_regress.txt in the same commit.
#include "AlfredDsp.h"
#include "AlfredDspTuning.h"
#include "DspMath.h"

using namespace alfred_dsp;

namespace
{
    constexpr double PI = 3.141592653589793;

    // Decibels to a linear gain; -60 dB and below is silence.
    double db2g(double d)
    {
        return d <= -59.95 ? 0 : std::exp(d * 0.11512925464970229);
    }

    // A tone or noise? Noise jumps from frame to frame (its spread is about as large as its average), a hum holds its
    // level. m1, m2: average of the level and of its square. thr: spread / average below which it counts as a tone.
    // Returns 0 (noise) .. 1 (tone).
    double steadyWeight(double m1, double m2, double thr)
    {
        const double v = std::sqrt(std::max(0.0, m2 - m1 * m1)) / (m1 + TINY);
        return std::max(0.0, std::min(1.0, (thr - v) / 0.4));
    }

    // A soft step from 0 to 1 over a tenth of an octave around a band edge (lf and edge as log2 of the frequency).
    double bandStep(double lf, double edge)
    {
        return std::max(0.0, std::min(1.0, (lf - edge + 0.05) / 0.1));
    }
} // namespace

AlfredDsp::AlfredDsp()
{
    setup();
    updateParams(par);
}

// =====================================================================================================================
// Noise estimate helpers
// =====================================================================================================================

// How tonal is each bin of a noise estimate? Compares it with the lower quartile of its neighborhood (the smooth
// floor): 0 = part of the floor, 1 = a peak. Works on a slice of bins (k0, cnt), so the cost spreads over frames.
void AlfredDsp::tonalSlice(const double* src, double* dst, int k0, int cnt)
{
    for (int k = k0; k < std::min(nb, k0 + cnt); ++k)
    {
        const int w = std::min(nbw, std::max(2, (int)std::floor(k * 0.5)));
        const int lo = std::max(0, k - w), cw = std::min(nb - 1, k + w) - lo + 1;

        // sort the neighborhood (insertion sort: it is short) to find its lower quartile
        for (int i = 0; i < cw; ++i)
        {
            const double t = src[lo + i];
            int j = i;
            while (j > 0 && qtmp[(size_t)j - 1] > t)
            {
                qtmp[(size_t)j] = qtmp[(size_t)j - 1];
                j -= 1;
            }
            qtmp[(size_t)j] = t;
        }

        // above 1.5 times the floor a bin starts to count as tonal, at 3 times it is fully tonal
        const double base = std::min(src[k], qtmp[(size_t)std::floor(cw * 0.25)] * PCTF * CAPM) + TINY;
        dst[k] = flush(src[k] > 0.5 * BIG ? 0 : std::max(0.0, std::min(1.0, (src[k] / base - 1.5) / 1.5)));
    }
}

// The five band thresholds work on fixed ranges: 20-120 Hz, 120-500 Hz, 500 Hz-2 kHz, 2-6 kHz, 6-20 kHz. Each shifts
// the noise estimate in its range (dB); at the edges they cross over within a tenth of an octave.
double AlfredDsp::bandDb(double f) const
{
    const double lf = std::log(std::max(f, 1.0)) * 1.442695;
    const double* b = par.bandThrDb;
    return b[0] + (b[1] - b[0]) * bandStep(lf, 6.907) + (b[2] - b[1]) * bandStep(lf, 8.966) +
           (b[3] - b[2]) * bandStep(lf, 10.966) + (b[4] - b[3]) * bandStep(lf, 12.551);
}

// Learned print: the steadiness test joins the neighbor test (tonalSlice). A bin counts as a tone if either says so.
void AlfredDsp::steadyPrint(int k0, int cnt)
{
    for (int k = k0; k < std::min(nb, k0 + cnt); ++k)
    {
        ptw[(size_t)k] = flush(std::max(ptw[(size_t)k], pst[(size_t)k]));
    }
}

// Adaptive mode: the same, once a bin has been seen at its noise floor often enough (80 frames) to judge it.
void AlfredDsp::steadyAdapt(int k0, int cnt)
{
    for (int k = k0; k < std::min(nb, k0 + cnt); ++k)
    {
        if (acn[(size_t)k] >= 80)
            atw[(size_t)k] = flush(std::max(atw[(size_t)k], steadyWeight(am1[(size_t)k], am2[(size_t)k], 0.7)));
    }
}

// The noise estimates with the thresholds applied: the smooth floor times the noise threshold, the peaks (tones) times
// the tonal threshold, both times the band threshold.

// ... for the learned print
void AlfredDsp::effRange(int k0, int cnt)
{
    for (int k = k0; k < std::min(nb, k0 + cnt); ++k)
    {
        const double t = ptw[(size_t)k];
        eff[(size_t)k] = flush(prof[(size_t)k] * PBIAS * (thn * (1 - t) + tht * t) * bwt[(size_t)k]);
    }
}

// ... and for the adaptive estimate
void AlfredDsp::anzRange(int k0, int cnt)
{
    for (int k = k0; k < std::min(nb, k0 + cnt); ++k)
    {
        const double t = atw[(size_t)k];
        anz[(size_t)k] = flush(std::min(BIG, BIAS * amin[(size_t)k] * (thn * (1 - t) + tht * t) * bwt[(size_t)k]));
    }
}

// The thresholds have changed: the band weights and both estimates are worked out again for every bin.
void AlfredDsp::buildProfile()
{
    const double hz = srate / NL;
    for (int k = 0; k < nb; ++k)
        bwt[(size_t)k] = flush(std::exp(bandDb(k * hz) * 0.2302585093));
    effRange(0, nb);
    if (wclosed)
        anzRange(0, nb);
}
// Average over a neighborhood that grows with frequency (rel: its half width as a share of the bin number, wmin: the
// smallest half width). A running sum makes it cost the same for any width.
void AlfredDsp::propSmooth(const double* src, double* dst, double rel, int wmin)
{
    double acc = 0;
    for (int k = 0; k < nb; ++k)
    {
        csum[(size_t)k] = acc;
        acc += src[k];
    }
    csum[(size_t)nb] = acc;
    for (int k = 0; k < nb; ++k)
    {
        const int w = std::max(wmin, (int)std::floor(k * rel)), lo = std::max(0, k - w), hi = std::min(nb - 1, k + w);
        dst[k] = flush((csum[(size_t)hi + 1] - csum[(size_t)lo]) / (hi - lo + 1));
    }
}

// =====================================================================================================================
// Setup, parameters and the audio loop
// =====================================================================================================================

void AlfredDsp::prepare(double sampleRate)
{
    srate = sampleRate;
    setup();
}

// Sizes every buffer for the sample rate and sets everything back to its starting state. The FFT size grows with the
// rate, so a frame always covers about 43 ms.
//   keepPrint  the learned noise print and its steadiness stay (see freshStart)
void AlfredDsp::setup(bool keepPrint)
{
    NL = srate < 50000 ? 2048 : srate < 100000 ? 4096 : 8192;
    nb = NL / 2 + 1;
    hop = NL / 4;
    const double ht = hop / srate, frt = srate / hop, hz = srate / NL;
    const size_t N = (size_t)NL, B = (size_t)nb;

    // ---- signal buffers and spectra
    fft.prepare(NL);
    zero(qtmp, 512);
    zero(inL, N);
    zero(inR, N);
    zero(outL, N);
    zero(outR, N);
    zero(win, N);
    zero(fL, 2 * N);
    zero(fR, 2 * N);
    zero(cb, 2 * N);
    zero(cbar, B);
    zero(cal, B);
    zero(cac, B);
    zero(zfa, B);
    zero(apwBuf, B + 2);
    apw = apwBuf.data() + 1;

    // ---- noise estimate: minimum tracker, adaptive estimate, learned print, steadiness
    zero(ars, B);
    zero(cur, B);
    zero(amin, B);
    zero(sub, B * SUBW);
    zero(anz, B);
    zero(anzs, B);
    zero(lacc, B);
    zero(eff, B);
    zero(bwt, B);
    zero(atw, B);
    zero(ptw, B);
    zero(lac1, B);
    zero(lac2, B);
    zero(am1, B);
    zero(am2, B);
    zero(acn, B);
    if (!keepPrint)
    {
        zero(prof, B);
        zero(pst, B);
        pst_ok = false;
        pmode = 0;
    }

    // ---- signal gain and transient detection
    zero(ghp, B);
    zero(gmp, B);
    zero(zet, B);
    zero(csum, B + 2);
    zero(gsm, B);
    zero(tmpa, B);
    zero(tmpb, B);
    zero(bav, B);
    zero(onk, B);

    // ---- reverb model (rvd frames = 50 ms)
    rvd = std::max(1, (int)std::floor(0.05 * frt + 0.5));
    zero(psr, B);
    zero(hist, B * (size_t)rvd);
    zero(kap, B);
    zero(rho, B);
    zero(pkr, B);
    zero(kph, B);
    zero(rvr, B);
    zero(rvb, B);
    zero(rdh, B * 4);
    rdi = 0;

    // ---- Enhance and the room filter have their own state
    enhance.prepare(nb, hz);
    room.prepare(srate, NL);
    zero(wna, B);

    // ---- voice gate and its look-ahead line (lk frames); the dry signal is delayed to match
    lk = std::max(1, (int)std::floor(LOOKT * frt + 0.5));
    vhold = (int)std::floor(VHOLDT * frt + 0.5);
    vrel = std::max(1, (int)std::floor(VRELT * frt + 0.5));
    const size_t LK = (size_t)lk + 1;
    zero(rgs, B * LK);
    zero(rrh, B * LK);
    zero(rpw, B * LK);
    zero(tvx, B);
    zero(indc, B);
    zero(rgl, 2 * B * LK);
    zero(rgr, 2 * B * LK);
    zero(rql, 2 * B * LK);
    zero(rqr, 2 * B * LK);
    zero(rvk, LK + 1);
    zero(rto, LK + 1);
    xlen = lk * hop;
    zero(xdl, (size_t)xlen);
    zero(xdr, (size_t)xlen);
    xp = 0;

    // the voice band (80 Hz - 3.5 kHz) and the pitch range (75 - 350 Hz) the voice detection looks at
    kv0 = std::max(1, (int)std::ceil(80 / hz));
    kv1 = std::min(nb - 2, (int)std::floor(3500 / hz));
    vq0 = (int)std::floor(srate / 350);
    vq1 = std::min(nb - 1, (int)std::floor(srate / 75));
    rw = 0;
    vdist = 100000;
    vv = 0;
    vrun = 0;
    vprev = false;
    vlag = 0;
    vact = false;
    vsince = 100000;
    vsust = (int)std::floor(0.6 * frt);

    // ---- analyzer spectra
    zero(dI, B);
    zero(dS, B);
    zero(dA, B);
    zero(dR, B);

    // ---- starting values
    // Hann window (with 4x overlap, analysis and synthesis windows add up to 1.5 * NL; onorm takes that out)
    for (int i = 0; i < NL; ++i)
        win[(size_t)i] = 0.5 - 0.5 * std::cos(2 * PI * ((double)i / NL));

    // no noise estimate yet (BIG), gains open, and how much of the steady-noise cut works
    // inside the voice per bin (indc)
    for (int i = 0; i < nb; ++i)
    {
        cur[(size_t)i] = BIG;
        amin[(size_t)i] = BIG;
        anz[(size_t)i] = BIG;
        bwt[(size_t)i] = 1;
        ghp[(size_t)i] = 1;
        gmp[(size_t)i] = 1;
        gsm[(size_t)i] = 1;
        zet[(size_t)i] = 1;
        indc[(size_t)i] =
            INDLO +
            (INDHI - INDLO) * std::max(0.0, std::min(1.0, std::log(std::max(i * hz, 1.0) / 1000) / std::log(3.0)));
    }
    std::fill(sub.begin(), sub.end(), BIG);

    // reverb decay per rvd frames: allowed between a reverb time of 0.35 s and 3 s, starting at 0.7 s
    kapmin = std::exp(-2 * (6.908 / 0.35) * rvd * ht);
    kapmax = std::exp(-2 * (6.908 / 3) * rvd * ht);
    rvdi = 1.0 / rvd;
    rvup = 1 + RVLR;
    rvdn = 1 - RVLR * ((1 - RVQ) / RVQ);
    for (int i = 0; i < nb; ++i)
    {
        kap[(size_t)i] = std::exp(-2 * (6.908 / 0.7) * rvd * ht);
        kph[(size_t)i] = std::exp(std::log(kap[(size_t)i]) * rvdi);
        rvb[(size_t)i] = RVB0;
    }

    // ---- time constants (per frame) of the trackers and smoothers
    onorm = 1 / (1.5 * NL);
    a_trk = std::exp(-ht / 0.05);
    subv = std::max(2, (int)std::floor(0.25 * frt + 0.5));
    conf_inc = 1 / (0.35 * frt);
    c_slew = 1 - std::exp(-ht / 0.12);
    c_eavg = 1 - std::exp(-ht / 0.06);
    ons = 0;
    a_dd = std::exp(-ht / DDT);
    a_rel = std::exp(-ht / RELT);
    a_z = std::exp(-ht / 0.03);
    // cepstral smoothing: envelope (below 0.375 ms) and pitch fast, the middle medium, the fine structure slow
    ca_fast = std::exp(std::log(0.2) * (ht / 0.016));
    for (int i = 0; i < nb; ++i)
    {
        cac[(size_t)i] = i / srate < 0.000375 ? ca_fast
                         : i / srate < 0.0024 ? std::exp(std::log(0.4) * (ht / 0.016))
                                              : std::exp(std::log(0.92) * (ht / 0.016));
        cal[(size_t)i] = cac[(size_t)i];
    }

    // the pitch range the cepstral smoothing keeps fast (70 - 400 Hz)
    cq0 = (int)std::floor(srate / 400);
    cq1 = std::min(nb - 1, (int)std::floor(srate / 70));
    cpw = std::max(1, (int)std::floor(4 * (srate / 48000) + 0.5));
    cnorm = 1.0 / NL;
    cepi = false;
    zscale = 1 / std::log(ZMAX / ZMIN);
    tsr = 1 / (TSL1 - TSL0);
    a_rv = std::exp(-ht / 0.02);
    a_pk = std::exp(-ht / 2);

    // tonal test: neighborhood of +-280 Hz; the slices of work are sized to finish within one tracker window
    nbw = std::max(2, (int)std::floor(280.0 * (NL / srate) + 0.5));
    jstep = (int)std::ceil(nb / (double)std::max(1, subv - 4));
    ajob = nb;
    pjob = nb;

    // ---- counters, meters, power crossfade (10 ms) and the latency the host has to compensate
    pos = 0;
    hopc = 0;
    fcount = 0;
    fsil = 0;
    subc = 0;
    subi = 0;
    hwr = 0;
    wclosed = false;
    lcount = 0;
    lvS = 0;
    lvA = 0;
    lvR = 0;
    bpc = 1 - std::exp(-1 / (0.01 * srate));
    bp = par.power ? 1 : 0;
    pdcDelay = NL + lk * hop;
    lastKey = -9999;
}

// Why (2026-11-25, 0.32 "every playback starts from a clean state"): the same audio rendered from the same place should
// give exactly the same samples every time, which it did not while the engine remembered what it heard before. The
// learned noise print stays because the user set it on purpose.
// Playback starts: everything picked up by listening (noise floor, room, voice, tone) is forgotten, so the same
// audio played or rendered from the same place always gives exactly the same result. Only what the user set on
// purpose stays: the learned noise print.
void AlfredDsp::freshStart()
{
    // Why setup() leaves the print alone (2026-12-23, performance): it used to be copied aside and back, which
    // allocated memory in the audio thread at every start of playback.
    setup(true);

    // the thresholds are applied to the print again on the next block
    needBuild = true;
    pjob = 0;
}

// Everything the audio side derives from the parameters: the gains of the three parts (with solo, mute and delta),
// Enhance, the mode, how long the gate holds, Preserve Transients, and - when a threshold moved - the noise estimates.
void AlfredDsp::updateParams(const Params& p)
{
    par = p;
    const int so = p.solo, dl = p.delta;

    // ---- gains of the three parts
    if (dl > 0)
    {
        // Delta: only what this fader takes away from (or adds to) its part. Output + delta = the untouched part.
        gS = dl == 1 ? 1 - (p.muteSignal ? 0 : db2g(p.signalDb)) : 0;
        gA = dl == 2 ? 1 - (p.muteNoise ? 0 : db2g(p.noiseDb)) : 0;
        gR = dl == 3 ? 1 - (p.muteReverb ? 0 : db2g(p.reverbDb)) : 0;
        gSd = dl == 1;
    }
    else
    {
        gS = (so & 1) ? 1 : (so > 0 || p.muteSignal) ? 0 : db2g(p.signalDb);
        gA = (so & 2) ? 1 : (so > 0 || p.muteNoise) ? 0 : db2g(p.noiseDb);
        gR = (so & 4) ? 1 : (so > 0 || p.muteReverb) ? 0 : db2g(p.reverbDb);
        gSd = false;

        // Enhance brings the voice closer: in Voice mode it also takes the room down, up to ENHDRY dB at 100 %
        if (so == 0 && !p.sfx)
            gR *= std::exp(-ENHDRY * p.enhance * 0.01 * 0.11512925464970229);
    }

    // ---- power, Enhance, mode
    bpt = p.power ? 1 : 0;
    // Why there is no switch to a network here (2026-12-13, 0.55, Bernd's decision; removed 2026-12-23): until 0.54
    // Restore or Sidon could do the enhancing instead. They were not real time, and Restore was not good enough.
    enh_amt = p.enhance * 0.01;
    mode_fx = p.sfx;

    // how much shorter the gate holds on after the voice when Reverb is turned down: 1 at 0 dB, 0.56 at -10 dB, 0.25 at
    // the bottom
    rvt = std::max(0.25, std::min(1.0, std::sqrt(p.muteReverb ? 0 : db2g(std::min(p.reverbDb, 0.0)))));

    // Preserve Transients: up to 50 % the broadband hit detector comes in, above 50 % also single bands and a lower
    // trigger
    tr_glob = std::min(1.0, p.preserve * 0.02);
    tr_loc = std::max(0.0, p.preserve * 0.02 - 1);
    tr_frac = 0.5 - 0.2 * tr_loc;

    // ---- thresholds: a change is noticed through one number built from all seven, then the estimates are rebuilt
    const double* b = p.bandThrDb;
    const double key = p.noiseThrDb + p.tonalThrDb * 29 + b[0] * 841 + b[1] * 24389 + b[2] * 707281 + b[3] * 20511149 +
                       b[4] * 594823321;
    if (!same(key, lastKey) || needBuild)
    {
        lastKey = key;
        needBuild = false;
        thn = std::exp(p.noiseThrDb * 0.2302585093);
        tht = std::exp(p.tonalThrDb * 0.2302585093);
        buildProfile();
    }
}

// Learn / clear, asked for by the interface and carried out here on the audio side (so the buffers are never touched
// from two threads). Learn the first time: the ear starts listening (pmode 1). Learn again: the average of what it
// heard becomes the noise print (pmode 2) - or, after less than 4 frames, nothing changes and it goes back to adaptive.
void AlfredDsp::serveRequests()
{
    if (requestLearn.exchange(false))
    {
        if (pmode == 1)
        {
            if (lcount >= 4)
            {
                for (int k = 0; k < nb; ++k)
                {
                    prof[(size_t)k] = flush(lacc[(size_t)k] / lcount);
                    ptw[(size_t)k] = 0;
                    pst[(size_t)k] = flush(steadyWeight(lac1[(size_t)k] / lcount, lac2[(size_t)k] / lcount,
                                                        0.8 - 1.5 / std::sqrt((double)lcount)));
                }
                pst_ok = lcount >= 30; // a third of a second or more: enough frames to tell steady from jumping
                needBuild = true;
                pjob = 0;
                pmode = 2;
            }
            else
                pmode = 0;
        }
        else
        {
            // start listening with empty sums
            std::fill(lacc.begin(), lacc.end(), 0.0);
            std::fill(lac1.begin(), lac1.end(), 0.0);
            std::fill(lac2.begin(), lac2.end(), 0.0);
            lcount = 0;
            pmode = 1;
        }
    }

    // clear: back to the adaptive estimate (the print itself stays until the next learn overwrites it)
    if (requestClear.exchange(false))
        pmode = 0;
}

// Once per audio block, before its samples.
void AlfredDsp::block(const Params& p, bool playing, bool neuralVoice)
{
    // the analyzer averages its spectra only while the interface shows them
    ana = p.analyzer;
    nvo = neuralVoice && !p.sfx;

    serveRequests();
    updateParams(p);

    // a new playback or render starts from the same state every time (see freshStart)
    if (playing && !lastPlay)
        freshStart();
    lastPlay = playing;
}

// One stereo sample in, one out (delayed by latency()). The input goes into the analysis buffer; every hop a frame is
// worked out. The dry input is delayed by the same amount, so the power switch can crossfade between the two.
void AlfredDsp::processSample(double& left, double& right)
{
    // the dry signal, delayed by the look-ahead (the analysis buffer adds the rest of the latency)
    const double d0 = xdl[(size_t)xp], d1 = xdr[(size_t)xp];
    xdl[(size_t)xp] = inL[(size_t)pos];
    xdr[(size_t)xp] = inR[(size_t)pos];
    xp += 1;
    if (xp >= xlen)
        xp = 0;

    // the new sample in, the finished output sample out of the overlap-add buffer
    inL[(size_t)pos] = flush(left);
    inR[(size_t)pos] = flush(right);
    const double w0 = outL[(size_t)pos], w1 = outR[(size_t)pos];
    outL[(size_t)pos] = 0;
    outR[(size_t)pos] = 0;
    pos = (pos + 1) & (NL - 1);
    hopc += 1;
    if (hopc >= hop)
    {
        hopc = 0;
        frame();
    }

    // power: a 10 ms crossfade between the delayed dry signal and the processed one
    bp = flush(bp + (bpt - bp) * bpc);
    left = flush(d0 + (w0 - d0) * bp);
    right = flush(d1 + (w1 - d1) * bp);
}

// =====================================================================================================================
// Project state
// =====================================================================================================================

// The float stream every Alfred version has written, so older projects load unchanged:
//   FFT size, print mode, [the learned print], room filter size, [room filters, Enhance tone], [steadiness of the
//   print]
// Parts in brackets are only there when they apply. Saving also makes the Enhance curve rebuild on the next frame.
void AlfredDsp::saveState(std::vector<float>& out)
{
    out.clear();
    out.push_back((float)NL);
    const bool learned = pmode == 2;
    out.push_back(learned ? 2.0f : 0.0f);
    if (learned)
        for (int k = 0; k < nb; ++k)
            out.push_back((float)prof[(size_t)k]);
    // what was learned about the room and the voice travels with the project: the room filters and the long-term
    // tone Enhance works from. A project then starts with them instead of learning again for some seconds.
    out.push_back((float)room.bins());
    out.push_back((float)RoomFilter::kTaps);
    for (int c = 0; c < 2; ++c)
        for (double v : room.taps(c))
            out.push_back((float)v);
    out.push_back((float)enhance.framesHeard());
    for (double v : enhance.longTermTone())
        out.push_back((float)v);
    enhance.rebuildSoon();
    // the steadiness of the learned print (which bins are tones)
    out.push_back(pst_ok ? (float)NL : -1.0f);
    if (pst_ok)
        for (int k = 0; k < nb; ++k)
            out.push_back((float)pst[(size_t)k]);
}

// Reads what saveState wrote. Whatever is missing (an older project) or does not fit this sample rate is left as it
// is; the print is only taken when it was made at the same FFT size.
void AlfredDsp::loadState(const float* data, size_t n)
{
    size_t at = 0;
    auto next = [&](double& v)
    {
        if (at < n)
            v = (double)data[at++];
        else
            v = 0;
    };
    auto mem = [&](std::vector<double>& v, size_t count)
    {
        for (size_t i = 0; i < count && at < n; ++i)
            v[i] = (double)data[at++];
    };

    // the learned print
    double sn = 0, smode = 0;
    next(sn);
    next(smode);
    const bool learned = same(sn, NL) && same(smode, 2);
    if (learned)
        mem(prof, (size_t)nb);

    // room filters and the voice's long-term tone
    double sw = 0, sk = 0;
    next(sw);
    next(sk);
    if (same(sw, room.bins()) && same(sk, RoomFilter::kTaps))
    {
        mem(room.taps(0), room.taps(0).size());
        mem(room.taps(1), room.taps(1).size());
        double heard = 0;
        next(heard);
        enhance.setFramesHeard((int)heard);
        mem(enhance.longTermTone(), enhance.longTermTone().size());
        enhance.rebuildSoon();
    }

    // steadiness of the print
    double sp = 0;
    next(sp);
    if (same(sp, NL))
    {
        mem(pst, (size_t)nb);
        pst_ok = true;
    }
    else
        pst_ok = false;

    pmode = learned ? 2 : 0;
    needBuild = true;
    pjob = 0;
}