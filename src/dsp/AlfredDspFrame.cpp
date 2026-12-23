// Alfred's sound engine: one frame of the short-time spectra, step by step. AlfredDsp.cpp holds the setup, the
// parameters, the audio loop and the project state; see AlfredDsp.h for the overview.
//
// The arithmetic is fixed, see the note at the top of AlfredDsp.cpp.

// Why a file of its own with one function per step (2026-12-23, Bernd's request to clean up): frame() was one function
// of 560 lines. The steps are the same and run in the same order; what one hands to the next can now be read in
// frame().

#include "AlfredDsp.h"
#include "AlfredDspTuning.h"
#include "DspMath.h"

#include <cstring>

using namespace alfred_dsp;

namespace
{
    // The exponential integral E1, used by the log-spectral amplitude gain (a series below 1, a rational
    // approximation above).
    double expint1(double v)
    {
        return v < 1 ? ((-std::log(v) - 0.5772156649) + (v - v * v * 0.25)) +
                           (v * v * v * 0.0555555556 - v * v * v * v * 0.0104166667)
                     : (std::exp(-v) / v) * ((v * v + 2.334733 * v + 0.250621) / (v * v + 3.330657 * v + 1.681534));
    }

    // The power of bin k of one channel.
    inline double binPower(const double* spec, int k)
    {
        return spec[2 * k] * spec[2 * k] + spec[2 * k + 1] * spec[2 * k + 1];
    }

    // A real, symmetric spectrum (or cepstrum): the upper half mirrors the lower one, nb bins of n.
    void mirrorReal(double* spec, int n, int nb)
    {
        for (int k = 1; k <= nb - 2; ++k)
        {
            const int j = (n - k) * 2;
            spec[j] = spec[2 * k];
            spec[j + 1] = 0;
        }
    }

    // The largest real value of spec between from and to (to not included).
    struct Peak
    {
        int at;
        double value;
    };
    Peak findPeak(const double* spec, int from, int to)
    {
        Peak p{ from, spec[2 * from] };
        for (int k = from; k < to; ++k)
            if (spec[2 * k] > p.value)
                p = { k, spec[2 * k] };
        return p;
    }
} // namespace

// Runs every hop (a quarter of the FFT size).
void AlfredDsp::frame()
{
    // 1. window and FFT both channels
    analyzeInput();

    // 2. room filter: take out the late reverb it can predict (Voice mode). It learns once the noise estimate is
    // trusted, with the noise estimate of the frame before.
    const bool learnRoom = tracking() && fcount * conf_inc >= 1;
    room.process(fL.data(), fR.data(), wna.data(), !mode_fx, learnRoom);

    // 3. noise estimate (adaptive tracker or learned print), learning a print while the ear listens
    const double total = sumPower();
    if (pmode == 1)
        learnPrint();
    trackNoise(total);
    detectHits();

    // 4. pass 1: a-priori SNR and the gain under "signal present"
    const VoiceBand band = estimateSnr();

    // 5. pass 2: is there signal at all? (smoothed in the cepstrum)
    smoothSnr();
    applyPresence();

    // 6. pass 3: the reverb model follows the room tail
    followReverb();

    // 7. voice detection, and the frame goes into the look-ahead line
    detectVoice(band);
    storeInLine(band);
    if (tracking())
    {
        fcount += 1;
        subc += 1;
    }
    if (subc >= subv)
        closeNoiseWindow();
    updateTonalWeights();

    // 8. synthesis of the oldest frame in the line: the three parts at their fader levels, Enhance, meters
    synthesize(updateGate());

    // 9. inverse FFT and overlap-add into the output buffer
    writeOutput();
}

// =====================================================================================================================
// Analysis and noise estimate
// =====================================================================================================================

// Windows the last NL input samples of both channels and takes their spectra (fL, fR).
void AlfredDsp::analyzeInput()
{
    const int m = NL - 1;
    for (int i = 0; i < NL; ++i)
    {
        const size_t j = 2 * (size_t)i, k = (size_t)((pos + i) & m);
        const double w = win[(size_t)i];
        fL[j] = flush(inL[k] * w);
        fL[j + 1] = 0;
        fR[j] = flush(inR[k] * w);
        fR[j + 1] = 0;
    }
    fft.forward(fL.data());
    fft.forward(fR.data());
}

// The power per bin of both channels together (apw), and its sum over all bins.
// One mask for both channels: it is built from the summed power, so the stereo image cannot wander.
double AlfredDsp::sumPower()
{
    const double* L = fL.data();
    const double* R = fR.data();
    double total = 0;
    for (int k = 0; k < nb; ++k)
    {
        const int j = k + k;
        const double pw = L[j] * L[j] + L[j + 1] * L[j + 1] + R[j] * R[j] + R[j + 1] * R[j + 1] + TINY;
        apw[k] = flush(pw);
        total += pw;
    }
    // a guard bin on each side (mirrored), so neighbors can be read at the edges
    apw[-1] = apw[1];
    apw[nb] = apw[nb - 2];
    return total;
}

// While the ear listens, the power of every bin is summed up for the noise print.
void AlfredDsp::learnPrint()
{
    for (int k = 0; k < nb; ++k)
    {
        const double pw = binPower(fL.data(), k);
        lacc[(size_t)k] = flush(lacc[(size_t)k] + apw[k]);
        lac1[(size_t)k] = flush(lac1[(size_t)k] + pw);
        lac2[(size_t)k] = flush(lac2[(size_t)k] + pw * pw);
    }
    lcount += 1;
}

// The minimum tracker follows the smoothed power of every bin. total: the power of the whole frame.
void AlfredDsp::trackNoise(double total)
{
    // steadiness of every bin while it sits at its noise floor (see steadyWeight)
    if (wclosed && fsil > 8)
    {
        for (int k = 0; k < nb; ++k)
        {
            const double pw = binPower(fL.data(), k);
            if (pw < 2 * BIAS * amin[(size_t)k])
            {
                am1[(size_t)k] = flush(am1[(size_t)k] + (pw - am1[(size_t)k]) * 0.0067);
                am2[(size_t)k] = flush(am2[(size_t)k] + (pw * pw - am2[(size_t)k]) * 0.0067);
                acn[(size_t)k] += 1;
            }
        }
    }

    // the tracker only looks at full frames of real signal: digital silence and the frames right after it
    // (or after a transport start) are left out
    fsil = total < (double)NL * NL * 0.0000000000004 ? 0 : fsil + 1;
    if (!tracking())
        return;

    // the first frame: start from an average over neighboring bins
    if (fcount == 0)
    {
        for (int k = 0; k < nb; ++k)
        {
            const int lo = std::max(0, k - 8), hi = std::min(nb - 1, k + 8);
            double s = 0;
            for (int i = lo; i <= hi; ++i)
                s += apw[i];
            ars[(size_t)k] = flush(s / (hi - lo + 1));
        }
    }
    for (int k = 0; k < nb; ++k)
    {
        const double s = a_trk * ars[(size_t)k] + (1 - a_trk) * apw[k];
        ars[(size_t)k] = flush(s);
        cur[(size_t)k] = flush(std::min(cur[(size_t)k], s));
    }
}

// A hit: the level jumps across most of the spectrum at once (every bin is compared, in a band around it, with its own
// last 60 ms). A voice starting to speak only jumps in part of the spectrum and does not count.
void AlfredDsp::detectHits()
{
    propSmooth(apw, tmpb.data(), 0.12, 8);
    if (fsil <= 8)
    {
        std::copy(tmpb.begin(), tmpb.end(), bav.begin());
        std::fill(onk.begin(), onk.end(), 0.0);
        ons = 0;
        return;
    }

    double jumping = 0; // bins that jump
    for (size_t k = 0; k < (size_t)nb; ++k)
    {
        const double x = tmpb[k] / (bav[k] + TINY);
        if (x > 1.6)
            jumping += 1;
        // per band: a clear jump of this band alone (a kick, a hi-hat) also counts, with Preserve Transients above
        // 50 %
        onk[k] = flush(std::max(onk[k] * 0.6, clamp01((x - 2.5) / 1.5) * tr_loc));
        bav[k] = flush(bav[k] + (tmpb[k] - bav[k]) * c_eavg);
    }
    ons = flush(std::max(ons * 0.6, clamp01((jumping / nb - tr_frac) / 0.3) * tr_glob));
}

// The minimum tracker closes a sub-window: the noise estimate becomes the lowest level of the last SUBW of them.
void AlfredDsp::closeNoiseWindow()
{
    subc = 0;
    double* closed = sub.data() + subi * nb;
    for (int k = 0; k < nb; ++k)
    {
        closed[k] = cur[(size_t)k];
        cur[(size_t)k] = ars[(size_t)k];
    }
    subi = (subi + 1) % SUBW;
    for (int k = 0; k < nb; ++k)
    {
        double c = sub[(size_t)k];
        for (int i = 1; i < SUBW; ++i)
            c = std::min(c, sub[(size_t)(i * nb + k)]);
        amin[(size_t)k] = c;
    }
    // the tonal weights of the new minimum follow over the next frames, a slice at a time
    ajob = 0;
    wclosed = true;
}

// Works on the next slice of bins of both noise estimates, as long as there is something left to do.
void AlfredDsp::updateTonalWeights()
{
    if (ajob < nb)
    {
        tonalSlice(amin.data(), atw.data(), ajob, jstep);
        steadyAdapt(ajob, jstep);
        anzRange(ajob, jstep);
        ajob += jstep;
    }
    if (pjob < nb)
    {
        tonalSlice(prof.data(), ptw.data(), pjob, jstep);
        if (pst_ok)
            steadyPrint(pjob, jstep);
        effRange(pjob, jstep);
        pjob += jstep;
    }
}

// =====================================================================================================================
// Signal gain
// =====================================================================================================================

// Pass 1: noise estimate per bin, a-priori SNR (decision-directed), gain under "signal present". Returns what the
// voice detection needs to know about the voice band.
AlfredDsp::VoiceBand AlfredDsp::estimateSnr()
{
    // until the tracker has closed its first window, its minimum has no bias to correct, and its estimate fades in
    // over the first 0.35 s
    const double bmc = wclosed ? BIAS : 1;
    const double conf = std::min(1.0, fcount * conf_inc);
    const bool printed = pmode == 2;
    double* C = cb.data();

    VoiceBand band;
    for (int k = 0; k < nb; ++k)
    {
        const size_t i = (size_t)k;
        const double pw = apw[k];

        // the adaptive estimate glides to its new value instead of stepping (the running minimum takes the same
        // thresholds as the estimate: noise threshold on the floor, tonal on the tones)
        const double tonal = atw[i];
        const double c = std::min(anz[i], bmc * cur[i] * (thn * (1 - tonal) + tht * tonal) * bwt[i]) * conf;
        anzs[i] = flush(anzs[i] + (c - anzs[i]) * c_slew);
        const double na = (printed ? eff[i] : anzs[i]) * OSUB + TINY;
        wna[i] = flush(na);

        const double q = pw / na;
        double xi = a_dd * ghp[i] * ghp[i] * gmp[i] + (1 - a_dd) * std::max(q - 1, 0.0);
        // transient safety: a bin that jumps far above the noise estimate, together with its neighbors, is let
        // through at once instead of waiting for the smoothed estimate
        const double around = (0.25 * apw[k - 1] + 0.5 * pw + 0.25 * apw[k + 1]) / na;
        if (around > TSL0)
            xi = std::max(xi, std::min(1.0, (around - TSL0) * tsr) * (q - 1));
        xi = std::max(xi, std::max(ons, onk[i]) * (q - 1));
        xi = std::max(xi, 0.001);

        const double v = q * (xi / (1 + xi));
        const double gh = std::min(1.0, xi / (1 + xi) * std::exp(LSAK * expint1(std::max(v, 0.00000001))));
        ghp[i] = flush(gh);
        gmp[i] = flush(std::min(q, 1000.0));
        if (k >= kv0 && k <= kv1)
        {
            const double a = flush(std::sqrt(std::max(pw - na, 0.0)));
            tvx[i] = a;
            band.amplitude += a;
            band.power += pw;
            band.noise += na;
        }
        zfa[i] = flush(a_z * zfa[i] + (1 - a_z) * xi);
        C[2 * k] = flush(std::log(std::max(q - 1, 0.00316)));
        C[2 * k + 1] = 0;
    }
    return band;
}

// Pass 2, first half: the instantaneous SNR is smoothed in the cepstrum. Its coarse shape and a pitch that is present
// follow quickly, everything else is averaged over about 200 ms. Stray bins of noise disappear in that average, so they
// are not taken for signal (that is what would chirp). Leaves the logarithm of the smoothed SNR in cb.
void AlfredDsp::smoothSnr()
{
    double* C = cb.data();
    mirrorReal(C, NL, nb);
    fft.forward(C);
    const Peak pitch = findPeak(C, cq0, cq1);
    const bool clearPitch = pitch.value * cnorm > 0.15;
    for (int k = 0; k < nb; ++k)
    {
        const size_t i = (size_t)k;
        const double c = C[2 * k] * cnorm;
        const double v = (clearPitch && std::abs(k - pitch.at) <= cpw) ? ca_fast : cac[i];
        cal[i] = flush(0.96 * cal[i] + 0.04 * v);
        cbar[i] = flush(cepi ? cbar[i] + (1 - cal[i]) * (c - cbar[i]) : c);
        C[2 * k] = cbar[i];
        C[2 * k + 1] = 0;
    }
    cepi = true;
    mirrorReal(C, NL, nb);
    fft.forward(C);
}

// Pass 2, second half: how probable signal is per bin, and from that the final gain (gsm).
void AlfredDsp::applyPresence()
{
    // signal is only taken as present where the slow, smoothed view and a quick view (30 ms) agree: the slow one
    // keeps stray noise bins out, the quick one closes again right after the sound ends
    const double* C = cb.data();
    double acc = 0;
    for (int k = 0; k < nb; ++k)
    {
        const double v = flush(std::min(std::exp(std::min(30.0, C[2 * k])) * 3, zfa[(size_t)k] * ZFK));
        zet[(size_t)k] = v;
        csum[(size_t)k] = flush(acc);
        acc += v;
    }
    csum[(size_t)nb] = flush(acc);

    // the average of that view over the bins k - w .. k + w, and how clearly it stands for signal (0..1)
    auto presence = [&](int k, int w)
    {
        const int lo = std::max(0, k - w), hi = std::min(nb - 1, k + w);
        const double mean = (csum[(size_t)hi + 1] - csum[(size_t)lo]) / (hi - lo + 1);
        return clamp01(std::log(mean / ZMIN + TINY) * zscale);
    };

    for (int k = 0; k < nb; ++k)
    {
        const size_t i = (size_t)k;
        const double local = presence(k, 2), wide = presence(k, std::max(8, (int)std::floor(k * 0.12)));
        const double q = std::min(QMAX, 1 - local * wide);
        const double xz = zet[i], v = gmp[i] * (xz / (1 + xz));
        const double pp =
            std::max(std::max(ons, onk[i]), 1 / (1 + q / (1 - q) * (1 + xz) * std::exp(-std::min(v, 50.0))));
        const double g = std::exp(pp * std::log(ghp[i] + TINY) + (1 - pp) * LOGGMIN);
        // the gain may open at once and closes over about 60 ms
        const double gsv = std::max(g, a_rel * gsm[i] + (1 - a_rel) * g);
        gsm[i] = flush(gsv);
        tmpa[i] = flush(gsv * gsv * apw[k]);
    }
}

// =====================================================================================================================
// Reverb and voice
// =====================================================================================================================

// Why a model of the tail (2026-11-23, 0.29): it replaced the earlier decay mask with its voiced/after-voice
// switch. Same reverb reduction in the bench, fewer artifacts and less damage to dry voices.
// Pass 3: looks at the smoothed spectrum of what is not noise, learns how slowly the room lets sound die away (per
// frequency) and how strongly it answers, and from that follows the tail under the sound (rho, its share per bin).
void AlfredDsp::followReverb()
{
    propSmooth(tmpa.data(), tmpb.data(), 0.08, 2);
    double* before = hist.data() + hwr * nb; // the spectrum 50 ms ago; the present one takes its place
    double* dry = rdh.data() + rdi * nb;     // the dry part 4 frames ago; likewise
    for (int k = 0; k < nb; ++k)
    {
        const size_t i = (size_t)k;
        const double px = tmpb[i];
        const double pp = psr[i];
        const double ps = flush(px > pp ? px : a_rv * pp + (1 - a_rv) * px);
        psr[i] = ps;
        const double pd = before[k];
        before[k] = ps;
        pkr[i] = flush(std::max(ps, a_pk * pkr[i]));

        // the sound dies away here: a step towards the decay that was seen
        const double q = ps / (pd + TINY);
        if (q < 0.95 && q > 0.03 && pd > 0.001 * pkr[i])
        {
            kap[i] = flush(std::max(kapmin, std::min(kapmax, kap[i] + (q > kap[i] ? 0.0034 : -0.0006))));
            kph[i] = flush(std::exp(std::log(kap[i]) * rvdi));
        }

        // the tail in this band is what is left of the tail one frame ago, plus the room's answer to the dry sound
        // of one window ago. It can never be more than the sound that is there.
        double xr = kph[i] * rvr[i] + rvb[i] * dry[k];
        // how strongly the room answers is learned while the sound dies away: the estimate may reach the sound
        // itself in only a share of those frames, so sound that ends drier than the room is left alone
        if (ps < pp && ps > 0.001 * pkr[i])
            rvb[i] = flush(std::max(0.0001, std::min(1.0, rvb[i] * (xr > ps ? rvdn : rvup))));
        // and at least what the room's decay leaves of the sound 50 ms ago (a late-reverb estimate of its own: it
        // catches the tail right after a word, before the model above has learned how strongly the room answers)
        xr = std::max(xr, RVLEB * kap[i] * pd);
        const double r = flush(std::min(xr, ps));
        rvr[i] = r;
        dry[k] = flush(ps - r);
        rho[i] = flush(std::min(RVMAX, r / (ps + TINY)));
    }
    hwr = (hwr + 1) % rvd;
    rdi = (rdi + 1) % 4;
}

// Is this frame voiced? The noise-reduced spectrum between 80 Hz and 3.5 kHz is searched for the regular ripple of a
// pitch (75 - 350 Hz). It counts when the ripple is clear, the band stands above the noise, and the pitch stays put
// over three frames. Steps, rustle, clicks and hum do not pass.
void AlfredDsp::detectVoice(const VoiceBand& band)
{
    double* C = cb.data();
    const double mean = band.amplitude / std::max(1, kv1 - kv0 + 1);
    for (int k = 0; k < nb; ++k)
    {
        C[2 * k] = flush((k >= kv0 && k <= kv1) ? tvx[(size_t)k] - mean : 0);
        C[2 * k + 1] = 0;
    }
    mirrorReal(C, NL, nb);
    fft.forward(C);
    const Peak pitch = findPeak(C, vq0, vq1);
    const bool voiced = pitch.value / (2 * band.amplitude + TINY) > VTH && band.power > VSNR * band.noise;
    vrun = (voiced && vprev && std::fabs(pitch.at - vlag) <= 0.08 * pitch.at) ? vrun + 1 : 0;
    vprev = voiced;
    vlag = pitch.at;
}

// Hands the frame to the look-ahead line: spectra, the two masks, and whether a voice is there.
void AlfredDsp::storeInLine(const VoiceBand& band)
{
    const size_t n = (size_t)nb, at = (size_t)rw * n, bytes = sizeof(double) * n;
    std::memcpy(rgs.data() + at, gsm.data(), bytes);
    std::memcpy(rrh.data() + at, rho.data(), bytes);
    std::memcpy(rpw.data() + at, apw, bytes);
    std::memcpy(rgl.data() + 2 * at, fL.data(), 2 * bytes);
    std::memcpy(rgr.data() + 2 * at, fR.data(), 2 * bytes);
    std::memcpy(rql.data() + 2 * at, room.prediction(0).data(), 2 * bytes);
    std::memcpy(rqr.data() + 2 * at, room.prediction(1).data(), 2 * bytes);

    // once a voice is there, the gate also stays open through its unvoiced and weaker stretches, as long as the band
    // keeps standing above the noise (for at most 0.6 s without a clear pitch)
    vsince = vrun >= 2 ? 0 : vsince + 1;
    vact = vrun >= 2 || (vact && vsince < vsust * rvt && band.power > VSNRH * band.noise);
    rvk[(size_t)rw] = vact ? 1 : 0;
    rto[(size_t)rw] = ons;
    rw = rw >= lk ? 0 : rw + 1;
}

// The voice gate for the oldest frame in the line (0..1). The voice decision for it already knows the frames after it,
// so the gate opens before the first voiced frame and unvoiced starts survive.
double AlfredDsp::updateGate()
{
    bool anyVoice = false;
    for (int k = 0; k <= lk; ++k)
        anyVoice = anyVoice || rvk[(size_t)k] > 0;
    vdist = anyVoice ? 0 : vdist + 1;
    const double vt = vdist <= vhold * rvt ? 1 : std::max(0.0, 1 - (vdist - vhold * rvt) / std::max(2.0, vrel * rvt));
    vv = mode_fx ? 1 : flush(vv + std::max(-1.0, std::min(0.5, vt - vv)));

    // a preserved hit passes the gate too; in Voice mode only when Preserve Transients is above 50 %
    return std::max(vv, rto[(size_t)rw] * (mode_fx ? 1 : tr_loc));
}

// =====================================================================================================================
// Synthesis
// =====================================================================================================================

// Mixes the oldest frame in the line: every bin is shared out between Signal, Noise and Reverb, and each part gets its
// fader's gain. gate: the voice gate for this frame. The result replaces the spectra in fL and fR.
void AlfredDsp::synthesize(double gate)
{
    double* L = fL.data();
    double* R = fR.data();

    // the frame: signal gain, reverb share, power, both spectra and both room predictions
    const double* gain = rgs.data() + rw * nb;
    const double* tail = rrh.data() + rw * nb;
    const double* power = rpw.data() + rw * nb;
    const double* specL = rgl.data() + rw * 2 * nb;
    const double* specR = rgr.data() + rw * 2 * nb;
    const double* roomL = rql.data() + rw * 2 * nb;
    const double* roomR = rqr.data() + rw * 2 * nb;

    // Voice mode goes easy on the spectrum while the voice sounds - unless a noise print was learned: then the noise
    // is known exactly and is taken out in full, under the voice too
    const bool fullCut = mode_fx || pmode == 2;

    // Why (2026-12-23, performance): with Enhance at 0 its gain is exactly 1 in every bin, so the exponential is
    // skipped. Same result, one of the costly functions per bin less.
    const double* tone = enhance.curve().data();
    const double wordDb = enhance.level();
    const bool enhancing = std::fabs(enh_amt) > 0 || std::fabs(wordDb) > 0;

    enhance.beginFrame();
    double sS = 0, sA = 0, sR = 0;
    for (int k = 0; k < nb; ++k)
    {
        const size_t i = (size_t)k;
        const double pw = power[k];

        // everything that is not voice is noise in Voice mode; inside the voice the spectral cut is gentler (a bin the
        // noise estimate holds a steady tone in - hum, a whine - is taken out in full under the voice too)
        // Why nvo (2026-11-25, 0.35 "cleaner neural voice"): the neural engine has already taken the voice out of the
        // noise, so what arrives here is all voice. The classic engine no longer looks for noise in it a second time;
        // with it, the output did not match the reference mix of network voice + rest, now it does.
        const double sv = nvo ? 1 : gate * (1 - (1 - gain[k]) * (fullCut ? 1 : std::max(indc[i], atw[i])));

        // Why the tail goes to Reverb (2026-11-30, 0.53 "better dereverb"): the tail after a word is room, so it
        // follows the Reverb fader instead of disappearing with the noise (before 0.53 it went to the Noise part as
        // soon as the voice gate closed). Known side effect: with Reverb at 0 dB the tail stays (0.5-1 dB more in
        // quiet parts of the student files).
        // three masks that always add up to 1: voice (mv), room (mr), noise (ma)
        const double mr = 1 - std::sqrt(1 - tail[k]);
        const double mv = sv * (1 - mr);
        const double ma = (1 - sv) * (1 - mr);

        // the gain of this bin: the Signal part with Enhance on top, plus the Reverb and Noise parts at their levels
        const double xe = enhancing ? std::exp((tone[k] * enh_amt + wordDb) * 0.1151292546) : 1;
        const double g = (gSd ? 1 - (1 - gS) * xe : gS * xe) * mv;
        const double gn = g + gR * mr + gA * ma;
        // what the room filter predicted belongs to the Reverb part - except for the share of the bin that is noise
        const double gq = gR + (gA - gR) * ma;

        // apply it to both channels; the upper half of the spectrum mirrors the lower one (real signal)
        const int j = 2 * k, mirror = (k > 0 && k < nb - 1) ? 2 * (NL - k) : -1;
        auto mix = [&](double* out, const double* spec, const double* late)
        {
            const double re = flush(spec[j] * gn + gq * late[j]), im = flush(spec[j + 1] * gn + gq * late[j + 1]);
            out[j] = re;
            out[j + 1] = im;
            if (mirror >= 0)
            {
                out[mirror] = re;
                out[mirror + 1] = flush(-im);
            }
        };
        mix(L, specL, roomL);
        mix(R, specR, roomR);
        enhance.addVoice(k, mv * mv * pw);

        // what each part carries, for the meters and (if shown) the analyzer
        const double late =
            roomL[j] * roomL[j] + roomL[j + 1] * roomL[j + 1] + roomR[j] * roomR[j] + roomR[j + 1] * roomR[j + 1];
        const double gm = gA * ma, gt = gR * mr;
        const double vS = g * g * pw;
        const double vA = gm * gm * (pw + late);
        const double vR = gt * gt * pw + gR * gR * (1 - ma) * (1 - ma) * late;
        sS += vS;
        sA += vA;
        sR += vR;
        if (ana)
        {
            dS[i] = flush(dS[i] + (vS - dS[i]) * 0.25);
            dA[i] = flush(dA[i] + (vA - dA[i]) * 0.25);
            dR[i] = flush(dR[i] + (vR - dR[i]) * 0.25);
            dI[i] = flush(dI[i] + (pw + (late - dI[i])) * 0.25);
        }
    }
    lvS = flush(lvS + (sS - lvS) * 0.3);
    lvA = flush(lvA + (sA - lvA) * 0.3);
    lvR = flush(lvR + (sR - lvR) * 0.3);

    // Enhance listens to the Signal part only while the voice gate is open. Its curve follows every 16 frames (about
    // 0.17 s), and at once when the mode changes.
    enhance.endFrame(!mode_fx && gate > 0.5, enh_amt);
    enhance.refresh((fcount & 15) == 0, mode_fx);
}

// Back to sound: inverse FFT, window again and add into the output (overlap-add).
void AlfredDsp::writeOutput()
{
    fft.inverse(fL.data());
    fft.inverse(fR.data());
    const int m = NL - 1;
    for (int i = 0; i < NL; ++i)
    {
        const size_t j = (size_t)((pos + i) & m), from = 2 * (size_t)i;
        const double w = win[(size_t)i] * onorm;
        outL[j] = flush(outL[j] + fL[from] * w);
        outR[j] = flush(outR[j] + fR[from] * w);
    }
}
