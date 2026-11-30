#pragma once
#include "Canvas.h"
#include <cstdint>
#include <deque>
#include <string>

class AlfredDsp;

// Alfred's interface, drawn and handled once per frame (immediate mode): every frame draws the whole window and
// works out what is under the mouse. Parameters are numbered as the host knows them (1..25, see Param).
class AlfredView
{
public:
    enum Param
    {
        pSignal = 1, pNoise, pReverb, pPower, pSolo, pMuteSignal, pMuteNoise, pMuteReverb, pView,
        pNoiseThr, pTonalThr, pBand1, pBand2, pBand3, pBand4, pBand5, pEnhance, pTheme, pDelta, pMode,
        pPreserve, pAnalyzer, pSpectrum, pEngine, pEnhanceModel
    };

    // what the view asks of the plug-in
    struct Host
    {
        virtual ~Host() = default;
        virtual double param(int index) const = 0;
        virtual void setParam(int index, double value) = 0;              // the value only
        virtual void touch(uint64_t mask, bool endGesture) = 0;          // tell the host (bit = index - 1)
        virtual const AlfredDsp& dsp() const = 0;
        virtual void learn() = 0;                                        // start / stop learning a noise print
        virtual void clearPrint() = 0;
        virtual void openManual() = 0;
        virtual void updateClick() = 0;
        virtual void updateMenu() = 0;
    };

    // what the plug-in tells the view each frame
    struct Info
    {
        int neural = 0;            // neural engine: 0 not built in, 1 ready, 2 not available right now
        int enhInstalled = 0;      // Enhance networks: 1 Restore, 2 Sidon, 3 both, 0 none (or not at 48 kHz)
        bool enhOn = false, enhLoading = false;
        int enhPending = 0;        // windows still to prepare
        int enhState = 0;          // 1 = the restored voice is what plays
        bool update = false; int updA = 0, updB = 0;
        int updDl = 0;             // 0 nothing, 1 downloading, 2 downloaded, 3 failed
        double updProg = 0;
        std::string updTip;
        std::string version;       // "0.51 beta"
    };

    struct Input
    {
        double mouseX = -1, mouseY = -1;
        int cap = 0;               // 1 left, 2 right, 4 command, 8 shift, 16 alt
        double wheel = 0;          // the view sets it back to 0
        std::deque<int> keys;      // typed characters; 13 Enter, 27 Esc, 8 Backspace
    };

    AlfredView();
    // layoutHeight: the height the window is about to have (a resize the host has not done yet), or 0. The layout
    // takes its scale from that height, so a tab change never shows the window shrunk for a moment.
    void frame(Canvas& c, int width, int height, Input& in, Host& host, const Info& info, int layoutHeight = 0);
    int backgroundColor() const { return cBG; }

    // the height the layout wants at a width of 664, and a key that changes when it does
    double wantHeight() const { return wantH; }
    int wantKey() const { return wantK; }

    static constexpr int kWidth = 664, kHeight = 505;

private:
    // drawing helpers
    void text(Canvas& c, const std::string& s, double cx, double y);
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
    double binValue(const double* arr, double b0, double b1, int nb) const;
    double specY(double p) const;
    void curve(Canvas& c, const double* arr, int col, bool fill, double scale, int nb);

    // the faders by id: 1..3 the parts, 40 noise thr, 41 tonal thr, 50..54 band thr, 60 Enhance, 61 Preserve
    static int paramOf(int id);
    static double minOf(int id) { return id >= 60 ? 0 : id >= 40 ? -12 : -60; }
    static double maxOf(int id) { return id >= 60 ? 100 : id >= 40 ? 12 : 24; }
    static double defaultOf(int id) { return id == 61 ? 50 : 0; }
    static uint64_t maskOf(int id) { return (uint64_t)1 << (paramOf(id) - 1); }
    double get(Host& h, int id) const { return h.param(paramOf(id)); }
    void set(Host& h, int id, double v);
    double posOf(Host& h, int id) const;
    static double valueAt(int id, double t);
    std::string valueText(Host& h, int id) const;
    bool in(double x, double y, double w, double h) const { return mx >= x && mx < x + w && my >= y && my < y + h; }
    bool inCircle(double x, double y, double r) const { const double dx = mx - x, dy = my - y; return dx * dx + dy * dy <= r * r; }

    // colors of the theme
    int cBG = 0, cSURF = 0, cBORD = 0, cTEXT = 0, cMUTED = 0, cLINE = 0, cHAIR = 0, cDIM = 0, cSTAGE = 0;
    int cACT = 0, cACTX = 0, cACTO = 0, cCTL = 0, cSIG = 0, cAMB = 0, cREV = 0, cIN = 0;

    double usc = 1, ox = 0;              // scale and left edge
    double mx = -1, my = -1;             // mouse in pixels
    // layout of the spectrum, set while drawing it
    double sx = 0, sy = 0, sw = 0, sh = 0, fb0 = 0, flog = 1, unorm = 1;
    double hovSpanY = 0, hovSpanH = 1;   // the fader under the mouse: its top and height
    int hover = 0, hoverPrev = 0;
    bool lbPrev = false, rbPrev = false;
    int drag = 0; double dragY = 0, dragAcc = 0, dragH = 1;
    int lastClicked = 0; double lastClickAt = 0;
    int edit = 0; std::string editText;
    bool help = false;
    bool enhAuto = false;
    double meter[3] = { 0, 0, 0 };
    // the update note's place (from the frame before)
    double upX = 0, upY = 0, upW = 0, upH = 0;
    double wantH = 0; int wantK = 0;
    std::vector<unsigned char> logo1, logo2;
};
