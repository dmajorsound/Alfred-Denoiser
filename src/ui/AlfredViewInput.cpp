// Alfred's interface: what the mouse and the keyboard do. The areas only drew themselves and found the control under
// the mouse (hover); here the input acts on it.

#include "AlfredView.h"

#include "ViewUtil.h"

#include <cstdlib>

using namespace alfred_ui;

namespace
{
    // the bits of Input::cap that change what a click does
    constexpr int kCommand = 4, kShift = 8, kAlt = 16;

    // fader values are kept to one decimal
    double roundTenth(double v)
    {
        return std::floor(v * 10 + 0.5) / 10;
    }
} // namespace

void AlfredView::handleInput(Frame& f)
{
    if (edit)
        typeValue(f);
    f.input.keys.clear();

    if (f.press)
        click(f);
    dragFader(f);
    turnWheel(f);
}

// Typing a value: click the number, type, Enter to set, Esc to leave it. A click anywhere else sets the value too.
void AlfredView::typeValue(Frame& f)
{
    auto& keys = f.input.keys;
    while (edit && !keys.empty())
    {
        const int ch = keys.front();
        keys.pop_front();
        if (ch == 13)
            commitValue(f.host);
        else if (ch == 27)
            edit = 0;
        else if (ch == 8)
        {
            if (!editText.empty())
                editText.pop_back();
        }
        else if (((ch >= '0' && ch <= '9') || ch == '-' || ch == '.' || ch == ',') && editText.size() < 7)
            editText.push_back(ch == ',' ? '.' : (char)ch);
    }

    if (f.press && hover != kValue + edit)
        commitValue(f.host);
}

// Sets the typed value (if it reads as a number) and leaves typing.
void AlfredView::commitValue(Host& h)
{
    char* end = nullptr;
    const double v = std::strtod(editText.c_str(), &end);
    if (edit && end != editText.c_str())
    {
        set(h, edit, v);
        h.touch(maskOf(edit), true);
    }
    edit = 0;
}

// A click: what it does depends on the control under the mouse.
void AlfredView::click(Frame& f)
{
    if (isFader(hover))
    {
        clickFader(f);
        return;
    }
    if (hover > kValue && isFader(hover - kValue))
    {
        // a click on a value: start typing a new one
        edit = hover - kValue;
        editText.clear();
        return;
    }

    switch (hover)
    {
        case kSolo:
        case kSolo + 1:
        case kSolo + 2:
        {
            // click: this part alone (or off again). Shift-click: add it to, or take it out of, the parts already
            // soloed
            const int bit = 1 << (hover - kSolo);
            f.change(pSolo, (f.input.cap & kShift) ? f.solo ^ bit : f.solo == bit ? 0 : bit);
            break;
        }
        case kMute:
        case kMute + 1:
        case kMute + 2:
        {
            const int p = pMuteSignal + (hover - kMute);
            f.change(p, f.isOn(p) ? 0 : 1);
            break;
        }
        case kDelta:
        case kDelta + 1:
        case kDelta + 2:
        {
            // one part at a time; a second click switches it off
            const int part = hover - kDelta + 1;
            f.change(pDelta, f.delta == part ? 0 : part);
            break;
        }
        case kPower:
            f.change(pPower, f.on ? 0 : 1);
            break;
        case kAdaptive:
            f.host.clearPrint();
            break;
        case kEar:
            // learn a print (start / stop), or Alt-click to clear it
            if (f.input.cap & kAlt)
                f.host.clearPrint();
            else
                f.host.learn();
            break;
        case kBasicTab:
            f.change(pView, 0);
            break;
        case kExpertTab:
            f.change(pView, 1);
            break;
        case kReset:
            resetSound(f);
            break;
        case kTheme:
            f.change(pTheme, f.dark ? 1 : 0);
            break;
        case kVoice:
            f.change(pMode, 0);
            break;
        case kSfx:
            f.change(pMode, 1);
            break;
        // opening the display leaves the analyzer as it is: off, unless switched on in the display
        case kSpectrumBar:
            f.change(pSpectrum, f.folded ? 1 : 0);
            break;
        case kAnalyzer:
            f.change(pAnalyzer, f.analyzer ? 0 : 1);
            break;
        case kHelp:
            help = true;
            break;
        case kPresetButton:
            presets = true;
            break;
        case kUpdateNote:
            f.host.updateClick();
            break;
        case kLogNote:
            openLog(f.host);
            break;
        default:
            break;
    }
}

// Command-click or double-click: back to the default. Otherwise a drag starts.
void AlfredView::clickFader(Frame& f)
{
    if ((f.input.cap & kCommand) || (hover == lastClicked && f.now - lastClickAt < 0.3))
    {
        set(f.host, hover, AlfredParams::info(paramOf(hover)).def);
        f.host.touch(maskOf(hover), true);
        drag = 0;
    }
    else
    {
        drag = hover;
        dragY = my;
        dragAcc = posOf(f.host, hover);
        dragH = hovSpanH;
    }
    lastClicked = hover;
    lastClickAt = f.now;
}

// Reset: all faders, solo, mute and delta back to their defaults, in one change for the host's undo.
// View, theme, mode, power, the engines and the noise print stay as they are.
void AlfredView::resetSound(Frame& f)
{
    static const int reset[] = { pSignal,     pNoise,    pReverb,   pSolo,  pMuteSignal, pMuteNoise,
                                 pMuteReverb, pNoiseThr, pTonalThr, pBand1, pBand2,      pBand3,
                                 pBand4,      pBand5,    pEnhance,  pDelta, pPreserve };
    uint64_t mask = 0;
    for (int p : reset)
    {
        f.host.setParam(p, AlfredParams::info(p).def);
        mask |= bitOf(p);
    }
    f.changed(mask);
}

// Dragging a fader: the movement in pixels moves the position by the same share of the fader's height
// (Shift: five times finer).
void AlfredView::dragFader(Frame& f)
{
    if (!drag)
        return;
    if (f.held)
    {
        if (std::fabs(my - dragY) > 0)
        {
            dragAcc += (dragY - my) / std::max(1.0, dragH) * ((f.input.cap & kShift) ? 0.2 : 1);
            dragAcc = clamp01(dragAcc);
            dragY = my;
            set(f.host, drag, roundTenth(valueAt(drag, dragAcc)));
        }
        hover = drag;
    }
    else if (f.release)
    {
        // the drag ends: tell the host the gesture is over
        f.host.touch(maskOf(drag), true);
        drag = 0;
    }
}

// The mouse wheel over a fader: 1 % of its travel per step (Shift: 0.2 %).
void AlfredView::turnWheel(Frame& f)
{
    const double wheel = f.input.wheel;
    f.input.wheel = 0;
    if (!(std::fabs(wheel) > 0) || !isFader(hover))
        return;

    const double step = (wheel > 0 ? 1 : -1) * ((f.input.cap & kShift) ? 0.002 : 0.01);
    set(f.host, hover, roundTenth(valueAt(hover, posOf(f.host, hover) + step)));
    f.host.touch(maskOf(hover), true);
}
