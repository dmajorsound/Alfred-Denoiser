// Alfred's interface: the bar that folds the spectrum away, the preset button on it, and the spectrum display.

#include "AlfredView.h"

#include "Presets.h"
#include "ViewUtil.h"

using namespace alfred_ui;

namespace
{
    constexpr double kLowest = 40; // the display's lowest frequency in Hz (the highest is 20 kHz)
}

// =====================================================================================================================
// The spectrum bar and the preset button
// =====================================================================================================================

// The bar above the display, with a triangle that points right (folded) or down (open), and its label. A click opens
// the spectrum or folds it away.
void AlfredView::drawSpectrumBar(Frame& f)
{
    Canvas& c = f.c;
    const Box bar{ sx, px(56), sw, px(18) };
    if (in(bar))
        hover = kSpectrumBar;
    if (in(presetButton()))
        hover = kPresetButton;

    const bool hot = hover == kSpectrumBar;
    const double r = std::max(3.0, px(8));
    c.color(cSURF);
    rrect(c, bar.x, bar.y, bar.w, bar.h, r, true);
    c.color(hot ? cTEXT : cBORD);
    rrect(c, bar.x, bar.y, bar.w, bar.h, r, false);

    c.color(hot ? cTEXT : cMUTED);
    const double tx = bar.x + px(13), ty = bar.y + bar.h * 0.5;
    if (f.folded)
        c.triangle(tx - 2.5 * usc, ty - 4 * usc, tx - 2.5 * usc, ty + 4 * usc, tx + 3 * usc, ty);
    else
        c.triangle(tx - 4 * usc, ty - 2.5 * usc, tx + 4 * usc, ty - 2.5 * usc, tx, ty + 3 * usc);
    c.font(kFontButton);
    c.textAt("Spectrum", bar.x + px(24), std::floor(bar.y + (bar.h - c.measure("Spectrum").h) / 2));

    drawPresetButton(f);
}

// Why (2026-12-13, 0.55): with the Neural and Enhance-model buttons gone, the preset button moved to the right end.
// The preset button at the right end of the bar; its menu opens below it (AlfredViewPanels.cpp). (Until 0.54 the
// Enhance model and Neural buttons sat to its right; since 0.55 Voice mode always runs the neural engine and Enhance
// is always the real-time one, so there is nothing left to switch.)
AlfredView::Box AlfredView::presetButton() const
{
    const double w = px(176), h = px(13);
    return { sx + sw - px(4) - w, px(56) + std::floor((px(18) - h) / 2), w, h };
}

// It shows the preset the values are now (or Custom), and a small arrow for its menu.
void AlfredView::drawPresetButton(Frame& f)
{
    Canvas& c = f.c;
    const Box b = presetButton();
    const bool hot = hover == kPresetButton || presets;
    const std::string name = f.preset >= 0 ? AlfredPresets::kList[f.preset].name : "Custom";
    const std::string label = "Preset: " + name;
    button(c, b, false, hot, c.measure(label).w > b.w - 30 * usc ? name : label);

    const double ax = b.x + b.w - px(12), ay = b.y + b.h * 0.5;
    c.color(hot ? cTEXT : cMUTED);
    c.triangle(ax - 3 * usc, ay - 1.5 * usc, ax + 3 * usc, ay - 1.5 * usc, ax, ay + 2 * usc);
}

// =====================================================================================================================
// The display
// =====================================================================================================================

// The display, when it is open: grid, curves, the Enhance tone curve, and the analyzer switch.
void AlfredView::drawSpectrum(Frame& f)
{
    Canvas& c = f.c;
    c.color(cSTAGE);
    c.rect(sx, sy, sw, sh);

    // the scales: power to dB (the window's gain taken out), and a log frequency axis
    const int NL = f.dsp.fftSize();
    const double srate = f.dsp.sampleRate(), highest = std::min(20000.0, srate * 0.5);
    unorm = 8.0 / ((double)NL * NL);
    flog = std::log(highest / kLowest);
    fb0 = kLowest * NL / srate;

    if (f.expert && isBand(hoverPrev))
        drawBandShade(c, highest);
    drawGrid(c);
    drawCurves(f);
    if (f.expert && f.param(pEnhance) > 0.5)
        drawEnhanceCurve(f);

    // the frame around the display
    c.color(cLINE);
    c.rect(sx, sy, sw, 1);
    c.rect(sx, sy + sh - 1, sw, 1);
    c.rect(sx, sy, 1, sh);
    c.rect(sx + sw - 1, sy, 1, sh);
    if (in(sx, sy, sw, sh))
        hover = kSpectrum;

    // analyzer on/off: a small switch in the bottom right corner of the display
    const double aw = px(72), ah = px(16);
    const Box sw1{ sx + sw - aw - px(6), sy + sh - ah - px(6), aw, ah };
    if (in(sw1))
        hover = kAnalyzer;
    c.font(kFontButton);
    c.color(cSTAGE);
    rrect(c, sw1.x, sw1.y, sw1.w, sw1.h, std::max(2.0, px(3)), true);
    button(c, sw1, f.analyzer, hover == kAnalyzer, "Analyzer");
}

// While a band threshold fader is under the mouse, its frequency range is shaded. highest: the display's upper end
// (Hz).
void AlfredView::drawBandShade(Canvas& c, double highest)
{
    const double edges[kBands + 1] = { kLowest, 120, 500, 2000, 6000, highest };
    const int band = hoverPrev - kFaderBand1;
    const double x0 = std::floor(sx + sw * std::log(edges[band] / kLowest) / flog);
    const double x1 = std::floor(sx + sw * std::log(std::min(edges[band + 1], highest) / kLowest) / flog);
    c.color(cACTO, 0.14);
    c.rect(x0, sy, x1 - x0, sh);
}

// The grid: three level lines, and frequency lines with labels (100, 1k and 10k stronger).
void AlfredView::drawGrid(Canvas& c)
{
    c.color(cLINE);
    for (int g = 1; g <= 3; ++g)
        c.rect(sx, std::floor(sy + sh * g / 4), sw, 1);

    static const struct
    {
        double freq;
        const char* label;
        bool strong;
    } marks[] = { { 50, "50", false },  { 100, "100", true },  { 200, "200", false }, { 500, "500", false },
                  { 1000, "1k", true }, { 2000, "2k", false }, { 5000, "5k", false }, { 10000, "10k", true } };
    c.font(kFontSmallNumber);
    for (const auto& m : marks)
    {
        const double gx = std::floor(sx + sw * std::log(m.freq / kLowest) / flog);
        if (gx >= sx + sw)
            continue;
        c.color(cLINE, m.strong ? 1 : 0.5);
        c.rect(gx, sy, 1, sh);
        c.color(cDIM);
        c.textAt(m.label, gx + 4 * usc, sy + 3 * usc);
    }
}

// The analyzer curves are the most drawing work of a frame: switched off, only the grid stays.
void AlfredView::drawCurves(Frame& f)
{
    Canvas& c = f.c;
    if (!f.analyzer)
    {
        c.font(kFontText);
        c.color(cDIM);
        const auto size = c.measure("Analyzer off");
        c.textAt("Analyzer off", std::floor(sx + (sw - size.w) / 2), std::floor(sy + sh / 2 - size.h / 2));
        return;
    }

    // the bin at every step, worked out once for all curves (until 2026-12-23 each curve did it for itself)
    const int n = (int)std::floor(sw / curveStep());
    curveBins.resize((size_t)n + 1);
    curveBins[0] = fb0;
    for (int i = 1; i <= n; ++i)
        curveBins[(size_t)i] = fb0 * std::exp(flog * i / n);

    const int nb = f.dsp.bins();
    curve(c, f.dsp.specNoise(), nb, cAMB, true, 1);
    curve(c, f.dsp.specReverb(), nb, cREV, true, 1);
    curve(c, f.dsp.specSignal(), nb, cSIG, true, 1);
    curve(c, f.dsp.specIn(), nb, cIN, false, 1);

    // on the Expert tab, the learned noise print as a line
    if (f.expert && f.printMode == 2)
        curve(c, f.dsp.noisePrint(), nb, cTEXT, false, AlfredDsp::OSUB);
}

// On the Expert tab with Enhance up: its tone curve, 0 dB in the middle, +-24 dB to the edges.
void AlfredView::drawEnhanceCurve(Frame& f)
{
    Canvas& c = f.c;
    c.color(cSIG, 0.9);
    const int n = (int)std::floor(sw / std::max(2.0, px(3))), nb = f.dsp.bins();
    const double* tone = f.dsp.enhanceCurve();
    const double amount = f.param(pEnhance) * 0.01, level = f.dsp.enhanceLevel();
    double lx = 0, ly = 0;
    for (int i = 0; i <= n; ++i)
    {
        const int k = std::min(nb - 1, iround(fb0 * std::exp(flog * i / n)));
        const double x = sx + sw * i / n;
        const double y = sy + sh * 0.5 - std::max(-22.0, std::min(22.0, tone[k] * amount + level)) * sh / 48;
        if (i > 0)
            c.line(lx, ly, x, y);
        lx = x;
        ly = y;
    }

    // its name on a small backing, so the curve never runs through the letters
    c.font(kFontHint);
    const auto size = c.measure("Enhance");
    const double tx = sx + sw - 52 * usc, ty = sy + sh * 0.5 - 13 * usc;
    c.color(cSTAGE, 0.9);
    c.rect(std::floor(tx - 3 * usc), std::floor(ty - 1 * usc), std::ceil(size.w + 6 * usc),
           std::ceil(size.h + 2 * usc));
    c.color(cSIG, 0.9);
    c.textAt("Enhance", tx, ty);
}

// =====================================================================================================================
// Curves
// =====================================================================================================================

// The value of a spectrum between the fractional bins b0 and b1. When the span is narrower than one bin
// (low frequencies on the log scale), the value is interpolated; when it is wider, the highest bin wins, so a
// narrow peak never disappears between two pixels.
double AlfredView::binValue(const double* arr, double b0, double b1, int nb) const
{
    int k = (int)std::floor(b0);
    if (b1 - b0 < 1)
    {
        const double fr = b0 - k;
        return arr[std::min(k, nb - 1)] * (1 - fr) + arr[std::min(k + 1, nb - 1)] * fr;
    }
    const int k1 = std::min((int)std::floor(b1), nb - 1);
    double m = 0;
    for (int n = std::max(1, k1 - k + 1); n > 0; --n, ++k)
        m = std::max(m, arr[std::min(k, nb - 1)]);
    return m;
}

// A power as a y position in the spectrum: -20 dB at the top, -100 dB at the bottom.
double AlfredView::specY(double p) const
{
    const double d = 10 * std::log10(p * unorm + TINY);
    return sy + clamp01((-20 - d) / 80) * sh;
}

// One spectrum curve across the width of the display, on a log frequency scale. fill adds a faint area under the
// curve. scale multiplies the power (to place a curve above or below another).
void AlfredView::curve(Canvas& c, const double* arr, int nb, int col, bool fill, double scale)
{
    const double st = curveStep(), bot = sy + sh;
    double lx = 0, ly = 0;
    for (size_t i = 0; i + 1 < curveBins.size(); ++i)
    {
        const double x = sx + (double)i * st;
        const double y = specY(binValue(arr, curveBins[i], curveBins[i + 1], nb) * scale);

        if (fill)
        {
            c.color(col, 0.16);
            c.rect(x, y, st, std::max(0.0, bot - y));
        }
        if (i > 0)
        {
            c.color(col, 1);
            c.line(lx, ly, x, y);
        }
        lx = x;
        ly = y;
    }
}
