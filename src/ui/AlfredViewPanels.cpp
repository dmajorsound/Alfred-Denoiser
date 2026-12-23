// Alfred's interface: what opens on top of the window - the help, the error log and the preset menu.
//
// Each has its layout (where its boxes are), its input and its drawing. While one is open, only its own controls react:
// its input runs before all other mouse handling and uses the click up. The drawing comes at the very end of the frame.

#include "AlfredView.h"

#include "Presets.h"
#include "ViewUtil.h"

using namespace alfred_ui;

namespace
{
    // takes all typed keys; true when Esc was among them
    bool escapeTyped(AlfredView::Input& input)
    {
        const bool escape = std::find(input.keys.begin(), input.keys.end(), 27) != input.keys.end();
        input.keys.clear();
        return escape;
    }
} // namespace

// A panel on top of the darkened window (down to the footer's line), with its title.
void AlfredView::drawPanel(Frame& f, const Box& b, const std::string& title)
{
    Canvas& c = f.c;
    c.color(0x000000, 0.35);
    c.rect(0, 0, f.width, std::floor(footerLine(f) - 20 * usc));
    c.color(cSURF);
    rrect(c, b.x, b.y, b.w, b.h, 8 * usc, true);
    c.color(cBORD);
    rrect(c, b.x, b.y, b.w, b.h, 8 * usc, false);
    c.font(kFontPanelTitle);
    c.color(cTEXT);
    c.textAt(title, b.x + 20 * usc, b.y + 16 * usc);
}

// =====================================================================================================================
// Help
// =====================================================================================================================

AlfredView::HelpLayout AlfredView::helpLayout() const
{
    const double w = px(440), h = px(206), x = std::floor(ox + 8 * usc + (664 * usc - w) / 2), y = px(50);
    const double bh = px(22), by = std::floor(y + h - 20 * usc - bh);
    HelpLayout l;
    l.panel = { x, y, w, h };
    l.manual = { std::floor(x + 20 * usc), by, px(118), bh };
    l.log = { std::floor(l.manual.x + l.manual.w + 10 * usc), by, px(96), bh };
    l.close = { std::floor(x + w - 20 * usc - px(70)), by, px(70), bh };
    return l;
}

// Esc or a click outside closes the help.
void AlfredView::helpInput(Frame& f)
{
    const HelpLayout l = helpLayout();
    hover = in(l.manual)  ? kHelpManual
            : in(l.log)   ? kHelpLog
            : in(l.close) ? kHelpClose
            : in(l.panel) ? kHelpPanel
                          : kHelpOutside;

    if (escapeTyped(f.input))
        help = false;
    if (!f.press)
        return;
    f.press = false;

    if (hover == kHelpManual)
        f.host.openManual();
    else if (hover == kHelpLog)
        openLog(f.host);
    if (hover != kHelpPanel)
        help = false;
}

// Why (2026-11-26, 0.49): a short help behind the ? button, and READ MANUAL opens the manual on dmajorsound.com.
// Since 0.56 it also opens the error log.
void AlfredView::drawHelp(Frame& f)
{
    Canvas& c = f.c;
    const HelpLayout l = helpLayout();
    drawPanel(f, l.panel, "Alfred Help");

    static const char* const lines[] = {
        "Signal, Noise, Reverb: 0 dB keeps a part as it is, lower turns it down.",
        "S solos a part (Shift adds more), M mutes it, the triangle plays what it removes.",
        "Voice keeps the voice. SFX keeps any sound and removes only steady noise.",
        "Expert: noise print (the ear), thresholds, Enhance, Preserve Transients.",
        "Double-click resets a fader, Shift moves it finely, click a number to type."
    };
    c.font(kFontText);
    c.color(cMUTED);
    int row = 0;
    for (const char* line : lines)
        c.textAt(line, l.panel.x + 20 * usc, l.panel.y + 44 * usc + row++ * 20 * usc);

    c.font(kFontButton);
    button(c, l.manual, true, hover == kHelpManual, "Read manual");
    button(c, l.log, false, hover == kHelpLog, "Error log");
    button(c, l.close, false, hover == kHelpClose, "Close");
}

// =====================================================================================================================
// Error log
// =====================================================================================================================

// The panel is as large as the window allows above the hint line.
AlfredView::LogLayout AlfredView::logLayout(const Frame& f) const
{
    const double w = px(560), x = std::floor(ox + 8 * usc + (664 * usc - w) / 2), y = px(46);
    const double h = std::floor(std::max(150 * usc, std::min(250 * usc, f.footY - 8 * usc - y)));
    const double bh = px(22), by = std::floor(y + h - 16 * usc - bh);
    LogLayout l;
    l.panel = { x, y, w, h };
    l.send = { std::floor(x + 20 * usc), by, px(124), bh };
    l.save = { std::floor(l.send.x + l.send.w + 10 * usc), by, px(104), bh };
    l.clear = { std::floor(l.save.x + l.save.w + 10 * usc), by, px(64), bh };
    l.close = { std::floor(x + w - 20 * usc - px(70)), by, px(70), bh };
    return l;
}

// Opens the log: everything in it counts as seen.
void AlfredView::openLog(Host& host)
{
    logPanel = true;
    host.logSeen();
}

// Esc or a click outside closes the log.
void AlfredView::logInput(Frame& f)
{
    const LogLayout l = logLayout(f);
    hover = in(l.send)    ? kLogSend
            : in(l.save)  ? kLogSave
            : in(l.clear) ? kLogClear
            : in(l.close) ? kLogClose
            : in(l.panel) ? kLogPanel
                          : kLogOutside;

    if (escapeTyped(f.input))
        logPanel = false;
    if (f.press)
    {
        f.press = false;
        switch (hover)
        {
            case kLogSend:
                f.host.logSend();
                break;
            case kLogSave:
                f.host.logSave();
                break;
            case kLogClear:
                f.host.logClear();
                break;
            case kLogPanel:
                break;
            default:
                logPanel = false;
                break;
        }
    }

    // new entries while it is open count as seen as well
    if (logPanel && f.info.logUnseen > 0)
        f.host.logSeen();
}

// The newest entries first, each with a dot for its level (red error, amber warning, gray info), its time, and its
// text over up to two lines.
void AlfredView::drawLog(Frame& f)
{
    Canvas& c = f.c;
    const LogLayout l = logLayout(f);
    const double left = l.panel.x + 20 * usc;
    drawPanel(f, l.panel, "Error log");
    c.font(kFontHint);
    c.color(cMUTED);
    c.textAt("Nothing is sent by itself. The file holds no names; your mail program asks before anything goes out.",
             left, l.panel.y + 38 * usc);

    // the entries, as many as fit above the buttons
    const double tx = l.panel.x + 112 * usc, tw = l.panel.x + l.panel.w - 20 * usc - tx, rowH = px(15);
    const double bottom = l.send.y - 10 * usc;
    double y = std::floor(l.panel.y + 60 * usc);
    c.font(kFontNote);
    if (f.info.log.empty())
    {
        c.color(cDIM);
        c.textAt("The log is empty: nothing has gone wrong.", left, y);
    }
    const int dots[3] = { cDIM, f.dark ? 0xF0B54A : 0xE29A2E, f.dark ? 0xF07A72 : 0xD24A50 }; // info, warning, error
    int shown = 0;
    for (const auto& e : f.info.log)
    {
        const auto lines = wrap(c, e.text, tw, 2);
        if (y + rowH * (double)lines.size() > bottom)
            break;
        c.color(dots[std::max(0, std::min(2, e.level))]);
        c.circle(l.panel.x + 24 * usc, y + rowH * 0.5, 3 * usc, true);
        c.color(cMUTED);
        c.textAt(e.when, l.panel.x + 34 * usc, y);
        c.color(e.level == 0 ? cMUTED : cTEXT);
        for (const auto& line : lines)
        {
            c.textAt(line, tx, y);
            y += rowH;
        }
        y += px(3);
        ++shown;
    }
    if (shown < (int)f.info.log.size())
    {
        c.color(cDIM);
        c.font(kFontHint);
        c.textAt(fmt("... and %d older entries. Save the file to see them all.", (int)f.info.log.size() - shown), tx,
                 std::min(y, bottom - rowH + 6 * usc));
    }

    c.font(kFontButton);
    button(c, l.send, true, hover == kLogSend, "Send to support");
    button(c, l.save, false, hover == kLogSave, "Save as file");
    button(c, l.clear, false, hover == kLogClear, "Clear");
    button(c, l.close, false, hover == kLogClose, "Close");
}

// =====================================================================================================================
// Preset menu
// =====================================================================================================================

// The menu hangs below its button, both end at the same place on the right.
AlfredView::Box AlfredView::presetMenu() const
{
    const Box b = presetButton();
    const double w = std::max(b.w, px(196));
    return { b.x + b.w - w, b.y + b.h + px(4), w, presetRow() * AlfredPresets::kCount + 2 * presetPad() };
}

// Esc or a click outside closes the menu.
void AlfredView::presetInput(Frame& f)
{
    const Box m = presetMenu();
    hover = kPresetOutside;
    if (in(m))
    {
        const int row = (int)std::floor((my - m.y - presetPad()) / presetRow());
        hover = row >= 0 && row < AlfredPresets::kCount ? kPresetEntry + row : kPresetPanel;
    }

    if (escapeTyped(f.input))
        presets = false;
    if (!f.press)
        return;
    f.press = false;

    if (hover >= kPresetEntry)
    {
        // the preset's sound, in one change for the host's undo
        uint64_t mask = 0;
        for (int p : AlfredPresets::kSound)
        {
            f.host.setParam(p, AlfredPresets::valueOf(hover - kPresetEntry, p));
            mask |= bitOf(p);
        }
        f.changed(mask);
    }
    if (hover != kPresetPanel)
        presets = false;
}

// The preset the values are now stands in the accent color, with a dot in front.
void AlfredView::drawPresets(Frame& f)
{
    Canvas& c = f.c;
    const Box m = presetMenu();
    const double rowH = presetRow();
    c.color(cSURF);
    rrect(c, m.x, m.y, m.w, m.h, 6 * usc, true);
    c.color(cBORD);
    rrect(c, m.x, m.y, m.w, m.h, 6 * usc, false);
    c.font(kFontNote);
    for (int p = 0; p < AlfredPresets::kCount; ++p)
    {
        const double y = m.y + presetPad() + p * rowH;
        const bool hot = hover == kPresetEntry + p, current = p == f.preset;
        if (hot)
        {
            c.color(cACTO, 0.16);
            c.rect(m.x + px(3), y, m.w - px(6), rowH);
        }
        if (current)
        {
            c.color(cACTO);
            c.circle(m.x + 12 * usc, y + rowH * 0.5, 2.5 * usc, true);
        }
        c.color(current ? cACTO : hot ? cTEXT : cMUTED);
        const char* name = AlfredPresets::kList[p].name;
        c.textAt(name, m.x + 22 * usc, std::floor(y + (rowH - c.measure(name).h) / 2));
    }
}
