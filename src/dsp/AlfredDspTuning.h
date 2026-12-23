// The numbers that shape the sound of Alfred's engine, in one place. Every change here changes the sound, so it needs
// new checksums in tests/dsp_regress.txt (see AlfredDsp.cpp). The room filter and Enhance keep their own numbers in
// RoomFilter.cpp and EnhanceCurve.cpp.

#pragma once

#include <cmath>

namespace alfred_dsp
{
    inline const double BIG = std::pow(10.0, 30.0); // "no estimate yet"

    // ---------------------------------------------------------------------------------------------- noise estimate
    // Adaptive mode: a bin may stand this far above its neighborhood before it counts as a peak (a tone).
    constexpr double CAPM = 1.6;
    // The minimum tracker keeps the lowest level of SUBW sub-windows (together about two seconds).
    constexpr int SUBW = 8;
    // The tracked minimum lies below the mean of the noise; this factor (measured with white noise) brings it back.
    constexpr double BIAS = 2.89;
    // From the lower quartile of a neighborhood to the mean of the tracked minima.
    constexpr double PCTF = 1.19;
    // A learned noise print: the average that was measured, times this.
    constexpr double PBIAS = 1.5;

    // ---------------------------------------------------------------------------------------------- signal gain
    // Transient safety: it starts when a bin and its neighbors stand TSL0 times above the noise, and is complete at
    // TSL1 times.
    constexpr double TSL0 = 12;
    constexpr double TSL1 = 20;
    // The deepest cut of the noise part, as a logarithm of the gain (-40 dB).
    inline const double LOGGMIN = std::log(0.01);
    // Presence of signal: the ratio of the local to the wide average of the a-priori SNR, between ZMIN and ZMAX.
    constexpr double ZMIN = 0.1;
    constexpr double ZMAX = 0.316;
    // Seconds the gain takes to close again after a sound.
    constexpr double RELT = 0.02;
    // Seconds of memory in the signal-to-noise estimate (decision-directed).
    constexpr double DDT = 0.08;
    // 0.5 = log-spectral amplitude gain, 0 = Wiener gain.
    constexpr double LSAK = 0.5;
    // Weight of the quick view of the SNR against the slow, smoothed one.
    constexpr double ZFK = 2;
    // The most a bin may be judged "probably no signal".
    constexpr double QMAX = 0.95;

    // ---------------------------------------------------------------------------------------------- voice gate
    // Voice mode: seconds the gate looks ahead, holds after the last voice frame, and takes to close.
    constexpr double LOOKT = 0.064;
    constexpr double VHOLDT = 0.15;
    constexpr double VRELT = 0.25;
    // How clearly a pitch must show for a frame to count as voiced.
    constexpr double VTH = 0.33;
    // How far the 80 Hz - 3.5 kHz band must stand above the noise (power ratio) for a voiced frame (VSNR), and to
    // keep the gate open once a voice is there (VSNRH).
    constexpr double VSNR = 3;
    constexpr double VSNRH = 2.5;
    // Share of the steady-noise reduction that also works inside the voice: below 1 kHz (INDLO), above 3 kHz (INDHI).
    constexpr double INDLO = 0.7;
    constexpr double INDHI = 1.0;

    // ---------------------------------------------------------------------------------------------- reverb model
    // Why RVLEB (2026-11-30, 0.53 "better dereverb"): the late-reverb estimate from the decay learned per band. Test
    // set (3 synthetic rooms, T60 0.4-1.0 s, Reverb at -60 dB): reverb in pauses -1.6 -> -9.9 dB, SI-SDR +1.5 -> +3.0
    // dB.
    constexpr double RVMAX = 0.97; // the most of a bin the reverb part may claim
    constexpr double RVQ = 0.25;   // share of decaying frames in which its estimate may reach the sound itself
    constexpr double RVLR = 0.004; // how quickly it learns how strongly the room answers (per frame)
    constexpr double RVB0 = 0.02;  // the room answer it starts from
    constexpr double RVLEB = 0.5;  // the tail is at least this share of the sound 50 ms ago, faded by the band's decay

    // ---------------------------------------------------------------------------------------------- Enhance
    // Why ENHDRY (2026-11-30, 0.53 "closer Enhance"): Enhance should bring the voice closer, so at 100 % it also takes
    // the room down. Together with more body at 160 Hz and the low cut at 110 Hz, Bernd approved it by ear (A3 and film
    // dialog).
    constexpr double ENHDRY = 12; // at 100 % the Reverb part also comes down by this many dB (a closer voice)
} // namespace alfred_dsp
