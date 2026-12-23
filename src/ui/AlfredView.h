// Alfred's interface.
//
// It works in immediate mode: once per frame the whole window is drawn, and while drawing, each control checks
// whether the mouse is over it. Clicks, drags and typed values are then handled for whatever is under the mouse.
// There are no widget objects; the state that has to outlive a frame (a drag, a value being typed, the meters)
// lives in the members below.
//
// The code is split by area:
//   AlfredView.cpp           the frame itself: colors, layout, the order of things, and the header
//   AlfredViewSpectrum.cpp   the spectrum bar, the preset button and the spectrum display
//   AlfredViewParts.cpp      the Expert tab, and the three parts with their faders
//   AlfredViewInput.cpp      what clicks, drags, the wheel and typed values do
//   AlfredViewFooter.cpp     the hint line, the footer and its notes
//   AlfredViewPanels.cpp     help, error log and preset menu
//   AlfredViewControls.cpp   the building blocks: text, faders, buttons, icons
//
// The view never talks to JUCE or the host directly. It reads and writes parameters through Host, gets the
// plug-in's status in Info and the mouse and keys in Input, and draws on a Canvas.

#pragma once

#include "../common/AlfredParams.h"
#include "Canvas.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

class AlfredView
{
public:
    // What the view asks of the plug-in.
    struct Host
    {
        virtual ~Host() = default;

        // parameter values in their own units (dB, %, 0/1 switches, choice numbers)
        virtual double param(int index) const = 0;
        virtual void setParam(int index, double value) = 0; // sets the value only; touch() tells the host

        // Tells the host which parameters changed (bit = index - 1), so it can record automation.
        // endGesture: the change is finished (a click, or the end of a drag).
        virtual void touch(uint64_t mask, bool endGesture) = 0;

        // the sound engine, for the meters, the spectrum and the noise print
        virtual const AlfredDsp& dsp() const = 0;

        virtual void learn() = 0;      // start / stop learning a noise print
        virtual void clearPrint() = 0; // drop the learned print
        virtual void openManual() = 0;
        virtual void updateClick() = 0;      // a click on the update note (download, or open the installer)
        virtual void updateMenu() = 0;       // a right-click on the update note
        virtual std::string updateTip() = 0; // the hint for the update note, asked for while the mouse is on it

        // the error log (ErrorLog.h)
        virtual void logSeen() = 0;  // the log panel was opened: its entries count as seen
        virtual void logSave() = 0;  // "Save as file": asks where, writes the log there
        virtual void logSend() = 0;  // "Send to support": writes the log to the Desktop, opens a mail to support
        virtual void logClear() = 0; // empties the log
    };

    // What the plug-in tells the view each frame.
    struct Info
    {
        int neural = 0; // neural engine: 0 not built in, 1 ready, 2 its files are missing

        // update note
        bool update = false;    // a newer version is out
        int updA = 0, updB = 0; // its version number, as A.B
        int updDl = 0;          // 0 nothing, 1 downloading, 2 downloaded, 3 failed
        double updProg = 0;

        std::string version; // "0.51 beta"

        // error log: errors not yet seen (the footer note blinks while there are any; warnings stay quiet)
        int logUnseen = 0;
        // the log's entries, newest first; only filled while the log panel is open (see logOpen)
        struct LogLine
        {
            int level = 0;    // 0 info, 1 warning, 2 error
            std::string when; // "14 Dec 09:12"
            std::string text;
        };
        std::vector<LogLine> log;
    };

    // The mouse and keyboard, as the editor collected them since the last frame.
    struct Input
    {
        double mouseX = -1, mouseY = -1; // in pixels; -1 when the mouse is outside
        int cap = 0;                     // 1 left, 2 right, 4 command, 8 shift, 16 alt
        double wheel = 0;                // the view sets it back to 0
        std::deque<int> keys;            // typed characters; 13 Enter, 27 Esc, 8 Backspace
    };

    // Draws one frame and handles the input.
    // layoutHeight: the height the window is about to have (a resize the host has not done yet), or 0. The layout
    // takes its scale from that height, so a tab change never shows the window shrunk for a moment.
    void frame(Canvas& c, int width, int height, Input& in, Host& host, const Info& info, int layoutHeight = 0);
    // the theme's background (the editor fills the window with it before the first frame)
    int backgroundColor() const { return cBG; }

    // The height the layout wants at a width of 664, and a key that changes when it does
    // (the editor resizes the window when the key changes).
    double wantHeight() const { return wantH; }
    int wantKey() const { return wantK; }

    // the window size at 100 %
    static constexpr int kWidth = 664, kHeight = 505;

    // the error log panel is open (the editor then fills Info::log)
    bool logOpen() const { return logPanel; }

private:
    // The controls, as hover holds them. A fader's value (click to type) is kValue + the fader's number.
    // Why names (2026-12-23, code clean-up): until then these were bare numbers all over the code, and each new control
    // meant looking for a free one.
    enum Control
    {
        kNone = 0,

        // the faders: the three parts, and those on the Expert tab
        kFaderSignal = 1, // .. 3
        kFaderNoiseThr = 40,
        kFaderTonalThr = 41,
        kFaderBand1 = 50, // .. 54
        kFaderEnhance = 60,
        kFaderPreserve = 61,
        kValue = 100,

        // the parts' buttons, one each per part
        kSolo = 4,
        kMute = 7,
        kDelta = 10,

        // header, spectrum, Expert tab, footer
        kPower = 20,
        kAdaptive,
        kEar, // learns a noise print
        kBasicTab,
        kExpertTab,
        kReset,
        kTheme,
        kVoice,
        kSfx,
        kSpectrum,
        kAnalyzer,
        kSpectrumBar,
        kUpdateNote,
        kLogNote,
        kHelp,

        // the preset menu; "outside" is everything around an open panel
        kPresetButton = 70,
        kPresetPanel,
        kPresetOutside,
        kPresetEntry = 300, // one per preset

        // the help panel and the error log
        kHelpManual = 200,
        kHelpLog,
        kHelpClose,
        kHelpPanel,
        kHelpOutside,
        kLogSend,
        kLogSave,
        kLogClear,
        kLogClose,
        kLogPanel,
        kLogOutside
    };
    static constexpr int kParts = 3, kBands = 5;

    struct Box
    {
        double x = 0, y = 0, w = 0, h = 0;
    };

    // Everything one frame works with: where it draws, and the state it shows. The values are read once at the start,
    // so a click never changes the picture halfway through; it shows in the next frame.
    struct Frame
    {
        Canvas& c;
        Input& input;
        Host& host;
        const Info& info;
        const AlfredDsp& dsp;
        int width, height; // of the window, in pixels
        double now;        // seconds

        bool dark = true;
        bool expert = false; // the Expert tab is open
        bool folded = true;  // the spectrum is folded away (the default)
        bool on = true;      // the power button
        bool sfx = false;
        bool analyzer = false;
        int solo = 0, delta = 0; // as the parameters
        int printMode = 0;       // 0 adaptive, 1 listening, 2 learned print
        int preset = -1;         // the preset the values are now; -1: none ("Custom")

        // the mouse buttons: held, and what changed since the last frame. A panel that uses a click up clears press.
        bool held = false, press = false, release = false, rightPress = false;

        // where the areas start (y)
        double expertY = 0, partsY = 0, footY = 0;

        double param(int index) const { return host.param(index); }
        bool isOn(int index) const { return host.param(index) >= 0.5; }

        // sets a parameter by a click: one finished change for the host
        void change(int index, double v)
        {
            host.setParam(index, v);
            changed(bitOf(index));
        }
        void changed(uint64_t mask)
        {
            host.touch(mask, false);
            host.touch(mask, true);
        }
    };
    static uint64_t bitOf(int param) { return (uint64_t)1 << (param - 1); }

    // ---- the frame, in its order
    void setColors(bool dark);
    void layout(Frame& f, int layoutHeight);
    void defineFonts(Canvas& c) const;

    void drawHeader(Frame& f);
    void drawMark(Canvas& c);
    void drawHelpButton(Canvas& c);
    void drawPower(Frame& f);
    void drawTheme(Frame& f);
    void drawMode(Frame& f);
    void drawTabs(Frame& f);

    void drawSpectrumBar(Frame& f);
    void drawPresetButton(Frame& f);
    void drawSpectrum(Frame& f);
    void drawBandShade(Canvas& c, double highest);
    void drawGrid(Canvas& c);
    void drawCurves(Frame& f);
    void drawEnhanceCurve(Frame& f);

    void drawExpert(Frame& f);
    void drawNoisePrint(Frame& f, double top);
    void drawExpertCaptions(Canvas& c, double top, double height);
    void drawPart(Frame& f, int part);
    void drawMeter(Frame& f, int part, double x, double y, double height);
    void drawPartButtons(Frame& f, int part, double kx, bool muted, bool soloed);
    void drawReset(Frame& f);

    void handleInput(Frame& f);
    void typeValue(Frame& f);
    void commitValue(Host& h);
    void click(Frame& f);
    void clickFader(Frame& f);
    void resetSound(Frame& f);
    void dragFader(Frame& f);
    void turnWheel(Frame& f);

    void hoverNotes(Frame& f);
    void drawFooter(Frame& f);
    void drawUpdateNote(Frame& f, double right);
    void drawLogNote(Frame& f, double right);
    void drawHint(Frame& f);
    std::string hintFor(const Frame& f) const;
    double footerLine(const Frame& f) const { return std::floor(f.footY + 32 * usc); } // its middle

    // ---- the panels on top of the window: where their boxes are, their input, their drawing
    struct HelpLayout
    {
        Box panel, manual, log, close;
    };
    struct LogLayout
    {
        Box panel, send, save, clear, close;
    };
    HelpLayout helpLayout() const;
    LogLayout logLayout(const Frame& f) const;
    Box presetButton() const;
    Box presetMenu() const;
    double presetRow() const { return px(20); }
    double presetPad() const { return px(6); }
    void helpInput(Frame& f);
    void logInput(Frame& f);
    void presetInput(Frame& f);
    void drawPanel(Frame& f, const Box& b, const std::string& title);
    void drawHelp(Frame& f);
    void drawLog(Frame& f);
    void drawPresets(Frame& f);
    void openLog(Host& host);

    // ---- building blocks
    void text(Canvas& c, const std::string& s, double cx, double y); // centered on cx
    void arcs(Canvas& c, double cx, double cy, double r, double a0, double a1, double th);
    void rrect(Canvas& c, double x, double y, double w, double h, double r, bool fill);
    void fader(Canvas& c, Host& h, int id, double cx, double y, double hgt, int col, double al, bool wide);
    void editBox(Canvas& c, double cx, double y, double w, double h, double r, double textY);
    void pill(Canvas& c, const Box& b, bool on, const std::string& s);
    void tab(Canvas& c, double x, double w, bool on, bool hot, const std::string& s);
    void button(Canvas& c, const Box& b, bool on, bool hot, const std::string& s);
    void logo(Canvas& c, double rx, double cy);
    double logoWidth() const;
    void brushQuad(Canvas& c, double cx, double cy, double s, double a0, double b0, double a1, double b1);
    void brush(Canvas& c, double cx, double cy, double s, int bg);
    void ear(Canvas& c, double cx, double cy, double r, double th);

    // a text split into lines no wider than w (in the current font), at spaces; at most maxLines, the last one
    // ending in "..." when the text is longer
    std::vector<std::string> wrap(Canvas& c, const std::string& s, double w, int maxLines);

    // the spectrum: the largest value between two fractional bins, a power as a y position, one curve
    double binValue(const double* arr, double b0, double b1, int nb) const;
    double specY(double p) const;
    double curveStep() const { return std::max(1.0, std::floor(usc + 0.5)); } // pixels per step of a curve
    void curve(Canvas& c, const double* arr, int nb, int col, bool fill, double scale);

    // ---- faders
    // Each fader has its number in Control; these map it to its parameter, with the parameter's range and default.
    static bool isPart(int id) { return id >= kFaderSignal && id < kFaderSignal + kParts; }
    static bool isBand(int id) { return id >= kFaderBand1 && id < kFaderBand1 + kBands; }
    static bool isThreshold(int id) { return id == kFaderNoiseThr || id == kFaderTonalThr || isBand(id); }
    static bool isPercent(int id) { return id == kFaderEnhance || id == kFaderPreserve; }
    static bool isFader(int id) { return isPart(id) || isThreshold(id) || isPercent(id); }
    static int paramOf(int id);
    static uint64_t maskOf(int id) { return bitOf(paramOf(id)); }
    double get(Host& h, int id) const { return h.param(paramOf(id)); }
    void set(Host& h, int id, double v);
    double posOf(Host& h, int id) const;     // the fader position 0..1 of the current value
    static double valueAt(int id, double t); // the value at fader position t (0..1)
    std::string valueText(Host& h, int id) const;

    // ---- sizes and places
    double px(double v) const { return std::floor(v * usc); } // a size at 100 % as whole pixels on the screen
    double headerY() const { return px(14); }                 // the buttons in the header: top and height
    double headerH() const { return px(18); }

    // is the mouse inside a rectangle / a circle?
    bool in(double x, double y, double w, double h) const { return mx >= x && mx < x + w && my >= y && my < y + h; }
    bool in(const Box& b) const { return in(b.x, b.y, b.w, b.h); }
    bool inCircle(double x, double y, double r) const
    {
        const double dx = mx - x, dy = my - y;
        return dx * dx + dy * dy <= r * r;
    }

    // ---- the theme's colors (set at the start of every frame from the Theme parameter)
    // Controls stay gray; only the three signals carry color.
    int cBG = 0, cSURF = 0, cBORD = 0;         // window, panels, panel borders
    int cTEXT = 0, cMUTED = 0, cDIM = 0;       // text: normal, secondary, faint
    int cLINE = 0, cHAIR = 0, cSTAGE = 0;      // grid lines, hairlines, the spectrum's background
    int cRULE = 0;                             // the lines under the header and above the footer
    int cACT = 0, cACTX = 0, cACTO = 0;        // active: fill, text on the fill, outline
    int cCTL = 0;                              // fader caps and knobs
    int cSIG = 0, cAMB = 0, cREV = 0, cIN = 0; // Signal, Noise, Reverb, the input spectrum
    int partColor(int part) const { return part == 0 ? cSIG : part == 1 ? cAMB : cREV; }

    // ---- layout
    double usc = 1, ox = 0;  // scale and left edge
    double mx = -1, my = -1; // mouse in pixels

    // the spectrum: its rectangle, and (set while drawing it) the first bin shown, ln(fmax / fmin), power scale
    double sx = 0, sy = 0, sw = 0, sh = 0, fb0 = 0, flog = 1, unorm = 1;
    std::vector<double> curveBins; // the bin at each step of a curve

    // ---- mouse
    double hovSpanH = 1;                 // the height of the fader under the mouse
    int hover = 0, hoverPrev = 0;        // the control under the mouse (this frame, last frame)
    bool lbPrev = false, rbPrev = false; // mouse buttons in the last frame (to see presses and releases)

    // a fader drag: which fader, the last mouse y, the position 0..1, the fader's height in pixels
    int drag = 0;
    double dragY = 0, dragAcc = 0, dragH = 1;

    // double-click (or command-click) sets a fader back to its default
    int lastClicked = 0;
    double lastClickAt = 0;

    // typing a value: the fader being edited (0 none) and the text so far
    int edit = 0;
    std::string editText;

    // ---- other state
    bool help = false;                  // the help overlay is open
    bool presets = false;               // the preset menu is open
    bool logPanel = false;              // the error log panel is open
    double meter[kParts] = { 0, 0, 0 }; // the meters' falling levels

    // where the footer's notes are (from the frame before); no width: the note is not shown
    Box updateNote, logNote;

    double wantH = 0;
    int wantK = 0;
};
