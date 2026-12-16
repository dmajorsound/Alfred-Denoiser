// Alfred's interface: drawing and input handling. See AlfredView.h for the overview.
//
// The file is laid out in the order a frame runs:
//   helpers         small drawing pieces (centered text, rounded rectangles, faders, buttons, icons)
//   the frame       theme and layout, header and tabs, the spectrum, the parts, the detail page, the footer,
//                   and at the end the mouse and keyboard
//
// All sizes are written for the window at 100 % (664 pixels wide) and multiplied by usc, the current scale.
// Positions are rounded down to whole pixels so lines stay sharp.

#include "AlfredView.h"

#include "../dsp/AlfredDsp.h"
#include "Presets.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

namespace
{
    constexpr double PI = 3.141592653589793;
    const double TINY = std::pow(10.0, -20.0); // keeps log10 away from zero

    // seconds on a steady clock (for double-clicks and blinking)
    double now()
    {
        using namespace std::chrono;
        return duration<double>(steady_clock::now().time_since_epoch()).count();
    }

    // rounds to the nearest whole number (halves go up)
    int iround(double v)
    {
        return (int)std::floor(v + 0.5);
    }

    // printf into a std::string (short texts only: up to 255 characters)
    std::string fmt(const char* f, ...)
    {
        char b[256];
        va_list ap;
        va_start(ap, f);
        std::vsnprintf(b, sizeof b, f, ap);
        va_end(ap);
        return b;
    }

    // The dmajorsound mark as two small bitmaps (1x and 2x screens). One string per pixel row, one hex digit per
    // pixel: its coverage from 0 (empty) to f (full), so the edges stay smooth.
    // clang-format off
    const char* kLogo1[] = {
        "0000007ffffeefffffdfd810",
        "0000008ffff84ffffc1fffe3",
        "0000008ffff84ffffb0ffffc",
        "0000008ffff84ffffb0fffff",
        "0000008ffff84ffffb0fffff",
        "0000008ffff84ffffb0fffff",
        "0000008ffff84ffffb0fffff",
        "0000008ffff8199996089998",
        "0015818ffff8000000000000",
        "05eff48ffff8000000000000",
        "4ffff48ffff8000000000000",
        "affff48ffff8000000000000",
        "bffff48ffff8000000000000",
        "9ffff48ffff8000000000000",
        "1cfff48ffff8000000000000",
        "017cfeeffff7000000000000" };
    const char* kLogo2[] = {
        "0000000000000bfffffffffffffffffffffffffec8400000",
        "0000000000001ffffffffffdbfffffffffffbdfffffd6000",
        "0000000000001ffffffffff209fffffffff902fffffffb10",
        "0000000000001ffffffffff108fffffffff800ffffffffb0",
        "0000000000001ffffffffff108fffffffff800fffffffff6",
        "0000000000001ffffffffff108fffffffff800fffffffffc",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff108fffffffff800ffffffffff",
        "0000000000001ffffffffff106fffffffff700cffffffffd",
        "0000000000001ffffffffff1002333333330001333333331",
        "0000000001001ffffffffff1000000000000000000000000",
        "0000038cff501ffffffffff1000000000000000000000000",
        "0002bfffff801ffffffffff1000000000000000000000000",
        "005effffff801ffffffffff1000000000000000000000000",
        "04ffffffff801ffffffffff1000000000000000000000000",
        "0dffffffff801ffffffffff1000000000000000000000000",
        "4fffffffff801ffffffffff1000000000000000000000000",
        "7fffffffff801ffffffffff1000000000000000000000000",
        "8fffffffff801ffffffffff1000000000000000000000000",
        "7fffffffff801ffffffffff1000000000000000000000000",
        "5fffffffff801ffffffffff1000000000000000000000000",
        "1effffffff801ffffffffff1000000000000000000000000",
        "05ffffffff801ffffffffff1000000000000000000000000",
        "005effffff901ffffffffff1000000000000000000000000",
        "0002affffffbdffffffffff1000000000000000000000000",
        "0000027bdfffffffffffffc0000000000000000000000000" };
    // clang-format on
    constexpr int kLogoW1 = 24, kLogoH1 = 16, kLogoW2 = 48, kLogoH2 = 32;

    // turns the hex rows into one coverage value (0..15) per pixel, row after row
    void decode(const char* const* rows, int h, std::vector<unsigned char>& out)
    {
        out.clear();
        for (int r = 0; r < h; ++r)
            for (const char* p = rows[r]; *p; ++p)
                out.push_back((unsigned char)(*p <= '9' ? *p - '0' : *p - 'a' + 10));
    }
} // namespace

// The view decodes the logo once; everything else is set up by the first frame.
AlfredView::AlfredView()
{
    decode(kLogo1, kLogoH1, logo1);
    decode(kLogo2, kLogoH2, logo2);
}

// =====================================================================================================================
// Helpers
// =====================================================================================================================

// Text centered on cx, its top at y.
void AlfredView::text(Canvas& c, const std::string& s, double cx, double y)
{
    double w = 0, h = 0;
    c.measure(s, w, h);
    c.x = std::floor(cx - w / 2);
    c.y = std::floor(y);
    c.text(s);
}

// A thick arc, drawn as several one-pixel arcs half a pixel apart. th: thickness in pixels.
void AlfredView::arcs(Canvas& c, double cx, double cy, double r, double a0, double a1, double th)
{
    const int n = std::max(1, (int)std::floor(th * 2));
    for (int k = 0; k < n; ++k)
        c.arc(cx, cy, r - k * 0.5, a0, a1);
}

// A rounded rectangle on whole pixels. Filled: two rectangles in a cross plus a circle in each corner.
void AlfredView::rrect(Canvas& c, double x, double y, double w, double h, double r, bool fill)
{
    x = std::floor(x);
    y = std::floor(y);
    w = std::floor(w);
    h = std::floor(h);
    r = std::floor(std::min(r, std::min(w, h) / 2));

    if (fill)
    {
        c.rect(x + r, y, w - 2 * r, h);
        c.rect(x, y + r, w, h - 2 * r);
        c.circle(x + r, y + r, r, true);
        c.circle(x + w - r - 1, y + r, r, true);
        c.circle(x + r, y + h - r - 1, r, true);
        c.circle(x + w - r - 1, y + h - r - 1, r, true);
    }
    else
        c.roundrect(x, y, w - 1, h - 1, r);
}

// The host parameter behind a fader id (see AlfredView.h).
int AlfredView::paramOf(int id)
{
    if (id >= 1 && id <= 3)
        return id;
    if (id == 40)
        return pNoiseThr;
    if (id == 41)
        return pTonalThr;
    if (id >= 50 && id <= 54)
        return pBand1 + (id - 50);
    if (id == 60)
        return pEnhance;
    return pPreserve;
}

// Sets a fader's value, kept inside its range, and tells the host.
void AlfredView::set(Host& h, int id, double v)
{
    v = std::max(minOf(id), std::min(maxOf(id), v));
    h.setParam(paramOf(id), v);
    h.touch(maskOf(id), false);
}

// The fader position 0..1 of the current value.
//   the three parts      0 dB in the middle, +24 dB at the top, -inf (stored as -60) at the bottom. Below 0 dB the
//                        scale is a square root, so the useful range near 0 dB gets most of the travel.
//   thresholds           -12 .. +12 dB, linear
//   Enhance, Preserve    0 .. 100 %, linear
double AlfredView::posOf(Host& h, int id) const
{
    const double v = get(h, id);
    return id >= 60   ? v / 100
           : id >= 40 ? (v + 12) / 24
           : v >= 0   ? 0.5 + v / 48
                      : 0.5 - 0.5 * std::sqrt(std::min(1.0, -v / 60));
}

// The value at fader position t: the exact inverse of posOf.
double AlfredView::valueAt(int id, double t)
{
    t = std::max(0.0, std::min(1.0, t));
    if (id >= 60)
        return t * 100;
    if (id >= 40)
        return t * 24 - 12;
    if (t >= 0.5)
        return (t - 0.5) * 48;
    const double u = (0.5 - t) * 2;
    return -60 * u * u;
}

// The value as the fader shows it: "50 %", "-inf dB", "0.0 dB", "+3.5 dB".
std::string AlfredView::valueText(Host& h, int id) const
{
    const double v = get(h, id);
    if (id >= 60)
        return fmt("%d %%", (int)std::floor(v + 0.5));
    if (id < 40 && v <= -59.95)
        return "-inf dB";
    if (std::fabs(v) < 0.05)
        return "0.0 dB";
    return fmt("%s%.1f dB", v > 0 ? "+" : "", v);
}

// Splits a text at spaces into lines that fit w pixels in the current font. A word that is wider than a line on its
// own gets a line of its own. Past maxLines the last line is cut and ends in "...".
std::vector<std::string> AlfredView::wrap(Canvas& c, const std::string& s, double w, int maxLines)
{
    std::vector<std::string> lines;
    std::string cur;
    size_t i = 0;
    bool cut = false;
    while (i < s.size())
    {
        // the next word, with the space in front of it when the line already has text
        const size_t j = s.find(' ', i);
        const std::string word = s.substr(i, j == std::string::npos ? std::string::npos : j - i);
        i = j == std::string::npos ? s.size() : j + 1;
        if (word.empty())
            continue;

        const std::string next = cur.empty() ? word : cur + " " + word;
        double tw = 0, th = 0;
        c.measure(next, tw, th);
        if (tw <= w || cur.empty())
            cur = next;
        else
        {
            lines.push_back(cur);
            cur = word;
            if ((int)lines.size() == maxLines)
            {
                cut = true;
                break;
            }
        }
    }
    if (!cut && !cur.empty())
        lines.push_back(cur);

    // too long: the last line loses words until it fits with "..."
    if (cut && !lines.empty())
    {
        std::string& last = lines.back();
        for (;;)
        {
            double tw = 0, th = 0;
            c.measure(last + " ...", tw, th);
            const size_t sp = last.rfind(' ');
            if (tw <= w || sp == std::string::npos)
                break;
            last.erase(sp);
        }
        last += " ...";
    }
    return lines;
}

// A vertical fader: a gray track, the travel from its rest position (0 dB, or 0 %) in the color col, small marks
// at the rest position, and the handle with a line across it. al < 1 draws it faded (a muted part).
void AlfredView::fader(Canvas& c, Host& h, int id, double cx, double y, double hgt, int col, double al, bool wide)
{
    const double t = posOf(h, id), t0 = id >= 60 ? 0 : 0.5;
    const double tw = std::max(2.0, std::floor((wide ? 4 : 3) * usc)), hw = std::floor((wide ? 30 : 20) * usc),
                 hh = std::floor((wide ? 12 : 9) * usc);
    const double hy = y + hgt * (1 - t), zy = y + hgt * (1 - t0); // handle and rest position

    // track, and the travel in color
    c.color(cHAIR);
    rrect(c, cx - tw / 2, y, tw, hgt, tw / 2, true);
    c.color(col, al);
    c.rect(std::floor(cx - tw / 2), std::floor(std::min(hy, zy)), tw, std::max(1.0, std::floor(std::fabs(hy - zy))));

    // marks at the rest position, left and right of the handle
    c.color(cDIM);
    c.rect(std::floor(cx - hw / 2 - 3 * usc), std::floor(zy), std::floor(3 * usc), 1);
    c.rect(std::floor(cx + hw / 2), std::floor(zy), std::floor(3 * usc), 1);

    // the handle
    c.color(cCTL, al < 1 ? 0.5 : 1);
    rrect(c, cx - hw / 2, hy - hh / 2, hw, hh, 3 * usc, true);
    c.color(cBG);
    c.rect(std::floor(cx - hw / 2 + 4 * usc), std::floor(hy), std::floor(hw - 8 * usc), 1);
}

// A pill-shaped switch with a label: filled in the active color when on, an outline when off.
void AlfredView::pill(Canvas& c, double x, double y, double w, double h, bool on, const std::string& s)
{
    if (on)
    {
        c.color(cACT);
        rrect(c, x, y, w, h, h / 2, true);
        c.color(cACTO);
        rrect(c, x, y, w, h, h / 2, false);
        c.color(cACTX);
    }
    else
    {
        c.color(cBORD);
        rrect(c, x, y, w, h, h / 2, false);
        c.color(cMUTED);
    }
    text(c, s, x + w / 2, y + h / 2 - 6 * usc);
}

// A tab that stands on the header line. The open one is taller, carries a frame and runs into the page below it.
void AlfredView::tab(Canvas& c, double x, double w, bool on, bool hot, const std::string& s)
{
    const double bot = std::floor(46 * usc), r = std::floor(6 * usc), b = std::max(1.0, std::floor(1.4 * usc));
    if (on)
    {
        const double ty = std::floor(15 * usc);
        c.color(cACTO);
        rrect(c, x, ty, w, bot - ty + r + 2, r, true);
        c.color(cBG);
        rrect(c, x + b, ty + b, w - 2 * b, bot - ty + r + 2, r - b, true);
        c.color(cTEXT);
    }
    else
    {
        const double ty = std::floor(19 * usc);
        c.color(hot ? cHAIR : cSURF);
        rrect(c, x, ty, w, bot - ty + r + 2, r, true);
        c.color(hot ? cTEXT : cMUTED);
    }
    text(c, s, x + w / 2, (on ? 24 : 26) * usc);
}

// A small rounded button: filled when on, an outline when off; hot = the mouse is over it.
void AlfredView::button(Canvas& c, double x, double y, double w, double h, bool on, bool hot, const std::string& s)
{
    const double r = std::max(3.0, std::floor(6 * usc));
    if (on)
    {
        c.color(cACT);
        rrect(c, x, y, w, h, r, true);
        c.color(cACTO);
        rrect(c, x, y, w, h, r, false);
        c.color(cACTX);
    }
    else
    {
        c.color(hot ? cTEXT : cBORD);
        rrect(c, x, y, w, h, r, false);
        c.color(hot ? cTEXT : cMUTED);
    }
    text(c, s, x + w / 2, y + h / 2 - 5.5 * usc);
}

// The dmajorsound mark, its right edge at rx, centered on cy, in the current color. On screens at 1.5x and more
// the 2x bitmap is used. Each pixel is a 1x1 rectangle at the pixel's coverage.
void AlfredView::logo(Canvas& c, double rx, double cy)
{
    const bool big = usc >= 1.5;
    const int w = big ? kLogoW2 : kLogoW1, h = big ? kLogoH2 : kLogoH1;
    const auto& m = big ? logo2 : logo1;
    const double x0 = std::floor(rx - w), y0 = std::floor(cy - h / 2.0);
    for (int r = 0; r < h; ++r)
        for (int col = 0; col < w; ++col)
        {
            const int v = m[(size_t)(r * w + col)];
            if (v > 0)
            {
                c.setAlpha(v / 15.0);
                c.rect(x0 + col, y0 + r, 1, 1);
            }
        }
}

// The brush icon of the Noise part (Alfred sweeps the noise away). It is drawn on an axis tilted by 45 degrees:
// a points up-right along the handle, b across it, and s is the size of one unit in pixels.
// brushQuad fills the quadrilateral from (a0, b0) to (a1, b1) on that axis.
void AlfredView::brushQuad(Canvas& c, double cx, double cy, double s, double a0, double b0, double a1, double b1)
{
    const double k = 0.7071 * s;
    const double x0 = cx + (a0 + b0) * k, y0 = cy + (b0 - a0) * k, x1 = cx + (a1 + b0) * k, y1 = cy + (b0 - a1) * k;
    const double x2 = cx + (a1 + b1) * k, y2 = cy + (b1 - a1) * k, x3 = cx + (a0 + b1) * k, y3 = cy + (b1 - a0) * k;
    c.triangle(x0, y0, x1, y1, x2, y2);
    c.triangle(x0, y0, x2, y2, x3, y3);
}

// The whole brush: handle, ferrule and bristles. The bristles are split into strands by two lines in the
// background color bg.
void AlfredView::brush(Canvas& c, double cx, double cy, double s, int bg)
{
    const double k = 0.7071 * s;
    brushQuad(c, cx, cy, s, 2, -0.9, 7.2, 0.9);          // handle
    c.circle(cx + 7.2 * k, cy - 7.2 * k, 0.9 * s, true); // its rounded end
    brushQuad(c, cx, cy, s, -0.4, -1.7, 1.4, 1.7);       // ferrule

    // bristles: widening a little toward the tip, split into strands
    c.triangle(cx + (-0.8 - 2) * k, cy + (-2 + 0.8) * k, cx + (-0.8 + 2) * k, cy + (2 + 0.8) * k, cx + (-6.4 + 2.5) * k,
               cy + (2.5 + 6.4) * k);
    c.triangle(cx + (-0.8 - 2) * k, cy + (-2 + 0.8) * k, cx + (-6.4 + 2.5) * k, cy + (2.5 + 6.4) * k,
               cx + (-6.4 - 2.5) * k, cy + (-2.5 + 6.4) * k);

    c.color(bg);
    for (int j = -1; j <= 1; j += 2)
        c.line(cx + (-2.2 + j * 0.9) * k, cy + (j * 0.9 + 2.2) * k, cx + (-6.6 + j * 1.15) * k,
               cy + (j * 1.15 + 6.6) * k);
}

// A small ear (the Delta listen buttons): outer rim, lobe and inner fold. th: line thickness in pixels.
void AlfredView::ear(Canvas& c, double cx, double cy, double r, double th)
{
    arcs(c, cx + r * 0.05, cy - r * 0.18, r * 0.62, -1.75, 2.15, th);
    arcs(c, cx + r * 0.02, cy + r * 0.42, r * 0.30, 1.55, 4.1, th);
    arcs(c, cx + r * 0.08, cy - r * 0.14, r * 0.30, -1.2, 2.5, th);
}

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
    return sy + std::max(0.0, std::min(1.0, (-20 - d) / 80)) * sh;
}

// One spectrum curve across the width of the spectrum, on a log frequency scale. Each step covers st pixels;
// fill adds a faint area under the curve. scale multiplies the power (to place a curve above or below another).
void AlfredView::curve(Canvas& c, const double* arr, int col, bool fill, double scale, int nb)
{
    const double st = std::max(1.0, std::floor(usc + 0.5));
    const int n = (int)std::floor(sw / st);
    const double bot = sy + sh;
    double b0 = fb0, lx = 0, ly = 0;

    for (int i = 0; i < n; ++i)
    {
        const double x = sx + i * st;
        const double b1 = fb0 * std::exp(flog * (i + 1) / n);
        const double y = specY(binValue(arr, b0, b1, nb) * scale);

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
        b0 = b1;
    }
}

// =====================================================================================================================
// The frame
// =====================================================================================================================

// Draws the whole window into c (gw x gh pixels) and handles the input. Each block below draws one area and, as it
// draws, marks the control under the mouse in hover. The click, drag and key handling at the end then acts on it.
void AlfredView::frame(Canvas& c, int gw, int gh, Input& input, Host& host, const Info& info, int layoutHeight)
{
    const AlfredDsp& dsp = host.dsp();

    // short ways to read a parameter, set one, and tell the host about a one-off change (a click on a switch)
    auto P = [&](int i)
    {
        return host.param(i);
    };
    auto setP = [&](int i, double v)
    {
        host.setParam(i, v);
    };
    auto touch = [&](int i)
    {
        host.touch((uint64_t)1 << (i - 1), false);
        host.touch((uint64_t)1 << (i - 1), true);
    };

    const double tNow = now();
    mx = input.mouseX;
    my = input.mouseY;
    const int cap = input.cap;

    // ---- theme: controls stay gray, only signals carry color
    const bool dark = P(pTheme) < 0.5;
    if (dark)
    {
        cBG = 0x1C1D1F;
        cSURF = 0x2A2C2F;
        cBORD = 0x4E5257;
        cTEXT = 0xECECEC;
        cMUTED = 0xA3A7AC;
        cLINE = 0x33363A;
        cHAIR = 0x44484D;
        cDIM = 0x767B81;
        cSTAGE = 0x161719;
        cACT = 0x8CC8F2;
        cACTX = 0x0F2638;
        cACTO = 0x8CC8F2;
        cCTL = 0xE4E5E9;
        cSIG = 0x8CC8F2;
        cAMB = 0xF0767A;
        cREV = 0xB9AEE6;
        cIN = 0xA7B4C4;
    }
    else
    {
        // Why (2026-11-28, 0.51 new look; Bernd's standing rule): light mode is pure white, never gray or beige (no "AI
        // look").
        cBG = 0xFFFFFF;
        cSURF = 0xF7F8F9;
        cBORD = 0xD3D7DC;
        cTEXT = 0x1E2124;
        cMUTED = 0x4F555B;
        cLINE = 0xEDEFF1;
        cHAIR = 0xDDE1E5;
        cDIM = 0x8C9298;
        cSTAGE = 0xFFFFFF;
        cACT = 0x8CC8F2;
        cACTX = 0x0F2638;
        cACTO = 0x3F8FCC;
        cCTL = 0x4F555B;
        cSIG = 0x3F8FCC;
        cAMB = 0xD24A50;
        cREV = 0x8578B8;
        cIN = 0x6A7580;
    }

    // ---- layout
    // adv: the Detail tab is open. fold: the spectrum is folded away (the default); a slim bar stands in its place
    // and the window holds only the controls.
    const bool adv = P(pView) >= 0.5;
    const bool fold = P(pSpectrum) < 0.5;

    // fix: the height of everything except the spectrum, at 100 %. The scale follows the window: as wide as it
    // fits, and as tall as it fits with at least 110 pixels of spectrum. The spectrum takes whatever height is left.
    const double fix = (adv ? 491 : 327) + (fold ? 14 : 22);
    const int layH = layoutHeight > 0 ? layoutHeight : gh;
    usc = std::max(0.5, std::min(gw / 664.0, layH / (fix + (fold ? 0 : 110))));
    const double shb = fold ? 0 : std::max(110.0, layH / usc - fix);

    // the height the window should have (240 pixels of spectrum when it is open), and a key the editor watches
    wantH = fix + (fold ? 0 : 240);
    wantK = 1 + (fold ? 1 : 0) + 2 * (adv ? 1 : 0);

    // the left edge: the layout is centered when the window is wider than it
    ox = std::floor((gw - 664 * usc) / 2 - 8 * usc);

    // ---- mouse buttons: what changed since the last frame
    const bool lb = (cap & 1) != 0, rb = (cap & 2) != 0;
    bool press = lb && !lbPrev;
    const bool release = !lb && lbPrev;
    const bool rpress = rb && !rbPrev;
    rbPrev = rb;

    // The control under the mouse, found while drawing (the last one drawn wins). The ids:
    //   1..3     the parts' faders            101..103  their values (click to type)
    //   4..6     solo        7..9 mute        10..12    delta
    //   20 power   21 Adaptive   22 the ear (noise print)   23 / 24 Basic / Expert tab   26 reset
    //   27 theme   28 / 29 Voice / SFX   30 spectrum   31 Analyzer   32 spectrum bar   (33 was Neural)
    //   34 update note   (35 was the Enhance model)   36 help   37..39 inside the help panel   99 outside it
    //   42 preset button   70..79 the entries of the preset menu   98 outside it
    //   43 error log note   44 "Error log" in the help panel   45..48 log panel buttons   49 inside it   96 outside
    //   40, 41, 50..54, 60, 61  the Expert faders (see AlfredView.h), 100 + id their values
    hover = 0;
    const bool on = P(pPower) >= 0.5;

    // ---- background and fonts
    c.color(cBG);
    c.rect(0, 0, gw, gh);

    // Why built-in fonts (2026-11-23 Liberation Sans; since 2026-11-28, 0.51, Mulish + Red Hat Mono, both OFL): the
    // layout is the same on Mac and Windows whatever fonts the system has.
    // Mulish for all text (semibold for headings), Red Hat Mono for numbers.
    //   1 the name "Alfred"   2 labels   3 small notes   4 part names   5 help title   6, 7 small headings
    //   8 hints   9 footer   10 the parts' values   11 small numbers
    c.defineFont(1, false, std::floor(21 * usc), true);
    c.defineFont(2, false, std::floor(12.5 * usc), false);
    c.defineFont(3, false, std::floor(11 * usc), false);
    c.defineFont(4, false, std::floor(14 * usc), true);
    c.defineFont(5, false, std::floor(15 * usc), true);
    c.defineFont(6, false, std::floor(11.5 * usc), true);
    c.defineFont(7, false, std::floor(11 * usc), true);
    c.defineFont(8, false, std::floor(10 * usc), false);
    c.defineFont(9, false, std::floor(10.5 * usc), false);
    c.defineFont(10, true, std::floor(15 * usc), false);
    c.defineFont(11, true, std::floor(10 * usc), false);

    // ---- header
    // Why (2026-11-26, 0.45 and 0.46): first the Alfred icon top left, then the bow tie alone as the mark, larger,
    // drawn as shapes.
    // the Alfred mark top left: the bow tie, drawn as shapes so it stays sharp at any size, with the blue dot in the
    // knot
    {
        const double cx = ox + 29 * usc, cy = 23 * usc, bw = 28 * usc, bh = 15 * usc, bk = bh * 0.18;
        c.color(cTEXT);
        // each wing is one triangle from the knot outwards (one shape, so no seam), the knot covers the middle
        c.triangle(cx, cy, cx - bw / 2, cy - bh / 2, cx - bw / 2, cy + bh / 2);
        c.triangle(cx, cy, cx + bw / 2, cy - bh / 2, cx + bw / 2, cy + bh / 2);
        rrect(c, cx - bk * 1.05, cy - bk * 1.05, bk * 2.1, bk * 2.1, bk * 0.35, true);
        c.color(0x4C93DC);
        c.circle(cx, cy, bk * 0.62, true);
    }
    // help: a "?" in a circle, left of the power button. A click opens the help panel with the manual link.
    {
        const double qx = std::floor(ox + 484 * usc), qy = std::floor(14 * usc) + std::floor(18 * usc) / 2,
                     qr = 9 * usc;
        if (inCircle(qx, qy, qr + 3 * usc))
            hover = 36;
        if (help || hover == 36)
        {
            c.color(cACT);
            c.circle(qx, qy, qr, true);
        }
        c.color(help || hover == 36 ? cACTO : cDIM);
        c.circle(qx, qy, qr, false);
        // on the light-blue circle the "?" is dark, so it stays readable
        if (help || hover == 36)
            c.color(cACTX);
        c.font(6);
        text(c, "?", qx, qy - 5.6 * usc);
    }

    // the power button (linked to the host's bypass) sits at the right, before Voice / SFX
    const double upy = std::floor(14 * usc) + std::floor(18 * usc) / 2;
    {
        const double px = std::floor(ox + 507 * usc), pr = 9 * usc;
        if (inCircle(px, upy, pr + 3 * usc))
            hover = 20;

        if (on)
        {
            c.color(cACT);
            c.circle(px, upy, pr, true);
        }
        c.color(on ? cACT : cDIM);
        c.circle(px, upy, pr, false);

        // the power symbol: an open circle with a stroke through the gap
        c.color(on ? cACTX : cDIM);
        arcs(c, px, upy, 4 * usc, 0.75, 5.53, 1.3 * usc);
        c.rect(std::floor(px - 0.65 * usc), std::floor(upy - 5.8 * usc), std::max(1.0, std::floor(1.4 * usc)),
               std::floor(5 * usc));
    }

    // the name and the line under it
    c.font(1);
    c.color(cTEXT);
    c.x = ox + 50 * usc;
    c.y = 8 * usc;
    c.text("Alfred");
    c.setAlpha(1);
    c.font(8);
    c.color(cMUTED);
    c.x = ox + 51 * usc;
    c.y = 30 * usc;
    c.text("A simple Denoiser at your Service");

    // height and top of the header buttons
    const double uph = std::floor(18 * usc), upy2 = std::floor(14 * usc);

    // theme: shows the mode it is in. Dark = a crescent moon, light = a sun, both drawn in outlines.
    {
        const double tx = std::floor(ox + 652 * usc), ty = std::floor(23 * usc), tr = 9 * usc;
        c.color(cTEXT);
        if (dark)
        {
            // the moon: a large arc, and a second arc that cuts the crescent out of it
            arcs(c, tx - 1.2 * usc, ty + 0.9 * usc, 7 * usc, 2.166, 5.977, 1.3 * usc);
            arcs(c, tx - 1.2 * usc + 3.69 * usc, ty + 0.9 * usc - 2.75 * usc, 7 * usc, 2.836, 5.307, 1.3 * usc);
        }
        else
        {
            // the sun: a circle and eight rays
            arcs(c, tx, ty, 4.2 * usc, 0, 6.2832, 1.3 * usc);
            for (int i = 0; i < 8; ++i)
            {
                const double a = i * 0.7854;
                c.line(tx + std::sin(a) * 6.4 * usc, ty - std::cos(a) * 6.4 * usc, tx + std::sin(a) * 9 * usc,
                       ty - std::cos(a) * 9 * usc);
            }
        }
        if (inCircle(tx, ty, tr + 3 * usc))
            hover = 27;
    }

    // mode, at the right: Voice (keeps the voice) or SFX (keeps any sound). The dot lights while a voice is detected.
    const bool sfx = P(pMode) >= 0.5;
    {
        const double x1 = std::floor(ox + 524 * usc), w1 = std::floor(56 * usc), x2 = std::floor(ox + 584 * usc),
                     w2 = std::floor(44 * usc);
        if (in(x1, upy2, w1, uph))
            hover = 28;
        if (in(x2, upy2, w2, uph))
            hover = 29;
        c.font(7);
        button(c, x1, upy2, w1, uph, !sfx, hover == 28, "    Voice");
        button(c, x2, upy2, w2, uph, sfx, hover == 29, "SFX");
        // on the light-blue button: dark while a voice is detected, a soft blue otherwise
        c.color(!sfx ? ((on && dsp.voiceGate() > 0.5) ? cACTX : 0x5C8DB2) : cDIM);
        c.circle(x1 + std::floor(10 * usc), upy2 + std::floor(uph / 2), std::max(2.0, 2.5 * usc), true);
    }

    // view: two tabs on the header line. Basic is what a new instance opens with.
    {
        c.font(6);
        const double vx = std::floor(ox + 208 * usc), vw = std::floor(70 * usc), vx2 = std::floor(ox + 282 * usc),
                     vw2 = std::floor(76 * usc);
        const double ty2 = std::floor(15 * usc), th = std::floor(46 * usc) - ty2;
        if (in(vx, ty2, vw, th))
            hover = 23;
        if (in(vx2, ty2, vw2, th))
            hover = 24;
        tab(c, vx, vw, !adv, hover == 23, "Basic");
        tab(c, vx2, vw2, adv, hover == 24, "Expert");
        // everything of the tabs below the header line is cut off, then the line, open under the tab that is showing
        c.color(cBG);
        c.rect(vx - 2, std::floor(46 * usc), vx2 + vw2 - vx + 4, std::floor(10 * usc));
        c.color(dark ? cHAIR : cBORD);
        c.rect(ox, std::floor(46 * usc), std::floor(680 * usc), 1);
        c.color(cBG);
        const double b = std::max(1.0, std::floor(1.4 * usc));
        if (adv)
            c.rect(vx2 + b, std::floor(46 * usc), vw2 - 2 * b, 1);
        else
            c.rect(vx + b, std::floor(46 * usc), vw - 2 * b, 1);
    }

    // ---- the bar that folds the spectrum away or opens it
    sx = std::floor(ox + 16 * usc);
    sw = std::floor(648 * usc);
    const double fby = std::floor(56 * usc), fbh = std::floor(18 * usc);
    if (in(sx, fby, sw, fbh))
        hover = 32;

    // Why (2026-12-13, 0.55): with the Neural and Enhance-model buttons gone, the preset button moved to the right end.
    // the preset button at the right end of the bar; its menu opens below it. (Until 0.54 the Enhance model and
    // Neural buttons sat to its right; since 0.55 Voice mode always runs the neural engine and Enhance is always
    // the real-time one, so there is nothing left to switch.)
    const double nbh = std::floor(13 * usc), nby = fby + std::floor((fbh - nbh) / 2);
    const double pbw = std::floor(176 * usc), pbx = sx + sw - std::floor(4 * usc) - pbw;
    if (in(pbx, nby, pbw, nbh))
        hover = 42;
    const double pmw = std::max(pbw, std::floor(196 * usc)), pmr = std::floor(20 * usc), pmp = std::floor(6 * usc),
                 pmx = pbx + pbw - pmw, pmy = nby + nbh + std::floor(4 * usc),
                 pmh = pmr * AlfredPresets::kCount + 2 * pmp;
    const int presetNow = AlfredPresets::current(P);

    // the update note is drawn with the footer, further down; its place is known from the frame before
    if (info.update && upW > 0 && in(upX, upY, upW, upH))
        hover = 34;
    // right-click on it: the menu (download only, the download folder, what's new)
    if (hover == 34 && rpress && !help)
        host.updateMenu();
    // the error log note sits in the footer too
    if (info.logUnseen > 0 && lgW > 0 && in(lgX, lgY, lgW, lgH))
        hover = 43;

    // the bar itself, with a triangle that points right (folded) or down (open), and its label
    c.color(cSURF);
    rrect(c, sx, fby, sw, fbh, std::max(3.0, std::floor(8 * usc)), true);
    c.color(hover == 32 ? cTEXT : cBORD);
    rrect(c, sx, fby, sw, fbh, std::max(3.0, std::floor(8 * usc)), false);
    c.color(hover == 32 ? cTEXT : cMUTED);
    {
        const double fcx = sx + std::floor(13 * usc), fcc = fby + fbh * 0.5;
        if (fold)
            c.triangle(fcx - 2.5 * usc, fcc - 4 * usc, fcx - 2.5 * usc, fcc + 4 * usc, fcx + 3 * usc, fcc);
        else
            c.triangle(fcx - 4 * usc, fcc - 2.5 * usc, fcx + 4 * usc, fcc - 2.5 * usc, fcx, fcc + 3 * usc);
        c.font(7);
        double w = 0, t = 0;
        c.measure("Spectrum", w, t);
        c.x = sx + std::floor(24 * usc);
        c.y = std::floor(fby + (fbh - t) / 2);
        c.text("Spectrum");
    }

    // the preset button: the preset the values are now (or Custom), and a small arrow for its menu
    {
        const std::string name = presetNow >= 0 ? AlfredPresets::kList[presetNow].name : "Custom";
        std::string label = "Preset: " + name;
        double tw = 0, th = 0;
        c.measure(label, tw, th);
        if (tw > pbw - 30 * usc)
            label = name;
        const bool hot = hover == 42 || presets;
        button(c, pbx, nby, pbw, nbh, false, hot, label);
        const double ax = pbx + pbw - std::floor(12 * usc), ay = nby + nbh * 0.5;
        c.color(hot ? cTEXT : cMUTED);
        c.triangle(ax - 3 * usc, ay - 1.5 * usc, ax + 3 * usc, ay - 1.5 * usc, ax, ay + 2 * usc);
    }

    // ---- spectrum (only when it is open)
    sy = std::floor(78 * usc);
    sh = std::floor(shb * usc);
    const bool ana = P(pAnalyzer) >= 0.5;
    if (!fold)
    {
        const int NL = dsp.fftSize(), nb = dsp.bins();
        const double srate = dsp.sampleRate();
        c.color(cSTAGE);
        c.rect(sx, sy, sw, sh);

        // the scales: power to dB (the window's gain taken out), and a log frequency axis from 40 Hz
        unorm = 8.0 / ((double)NL * NL);
        const double fmin = 40, fmax = std::min(20000.0, srate * 0.5);
        flog = std::log(fmax / fmin);
        fb0 = fmin * NL / srate;

        // while a band threshold fader is under the mouse, its frequency range is shaded
        if (adv && hoverPrev >= 50 && hoverPrev <= 54)
        {
            const double edges[6] = { fmin, 120, 500, 2000, 6000, fmax };
            const double b0 = edges[hoverPrev - 50], b1 = edges[hoverPrev - 49];
            const double x0 = std::floor(sx + sw * std::log(b0 / fmin) / flog),
                         x1 = std::floor(sx + sw * std::log(std::min(b1, fmax) / fmin) / flog);
            c.color(cACTO, 0.14);
            c.rect(x0, sy, x1 - x0, sh);
        }

        // the grid: three level lines, and frequency lines with labels (100, 1k and 10k stronger)
        c.font(11);
        for (int g = 1; g <= 3; ++g)
        {
            c.color(cLINE);
            c.rect(sx, std::floor(sy + sh * g / 4), sw, 1);
        }
        const double freqs[8] = { 50, 100, 200, 500, 1000, 2000, 5000, 10000 };
        const char* labels[8] = { "50", "100", "200", "500", "1k", "2k", "5k", "10k" };
        for (int g = 0; g < 8; ++g)
        {
            const double gx = std::floor(sx + sw * std::log(freqs[g] / fmin) / flog);
            if (gx >= sx + sw)
                continue;
            c.color(cLINE, (g == 1 || g == 4 || g == 7) ? 1 : 0.5);
            c.rect(gx, sy, 1, sh);
            c.color(cDIM);
            c.x = gx + 4 * usc;
            c.y = sy + 3 * usc;
            c.text(labels[g]);
        }

        // the analyzer curves are the most drawing work of a frame: switched off, only the grid stays
        if (ana)
        {
            curve(c, dsp.specNoise(), cAMB, true, 1, nb);
            curve(c, dsp.specReverb(), cREV, true, 1, nb);
            curve(c, dsp.specSignal(), cSIG, true, 1, nb);
            curve(c, dsp.specIn(), cIN, false, 1, nb);

            // on the Expert tab, the learned noise print as a line
            if (adv && dsp.printMode() == 2)
                curve(c, dsp.noisePrint(), cTEXT, false, AlfredDsp::OSUB, nb);
        }
        else
        {
            c.font(2);
            c.color(cDIM);
            double w = 0, h = 0;
            c.measure("Analyzer off", w, h);
            c.x = std::floor(sx + (sw - w) / 2);
            c.y = std::floor(sy + sh / 2 - h / 2);
            c.text("Analyzer off");
        }

        // on the Expert tab with Enhance up: its tone curve, 0 dB in the middle, +-24 dB to the edges
        if (adv && P(pEnhance) > 0.5)
        {
            c.color(cSIG, 0.9);
            const int n = (int)std::floor(sw / std::max(2.0, std::floor(3 * usc)));
            const double* enhc = dsp.enhanceCurve();
            const double amt = P(pEnhance) * 0.01, glev = dsp.enhanceLevel();
            double px = 0, py = 0;
            for (int i = 0; i <= n; ++i)
            {
                const int k = std::min(nb - 1, (int)std::floor(fb0 * std::exp(flog * i / n) + 0.5));
                const double x2 = sx + sw * i / n;
                const double y2 = sy + sh * 0.5 - std::max(-22.0, std::min(22.0, enhc[k] * amt + glev)) * sh / 48;
                if (i > 0)
                    c.line(px, py, x2, y2);
                px = x2;
                py = y2;
            }
            // its name on a small backing, so the curve never runs through the letters
            c.font(8);
            double lw = 0, lh = 0;
            c.measure("Enhance", lw, lh);
            const double lx = sx + sw - 52 * usc, ly = sy + sh * 0.5 - 13 * usc;
            c.color(cSTAGE, 0.9);
            c.rect(std::floor(lx - 3 * usc), std::floor(ly - 1 * usc), std::ceil(lw + 6 * usc),
                   std::ceil(lh + 2 * usc));
            c.color(cSIG, 0.9);
            c.x = lx;
            c.y = ly;
            c.text("Enhance");
        }

        // the frame around the display
        c.color(cLINE);
        c.rect(sx, sy, sw, 1);
        c.rect(sx, sy + sh - 1, sw, 1);
        c.rect(sx, sy, 1, sh);
        c.rect(sx + sw - 1, sy, 1, sh);
        if (in(sx, sy, sw, sh))
            hover = 30;

        // analyzer on/off: a small switch in the bottom right corner of the display
        c.font(7);
        const double aw = std::floor(72 * usc), ah = std::floor(16 * usc), ax = sx + sw - aw - std::floor(6 * usc),
                     ay = sy + sh - ah - std::floor(6 * usc);
        if (in(ax, ay, aw, ah))
            hover = 31;
        c.color(cSTAGE);
        rrect(c, ax, ay, aw, ah, std::max(2.0, std::floor(3 * usc)), true);
        button(c, ax, ay, aw, ah, ana, hover == 31, "Analyzer");
    }

    // ---- Expert tab: noise print, thresholds, Enhance
    const int pmode = dsp.printMode();
    double yk = fold ? std::floor(82 * usc) : sy + sh + std::floor(12 * usc);
    if (adv)
    {
        const double ay = yk, ah = std::floor(152 * usc);
        c.color(cSURF);
        rrect(c, sx, ay, sw, ah, 6 * usc, true);

        // the ear: click to learn a noise print. It pulses while listening and is filled once a print is learned.
        const double ex = std::floor(ox + 44 * usc), ey = std::floor(ay + 44 * usc), er = 19 * usc;
        const double pulse = 0.8 + 0.2 * std::sin(tNow * 6);
        if (pmode == 1)
        {
            c.color(cACTO, pulse);
            c.circle(ex, ey, er, true);
            c.color(cBG);
        }
        else if (pmode == 2)
        {
            c.color(cACT);
            c.circle(ex, ey, er, true);
            c.color(cACTO);
            c.circle(ex, ey, er, false);
            c.color(cACTX);
        }
        else
        {
            c.color(cBORD);
            c.circle(ex, ey, er, false);
            c.color(cMUTED);
        }
        ear(c, ex, ey, er * 0.74, 1.6 * usc);
        if (inCircle(ex, ey, er + 3 * usc))
            hover = 22;

        // its label and state, the Adaptive switch, and the hint
        c.font(6);
        c.color(cTEXT);
        c.x = ox + 72 * usc;
        c.y = ay + 30 * usc;
        c.text("Noise print");
        c.font(2);
        c.color(cMUTED);
        c.x = ox + 72 * usc;
        c.y = ay + 45 * usc;
        c.text(pmode == 1 ? "Listening ..." : pmode == 2 ? "Learned" : "None, adaptive");
        c.font(6);
        const double apx = std::floor(ox + 28 * usc), apy = std::floor(ay + 82 * usc), apw = std::floor(84 * usc);
        pill(c, apx, apy, apw, uph, pmode == 0, "Adaptive");
        if (in(apx, apy, apw, uph))
            hover = 21;
        c.font(3);
        c.color(cDIM);
        c.x = ox + 28 * usc;
        c.y = ay + 116 * usc;
        c.text("Alt-click the ear to clear");

        // noise and tonal threshold: a framed block of their own
        const double tfx = std::floor(ox + 176 * usc), tfy = std::floor(ay + 6 * usc), tfw = std::floor(116 * usc),
                     tfh = ah - std::floor(12 * usc);
        c.color(cBG);
        rrect(c, tfx, tfy, tfw, tfh, 6 * usc, true);
        c.color(cBORD);
        rrect(c, tfx, tfy, tfw, tfh, 6 * usc, false);

        // group captions, and a line between the band thresholds and the Signal faders
        c.font(7);
        c.color(cMUTED);
        text(c, "Threshold", ox + (208 + 26) * usc, ay + 11 * usc);
        c.color(cDIM);
        text(c, "Band thresholds (Hz)", ox + (214 + 52 * 4) * usc, ay + 10 * usc);
        text(c, "Signal", ox + (214 + 52 * 7.5) * usc, ay + 10 * usc);
        c.color(cLINE);
        c.rect(std::floor(ox + (214 + 52 * 6.5) * usc), ay + std::floor(10 * usc), 1, ah - std::floor(20 * usc));

        // the nine faders in a row, each with its name above and its value below (click the value to type one)
        static const int ids[9] = { 40, 41, 50, 51, 52, 53, 54, 60, 61 };
        static const char* names[9] = { "Noise", "Tonal",  "20-120",  "120-500", "500-2k",
                                        "2k-6k", "6k-20k", "Enhance", "Preserve" };
        for (int i = 0; i < 9; ++i)
        {
            const int id = ids[i];
            const double fx = std::floor(ox + (208 + 52 * i + (i >= 2 ? 6 : 0)) * usc), fy = std::floor(ay + 48 * usc),
                         fh = std::floor(72 * usc);
            const bool dim = !on;

            c.font(7);
            c.color(cMUTED, dim ? 0.5 : 1);
            text(c, names[i], fx, ay + 26 * usc);
            fader(c, host, id, fx, fy, fh, id >= 60 ? cSIG : cAMB, dim ? 0.4 : 1, false);
            if (in(fx - 24 * usc, ay + 22 * usc, 48 * usc, 102 * usc))
            {
                hover = id;
                hovSpanY = fy;
                hovSpanH = fh;
            }

            // the value, or the text being typed with a cursor
            c.font(11);
            if (edit == id)
            {
                c.color(cACTO);
                rrect(c, fx - 23 * usc, ay + 127 * usc, 46 * usc, 16 * usc, 3 * usc, false);
                c.color(cTEXT);
                text(c, editText + "|", fx, ay + 130 * usc);
            }
            else
            {
                c.color(cTEXT, dim ? 0.5 : 1);
                text(c, valueText(host, id), fx, ay + 130 * usc);
            }
            if (in(fx - 24 * usc, ay + 126 * usc, 48 * usc, 18 * usc))
                hover = 100 + id;
        }

        yk = ay + ah + std::floor(12 * usc);
    }

    // ---- the three parts: Signal, Noise and Reverb, each with name, fader, meter, value and S / M / delta
    const int solo = iround(P(pSolo)), delta = iround(P(pDelta));
    for (int gi = 0; gi < 3; ++gi)
    {
        const double kx = std::floor(ox + (124 + 216 * gi) * usc);
        const int kc = gi == 0 ? cSIG : gi == 1 ? cAMB : cREV;
        const bool muted = P(gi == 0 ? pMuteSignal : gi == 1 ? pMuteNoise : pMuteReverb) >= 0.5;
        const bool soloed = (solo & (1 << gi)) > 0;

        // a part is drawn faded when it is not heard: another part is soloed or in delta, it is muted, or power is off
        const bool kdim = (solo > 0 && !soloed) || (delta > 0 && delta != gi + 1) || (muted && delta == 0) || !on;
        const double ka = kdim ? 0.4 : 1;

        c.font(4);
        c.color(kc, ka);
        const char* name = gi == 0 ? "Signal" : gi == 1 ? "Noise" : "Reverb";
        text(c, name, kx, yk);
        // the Noise part carries a brush in front of its name
        if (gi == 1)
        {
            double w = 0, h = 0;
            c.measure("Noise", w, h);
            c.color(kc, ka);
            brush(c, std::floor(kx - w / 2 - 12 * usc), yk + h * 0.5, 1.05 * usc, cBG);
        }

        // fader with scale on the left and level meter on the right
        const double ky = std::floor(yk + 24 * usc), kh = std::floor(118 * usc);
        c.font(11);
        c.color(cDIM);
        c.x = kx - 56 * usc;
        c.y = ky - 6 * usc;
        c.text("+24");
        c.x = kx - 48 * usc;
        c.y = ky + kh / 2 - 6 * usc;
        c.text("0");
        c.x = kx - 54 * usc;
        c.y = ky + kh - 6 * usc;
        c.text("-inf");
        fader(c, host, gi + 1, kx - 10 * usc, ky, kh, kc, ka, true);
        if (in(kx - 60 * usc, ky - 8 * usc, 104 * usc, kh + 16 * usc))
        {
            hover = 1 + gi;
            hovSpanY = ky;
            hovSpanH = kh;
        }

        // the meter: 72 dB range, rises at once and falls by 2 % of its height per frame
        const int NL = dsp.fftSize();
        const double lv = (gi == 0   ? dsp.levelSignal()
                           : gi == 1 ? dsp.levelNoise()
                                     : dsp.levelReverb()) *
                          8 / (3.0 * NL * NL);
        const double ld = 10 * std::log10(lv + TINY), lf = std::max(0.0, std::min(1.0, (ld + 72) / 72));
        meter[gi] = std::max(lf, meter[gi] - 0.02);
        const double mw = std::max(3.0, std::floor(6 * usc)), mxx = std::floor(kx + 22 * usc);
        c.color(cHAIR);
        c.rect(mxx, ky, mw, kh);
        c.color(kc, on ? 1 : 0.4);
        c.rect(mxx, std::floor(ky + kh * (1 - meter[gi])), mw, std::ceil(kh * meter[gi]));

        // the value; instead of the level it says Delta, Muted or Solo when one of those is on
        c.font(10);
        if (edit == gi + 1)
        {
            c.color(cACTO);
            rrect(c, kx - 44 * usc, yk + 146 * usc, 88 * usc, 22 * usc, 4 * usc, false);
            c.color(cTEXT);
            text(c, editText + "|", kx, yk + 150 * usc);
        }
        else
        {
            const std::string v = delta == gi + 1 ? "Delta"
                                  : muted         ? "Muted"
                                  : soloed        ? "Solo"
                                                  : valueText(host, gi + 1);
            c.color(cTEXT, ka);
            text(c, v, kx, yk + 150 * usc);
        }
        if (in(kx - 44 * usc, yk + 146 * usc, 88 * usc, 22 * usc))
            hover = 101 + gi;

        // solo / mute / delta: a letter or a triangle on a soft rounded square, filled when on
        const double bs = std::floor(20 * usc), by = std::floor(yk + 172 * usc);
        double bx = std::floor(kx - bs * 1.5 - 5 * usc);
        if (soloed)
        {
            c.color(kc);
            rrect(c, bx, by, bs, bs, 7 * usc, true);
            c.color(dark ? cBG : 0xFFFFFF);
        }
        else
        {
            c.color(cBORD);
            rrect(c, bx, by, bs, bs, 7 * usc, false);
            c.color(cMUTED);
        }
        c.font(6);
        text(c, "S", bx + bs / 2, by + bs / 2 - 6 * usc);
        if (in(bx, by, bs, bs))
            hover = 4 + gi;

        bx = std::floor(kx - bs * 0.5);
        if (muted)
        {
            c.color(cCTL);
            rrect(c, bx, by, bs, bs, 7 * usc, true);
            c.color(cBG);
        }
        else
        {
            c.color(cBORD);
            rrect(c, bx, by, bs, bs, 7 * usc, false);
            c.color(cMUTED);
        }
        text(c, "M", bx + bs / 2, by + bs / 2 - 6 * usc);
        if (in(bx, by, bs, bs))
            hover = 7 + gi;

        bx = std::floor(kx + bs * 0.5 + 5 * usc);
        if (delta == gi + 1)
        {
            c.color(kc);
            rrect(c, bx, by, bs, bs, 7 * usc, true);
            c.color(dark ? cBG : 0xFFFFFF);
        }
        else
        {
            c.color(cBORD);
            rrect(c, bx, by, bs, bs, 7 * usc, false);
            c.color(cMUTED);
        }

        // delta: an outlined triangle
        const double tx0 = bx + bs * 0.5, ty0 = by + bs * 0.28, tx1 = bx + bs * 0.25, tx2 = bx + bs * 0.75,
                     ty1 = by + bs * 0.72;
        c.line(tx0, ty0, tx1, ty1);
        c.line(tx1, ty1, tx2, ty1);
        c.line(tx2, ty1, tx0, ty0);
        if (in(bx, by, bs, bs))
            hover = 10 + gi;
    }
    const double yf = yk + 204 * usc;

    // ---- reset: an arrow that turns back, at the right of the S / M / delta buttons
    {
        const double rx = std::floor(ox + 648 * usc), ry = std::floor(yk + 182 * usc), rr = 7 * usc;
        if (inCircle(rx, ry, rr + 5 * usc))
            hover = 26;
        c.color(hover == 26 ? cTEXT : cMUTED);
        arcs(c, rx, ry, rr, 1.35, 6.05, 1.4 * usc);

        // the arrow head at the arc's start
        const double sn = std::sin(1.35), cs = std::cos(1.35);
        const double px = rx + sn * (rr - 0.35 * usc), py = ry - cs * (rr - 0.35 * usc);
        c.triangle(px - cs * 5 * usc, py - sn * 5 * usc, px + sn * 3.4 * usc, py - cs * 3.4 * usc, px - sn * 3.4 * usc,
                   py + cs * 3.4 * usc);
    }

    // the help panel (drawn last, on top of everything): while it is open the rest of the window does not react
    const double hpw = std::floor(440 * usc), hph = std::floor(206 * usc),
                 hpx = std::floor(ox + 8 * usc + (664 * usc - hpw) / 2), hpy = std::floor(50 * usc);
    const double hbw = std::floor(118 * usc), hbh = std::floor(22 * usc), hbx = std::floor(hpx + 20 * usc),
                 hby = std::floor(hpy + hph - 20 * usc - hbh);
    const double hcw = std::floor(70 * usc), hcx = std::floor(hpx + hpw - 20 * usc - hcw);
    const double hlw = std::floor(96 * usc), hlx = std::floor(hbx + hbw + 10 * usc); // "Error log"
    if (help)
    {
        // inside the panel only its own buttons react; Esc or a click outside closes it
        hover = in(hbx, hby, hbw, hbh)   ? 37
                : in(hlx, hby, hlw, hbh) ? 44
                : in(hcx, hby, hcw, hbh) ? 38
                : in(hpx, hpy, hpw, hph) ? 39
                                         : 99;

        while (!input.keys.empty())
        {
            if (input.keys.front() == 27)
                help = false;
            input.keys.pop_front();
        }

        if (press)
        {
            if (hover == 37)
            {
                host.openManual();
                help = false;
            }
            else if (hover == 44)
            {
                help = false;
                logPanel = true;
                host.logSeen();
            }
            else if (hover != 39)
                help = false;
            press = false;
        }
    }

    // the error log panel (drawn last, on top of everything), as large as the window allows above the hint line.
    // While it is open only its buttons react; Esc or a click outside closes it.
    const double lpw = std::floor(560 * usc), lpy = std::floor(46 * usc),
                 lph = std::floor(std::max(150 * usc, std::min(250 * usc, yf - 8 * usc - lpy))),
                 lpx = std::floor(ox + 8 * usc + (664 * usc - lpw) / 2);
    const double lbh = std::floor(22 * usc), lby = std::floor(lpy + lph - 16 * usc - lbh);
    const double lb1w = std::floor(124 * usc), lb1x = std::floor(lpx + 20 * usc);             // Send to support
    const double lb2w = std::floor(104 * usc), lb2x = std::floor(lb1x + lb1w + 10 * usc);     // Save as file
    const double lb3w = std::floor(64 * usc), lb3x = std::floor(lb2x + lb2w + 10 * usc);      // Clear
    const double lb4w = std::floor(70 * usc), lb4x = std::floor(lpx + lpw - 20 * usc - lb4w); // Close
    if (logPanel && !help)
    {
        hover = in(lb1x, lby, lb1w, lbh)   ? 45
                : in(lb2x, lby, lb2w, lbh) ? 46
                : in(lb3x, lby, lb3w, lbh) ? 47
                : in(lb4x, lby, lb4w, lbh) ? 48
                : in(lpx, lpy, lpw, lph)   ? 49
                                           : 96;

        while (!input.keys.empty())
        {
            if (input.keys.front() == 27)
                logPanel = false;
            input.keys.pop_front();
        }

        if (press)
        {
            if (hover == 45)
                host.logSend();
            else if (hover == 46)
                host.logSave();
            else if (hover == 47)
                host.logClear();
            else if (hover != 49)
                logPanel = false;
            press = false;
        }
        // new entries while it is open count as seen as well
        if (logPanel && info.logUnseen > 0)
            host.logSeen();
    }

    // the preset menu (drawn last, on top): while it is open only its entries react; Esc or a click outside closes it
    if (presets && !help && !logPanel)
    {
        hover = 98;
        if (in(pmx, pmy, pmw, pmh))
        {
            const int row = (int)std::floor((my - pmy - pmp) / pmr);
            hover = row >= 0 && row < AlfredPresets::kCount ? 70 + row : 97;
        }

        while (!input.keys.empty())
        {
            if (input.keys.front() == 27)
                presets = false;
            input.keys.pop_front();
        }

        if (press)
        {
            if (hover >= 70 && hover < 70 + AlfredPresets::kCount)
            {
                // the preset's sound, in one change for the host's undo
                const int p = hover - 70;
                uint64_t mask = 0;
                for (const auto& v : AlfredPresets::kSound)
                {
                    setP(v.index, AlfredPresets::valueOf(p, v.index));
                    mask |= (uint64_t)1 << (v.index - 1);
                }
                host.touch(mask, false);
                host.touch(mask, true);
                presets = false;
            }
            else if (hover != 97)
                presets = false;
            press = false;
        }
    }

    // ---- mouse and keyboard
    // Everything above only drew and found the control under the mouse. Here the input acts on it.

    auto isFader = [](int h)
    {
        return (h >= 1 && h <= 3) || h == 40 || h == 41 || (h >= 50 && h <= 54) || h == 60 || h == 61;
    };
    const bool overFader = isFader(hover);

    // sets the typed value (if it reads as a number) and leaves typing
    auto commitEdit = [&]()
    {
        char* end = nullptr;
        const double v = std::strtod(editText.c_str(), &end);
        if (end != editText.c_str())
        {
            set(host, edit, v);
            host.touch(maskOf(edit), true);
        }
        edit = 0;
    };

    // typing a value: click the number, type, Enter to set, Esc to leave it
    if (edit)
    {
        while (edit && !input.keys.empty())
        {
            const int ch = input.keys.front();
            input.keys.pop_front();
            if (ch == 13)
                commitEdit();
            else if (ch == 27)
                edit = 0;
            else if (ch == 8)
            {
                if (!editText.empty())
                    editText.pop_back();
            }
            else if ((ch >= '0' && ch <= '9') || ch == '-' || ch == '.' || ch == ',')
            {
                if (editText.size() < 7)
                    editText.push_back(ch == ',' ? '.' : (char)ch);
            }
        }

        // a click anywhere else sets the value too
        if (press && hover != 100 + edit)
            commitEdit();
    }
    input.keys.clear();

    // a click: what it does depends on the control under the mouse
    if (press)
    {
        if (overFader)
        {
            // command-click or double-click: back to the default. Otherwise a drag starts.
            if ((cap & 4) || (hover == lastClicked && tNow - lastClickAt < 0.3))
            {
                set(host, hover, defaultOf(hover));
                host.touch(maskOf(hover), true);
                drag = 0;
            }
            else
            {
                drag = hover;
                dragY = my;
                dragAcc = posOf(host, hover);
                dragH = hovSpanH;
            }
            lastClicked = hover;
            lastClickAt = tNow;
        }
        else if (hover >= 4 && hover <= 6)
        {
            // click: this part alone (or off again). Shift-click: add it to, or take it out of, the parts already
            // soloed
            const int bit = 1 << (hover - 4);
            setP(pSolo, (cap & 8) ? ((solo & bit) ? solo - bit : solo + bit) : (solo == bit ? 0 : bit));
            touch(pSolo);
        }
        else if (hover >= 7 && hover <= 9)
        {
            // mute on / off
            const int p = hover == 7 ? pMuteSignal : hover == 8 ? pMuteNoise : pMuteReverb;
            setP(p, P(p) >= 0.5 ? 0 : 1);
            touch(p);
        }
        else if (hover >= 10 && hover <= 12)
        {
            // delta: one part at a time; a second click switches it off
            setP(pDelta, delta == hover - 9 ? 0 : hover - 9);
            touch(pDelta);
        }
        else if (hover == 20)
        {
            setP(pPower, on ? 0 : 1);
            touch(pPower);
        }
        else if (hover == 21)
            host.clearPrint();
        else if (hover == 22)
        {
            // the ear: learn a print (start / stop), or Alt-click to clear it
            if (cap & 16)
                host.clearPrint();
            else
                host.learn();
        }
        else if (hover == 23)
        {
            setP(pView, 0);
            touch(pView);
        }
        else if (hover == 24)
        {
            setP(pView, 1);
            touch(pView);
        }
        else if (hover == 26)
        {
            // reset: all faders, solo, mute and delta back to their defaults, in one change for the host's undo.
            // View, theme, mode, power, the engines and the noise print stay as they are.
            static const int reset[] = { pSignal,     pNoise,    pReverb,   pSolo,  pMuteSignal, pMuteNoise,
                                         pMuteReverb, pNoiseThr, pTonalThr, pBand1, pBand2,      pBand3,
                                         pBand4,      pBand5,    pEnhance,  pDelta };
            uint64_t mask = 0;
            for (int p : reset)
            {
                setP(p, 0);
                mask |= (uint64_t)1 << (p - 1);
            }
            setP(pPreserve, 50);
            mask |= (uint64_t)1 << (pPreserve - 1);
            host.touch(mask, false);
            host.touch(mask, true);
        }
        else if (hover == 27)
        {
            setP(pTheme, dark ? 1 : 0);
            touch(pTheme);
        }
        else if (hover == 28)
        {
            setP(pMode, 0);
            touch(pMode);
        }
        else if (hover == 29)
        {
            setP(pMode, 1);
            touch(pMode);
        }
        else if (hover == 36)
            help = true;
        else if (hover == 42)
            presets = true;
        else if (hover == 34)
            host.updateClick();
        else if (hover == 43)
        {
            logPanel = true;
            host.logSeen();
        }
        else if (hover == 32)
        {
            // open the spectrum display or fold it away. The analyzer stays as it is: off, unless switched on in the
            // display
            setP(pSpectrum, fold ? 1 : 0);
            touch(pSpectrum);
        }
        else if (hover == 31)
        {
            setP(pAnalyzer, ana ? 0 : 1);
            touch(pAnalyzer);
        }
        else if (hover > 100)
        {
            // a click on a value: start typing a new one
            edit = hover - 100;
            editText.clear();
        }
    }

    // dragging a fader: the movement in pixels moves the position by the same share of the fader's height
    // (Shift: five times finer). Values are rounded to 0.1.
    if (lb && drag)
    {
        if (std::fabs(my - dragY) > 0)
        {
            dragAcc += (dragY - my) / std::max(1.0, dragH) * ((cap & 8) ? 0.2 : 1);
            dragAcc = std::max(0.0, std::min(1.0, dragAcc));
            dragY = my;
            set(host, drag, std::floor(valueAt(drag, dragAcc) * 10 + 0.5) / 10);
        }
        hover = drag;
    }

    // the drag ends: tell the host the gesture is over
    if (release && drag)
    {
        host.touch(maskOf(drag), true);
        drag = 0;
    }

    // the mouse wheel over a fader: 1 % of its travel per step (Shift: 0.2 %)
    if (std::fabs(input.wheel) > 0)
    {
        if (overFader)
        {
            set(host, hover,
                std::floor(
                    valueAt(hover, posOf(host, hover) + (input.wheel > 0 ? 1 : -1) * ((cap & 8) ? 0.002 : 0.01)) * 10 +
                    0.5) /
                    10);
            host.touch(maskOf(hover), true);
        }
        input.wheel = 0;
    }

    lbPrev = lb;
    hoverPrev = hover;

    // Why (Bernd's rule for all his tools; dmajorsound mark in the corner since 2026-11-25, 0.33): the same footer in
    // every dmajorsound tool: a line above it, the version info left ("developed with AI assistance"),
    // "dmajorsound.com" next to the dmajorsound logo right.
    // ---- footer (the same in every dmajorsound plug-in): what the control under the mouse does, a dividing line,
    // below it the version on the left and dmajorsound.com in the right corner
    c.color(dark ? cHAIR : cBORD);
    c.rect(ox, std::floor(yf + 20 * usc), std::floor(680 * usc), 1);

    const double fcy = std::floor(yf + 32 * usc);
    c.font(9);
    {
        const std::string ver = "V " + info.version + " - developed with AI assistance";
        double w = 0, h = 0;
        c.measure(ver, w, h);
        c.color(cMUTED);
        c.x = ox + 16 * usc;
        c.y = std::floor(fcy - h / 2);
        c.text(ver);
    }

    double dw = 0, dh = 0;
    c.measure("dmajorsound.com", dw, dh);
    // the dmajorsound mark sits in the bottom right corner, "dmajorsound.com" to its left, both on one center line
    const double lmw = usc >= 1.5 ? kLogoW2 : kLogoW1;
    const double dmx = std::floor(ox + 664 * usc - lmw - 6 * usc - dw);
    // a newer Alfred has been released: left of "dmajorsound.com" a light red dot and the note in red
    if (info.update)
    {
        const std::string note = info.updDl == 1   ? fmt("Downloading %d.%d ... %d%%", info.updA, info.updB,
                                                         (int)std::floor(info.updProg * 100))
                                 : info.updDl == 2 ? fmt("%d.%d downloaded", info.updA, info.updB)
                                 : info.updDl == 3 ? std::string("Download failed")
                                                   : fmt("%d.%d is out", info.updA, info.updB);
        double nw = 0, nh = 0;
        c.measure(note, nw, nh);

        const double dr = 3.5 * usc;
        // right-aligned: the text ends 14 px before "dmajorsound.com"
        const double tx = std::floor(dmx - 14 * usc - nw);
        const double dx = tx - std::floor(4 * usc) - dr, dy = fcy;
        c.color(0xF06E6E);
        if (info.updDl == 1)
        {
            // a thin ring that fills from the top as the file comes in
            c.circle(dx, dy, dr, false);
            const double step = 2 * PI / 32;
            double a = 0;
            const int n = (int)std::floor(std::max(0.0, std::min(1.0, info.updProg)) * 32 + 0.5);
            for (int i = 0; i < n; ++i, a += step)
                c.triangle(dx, dy, dx + std::sin(a) * dr, dy - std::cos(a) * dr, dx + std::sin(a + step) * dr,
                           dy - std::cos(a + step) * dr);
        }
        else if (info.updDl == 2 || info.updDl == 3)
            c.circle(dx, dy, dr, true);
        else // not downloaded yet: the dot blinks
            c.circle(dx, dy, dr, ((long long)std::floor(tNow / 0.7) % 2) == 0);

        // the note in red (a softer red in dark mode)
        if (dark)
            c.colorRGB(1, 0x7A / 255.0, 0x6E / 255.0);
        else
            c.colorRGB(0xC8 / 255.0, 0x42 / 255.0, 0x3B / 255.0);
        c.x = tx;
        c.y = std::floor(fcy - nh / 2);
        c.text(note);

        // remember where the note is, for the hover test in the next frame
        upX = std::floor(dx - dr - 4 * usc);
        upY = std::floor(fcy - 9 * usc);
        upW = std::floor(c.x + 4 * usc) - upX;
        upH = std::floor(18 * usc);
    }
    else
        upW = 0;

    // Why only errors (2026-12-14, 0.56, Bernd): blink only for serious problems, never distract while working.
    // something went seriously wrong (ErrorLog.h; only errors, warnings stay quiet): left of the update note (or of
    // "dmajorsound.com") an amber dot that blinks every 0.7 s and how many errors are new. A click opens the log.
    if (info.logUnseen > 0)
    {
        const std::string note = info.logUnseen == 1 ? std::string("1 error") : fmt("%d errors", info.logUnseen);
        double nw = 0, nh = 0;
        c.measure(note, nw, nh);
        const double dr = 3.5 * usc;
        const double right = upW > 0 ? upX - 10 * usc : dmx - 14 * usc; // where the note ends
        const double tx = std::floor(right - nw), dx = tx - std::floor(4 * usc) - dr, dy = fcy;
        const int amber = dark ? 0xF0B54A : 0xE29A2E;
        c.color(amber);
        c.circle(dx, dy, dr, ((long long)std::floor(tNow / 0.7) % 2) == 0 || hover == 43);
        c.color(dark ? 0xF0B54A : 0xA8650F);
        c.x = tx;
        c.y = std::floor(fcy - nh / 2);
        c.text(note);
        if (hover == 43)
            c.rect(tx, std::floor(fcy + nh / 2), nw, std::max(1.0, std::floor(usc)));

        lgX = std::floor(dx - dr - 4 * usc);
        lgY = std::floor(fcy - 9 * usc);
        lgW = std::floor(tx + nw + 4 * usc) - lgX;
        lgH = std::floor(18 * usc);
    }
    else
        lgW = 0;

    c.color(cMUTED);
    c.x = dmx;
    c.y = std::floor(fcy - dh / 2);
    c.text("dmajorsound.com");
    c.color(cMUTED);
    logo(c, std::floor(ox + 664 * usc), fcy);
    c.setAlpha(1);

    // the hint line above the footer: what the control under the mouse does, or else the current state
    c.font(2);
    c.color(cMUTED);
    c.x = ox + 16 * usc;
    c.y = std::floor(yf);

    const int h = hover;
    const char* tip = nullptr;
    std::string tipS;
    if (h == 1)
        tip = "Signal: level of the sound you want to keep.";
    else if (h == 2)
        tip =
            sfx ? "Noise: level of the steady background noise." : "Noise: level of everything that is not the voice.";
    else if (h == 3)
        tip = "Reverb: level of the room tail behind the sound.";
    else if (h >= 4 && h <= 6)
        tip = "Solo: hear this part alone. Shift-click adds another part, e.g. Noise + Reverb.";
    else if (h >= 7 && h <= 9)
        tip = "Mute: silence this part.";
    else if (h >= 10 && h <= 12)
        tip = "Delta: hear only what this fader takes away from its part.";
    else if (h == 20)
        tip = "Power: bypass. The delay stays compensated.";
    else if (h == 21)
        tip = "Adaptive: drop the noise print and follow the noise floor.";
    else if (h == 22)
        tip = pmode == 1 ? "Listening. Click again to stop and keep the noise print."
                         : "Learn: click, play only the noise, click again. Alt-click clears the print.";
    else if (h == 23)
        tip = "Basic tab: three levels with solo and mute.";
    else if (h == 24)
        tip = "Expert tab: noise print, thresholds, Enhance and Preserve Transients.";
    else if (h == 26)
        tip = "Reset: all faders back to their defaults. The noise print stays.";
    else if (h == 27)
        tip = dark ? "Dark mode. Click for light." : "Light mode. Click for dark.";
    else if (h == 30)
        tip = ana ? "Gray: input. Colors: what you hear of each part."
                  : "The analyzer is off. The faders and meters still work.";
    else if (h == 34)
    {
        tipS = info.updTip;
        tip = tipS.c_str();
    }
    else if (h == 36)
        tip = "Help: what the controls do, a link to the manual, and the error log.";
    else if (h == 43)
        tip = "Something went wrong. Click to see the error log and send it to support.";
    else if (h == 44)
        tip = "Error log: what went wrong in Alfred, to save or send to support.";
    else if (h == 45)
        tip = "Saves the log to your Desktop and opens a mail to support@dmajorsound.com. Attach the file.";
    else if (h == 46)
        tip = "Saves the log as a text file where you choose.";
    else if (h == 47)
        tip = "Empties the log.";
    else if (h == 48 || h == 49 || h == 96)
        tip = "Esc or a click outside closes the log.";
    else if (h == 42)
        tip = "Presets: starting points for typical recordings. They set the sound; the noise print stays.";
    else if (h >= 70 && h < 70 + AlfredPresets::kCount)
    {
        static const char* notes[AlfredPresets::kCount] = {
            "Default: every part as it is recorded.",
            "Light cleanup: takes the steady noise down a little.",
            "Exterior: takes traffic and wind noise down, keeps consonants and hits.",
            "Hum and air conditioning: takes steady tones and hiss down.",
            "Dry the room: takes the reverb down, the noise a little.",
            "Voice-over and ADR: less noise and room, a closer studio voice.",
            "Field recording (SFX mode): any sound stays, the steady noise goes down.",
            "Room tone: only the steady noise remains, to fill gaps in the background."
        };
        tip = notes[h - 70];
    }
    else if (h == 97 || h == 98)
        tip = "Esc or a click outside closes the presets.";
    else if (h == 37)
        tip = "Opens the manual on dmajorsound.com in your browser.";
    else if (h == 38 || h == 39 || h == 99)
        tip = "Esc or a click outside closes the help.";
    else if (h == 32)
        tip = fold ? "Spectrum: click to open the display. The analyzer stays off until you switch it on there."
                   : "Spectrum: click to fold the display away.";
    else if (h == 31)
        tip = ana ? "Analyzer: click to switch the spectrum off and save CPU."
                  : "Analyzer: off, it costs no CPU. Click to show the spectrum.";
    else if (h == 40)
        tip = "Noise threshold: higher treats more as noise, lower keeps more.";
    else if (h == 41)
        tip = "Tonal threshold: higher removes more hum and steady tones, lower protects tonal sounds.";
    else if (h == 50)
        tip = "Band threshold 20 - 120 Hz: up cleans harder here, down keeps more.";
    else if (h == 51)
        tip = "Band threshold 120 - 500 Hz: up cleans harder here, down keeps more.";
    else if (h == 52)
        tip = "Band threshold 500 Hz - 2 kHz: up cleans harder here, down keeps more.";
    else if (h == 53)
        tip = "Band threshold 2 - 6 kHz: up cleans harder here, down keeps more.";
    else if (h == 54)
        tip = "Band threshold 6 - 20 kHz: up cleans harder here, down keeps more.";
    else if (h == 61)
        tip = "Preserve Transients: keeps hits and clicks through the cleaning. Above 50 % also single bands.";
    else if (h == 28)
        tip = "Voice: keeps the voice, treats everything else as noise. The dot lights on a voice.";
    else if (h == 29)
        tip = "SFX: keeps any sound and removes only the steady noise.";
    else if (h > 100)
        tip = "Click to type a value. Enter sets it, Esc leaves it.";
    else if (h == 60)
        tip = "Enhance: a close studio voice. Evens the tone and the words, and takes the room down (Voice mode).";
    else if (!on)
        tip = "Bypassed.";
    // Why (2026-12-13, 0.55): Voice mode has no engine switch any more, so a missing network is said in red, and the
    // classic engine keeps working.
    // the neural engine's files are missing (a broken install): Voice mode runs the classic engine, say so in red
    else if (info.neural == 2 && !sfx)
    {
        c.colorRGB(0.94, 0.27, 0.27);
        tip = "Neural engine files are missing: please reinstall Alfred. The classic engine runs meanwhile.";
    }
    else if (pmode == 2)
        tip = "Using the learned noise print.";
    else if (pmode == 1)
        tip = "Learning the noise print: click the ear again to stop.";
    else
        tip = "Double-click resets a fader, Shift moves it in fine steps, click a number to type it.";
    c.text(tip);

    // Why (2026-11-26, 0.49): a short help behind the ? button, and READ MANUAL opens the manual on dmajorsound.com.
    // Since 0.56 it also opens the error log.
    // ---- help panel, on top of a darkened window
    if (help)
    {
        c.color(0x000000, 0.35);
        c.rect(0, 0, gw, std::floor(fcy - 20 * usc));
        c.color(cSURF);
        rrect(c, hpx, hpy, hpw, hph, 8 * usc, true);
        c.color(cBORD);
        rrect(c, hpx, hpy, hpw, hph, 8 * usc, false);
        c.font(5);
        c.color(cTEXT);
        c.x = hpx + 20 * usc;
        c.y = hpy + 16 * usc;
        c.text("Alfred Help");
        c.font(2);
        c.color(cMUTED);
        static const char* lines[5] = {
            "Signal, Noise, Reverb: 0 dB keeps a part as it is, lower turns it down.",
            "S solos a part (Shift adds more), M mutes it, the triangle plays what it removes.",
            "Voice keeps the voice. SFX keeps any sound and removes only steady noise.",
            "Expert: noise print (the ear), thresholds, Enhance, Preserve Transients.",
            "Double-click resets a fader, Shift moves it finely, click a number to type."
        };
        for (int l = 0; l < 5; ++l)
        {
            c.x = hpx + 20 * usc;
            c.y = hpy + 44 * usc + l * 20 * usc;
            c.text(lines[l]);
        }

        c.font(7);
        button(c, hbx, hby, hbw, hbh, true, hover == 37, "Read manual");
        button(c, hlx, hby, hlw, hbh, false, hover == 44, "Error log");
        button(c, hcx, hby, hcw, hbh, false, hover == 38, "Close");
    }

    // ---- error log panel, on top of a darkened window: the newest entries first, each with a dot for its level
    // (red error, amber warning, gray info), its time and its text over up to two lines
    if (logPanel && !help)
    {
        c.color(0x000000, 0.35);
        c.rect(0, 0, gw, std::floor(fcy - 20 * usc));
        c.color(cSURF);
        rrect(c, lpx, lpy, lpw, lph, 8 * usc, true);
        c.color(cBORD);
        rrect(c, lpx, lpy, lpw, lph, 8 * usc, false);

        c.font(5);
        c.color(cTEXT);
        c.x = lpx + 20 * usc;
        c.y = lpy + 16 * usc;
        c.text("Error log");
        c.font(8);
        c.color(cMUTED);
        c.x = lpx + 20 * usc;
        c.y = lpy + 38 * usc;
        c.text("Nothing is sent by itself. The file holds no names; your mail program asks before anything goes out.");

        // the entries, as many as fit above the buttons
        const double tx = lpx + 112 * usc, tw = lpx + lpw - 20 * usc - tx, rowH = std::floor(15 * usc);
        const double top = std::floor(lpy + 60 * usc), bottom = lby - 10 * usc;
        double y = top;
        c.font(3);
        if (info.log.empty())
        {
            c.color(cDIM);
            c.x = lpx + 20 * usc;
            c.y = y;
            c.text("The log is empty: nothing has gone wrong.");
        }
        int shown = 0;
        for (const auto& e : info.log)
        {
            const auto lines = wrap(c, e.text, tw, 2);
            if (y + rowH * (double)lines.size() > bottom)
                break;
            const int dot = e.level == 2   ? (dark ? 0xF07A72 : 0xD24A50)
                            : e.level == 1 ? (dark ? 0xF0B54A : 0xE29A2E)
                                           : cDIM;
            c.color(dot);
            c.circle(lpx + 24 * usc, y + rowH * 0.5, 3 * usc, true);
            c.color(cMUTED);
            c.x = lpx + 34 * usc;
            c.y = y;
            c.text(e.when);
            c.color(e.level == 0 ? cMUTED : cTEXT);
            for (const auto& l : lines)
            {
                c.x = tx;
                c.y = y;
                c.text(l);
                y += rowH;
            }
            y += std::floor(3 * usc);
            ++shown;
        }
        if (shown < (int)info.log.size())
        {
            c.color(cDIM);
            c.x = tx;
            c.y = std::min(y, bottom - rowH + 6 * usc);
            c.font(8);
            c.text(fmt("... and %d older entries. Save the file to see them all.", (int)info.log.size() - shown));
        }

        c.font(7);
        button(c, lb1x, lby, lb1w, lbh, true, hover == 45, "Send to support");
        button(c, lb2x, lby, lb2w, lbh, false, hover == 46, "Save as file");
        button(c, lb3x, lby, lb3w, lbh, false, hover == 47, "Clear");
        button(c, lb4x, lby, lb4w, lbh, false, hover == 48, "Close");
    }

    // ---- preset menu, below its button, on top of everything
    if (presets && !help)
    {
        c.color(cSURF);
        rrect(c, pmx, pmy, pmw, pmh, 6 * usc, true);
        c.color(cBORD);
        rrect(c, pmx, pmy, pmw, pmh, 6 * usc, false);
        c.font(3);
        for (int p = 0; p < AlfredPresets::kCount; ++p)
        {
            const double ry = pmy + pmp + p * pmr;
            if (hover == 70 + p)
            {
                c.color(cACTO, 0.16);
                c.rect(pmx + std::floor(3 * usc), ry, pmw - std::floor(6 * usc), pmr);
            }
            // the preset the values are now: in the accent color, with a dot in front
            if (p == presetNow)
            {
                c.color(cACTO);
                c.circle(pmx + 12 * usc, ry + pmr * 0.5, 2.5 * usc, true);
            }
            c.color(p == presetNow ? cACTO : hover == 70 + p ? cTEXT : cMUTED);
            double tw = 0, th = 0;
            c.measure(AlfredPresets::kList[p].name, tw, th);
            c.x = pmx + 22 * usc;
            c.y = std::floor(ry + (pmr - th) / 2);
            c.text(AlfredPresets::kList[p].name);
        }
    }
}
