// The painter behind Alfred's interface. See Canvas.h for the overview.

#include "Canvas.h"

#include "BinaryData.h"

// =====================================================================================================================
// Fonts
// =====================================================================================================================

// The plug-in brings its own fonts, so text looks and measures the same on macOS and Windows, and a missing system
// font cannot break the layout:
//   Mulish        regular (400) and semibold (600, used for "bold") for all text
//   Red Hat Mono  medium (500) for numbers
// Both are under the SIL Open Font License. The faces are loaded once and then shared.
static juce::Typeface::Ptr builtInTypeface(bool mono, bool bold)
{
    static const juce::Typeface::Ptr faces[3] = {
        juce::Typeface::createSystemTypefaceFor(BinaryData::MulishRegular_ttf,
                                                (size_t)BinaryData::MulishRegular_ttfSize),
        juce::Typeface::createSystemTypefaceFor(BinaryData::MulishSemiBold_ttf,
                                                (size_t)BinaryData::MulishSemiBold_ttfSize),
        juce::Typeface::createSystemTypefaceFor(BinaryData::RedHatMonoMedium_ttf,
                                                (size_t)BinaryData::RedHatMonoMedium_ttfSize)
    };
    return faces[mono ? 2 : bold ? 1 : 0];
}

// A font of the given line height from one of the built-in faces.
static juce::Font builtInFont(float height, bool mono, bool bold, bool underline)
{
    return juce::Font(juce::FontOptions()
                          .withTypeface(builtInTypeface(mono, bold))
                          .withHeight(juce::jmax(1.0f, height))
                          .withUnderline(underline));
}

// =====================================================================================================================
// Color and frame
// =====================================================================================================================

void Canvas::color(int rgb, double alpha)
{
    cr = (rgb >> 16 & 255) / 255.0;
    cg = (rgb >> 8 & 255) / 255.0;
    cb = (rgb & 255) / 255.0;
    ca = alpha;
}

void Canvas::begin(juce::Image& img)
{
    gr = std::make_unique<juce::Graphics>(img);
    bits = std::make_unique<juce::Image::BitmapData>(img, juce::Image::BitmapData::readWrite);

    // The direct path needs 32-bit pixels in the order blue, green, red, alpha (JUCE's ARGB on little-endian machines)
#if JUCE_LITTLE_ENDIAN
    direct = img.getFormat() == juce::Image::ARGB && bits->pixelStride == 4;
#else
    direct = false;
#endif
}

void Canvas::end()
{
    bits.reset();
    gr.reset();
}

// =====================================================================================================================
// Direct drawing
// =====================================================================================================================

// Blends n pixels of one row with the color c8 (0xffRRGGBB) at coverage a256 (0..256, 256 = opaque).
// The image is opaque (alpha 255 everywhere), so blending only touches the three colors. Red and blue are blended
// together in one 32-bit multiply (they sit 16 bits apart), green on its own.
inline void Canvas::blendSpan(int px, int py, int n, juce::uint32 c8, int a256)
{
    auto* p = (juce::uint32*)(void*)bits->getPixelPointer(px, py);

    // fully opaque: just write
    if (a256 >= 256)
    {
        for (int i = 0; i < n; ++i)
            p[i] = c8;
        return;
    }

    // dst = dst * (1 - a) + src * a, with a = a256 / 256
    const juce::uint32 srb = (c8 & 0x00ff00ffu) * (juce::uint32)a256, sg = (c8 & 0x0000ff00u) * (juce::uint32)a256;
    const juce::uint32 ia = (juce::uint32)(256 - a256);
    for (int i = 0; i < n; ++i)
    {
        const juce::uint32 d = p[i];
        const juce::uint32 rb = (((d & 0x00ff00ffu) * ia + srb) >> 8) & 0x00ff00ffu;
        const juce::uint32 gg = (((d & 0x0000ff00u) * ia + sg) >> 8) & 0x0000ff00u;
        p[i] = 0xff000000u | rb | gg;
    }
}

// One pixel, clipped to the image.
inline void Canvas::blendPixel(int px, int py, juce::uint32 c8, int a256)
{
    if (px < 0 || py < 0 || px >= bits->width || py >= bits->height || a256 <= 0)
        return;
    blendSpan(px, py, 1, c8, a256);
}

// A filled rectangle in whole pixels, clipped to the image.
void Canvas::fillRectDirect(int x0, int y0, int w, int h)
{
    int x1 = x0 + w, y1 = y0 + h;
    x0 = juce::jmax(0, x0);
    y0 = juce::jmax(0, y0);
    x1 = juce::jmin(bits->width, x1);
    y1 = juce::jmin(bits->height, y1);
    if (x1 <= x0 || y1 <= y0)
        return;

    const juce::Colour c = colour();
    const juce::uint32 c8 =
        0xff000000u | ((juce::uint32)c.getRed() << 16) | ((juce::uint32)c.getGreen() << 8) | (juce::uint32)c.getBlue();
    const int a256 = (int)std::lround(c.getFloatAlpha() * 256.0f);
    if (a256 <= 0)
        return;

    for (int yy = y0; yy < y1; ++yy)
        blendSpan(x0, yy, x1 - x0, c8, a256);
}

// An anti-aliased line, one pixel wide (Xiaolin Wu's algorithm). Coordinates are pixel centers.
// The line is walked along its longer axis; at each step the two pixels across it share the coverage.
void Canvas::lineDirect(double x1, double y1, double x2, double y2)
{
    const juce::Colour c = colour();
    const juce::uint32 c8 =
        0xff000000u | ((juce::uint32)c.getRed() << 16) | ((juce::uint32)c.getGreen() << 8) | (juce::uint32)c.getBlue();
    const double al = (double)c.getFloatAlpha() * 256.0;
    if (al <= 0)
        return;

    // ignore lines with absurd coordinates (a NaN or a value that ran away) instead of drawing for ages
    const double lim = 1.0e6;
    if (!(std::abs(x1) < lim && std::abs(y1) < lim && std::abs(x2) < lim && std::abs(y2) < lim))
        return;

    // walk along x; a steep line is mirrored so that x is its longer axis, and drawn mirrored back
    const bool steep = std::abs(y2 - y1) > std::abs(x2 - x1);
    if (steep)
    {
        std::swap(x1, y1);
        std::swap(x2, y2);
    }
    if (x1 > x2)
    {
        std::swap(x1, x2);
        std::swap(y1, y2);
    }

    const double dx = x2 - x1, dy = y2 - y1;
    const double grad = dx < 1.0e-9 ? 0.0 : dy / dx;
    const int maxMajor = steep ? bits->height : bits->width;

    // the first and last pixel along the axis, clipped to the image
    int xa = (int)std::floor(x1 + 0.5), xb = (int)std::floor(x2 + 0.5);
    double yv = y1 + grad * ((double)xa - x1);
    if (xa < 0)
    {
        yv += grad * (double)(-xa);
        xa = 0;
    }
    if (xb >= maxMajor)
        xb = maxMajor - 1;

    // per step: the line passes between two pixels; each gets the share of the line that falls on it
    for (int xx = xa; xx <= xb; ++xx, yv += grad)
    {
        const double fl = std::floor(yv);
        const int yi = (int)fl;
        const double fr = yv - fl;
        const int a0 = (int)(al * (1.0 - fr) + 0.5), a1 = (int)(al * fr + 0.5);
        if (steep)
        {
            blendPixel(yi, xx, c8, a0);
            blendPixel(yi + 1, xx, c8, a1);
        }
        else
        {
            blendPixel(xx, yi, c8, a0);
            blendPixel(xx, yi + 1, c8, a1);
        }
    }
}

// The current color as a JUCE colour (each channel rounded to 8 bits, alpha clamped to 0..1).
juce::Colour Canvas::colour() const
{
    auto c = [](double v)
    {
        return (juce::uint8)juce::jlimit(0, 255, (int)std::lround(v * 255.0));
    };
    const float al = (float)juce::jlimit(0.0, 1.0, ca);
    return juce::Colour(c(cr), c(cg), c(cb), al);
}

// =====================================================================================================================
// Shapes
// =====================================================================================================================

// Filled rectangles go straight into the pixels; outlines go through JUCE.
void Canvas::rect(double rx, double ry, double w, double h, bool fill)
{
    if (!gr || w <= 0 || h <= 0)
        return;

    const juce::Rectangle<int> rc((int)std::floor(rx), (int)std::floor(ry), (int)w, (int)h);
    if (fill && direct)
    {
        fillRectDirect(rc.getX(), rc.getY(), rc.getWidth(), rc.getHeight());
        return;
    }

    gr->setColour(colour());
    if (fill)
        gr->fillRect(rc);
    else
        gr->drawRect(rc, 1);
}

// Lines are always anti-aliased; the flag is kept so calls read the same as before.
// JUCE takes coordinates at pixel edges, so the fallback adds half a pixel to match the direct path.
void Canvas::line(double x1, double y1, double x2, double y2, bool)
{
    if (!gr)
        return;
    if (direct)
    {
        lineDirect(x1, y1, x2, y2);
        return;
    }

    gr->setColour(colour());
    gr->drawLine((float)x1 + 0.5f, (float)y1 + 0.5f, (float)x2 + 0.5f, (float)y2 + 0.5f, 1.0f);
}

// Circles, arcs, rounded rectangles and triangles go through JUCE (they are rare and need the smooth edges).
void Canvas::circle(double cx, double cy, double rad, bool fill, bool)
{
    if (!gr || rad <= 0)
        return;

    gr->setColour(colour());
    const float fx = (float)cx + 0.5f, fy = (float)cy + 0.5f, fr = (float)rad;
    if (fill)
        gr->fillEllipse(fx - fr, fy - fr, fr * 2, fr * 2);
    else
        gr->drawEllipse(fx - fr, fy - fr, fr * 2, fr * 2, 1.0f);
}

void Canvas::arc(double cx, double cy, double rad, double a1, double a2, bool)
{
    if (!gr || rad <= 0)
        return;

    gr->setColour(colour());
    juce::Path p;
    p.addCentredArc((float)cx + 0.5f, (float)cy + 0.5f, (float)rad, (float)rad, 0.0f, (float)a1, (float)a2, true);
    gr->strokePath(p, juce::PathStrokeType(1.0f));
}

void Canvas::roundrect(double rx, double ry, double w, double h, double rad, bool)
{
    if (!gr || w <= 0 || h <= 0)
        return;

    gr->setColour(colour());
    gr->drawRoundedRectangle((float)rx + 0.5f, (float)ry + 0.5f, (float)w, (float)h, (float)rad, 1.0f);
}

void Canvas::triangle(double x1, double y1, double x2, double y2, double x3, double y3)
{
    if (!gr)
        return;

    gr->setColour(colour());
    juce::Path p;
    p.startNewSubPath((float)x1, (float)y1);
    p.lineTo((float)x2, (float)y2);
    p.lineTo((float)x3, (float)y3);
    p.closeSubPath();
    gr->fillPath(p);
}

// =====================================================================================================================
// Text
// =====================================================================================================================

float Canvas::ascent(const juce::Font& f)
{
    // Some font set-ups report no ascent (NaN). Then use Arial's share of the line height.
    const float a = f.getAscent();
    return std::isfinite(a) && a > 0.0f ? a : f.getHeight() * 0.7877f;
}

// The current font, or a 13-pixel Mulish while no font has been defined for the current slot.
const juce::Font& Canvas::currentFont()
{
    if (cur > 0 && cur < 32 && fonts[cur].valid)
        return fonts[cur].font;
    if (!defaultFont)
        defaultFont = std::make_unique<juce::Font>(builtInFont(13.0f, false, false, false));
    return *defaultFont;
}

// Defines a font slot and makes it current. Redefining a slot with the same values changes nothing, so the
// interface can call this every frame without losing the text cache.
void Canvas::defineFont(int idx, bool mono, double size, bool bold)
{
    cur = juce::jlimit(0, 31, idx);
    auto& f = fonts[cur];
    if (f.valid && f.mono == mono && juce::exactlyEqual(f.size, size) && f.bold == bold)
        return;

    f.mono = mono;
    f.size = size;
    f.bold = bold;
    f.generation = ++fontGeneration;

    // the size is the line height (ascent + descent)
    f.font = builtInFont((float)size, mono, bold, false);
    f.valid = true;
}

// Text is cached per font and string: its width, its glyph outlines, and (on the first draw) a coverage mask that
// is then blended straight into the image. Measuring and drawing a string that was seen before costs almost nothing.
Canvas::TextEntry& Canvas::textEntry(const std::string& s)
{
    // the key: font slot, the slot's generation (so a redefined font gets new entries), then the text
    std::string key;
    key.reserve(s.size() + 8);
    key.push_back((char)(cur + 1));
    const juce::uint32 gen = (cur > 0 && cur < 32) ? fonts[cur].generation : 0u;
    key.append((const char*)&gen, sizeof(gen));
    key.append(s);

    auto it = textCache.find(key);
    if (it == textCache.end())
    {
        // a simple bound: the interface draws a few hundred different strings, so this only clears after a
        // long session of changing values
        if (textCache.size() > 4000)
            textCache.clear();

        const auto& f = currentFont();
        TextEntry e;
        const juce::String text = juce::String::fromUTF8(s.c_str());
        e.w = (double)juce::GlyphArrangement::getStringWidth(f, text);
        e.h = (double)f.getHeight();
        e.asc = ascent(f);

        juce::GlyphArrangement ga;
        ga.addLineOfText(f, text, 0.0f, 0.0f);
        ga.createPath(e.path);
        it = textCache.emplace(std::move(key), std::move(e)).first;
    }
    return it->second;
}

void Canvas::measure(const std::string& s, double& w, double& h)
{
    const auto& e = textEntry(s);
    w = e.w;
    h = e.h;
}

double Canvas::textWidth(const std::string& s)
{
    return textEntry(s).w;
}

// Draws text at the pen and moves the pen on. Without the direct path JUCE fills the outline; with it, the coverage
// mask is made once and then blended into the pixels.
void Canvas::text(const std::string& s)
{
    auto& e = textEntry(s);
    const double tx = x;
    x += e.w;
    if (!gr || s.empty())
        return;

    // the baseline start, in whole pixels (so a text looks the same wherever it is drawn)
    const int ox = (int)std::floor(tx), oy = (int)std::floor(y + (double)e.asc);
    if (!direct)
    {
        gr->setColour(colour());
        gr->fillPath(e.path, juce::AffineTransform::translation((float)ox, (float)oy));
        return;
    }

    // the first time this text is drawn: render its outline once into a grayscale mask
    if (!e.masked)
    {
        e.masked = true;
        const auto bounds = e.path.getBounds();
        if (!bounds.isEmpty())
        {
            e.mx = (int)std::floor(bounds.getX()) - 1;
            e.my = (int)std::floor(bounds.getY()) - 1;
            e.mw = (int)std::ceil(bounds.getRight()) + 1 - e.mx;
            e.mh = (int)std::ceil(bounds.getBottom()) + 1 - e.my;
            juce::Image m(juce::Image::SingleChannel, e.mw, e.mh, true, juce::SoftwareImageType());
            {
                juce::Graphics mg(m);
                mg.setColour(juce::Colours::white);
                mg.fillPath(e.path, juce::AffineTransform::translation((float)-e.mx, (float)-e.my));
            }
            juce::Image::BitmapData md(m, juce::Image::BitmapData::readOnly);
            e.cov.resize((size_t)e.mw * (size_t)e.mh);
            for (int j = 0; j < e.mh; ++j)
                for (int i = 0; i < e.mw; ++i)
                    e.cov[(size_t)j * (size_t)e.mw + (size_t)i] = *md.getPixelPointer(i, j);
        }
    }
    if (e.cov.empty())
        return;

    const juce::Colour c = colour();
    const juce::uint32 c8 =
        0xff000000u | ((juce::uint32)c.getRed() << 16) | ((juce::uint32)c.getGreen() << 8) | (juce::uint32)c.getBlue();
    const int al = (int)std::lround(c.getFloatAlpha() * 256.0f);
    if (al <= 0)
        return;

    // blend the mask into the image, clipped to its edges; coverage 0..255 is scaled to 0..256
    const int x0 = ox + e.mx, y0 = oy + e.my;
    const int i0 = juce::jmax(0, -x0), i1 = juce::jmin(e.mw, bits->width - x0);
    const int j0 = juce::jmax(0, -y0), j1 = juce::jmin(e.mh, bits->height - y0);
    for (int j = j0; j < j1; ++j)
    {
        const juce::uint8* cv = e.cov.data() + (size_t)j * (size_t)e.mw;
        for (int i = i0; i < i1; ++i)
            if (const int cvv = cv[i])
                blendSpan(x0 + i, y0 + j, 1, c8, (al * (cvv + (cvv >> 7))) >> 8);
    }
}
