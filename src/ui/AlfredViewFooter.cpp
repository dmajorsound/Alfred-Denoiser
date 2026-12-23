// Alfred's interface: the hint line and the footer with its two notes (a newer version, new errors in the log).
//
// Why (Bernd's rule for all his tools; dmajorsound mark in the corner since 2026-11-25, 0.33): the same footer in
// every dmajorsound tool: a line above it, the version info left ("developed with AI assistance"),
// "dmajorsound.com" next to the dmajorsound logo right.

#include "AlfredView.h"

#include "Presets.h"
#include "ViewUtil.h"

using namespace alfred_ui;

// The notes are drawn at the end of the frame; their places are known from the frame before.
void AlfredView::hoverNotes(Frame& f)
{
    if (f.info.update && updateNote.w > 0 && in(updateNote))
    {
        hover = kUpdateNote;
        // right-click: the menu (download only, the download folder, what's new)
        if (f.rightPress && !help)
            f.host.updateMenu();
    }
    if (f.info.logUnseen > 0 && logNote.w > 0 && in(logNote))
        hover = kLogNote;
}

// The hint line, a dividing line, and below it the version on the left and dmajorsound.com in the right corner.
void AlfredView::drawFooter(Frame& f)
{
    Canvas& c = f.c;
    const double middle = footerLine(f);
    c.color(cRULE);
    c.rect(ox, std::floor(f.footY + 20 * usc), px(680), 1);

    c.font(kFontFooter);
    c.color(cMUTED);
    const std::string version = "V " + f.info.version + " - developed with AI assistance";
    const double textY = std::floor(middle - c.measure(version).h / 2);
    c.textAt(version, ox + 16 * usc, textY);

    // the dmajorsound mark sits in the bottom right corner, "dmajorsound.com" to its left, both on one center line
    const std::string site = "dmajorsound.com";
    const double siteX = std::floor(ox + 664 * usc - logoWidth() - 6 * usc - c.measure(site).w);
    c.textAt(site, siteX, textY);
    logo(c, std::floor(ox + 664 * usc), middle);

    // the notes end 14 px before "dmajorsound.com"; the errors stand left of the update when both are there
    updateNote.w = logNote.w = 0;
    if (f.info.update)
        drawUpdateNote(f, siteX - 14 * usc);
    if (f.info.logUnseen > 0)
        drawLogNote(f, updateNote.w > 0 ? updateNote.x - 10 * usc : siteX - 14 * usc);

    drawHint(f);
}

// A newer Alfred has been released: a light red dot and the note in red, its right end at right.
void AlfredView::drawUpdateNote(Frame& f, double right)
{
    enum
    {
        kLoading = 1,
        kLoaded,
        kFailed
    };
    Canvas& c = f.c;
    const Info& info = f.info;
    const std::string note = info.updDl == kLoading  ? fmt("Downloading %d.%d ... %d%%", info.updA, info.updB,
                                                           (int)std::floor(info.updProg * 100))
                             : info.updDl == kLoaded ? fmt("%d.%d downloaded", info.updA, info.updB)
                             : info.updDl == kFailed ? std::string("Download failed")
                                                     : fmt("%d.%d is out", info.updA, info.updB);
    const auto size = c.measure(note);
    const double tx = std::floor(right - size.w), dr = 3.5 * usc, dx = tx - px(4) - dr, dy = footerLine(f);

    c.color(0xF06E6E);
    if (info.updDl == kLoading)
    {
        // a thin ring that fills from the top as the file comes in
        c.circle(dx, dy, dr, false);
        const double step = 2 * PI / 32;
        double a = 0;
        const int n = iround(clamp01(info.updProg) * 32);
        for (int i = 0; i < n; ++i, a += step)
            c.triangle(dx, dy, dx + std::sin(a) * dr, dy - std::cos(a) * dr, dx + std::sin(a + step) * dr,
                       dy - std::cos(a + step) * dr);
    }
    else // the dot blinks until the file is there
        c.circle(dx, dy, dr, info.updDl == kLoaded || info.updDl == kFailed || blinkOn(f.now));

    c.color(f.dark ? 0xFF7A6E : 0xC8423B); // a softer red in dark mode
    c.textAt(note, tx, std::floor(dy - size.h / 2));

    const double x = std::floor(dx - dr - 4 * usc);
    updateNote = { x, std::floor(dy - 9 * usc), std::floor(tx + size.w + 4 * usc) - x, px(18) };
}

// Why only errors (2026-12-14, 0.56, Bernd): blink only for serious problems, never distract while working.
// Something went seriously wrong (ErrorLog.h; warnings stay quiet): an amber dot that blinks, and how many errors are
// new, its right end at right. A click opens the log.
void AlfredView::drawLogNote(Frame& f, double right)
{
    Canvas& c = f.c;
    const std::string note = f.info.logUnseen == 1 ? std::string("1 error") : fmt("%d errors", f.info.logUnseen);
    const auto size = c.measure(note);
    const double tx = std::floor(right - size.w), dr = 3.5 * usc, dx = tx - px(4) - dr, dy = footerLine(f);
    const bool hot = hover == kLogNote;

    c.color(f.dark ? 0xF0B54A : 0xE29A2E);
    c.circle(dx, dy, dr, hot || blinkOn(f.now));
    c.color(f.dark ? 0xF0B54A : 0xA8650F);
    c.textAt(note, tx, std::floor(dy - size.h / 2));
    if (hot)
        c.rect(tx, std::floor(dy + size.h / 2), size.w, std::max(1.0, std::floor(usc)));

    const double x = std::floor(dx - dr - 4 * usc);
    logNote = { x, std::floor(dy - 9 * usc), std::floor(tx + size.w + 4 * usc) - x, px(18) };
}

// The hint line above the footer: what the control under the mouse does, or else the current state.
void AlfredView::drawHint(Frame& f)
{
    Canvas& c = f.c;
    std::string hint = hover == kUpdateNote ? f.host.updateTip() : hintFor(f);
    c.color(cMUTED);
    if (hint.empty())
    {
        if (!f.on)
            hint = "Bypassed.";
        // Why (2026-12-13, 0.55): Voice mode has no engine switch any more, so a missing network is said in red, and
        // the classic engine keeps working. the neural engine's files are missing (a broken install): Voice mode runs
        // the classic engine
        else if (f.info.neural == 2 && !f.sfx)
        {
            c.color(0xF04545);
            hint = "Neural engine files are missing: please reinstall Alfred. The classic engine runs meanwhile.";
        }
        else if (f.printMode == 2)
            hint = "Using the learned noise print.";
        else if (f.printMode == 1)
            hint = "Learning the noise print: click the ear again to stop.";
        else
            hint = "Double-click resets a fader, Shift moves it in fine steps, click a number to type it.";
    }
    c.font(kFontText);
    c.textAt(hint, ox + 16 * usc, std::floor(f.footY));
}

// The hint for the control under the mouse, or "" when there is none.
std::string AlfredView::hintFor(const Frame& f) const
{
    if (hover >= kPresetEntry && hover < kPresetEntry + AlfredPresets::kCount)
        return AlfredPresets::kList[hover - kPresetEntry].hint;
    if (hover > kValue && isFader(hover - kValue))
        return "Click to type a value. Enter sets it, Esc leaves it.";

    switch (hover)
    {
        // the parts
        case kFaderSignal:
            return "Signal: level of the sound you want to keep.";
        case kFaderSignal + 1:
            return f.sfx ? "Noise: level of the steady background noise."
                         : "Noise: level of everything that is not the voice.";
        case kFaderSignal + 2:
            return "Reverb: level of the room tail behind the sound.";
        case kSolo:
        case kSolo + 1:
        case kSolo + 2:
            return "Solo: hear this part alone. Shift-click adds another part, e.g. Noise + Reverb.";
        case kMute:
        case kMute + 1:
        case kMute + 2:
            return "Mute: silence this part.";
        case kDelta:
        case kDelta + 1:
        case kDelta + 2:
            return "Delta: hear only what this fader takes away from its part.";
        case kReset:
            return "Reset: all faders back to their defaults. The noise print stays.";

        // the header and the spectrum
        case kPower:
            return "Power: bypass. The delay stays compensated.";
        case kBasicTab:
            return "Basic tab: three levels with solo and mute.";
        case kExpertTab:
            return "Expert tab: noise print, thresholds, Enhance and Preserve Transients.";
        case kTheme:
            return f.dark ? "Dark mode. Click for light." : "Light mode. Click for dark.";
        case kVoice:
            return "Voice: keeps the voice, treats everything else as noise. The dot lights on a voice.";
        case kSfx:
            return "SFX: keeps any sound and removes only the steady noise.";
        case kHelp:
            return "Help: what the controls do, a link to the manual, and the error log.";
        case kSpectrum:
            return f.analyzer ? "Gray: input. Colors: what you hear of each part."
                              : "The analyzer is off. The faders and meters still work.";
        case kSpectrumBar:
            return f.folded
                       ? "Spectrum: click to open the display. The analyzer stays off until you switch it on there."
                       : "Spectrum: click to fold the display away.";
        case kAnalyzer:
            return f.analyzer ? "Analyzer: click to switch the spectrum off and save CPU."
                              : "Analyzer: off, it costs no CPU. Click to show the spectrum.";

        // the Expert tab
        case kAdaptive:
            return "Adaptive: drop the noise print and follow the noise floor.";
        case kEar:
            return f.printMode == 1 ? "Listening. Click again to stop and keep the noise print."
                                    : "Learn: click, play only the noise, click again. Alt-click clears the print.";
        case kFaderNoiseThr:
            return "Noise threshold: higher treats more as noise, lower keeps more.";
        case kFaderTonalThr:
            return "Tonal threshold: higher removes more hum and steady tones, lower protects tonal sounds.";
        case kFaderBand1:
            return "Band threshold 20 - 120 Hz: up cleans harder here, down keeps more.";
        case kFaderBand1 + 1:
            return "Band threshold 120 - 500 Hz: up cleans harder here, down keeps more.";
        case kFaderBand1 + 2:
            return "Band threshold 500 Hz - 2 kHz: up cleans harder here, down keeps more.";
        case kFaderBand1 + 3:
            return "Band threshold 2 - 6 kHz: up cleans harder here, down keeps more.";
        case kFaderBand1 + 4:
            return "Band threshold 6 - 20 kHz: up cleans harder here, down keeps more.";
        case kFaderEnhance:
            return "Enhance: a close studio voice. Evens the tone and the words, and takes the room down (Voice "
                   "mode).";
        case kFaderPreserve:
            return "Preserve Transients: keeps hits and clicks through the cleaning. Above 50 % also single bands.";

        // the preset menu, the help and the error log
        case kPresetButton:
            return "Presets: starting points for typical recordings. They set the sound; the noise print stays.";
        case kPresetPanel:
        case kPresetOutside:
            return "Esc or a click outside closes the presets.";
        case kHelpManual:
            return "Opens the manual on dmajorsound.com in your browser.";
        case kHelpLog:
            return "Error log: what went wrong in Alfred, to save or send to support.";
        case kHelpClose:
        case kHelpPanel:
        case kHelpOutside:
            return "Esc or a click outside closes the help.";
        case kLogNote:
            return "Something went wrong. Click to see the error log and send it to support.";
        case kLogSend:
            return "Saves the log to your Desktop and opens a mail to support@dmajorsound.com. Attach the file.";
        case kLogSave:
            return "Saves the log as a text file where you choose.";
        case kLogClear:
            return "Empties the log.";
        case kLogClose:
        case kLogPanel:
        case kLogOutside:
            return "Esc or a click outside closes the log.";
        default:
            return {};
    }
}
