// A small immediate-mode painter for Alfred's interface.
//
// It draws into an image at the screen's pixel density. Rectangles, lines and text are written straight into the
// pixels: that is fast, and it looks the same on every system. Circles, arcs and triangles go through JUCE.
//
// The canvas has one current color and one current font. The interface sets them and then draws; nothing is kept
// between frames except the text cache.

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
    void color(int rgb, double alpha = 1.0)
    {
        crgb = rgb;
        ca = alpha;
    }

    void setAlpha(double a) { ca = a; }

    // ---- shapes (coordinates in pixels; lines and outlines are one pixel wide)

    void rect(double x, double y, double w, double h); // always filled
    void line(double x1, double y1, double x2, double y2);
    void circle(double x, double y, double r, bool fill);
    void arc(double x, double y, double r, double a1, double a2); // angles in radians, 0 = up
    void roundrect(double x, double y, double w, double h, double r);
    void triangle(double x1, double y1, double x2, double y2, double x3, double y3); // always filled

    // ---- text

    // Fonts are numbered 0..31. A font is Mulish (bold = semibold) or Red Hat Mono; size is the line height in pixels.
    // defineFont also makes the font current.
    void defineFont(int idx, bool mono, double size, bool bold);
    void font(int idx) { cur = juce::jlimit(0, 31, idx); }

    // Draws text with its top left corner at x, y.
    void textAt(const std::string& s, double x, double y);

    // Width and height of a text in the current font, without drawing it.
    struct Size
    {
        double w, h;
    };
    Size measure(const std::string& s);

private:
    juce::Colour colour() const;
    const juce::Font& currentFont();
    static float ascent(const juce::Font& f);

    // the current color: 0xRRGGBB, and alpha 0..1
    int crgb = 0xffffff;
    double ca = 1;

    // JUCE's painter for the shapes it draws
    std::unique_ptr<juce::Graphics> gr;

    // ---- direct drawing
    // Rectangles, lines and text are most of what a frame draws, so they are written straight into the image.
    // This needs 32-bit pixels in a known order; when the image has another format, everything goes through JUCE.
    std::unique_ptr<juce::Image::BitmapData> bits;
    bool direct = false;

    static void blendSpan(juce::uint32* p, int n, juce::uint32 c8, int a256);
    juce::uint32* pixelAt(int px, int py) const { return (juce::uint32*)(void*)bits->getPixelPointer(px, py); }
    juce::uint32 opaque() const { return 0xff000000u | (juce::uint32)crgb; } // the current color, without its alpha
    int alpha256() const;                                                    // its alpha as 0..256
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
