#pragma once
#include <juce_graphics/juce_graphics.h>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

// A small immediate-mode painter for Alfred's interface: draws into an image at the screen's pixel density.
// Rectangles, lines and text are written straight into the pixels (fast, and the same on every system);
// circles, arcs and triangles go through JUCE. One current color and one current font, as in a pen plotter.
class Canvas
{
public:
    void begin(juce::Image& img);
    void end();

    // color as 0xRRGGBB plus alpha 0..1
    void color(int rgb, double alpha = 1.0);
    void colorRGB(double r, double g, double b, double alpha = 1.0) { cr = r; cg = g; cb = b; ca = alpha; }
    double alpha() const { return ca; }
    void setAlpha(double a) { ca = a; }

    void rect(double x, double y, double w, double h, bool fill = true);
    void line(double x1, double y1, double x2, double y2, bool aa = true);
    void circle(double x, double y, double r, bool fill, bool aa = true);
    void arc(double x, double y, double r, double a1, double a2, bool aa = true);
    void roundrect(double x, double y, double w, double h, double r, bool aa = true);
    void triangle(double x1, double y1, double x2, double y2, double x3, double y3);

    // fonts by number: Mulish (bold = semibold) or Red Hat Mono; size = line height in pixels
    void defineFont(int idx, bool mono, double size, bool bold);
    void font(int idx) { cur = juce::jlimit(0, 31, idx); }
    // text at the pen (x, y = top left); the pen moves on by the width
    void text(const std::string& s);
    void measure(const std::string& s, double& w, double& h);
    double textWidth(const std::string& s);

    double x = 0, y = 0;     // the pen

private:
    juce::Colour colour() const;
    const juce::Font& currentFont();
    static float ascent(const juce::Font& f);

    double cr = 1, cg = 1, cb = 1, ca = 1;
    std::unique_ptr<juce::Graphics> gr;
    // rectangles and lines are most of what a frame draws: they are written straight into the image
    std::unique_ptr<juce::Image::BitmapData> bits;
    bool direct = false;
    void blendSpan(int px, int py, int n, juce::uint32 c8, int a256);
    void blendPixel(int px, int py, juce::uint32 c8, int a256);
    void fillRectDirect(int x0, int y0, int w, int h);
    void lineDirect(double x1, double y1, double x2, double y2);
    struct FontSlot { bool mono = false, bold = false; double size = 0; juce::Font font { juce::FontOptions() }; bool valid = false; juce::uint32 generation = 0; };
    juce::uint32 fontGeneration = 0;
    FontSlot fonts[32];
    int cur = 0;
    std::unique_ptr<juce::Font> defaultFont;
    struct TextEntry { double w = 0, h = 0; float asc = 0; juce::Path path; bool masked = false; int mx = 0, my = 0, mw = 0, mh = 0; std::vector<juce::uint8> cov; };
    std::unordered_map<std::string, TextEntry> textCache;
    TextEntry& textEntry(const std::string& s);
};
