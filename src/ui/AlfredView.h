// Alfred's interface.
//
// It works in immediate mode: once per frame the whole window is drawn, and while drawing, each control checks
// whether the mouse is over it. Clicks, drags and typed values are then handled for whatever is under the mouse.
// There are no widget objects; the state that has to outlive a frame (a drag, a value being typed, the meters)
// lives in the members below.
//
// The view never talks to JUCE or the host directly. It reads and writes parameters through Host, gets the
// plug-in's status in Info and the mouse and keys in Input, and draws on a Canvas.

#pragma once

#include "Canvas.h"

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

class AlfredDsp;

class AlfredView
{
public:
    // The parameters, numbered as the host knows them (1..25). The order is fixed: projects store them by number.
    enum Param
    {
        pSignal = 1,
        pNoise,
        pReverb,
        pPower,
        pSolo,
        pMuteSignal,
        pMuteNoise,
        pMuteReverb,
        pView,
        pNoiseThr,
        pTonalThr,
        pBand1,
        pBand2,
        pBand3,
        pBand4,
        pBand5,
        pEnhance,
        pTheme,
        pDelta,
        pMode,
        pPreserve,
        pAnalyzer,
        pSpectrum,
        pEngine,      // unused since 0.55 (Voice mode always runs the neural engine)
        pEnhanceModel // unused since 0.55 (Enhance is always the real-time one)
    };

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
        virtual void updateClick() = 0; // a click on the update note (download, or open the installer)
        virtual void updateMenu() = 0;  // a right-click on the update note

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
        std::string updTip; // the tooltip on the note

        std::string version; // "0.51 beta"

        // error log: errors and warnings not yet seen (the footer note blinks while there are any), and whether one
        // of them is an error
        int logUnseen = 0;
        bool logError = false;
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

    AlfredView();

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
    // ---- drawing helpers
    void text(Canvas& c, const std::string& s, double cx, double y); // centered on cx
    void arcs(Canvas& c, double cx, double cy, double r, double a0, double a1, double th);
    void rrect(Canvas& c, double x, double y, double w, double h, double r, bool fill);
    void fader(Canvas& c, Host& h, int id, double cx, double y, double hgt, int col, double al, bool wide);
    void pill(Canvas& c, double x, double y, double w, double h, bool on, const std::string& s);
    void tab(Canvas& c, double x, double w, bool on, bool hot, const std::string& s);
    void button(Canvas& c, double x, double y, double w, double h, bool on, bool hot, const std::string& s);
    void logo(Canvas& c, double rx, double cy);
    void brushQuad(Canvas& c, double cx, double cy, double s, double a0, double b0, double a1, double b1);
    void brush(Canvas& c, double cx, double cy, double s, int bg);
    void ear(Canvas& c, double cx, double cy, double r, double th);

    // the spectrum: the largest value between two fractional bins, a power as a y position, one curve
    double binValue(const double* arr, double b0, double b1, int nb) const;
    double specY(double p) const;
    void curve(Canvas& c, const double* arr, int col, bool fill, double scale, int nb);

    // ---- faders
    // Each fader has an id: 1..3 the parts, 40 noise threshold, 41 tonal threshold, 50..54 band thresholds,
    // 60 Enhance, 61 Preserve Transients. These helpers map an id to its parameter, range and default.
    static int paramOf(int id);
    static double minOf(int id) { return id >= 60 ? 0 : id >= 40 ? -12 : -60; }
    static double maxOf(int id) { return id >= 60 ? 100 : id >= 40 ? 12 : 24; }
    static double defaultOf(int id) { return id == 61 ? 50 : 0; }
    static uint64_t maskOf(int id) { return (uint64_t)1 << (paramOf(id) - 1); }
    double get(Host& h, int id) const { return h.param(paramOf(id)); }
    void set(Host& h, int id, double v);
    double posOf(Host& h, int id) const;     // the fader position 0..1 of the current value
    static double valueAt(int id, double t); // the value at fader position t (0..1)
    std::string valueText(Host& h, int id) const;

    // a text split into lines no wider than w (in the current font), at spaces; at most maxLines, the last one
    // ending in "..." when the text is longer
    std::vector<std::string> wrap(Canvas& c, const std::string& s, double w, int maxLines);

    // is the mouse inside a rectangle / a circle?
    bool in(double x, double y, double w, double h) const { return mx >= x && mx < x + w && my >= y && my < y + h; }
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
    int cACT = 0, cACTX = 0, cACTO = 0;        // active: fill, text on the fill, outline
    int cCTL = 0;                              // fader caps and knobs
    int cSIG = 0, cAMB = 0, cREV = 0, cIN = 0; // Signal, Noise, Reverb, the input spectrum

    // ---- layout
    double usc = 1, ox = 0;  // scale and left edge
    double mx = -1, my = -1; // mouse in pixels

    // the spectrum, set while drawing it: its rectangle, the first bin shown, ln(fmax / fmin), power scale
    double sx = 0, sy = 0, sw = 0, sh = 0, fb0 = 0, flog = 1, unorm = 1;

    // ---- mouse
    double hovSpanY = 0, hovSpanH = 1;   // the fader under the mouse: its top and height
    int hover = 0, hoverPrev = 0;        // the control under the mouse (this frame, last frame); 0 none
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
    bool help = false;             // the help overlay is open
    bool presets = false;          // the preset menu is open
    bool logPanel = false;         // the error log panel is open
    double meter[3] = { 0, 0, 0 }; // the meters' falling levels

    // the update note's place (from the frame before)
    double upX = 0, upY = 0, upW = 0, upH = 0;
    // the error log note's place (from the frame before)
    double lgX = 0, lgY = 0, lgW = 0, lgH = 0;

    double wantH = 0;
    int wantK = 0;

    // the dmajorsound mark, decoded once (1x and 2x)
    std::vector<unsigned char> logo1, logo2;
};
