// Alfred's interface: the Expert tab's block (noise print, thresholds, Enhance, Preserve Transients), and the three
// parts Signal, Noise and Reverb with their faders, meters and buttons.

#include "AlfredView.h"

#include "ViewUtil.h"

using namespace alfred_ui;

// =====================================================================================================================
// The Expert tab
// =====================================================================================================================

// The noise print on the left, then the nine faders in a row, each with its name above and its value below (click the
// value to type one).
void AlfredView::drawExpert(Frame& f)
{
    Canvas& c = f.c;
    const double top = f.expertY, height = px(152);
    c.color(cSURF);
    rrect(c, sx, top, sw, height, 6 * usc, true);
    drawNoisePrint(f, top);
    drawExpertCaptions(c, top, height);

    static const struct
    {
        int id;
        const char* name;
    } faders[] = { { kFaderNoiseThr, "Noise" },    { kFaderTonalThr, "Tonal" },   { kFaderBand1, "20-120" },
                   { kFaderBand1 + 1, "120-500" }, { kFaderBand1 + 2, "500-2k" }, { kFaderBand1 + 3, "2k-6k" },
                   { kFaderBand1 + 4, "6k-20k" },  { kFaderEnhance, "Enhance" },  { kFaderPreserve, "Preserve" } };
    int i = 0;
    for (const auto& [id, name] : faders)
    {
        const double fx = std::floor(ox + (208 + 52 * i + (i >= 2 ? 6 : 0)) * usc), fy = std::floor(top + 48 * usc),
                     fh = px(72);
        ++i;

        c.font(kFontButton);
        c.color(cMUTED, f.on ? 1 : 0.5);
        text(c, name, fx, top + 26 * usc);
        fader(c, f.host, id, fx, fy, fh, isPercent(id) ? cSIG : cAMB, f.on ? 1 : 0.4, false);
        if (in(fx - 24 * usc, top + 22 * usc, 48 * usc, 102 * usc))
        {
            hover = id;
            hovSpanH = fh;
        }

        c.font(kFontSmallNumber);
        if (edit == id)
            editBox(c, fx, top + 127 * usc, 46 * usc, 16 * usc, 3 * usc, top + 130 * usc);
        else
        {
            c.color(cTEXT, f.on ? 1 : 0.5);
            text(c, valueText(f.host, id), fx, top + 130 * usc);
        }
        if (in(fx - 24 * usc, top + 126 * usc, 48 * usc, 18 * usc))
            hover = kValue + id;
    }
}

// The ear: click to learn a noise print. It pulses while listening and is filled once a print is learned. Beside it its
// state, below it the Adaptive switch and a hint.
void AlfredView::drawNoisePrint(Frame& f, double top)
{
    Canvas& c = f.c;
    const double ex = std::floor(ox + 44 * usc), ey = std::floor(top + 44 * usc), er = 19 * usc;
    if (f.printMode == 1)
    {
        c.color(cACTO, 0.8 + 0.2 * std::sin(f.now * 6));
        c.circle(ex, ey, er, true);
        c.color(cBG);
    }
    else if (f.printMode == 2)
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
        hover = kEar;

    c.font(kFontHeading);
    c.color(cTEXT);
    c.textAt("Noise print", ox + 72 * usc, top + 30 * usc);
    c.font(kFontText);
    c.color(cMUTED);
    c.textAt(f.printMode == 1   ? "Listening ..."
             : f.printMode == 2 ? "Learned"
                                : "None, adaptive",
             ox + 72 * usc, top + 45 * usc);

    c.font(kFontHeading);
    const Box adaptive{ std::floor(ox + 28 * usc), std::floor(top + 82 * usc), px(84), px(18) };
    pill(c, adaptive, f.printMode == 0, "Adaptive");
    if (in(adaptive))
        hover = kAdaptive;
    c.font(kFontNote);
    c.color(cDIM);
    c.textAt("Alt-click the ear to clear", ox + 28 * usc, top + 116 * usc);
}

// The frame around the noise and tonal thresholds (a block of their own), the group captions, and a line between the
// band thresholds and the Signal faders.
void AlfredView::drawExpertCaptions(Canvas& c, double top, double height)
{
    const Box b{ std::floor(ox + 176 * usc), std::floor(top + 6 * usc), px(116), height - px(12) };
    c.color(cBG);
    rrect(c, b.x, b.y, b.w, b.h, 6 * usc, true);
    c.color(cBORD);
    rrect(c, b.x, b.y, b.w, b.h, 6 * usc, false);

    c.font(kFontButton);
    c.color(cMUTED);
    text(c, "Threshold", ox + (208 + 26) * usc, top + 11 * usc);
    c.color(cDIM);
    text(c, "Band thresholds (Hz)", ox + (214 + 52 * 4) * usc, top + 10 * usc);
    text(c, "Signal", ox + (214 + 52 * 7.5) * usc, top + 10 * usc);
    c.color(cLINE);
    c.rect(std::floor(ox + (214 + 52 * 6.5) * usc), top + px(10), 1, height - px(20));
}

// =====================================================================================================================
// The three parts
// =====================================================================================================================

// One part (0 Signal, 1 Noise, 2 Reverb) with name, fader, meter, value and S / M / delta.
void AlfredView::drawPart(Frame& f, int part)
{
    static const char* const names[kParts] = { "Signal", "Noise", "Reverb" };
    Canvas& c = f.c;
    const int id = kFaderSignal + part, col = partColor(part);
    const double kx = std::floor(ox + (124 + 216 * part) * usc), top = f.partsY;
    const bool muted = f.isOn(pMuteSignal + part), soloed = (f.solo & (1 << part)) > 0, inDelta = f.delta == part + 1;

    // a part is drawn faded when it is not heard: another part is soloed or in delta, it is muted, or power is off
    const bool faded = (f.solo > 0 && !soloed) || (f.delta > 0 && !inDelta) || (muted && f.delta == 0) || !f.on;
    const double alpha = faded ? 0.4 : 1;

    c.font(kFontPart);
    c.color(col, alpha);
    text(c, names[part], kx, top);
    // the Noise part carries a brush in front of its name
    if (part == 1)
    {
        const auto size = c.measure(names[part]);
        brush(c, std::floor(kx - size.w / 2 - 12 * usc), top + size.h * 0.5, 1.05 * usc, cBG);
    }

    // the fader, with its scale on the left and the level meter on the right
    const double ky = std::floor(top + 24 * usc), kh = px(118);
    c.font(kFontSmallNumber);
    c.color(cDIM);
    c.textAt("+24", kx - 56 * usc, ky - 6 * usc);
    c.textAt("0", kx - 48 * usc, ky + kh / 2 - 6 * usc);
    c.textAt("-inf", kx - 54 * usc, ky + kh - 6 * usc);
    fader(c, f.host, id, kx - 10 * usc, ky, kh, col, alpha, true);
    if (in(kx - 60 * usc, ky - 8 * usc, 104 * usc, kh + 16 * usc))
    {
        hover = id;
        hovSpanH = kh;
    }
    drawMeter(f, part, kx + 22 * usc, ky, kh);

    // the value; instead of the level it says Delta, Muted or Solo when one of those is on
    const Box value{ kx - 44 * usc, top + 146 * usc, 88 * usc, 22 * usc };
    c.font(kFontValue);
    if (edit == id)
        editBox(c, kx, value.y, value.w, value.h, 4 * usc, top + 150 * usc);
    else
    {
        c.color(cTEXT, alpha);
        text(c, inDelta ? "Delta" : muted ? "Muted" : soloed ? "Solo" : valueText(f.host, id), kx, top + 150 * usc);
    }
    if (in(value))
        hover = kValue + id;

    drawPartButtons(f, part, kx, muted, soloed);
}

// A part's level meter: 72 dB range, rises at once and falls by 2 % of its height per frame.
void AlfredView::drawMeter(Frame& f, int part, double x, double y, double height)
{
    const int NL = f.dsp.fftSize();
    const double power = part == 0 ? f.dsp.levelSignal() : part == 1 ? f.dsp.levelNoise() : f.dsp.levelReverb();
    const double db = 10 * std::log10(power * 8 / (3.0 * NL * NL) + TINY);
    meter[part] = std::max(clamp01((db + 72) / 72), meter[part] - 0.02);

    Canvas& c = f.c;
    const double w = std::max(3.0, px(6));
    x = std::floor(x);
    c.color(cHAIR);
    c.rect(x, y, w, height);
    c.color(partColor(part), f.on ? 1 : 0.4);
    c.rect(x, std::floor(y + height * (1 - meter[part])), w, std::ceil(height * meter[part]));
}

// Solo, mute and delta: a letter or a triangle on a soft rounded square, filled when on. kx: the middle of the part.
void AlfredView::drawPartButtons(Frame& f, int part, double kx, bool muted, bool soloed)
{
    Canvas& c = f.c;
    const double size = px(20), by = std::floor(f.partsY + 172 * usc);

    // the square; what is drawn next has the color that reads well on it
    auto square = [&](double bx, int id, bool lit, int fill, int symbol)
    {
        c.color(lit ? fill : cBORD);
        rrect(c, bx, by, size, size, 7 * usc, lit);
        c.color(lit ? symbol : cMUTED);
        if (in(bx, by, size, size))
            hover = id;
    };
    const int col = partColor(part), onCol = f.dark ? cBG : 0xFFFFFF;

    c.font(kFontHeading);
    double bx = std::floor(kx - size * 1.5 - 5 * usc);
    square(bx, kSolo + part, soloed, col, onCol);
    text(c, "S", bx + size / 2, by + size / 2 - 6 * usc);

    bx = std::floor(kx - size * 0.5);
    square(bx, kMute + part, muted, cCTL, cBG);
    text(c, "M", bx + size / 2, by + size / 2 - 6 * usc);

    // delta: an outlined triangle
    bx = std::floor(kx + size * 0.5 + 5 * usc);
    square(bx, kDelta + part, f.delta == part + 1, col, onCol);
    const double tipX = bx + size * 0.5, tipY = by + size * 0.28, leftX = bx + size * 0.25, rightX = bx + size * 0.75,
                 baseY = by + size * 0.72;
    c.line(tipX, tipY, leftX, baseY);
    c.line(leftX, baseY, rightX, baseY);
    c.line(rightX, baseY, tipX, tipY);
}

// Reset: an arrow that turns back, at the right of the S / M / delta buttons.
void AlfredView::drawReset(Frame& f)
{
    Canvas& c = f.c;
    const double rx = std::floor(ox + 648 * usc), ry = std::floor(f.partsY + 182 * usc), rr = 7 * usc;
    if (inCircle(rx, ry, rr + 5 * usc))
        hover = kReset;
    c.color(hover == kReset ? cTEXT : cMUTED);
    arcs(c, rx, ry, rr, 1.35, 6.05, 1.4 * usc);

    // the arrow head at the arc's start
    const double sn = std::sin(1.35), cs = std::cos(1.35);
    const double ax = rx + sn * (rr - 0.35 * usc), ay = ry - cs * (rr - 0.35 * usc);
    c.triangle(ax - cs * 5 * usc, ay - sn * 5 * usc, ax + sn * 3.4 * usc, ay - cs * 3.4 * usc, ax - sn * 3.4 * usc,
               ay + cs * 3.4 * usc);
}
