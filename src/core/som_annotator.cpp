#include "core/som_annotator.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace pc::som {
namespace {

constexpr int kGlyphW = 5;
constexpr int kGlyphH = 7;
constexpr uint8_t kDigits[10][kGlyphH] = {
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, // 0
    {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, // 1
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, // 2
    {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, // 3
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, // 4
    {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, // 5
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, // 6
    {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, // 7
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, // 8
    {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, // 9
};

struct Rgb { uint8_t r, g, b; };

constexpr Rgb kPalette[] = {
    {230, 25, 75}, {60, 180, 75}, {0, 130, 200}, {245, 130, 48},
    {145, 30, 180}, {70, 240, 240}, {240, 50, 230}, {210, 245, 60},
};
constexpr int kPaletteSize = static_cast<int>(sizeof(kPalette) / sizeof(kPalette[0]));

class Canvas {
public:
    explicit Canvas(RawImage& img)
        : px_(img.pixels.data()), w_(img.width), h_(img.height), ch_(img.channels) {}

    void put(int x, int y, Rgb c) {
        if (x < 0 || y < 0 || x >= w_ || y >= h_) return;
        uint8_t* p = px_ + (static_cast<size_t>(y) * w_ + x) * ch_;
        p[0] = c.r;
        if (ch_ >= 3) { p[1] = c.g; p[2] = c.b; }
    }

    void fillRect(int x, int y, int w, int h, Rgb c) {
        for (int yy = y; yy < y + h; ++yy)
            for (int xx = x; xx < x + w; ++xx) put(xx, yy, c);
    }

    void strokeRect(int x, int y, int w, int h, int t, Rgb c) {
        if (w <= 0 || h <= 0) return;
        fillRect(x, y, w, t, c);
        fillRect(x, y + h - t, w, t, c);
        fillRect(x, y, t, h, c);
        fillRect(x + w - t, y, t, h, c);
    }

    void digit(int d, int x, int y, int s, Rgb c) {
        if (d < 0 || d > 9) return;
        for (int row = 0; row < kGlyphH; ++row)
            for (int col = 0; col < kGlyphW; ++col)
                if (kDigits[d][row] & (1 << (kGlyphW - 1 - col)))
                    fillRect(x + col * s, y + row * s, s, s, c);
    }

    int width()  const { return w_; }
    int height() const { return h_; }

private:
    uint8_t* px_;
    int w_, h_, ch_;
};

std::vector<int> digitsOf(int n) {
    if (n <= 0) return {0};
    std::vector<int> d;
    while (n > 0) { d.push_back(n % 10); n /= 10; }
    std::reverse(d.begin(), d.end());
    return d;
}

} // namespace

void annotateInPlace(RawImage& img,
                     const std::vector<Box>& boxes,
                     double scale_x,
                     double scale_y) {
    if (img.empty() || boxes.empty()) return;
    Canvas canvas(img);

    for (size_t i = 0; i < boxes.size(); ++i) {
        const Box& b = boxes[i];
        const int x  = static_cast<int>(std::lround(b.x * scale_x));
        const int y  = static_cast<int>(std::lround(b.y * scale_y));
        const int bw = std::max(2, static_cast<int>(std::lround(b.w * scale_x)));
        const int bh = std::max(2, static_cast<int>(std::lround(b.h * scale_y)));

        if (x + bw < 0 || y + bh < 0 || x >= canvas.width() || y >= canvas.height()) continue;

        const Rgb color = kPalette[i % kPaletteSize];
        canvas.strokeRect(x, y, bw, bh, 2, color);

        const auto ds = digitsOf(b.id);
        const int s   = (bw < 34 || bh < 24) ? 1 : 2;
        const int pad = (s == 1) ? 1 : 2;
        const int chip_w = static_cast<int>(ds.size()) * (kGlyphW * s + s) + pad * 2 - s;
        const int chip_h = kGlyphH * s + pad * 2;
        int cx = std::max(0, x);
        int cy = std::max(0, y);

        canvas.fillRect(cx, cy, chip_w, chip_h, color);
        canvas.strokeRect(cx, cy, chip_w, chip_h, 1, Rgb{255, 255, 255});

        int pen = cx + pad;
        for (int d : ds) {
            canvas.digit(d, pen, cy + pad, s, Rgb{255, 255, 255});
            pen += kGlyphW * s + s;
        }
    }
}

} // namespace pc::som
