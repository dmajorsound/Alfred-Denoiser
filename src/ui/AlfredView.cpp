// Alfred's interface: one frame. See AlfredView.h for the overview.
//
// This file holds the frame itself - colors, layout, the order in which the areas are drawn - and the header.
//
// All sizes are written for the window at 100 % (664 pixels wide) and multiplied by usc, the current scale.
// Positions are rounded down to whole pixels so lines stay sharp.

#include "AlfredView.h"

#include "Presets.h"
#include "ViewUtil.h"

#include <chrono>

using namespace alfred_ui;

namespace
{
    // seconds on a steady clock (for double-clicks and blinking)
    double secondsNow()
    {
        using namespace std::chrono;
        return duration<double>(steady_clock::now().time_since_epoch()).count();
    }
} // namespace

// =====================================================================================================================
// The frame
// =====================================================================================================================

// Draws the whole window into c (width x height pixels) and handles the input. Each area marks the control under the
// mouse in hover while it draws (the last one drawn wins); the click, drag and key handling then acts on it. The footer
// comes after that, because its hint tells about the control under the mouse, and open panels come last, on top.
void AlfredView::frame(Canvas& c, int width, int height, Input& input, Host& host, const Info& info, int layoutHeight)
{
    Frame f{ c, input, host, info, host.dsp(), width, height, secondsNow() };
    f.dark = !f.isOn(pTheme);
    f.expert = f.isOn(pView);
    f.folded = !f.isOn(pSpectrum);
    f.on = f.isOn(pPower);
    f.sfx = f.isOn(pMode);
    f.analyzer = f.isOn(pAnalyzer);
    f.solo = iround(f.param(pSolo));
    f.delta = iround(f.param(pDelta));
    f.printMode = f.dsp.printMode();
    f.preset = AlfredPresets::current([&](int i) { return f.param(i); });

    mx = input.mouseX;
    my = input.mouseY;
    const bool left = (input.cap & 1) != 0, right = (input.cap & 2) != 0;
    f.held = left;
    f.press = left && !lbPrev;
    f.release = !left && lbPrev;
    f.rightPress = right && !rbPrev;
    lbPrev = left;
    rbPrev = right;

    setColors(f.dark);
    layout(f, layoutHeight);
    defineFonts(c);
    c.color(cBG);
    c.rect(0, 0, width, height);

    hover = kNone;
    hoverNotes(f);
    drawHeader(f);
    drawSpectrumBar(f);
    if (!f.folded)
        drawSpectrum(f);
    if (f.expert)
        drawExpert(f);
    for (int part = 0; part < kParts; ++part)
        drawPart(f, part);
    drawReset(f);

    // an open panel takes all the input
    if (help)
        helpInput(f);
    if (logPanel && !help)
        logInput(f);
    if (presets && !help && !logPanel)
        presetInput(f);
    handleInput(f);
    hoverPrev = hover;

    drawFooter(f);
    if (help)
        drawHelp(f);
    if (logPanel && !help)
        drawLog(f);
    if (presets && !help)
        drawPresets(f);
}

// Controls stay gray, only signals carry color.
void AlfredView::setColors(bool dark)
{
    cACT = 0x8CC8F2;
    cACTX = 0x0F2638;
    if (dark)
    {
        cBG = 0x1C1D1F;
        cSURF = 0x2A2C2F;
        cBORD = 0x4E5257;
        cTEXT = 0xECECEC;
        cMUTED = 0xA3A7AC;
        cLINE = 0x33363A;
        cHAIR = 0x44484D;
        cRULE = cHAIR;
        cDIM = 0x767B81;
        cSTAGE = 0x161719;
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
        cRULE = cBORD;
        cDIM = 0x8C9298;
        cSTAGE = 0xFFFFFF;
        cACTO = 0x3F8FCC;
        cCTL = 0x4F555B;
        cSIG = 0x3F8FCC;
        cAMB = 0xD24A50;
        cREV = 0x8578B8;
        cIN = 0x6A7580;
    }
}

// The scale, and where the areas are. With the spectrum folded away a slim bar stands in its place and the window holds
// only the controls.
void AlfredView::layout(Frame& f, int layoutHeight)
{
    // fix: the height of everything except the spectrum, at 100 %. The scale follows the window: as wide as it
    // fits, and as tall as it fits with at least 110 pixels of spectrum. The spectrum takes whatever height is left.
    const double fix = (f.expert ? 491 : 327) + (f.folded ? 14 : 22);
    const int height = layoutHeight > 0 ? layoutHeight : f.height;
    usc = std::max(0.5, std::min(f.width / 664.0, height / (fix + (f.folded ? 0 : 110))));

    // the height the window should have (240 pixels of spectrum when it is open), and a key the editor watches
    wantH = fix + (f.folded ? 0 : 240);
    wantK = 1 + (f.folded ? 1 : 0) + 2 * (f.expert ? 1 : 0);

    // the left edge: the layout is centered when the window is wider than it
    ox = std::floor((f.width - 664 * usc) / 2 - 8 * usc);

    // the spectrum, then the Expert block, then the three parts, then the footer
    sx = std::floor(ox + 16 * usc);
    sw = px(648);
    sy = px(78);
    sh = f.folded ? 0 : std::floor(std::max(110.0, height / usc - fix) * usc);
    f.expertY = f.folded ? px(82) : sy + sh + px(12);
    f.partsY = f.expert ? f.expertY + px(152) + px(12) : f.expertY;
    f.footY = f.partsY + 204 * usc;
}

// Why built-in fonts (2026-11-23 Liberation Sans; since 2026-11-28, 0.51, Mulish + Red Hat Mono, both OFL): the
// layout is the same on Mac and Windows whatever fonts the system has.
void AlfredView::defineFonts(Canvas& c) const
{
    c.defineFont(kFontName, false, px(21), true);
    c.defineFont(kFontText, false, px(12.5), false);
    c.defineFont(kFontNote, false, px(11), false);
    c.defineFont(kFontPart, false, px(14), true);
    c.defineFont(kFontPanelTitle, false, px(15), true);
    c.defineFont(kFontHeading, false, px(11.5), true);
    c.defineFont(kFontButton, false, px(11), true);
    c.defineFont(kFontHint, false, px(10), false);
    c.defineFont(kFontFooter, false, px(10.5), false);
    c.defineFont(kFontValue, true, px(15), false);
    c.defineFont(kFontSmallNumber, true, px(10), false);
}

// =====================================================================================================================
// The header
// =====================================================================================================================

void AlfredView::drawHeader(Frame& f)
{
    Canvas& c = f.c;
    drawMark(c);
    drawHelpButton(c);
    drawPower(f);

    // the name and the line under it
    c.font(kFontName);
    c.color(cTEXT);
    c.textAt("Alfred", ox + 50 * usc, 8 * usc);
    c.font(kFontHint);
    c.color(cMUTED);
    c.textAt("A simple Denoiser at your Service", ox + 51 * usc, 30 * usc);

    drawTheme(f);
    drawMode(f);
    drawTabs(f);
}

// Why (2026-11-26, 0.45 and 0.46): first the Alfred icon top left, then the bow tie alone as the mark, larger,
// drawn as shapes.
// The Alfred mark top left: the bow tie, drawn as shapes so it stays sharp at any size, with the blue dot in the knot.
void AlfredView::drawMark(Canvas& c)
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

// Help: a "?" in a circle, left of the power button. A click opens the help panel with the manual link.
void AlfredView::drawHelpButton(Canvas& c)
{
    const double qx = std::floor(ox + 484 * usc), qy = headerY() + headerH() / 2, qr = 9 * usc;
    if (inCircle(qx, qy, qr + 3 * usc))
        hover = kHelp;
    const bool lit = help || hover == kHelp;
    if (lit)
    {
        c.color(cACT);
        c.circle(qx, qy, qr, true);
    }
    c.color(lit ? cACTO : cDIM);
    c.circle(qx, qy, qr, false);
    // on the light-blue circle the "?" is dark, so it stays readable
    if (lit)
        c.color(cACTX);
    c.font(kFontHeading);
    text(c, "?", qx, qy - 5.6 * usc);
}

// The power button (linked to the host's bypass) sits at the right, before Voice / SFX.
void AlfredView::drawPower(Frame& f)
{
    Canvas& c = f.c;
    const double cx = std::floor(ox + 507 * usc), cy = headerY() + headerH() / 2, r = 9 * usc;
    if (inCircle(cx, cy, r + 3 * usc))
        hover = kPower;

    c.color(f.on ? cACT : cDIM);
    if (f.on)
        c.circle(cx, cy, r, true);
    c.circle(cx, cy, r, false);

    // the power symbol: an open circle with a stroke through the gap
    c.color(f.on ? cACTX : cDIM);
    arcs(c, cx, cy, 4 * usc, 0.75, 5.53, 1.3 * usc);
    c.rect(std::floor(cx - 0.65 * usc), std::floor(cy - 5.8 * usc), std::max(1.0, px(1.4)), px(5));
}

// The theme button shows the mode it is in. Dark = a crescent moon, light = a sun, both drawn in outlines.
void AlfredView::drawTheme(Frame& f)
{
    Canvas& c = f.c;
    const double tx = std::floor(ox + 652 * usc), ty = px(23), tr = 9 * usc;
    c.color(cTEXT);
    if (f.dark)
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
        hover = kTheme;
}

// The mode, at the right: Voice (keeps the voice) or SFX (keeps any sound). The dot lights while a voice is detected.
void AlfredView::drawMode(Frame& f)
{
    Canvas& c = f.c;
    const Box voice{ std::floor(ox + 524 * usc), headerY(), px(56), headerH() };
    const Box sfx{ std::floor(ox + 584 * usc), headerY(), px(44), headerH() };
    if (in(voice))
        hover = kVoice;
    if (in(sfx))
        hover = kSfx;
    c.font(kFontButton);
    button(c, voice, !f.sfx, hover == kVoice, "    Voice");
    button(c, sfx, f.sfx, hover == kSfx, "SFX");

    // on the light-blue button: dark while a voice is detected, a soft blue otherwise
    c.color(f.sfx ? cDIM : f.on && f.dsp.voiceGate() > 0.5 ? cACTX : 0x5C8DB2);
    c.circle(voice.x + px(10), voice.y + std::floor(voice.h / 2), std::max(2.0, 2.5 * usc), true);
}

// The view: two tabs on the header line. Basic is what a new instance opens with.
void AlfredView::drawTabs(Frame& f)
{
    Canvas& c = f.c;
    const double line = px(46), top = px(15);
    const Box basic{ std::floor(ox + 208 * usc), top, px(70), line - top };
    const Box expert{ std::floor(ox + 282 * usc), top, px(76), line - top };
    if (in(basic))
        hover = kBasicTab;
    if (in(expert))
        hover = kExpertTab;
    c.font(kFontHeading);
    tab(c, basic.x, basic.w, !f.expert, hover == kBasicTab, "Basic");
    tab(c, expert.x, expert.w, f.expert, hover == kExpertTab, "Expert");

    // everything of the tabs below the header line is cut off, then the line, open under the tab that is showing
    c.color(cBG);
    c.rect(basic.x - 2, line, expert.x + expert.w - basic.x + 4, px(10));
    c.color(cRULE);
    c.rect(ox, line, px(680), 1);
    c.color(cBG);
    const Box& open = f.expert ? expert : basic;
    const double b = std::max(1.0, px(1.4));
    c.rect(open.x + b, line, open.w - 2 * b, 1);
}
