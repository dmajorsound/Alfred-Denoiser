// The building blocks of Alfred's interface: text, rounded rectangles, faders, switches, tabs, buttons and small icons.
// They draw where they are told to; which control is under the mouse is found by the code that places them.

#include "AlfredView.h"

#include "Logo.h"
#include "ViewUtil.h"

using namespace alfred_ui;

// =====================================================================================================================
// Text and shapes
// =====================================================================================================================

// Text centered on cx, its top at y.
void AlfredView::text(Canvas& c, const std::string& s, double cx, double y)
{
    c.textAt(s, std::floor(cx - c.measure(s).w / 2), std::floor(y));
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
        if (cur.empty() || c.measure(next).w <= w)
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
            const size_t sp = last.rfind(' ');
            if (sp == std::string::npos || c.measure(last + " ...").w <= w)
                break;
            last.erase(sp);
        }
        last += " ...";
    }
    return lines;
}

// =====================================================================================================================
// Fader values
// =====================================================================================================================

// The host parameter behind a fader id (see AlfredView.h).
int AlfredView::paramOf(int id)
{
    if (id >= kFaderBand1 && id < kFaderBand1 + kBands)
        return pBand1 + (id - kFaderBand1);
    switch (id)
    {
        case kFaderNoiseThr:
            return pNoiseThr;
        case kFaderTonalThr:
            return pTonalThr;
        case kFaderEnhance:
            return pEnhance;
        case kFaderPreserve:
            return pPreserve;
        default:
            return pSignal + (id - kFaderSignal); // the three parts
    }
}

// Sets a fader's value, kept inside its range, and tells the host.
void AlfredView::set(Host& h, int id, double v)
{
    const auto& p = AlfredParams::info(paramOf(id));
    v = std::max(p.lo, std::min(p.hi, v));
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
    return isPercent(id)     ? v / 100
           : isThreshold(id) ? (v + 12) / 24
           : v >= 0          ? 0.5 + v / 48
                             : 0.5 - 0.5 * std::sqrt(std::min(1.0, -v / 60));
}

// The value at fader position t: the exact inverse of posOf.
double AlfredView::valueAt(int id, double t)
{
    t = clamp01(t);
    if (isPercent(id))
        return t * 100;
    if (isThreshold(id))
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
    if (isPercent(id))
        return fmt("%d %%", iround(v));
    if (isPart(id) && v <= -59.95)
        return "-inf dB";
    if (std::fabs(v) < 0.05)
        return "0.0 dB";
    return fmt("%s%.1f dB", v > 0 ? "+" : "", v);
}

// =====================================================================================================================
// Controls
// =====================================================================================================================

// A vertical fader: a gray track, the travel from its rest position (0 dB, or 0 %) in the color col, small marks
// at the rest position, and the handle with a line across it. al < 1 draws it faded (a muted part).
void AlfredView::fader(Canvas& c, Host& h, int id, double cx, double y, double hgt, int col, double al, bool wide)
{
    const double t = posOf(h, id), t0 = isPercent(id) ? 0 : 0.5;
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
    c.rect(std::floor(cx - hw / 2 - 3 * usc), std::floor(zy), px(3), 1);
    c.rect(std::floor(cx + hw / 2), std::floor(zy), px(3), 1);

    // the handle
    c.color(cCTL, al < 1 ? 0.5 : 1);
    rrect(c, cx - hw / 2, hy - hh / 2, hw, hh, 3 * usc, true);
    c.color(cBG);
    c.rect(std::floor(cx - hw / 2 + 4 * usc), std::floor(hy), std::floor(hw - 8 * usc), 1);
}

// A value being typed, with a cursor, in a box of w x h centered on cx.
void AlfredView::editBox(Canvas& c, double cx, double y, double w, double h, double r, double textY)
{
    c.color(cACTO);
    rrect(c, cx - w / 2, y, w, h, r, false);
    c.color(cTEXT);
    text(c, editText + "|", cx, textY);
}

// A pill-shaped switch with a label: filled in the active color when on, an outline when off.
void AlfredView::pill(Canvas& c, const Box& b, bool on, const std::string& s)
{
    const auto [x, y, w, h] = b;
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
    const double bot = px(46), r = px(6), b = std::max(1.0, px(1.4));
    if (on)
    {
        const double ty = px(15);
        c.color(cACTO);
        rrect(c, x, ty, w, bot - ty + r + 2, r, true);
        c.color(cBG);
        rrect(c, x + b, ty + b, w - 2 * b, bot - ty + r + 2, r - b, true);
        c.color(cTEXT);
    }
    else
    {
        const double ty = px(19);
        c.color(hot ? cHAIR : cSURF);
        rrect(c, x, ty, w, bot - ty + r + 2, r, true);
        c.color(hot ? cTEXT : cMUTED);
    }
    text(c, s, x + w / 2, (on ? 24 : 26) * usc);
}

// A small rounded button: filled when on, an outline when off; hot = the mouse is over it.
void AlfredView::button(Canvas& c, const Box& b, bool on, bool hot, const std::string& s)
{
    const auto [x, y, w, h] = b;
    const double r = std::max(3.0, px(6));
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

// =====================================================================================================================
// Icons
// =====================================================================================================================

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

// The dmajorsound mark, its right edge at rx, centered on cy, in the current color. On screens at 1.5x and more
// the 2x bitmap is used. Each pixel is a 1x1 rectangle at the pixel's coverage.
void AlfredView::logo(Canvas& c, double rx, double cy)
{
    const bool large = usc >= 1.5;
    const char* const* rows = large ? DmajorsoundLogo::kLarge : DmajorsoundLogo::kSmall;
    const int w = (int)logoWidth(), h = large ? DmajorsoundLogo::kLargeH : DmajorsoundLogo::kSmallH;
    const double x0 = std::floor(rx - w), y0 = std::floor(cy - h / 2.0);
    for (int r = 0; r < h; ++r)
        for (int col = 0; col < w; ++col)
            if (const int v = DmajorsoundLogo::coverage(rows[r][col]))
            {
                c.setAlpha(v / 15.0);
                c.rect(x0 + col, y0 + r, 1, 1);
            }
}

double AlfredView::logoWidth() const
{
    return usc >= 1.5 ? DmajorsoundLogo::kLargeW : DmajorsoundLogo::kSmallW;
}
