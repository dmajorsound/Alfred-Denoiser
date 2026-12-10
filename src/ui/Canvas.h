// A small immediate-mode painter for Alfred's interface.
//
// It draws into an image at the screen's pixel density. Rectangles, lines and text are written straight into the
// pixels: that is fast, and it looks the same on every system. Circles, arcs and triangles go through JUCE.
//
// Like a pen plotter, the canvas has one current color, one current font and a pen position (x, y). The interface
// sets them and then draws; nothing is kept between frames except the text cache.

#pragma once

#include <juce_graphics/juce_graphics.h>

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class Canvas
{
public:
    // ---- frame

    // Starts drawing into img. Everything drawn until end() lands in this image.
    void begin(juce::Image& img);
    void end();

    // ---- color

    // Color as 0xRRGGBB plus alpha 0..1.
    void color(int rgb, double alpha = 1.0);

    // Color as red, green, blue 0..1 plus alpha 0..1.
    void colorRGB(double r, double g, double b, double alpha = 1.0)
    {
        cr = r;
        cg = g;
        cb = b;
        ca = alpha;
    }

    double alpha() const { return ca; }
    void setAlpha(double a) { ca = a; }

    // ---- shapes (coordinates in pixels; lines and outlines are one pixel wide)

    void rect(double x, double y, double w, double h, bool fill = true);
    void line(double x1, double y1, double x2, double y2, bool aa = true);
    void circle(double x, double y, double r, bool fill, bool aa = true);
    void arc(double x, double y, double r, double a1, double a2, bool aa = true); // angles in radians, 0 = up
    void roundrect(double x, double y, double w, double h, double r, bool aa = true);
    void triangle(double x1, double y1, double x2, double y2, double x3, double y3); // always filled

    // ---- text

    // Fonts are numbered 0..31. A font is Mulish (bold = semibold) or Red Hat Mono; size is the line height in pixels.
    // defineFont also makes the font current.
    void defineFont(int idx, bool mono, double size, bool bold);
    void font(int idx) { cur = juce::jlimit(0, 31, idx); }

    // Draws text at the pen (x, y = top left). The pen moves on by the width of the text.
    void text(const std::string& s);

    // Width and height of a text in the current font, without drawing it.
    void measure(const std::string& s, double& w, double& h);
    double textWidth(const std::string& s);

    // The pen.
    double x = 0, y = 0;

private:
    juce::Colour colour() const;
    const juce::Font& currentFont();
    static float ascent(const juce::Font& f);

    // the current color, each 0..1
    double cr = 1, cg = 1, cb = 1, ca = 1;

    // JUCE's painter for the shapes it draws
    std::unique_ptr<juce::Graphics> gr;

    // ---- direct drawing
    // Rectangles, lines and text are most of what a frame draws, so they are written straight into the image.
    // This needs 32-bit pixels in a known order; when the image has another format, everything goes through JUCE.
    std::unique_ptr<juce::Image::BitmapData> bits;
    bool direct = false;

    void blendSpan(int px, int py, int n, juce::uint32 c8, int a256);
    void blendPixel(int px, int py, juce::uint32 c8, int a256);
    void fillRectDirect(int x0, int y0, int w, int h);
    void lineDirect(double x1, double y1, double x2, double y2);

    // ---- fonts
    struct FontSlot
    {
        bool mono = false, bold = false;
        double size = 0;
        juce::Font font{ juce::FontOptions() };
        bool valid = false;
        juce::uint32 generation = 0; // changes whenever the slot gets a new font, so cached text is not reused
    };

    juce::uint32 fontGeneration = 0;
    FontSlot fonts[32];
    int cur = 0;                             // the current font
    std::unique_ptr<juce::Font> defaultFont; // used while slot 0 or an undefined slot is current

    // ---- text cache
    // One entry per font and string: its size, its outline, and a coverage mask made on the first draw.
    struct TextEntry
    {
        double w = 0, h = 0;
        float asc = 0;                      // ascent: from the top of the line to the baseline
        juce::Path path;                    // the glyph outlines, baseline at y = 0
        bool masked = false;                // the coverage mask has been made
        int mx = 0, my = 0, mw = 0, mh = 0; // the mask's position (relative to the baseline start) and size
        std::vector<juce::uint8> cov;       // the mask: coverage 0..255 per pixel
    };

    std::unordered_map<std::string, TextEntry> textCache;
    TextEntry& textEntry(const std::string& s);
};
