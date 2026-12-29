#include "canvas.hpp"

#include <algorithm>
#include <cmath>

// font.bin (make-font.py): per size a cell width, cell height and 95 advances, then 95 cells of 8-bit coverage.
asm(".section .rodata\n.balign 4\nfont_bin:\n.incbin \"" FONT_BIN "\"\n.previous\n");
extern "C" const std::uint8_t font_bin[];

namespace {
struct Face {
    int cell_w, cell_h;
    const std::uint8_t *advance, *cells;
};
Face face(Canvas::Font font) {
    const std::uint8_t* p = font_bin;
    for (int skip = int(font); skip--;) p += 97 + 95 * p[0] * p[1];
    return {p[0], p[1], p + 2, p + 97};
}
int glyph(char c) { return c < 32 || c > 126 ? '?' - 32 : c - 32; }
}

void Canvas::blend(int x, int y, std::uint32_t colour, unsigned alpha) {
    if (x < 0 || y < 0 || x >= w || y >= h || !alpha) return;
    std::uint32_t& d = px[static_cast<std::size_t>(y) * w + x];
    std::uint32_t out = 0;
    for (int shift = 0; shift < 24; shift += 8)
        out |= ((colour >> shift & 255) * alpha + (d >> shift & 255) * (255 - alpha) + 127) / 255 << shift;
    d = out;
}

void Canvas::rect(int x, int y, int rw, int rh, std::uint32_t colour) {
    const int x1 = std::min(x + rw, w), y1 = std::min(y + rh, h);
    x = std::max(x, 0);
    for (y = std::max(y, 0); y < y1; ++y)
        if (x < x1) std::fill_n(px.begin() + static_cast<std::ptrdiff_t>(y) * w + x, x1 - x, colour);
}

void Canvas::round_rect(int x, int y, int rw, int rh, int radius, std::uint32_t colour) {
    for (int j = 0; j < rh; ++j)
        for (int i = 0; i < rw; ++i) {
            if ((i >= radius && i < rw - radius) || (j >= radius && j < rh - radius)) { // all but the corners
                blend(x + i, y + j, colour, 255);
                continue;
            }
            const float dx = std::max({float(radius) - i - .5f, i + .5f - float(rw - radius), 0.f});
            const float dy = std::max({float(radius) - j - .5f, j + .5f - float(rh - radius), 0.f});
            blend(x + i, y + j, colour, unsigned(std::clamp(radius + .5f - std::hypot(dx, dy), 0.f, 1.f) * 255));
        }
}

void Canvas::disc(int cx, int cy, int radius, std::uint32_t colour) {
    round_rect(cx - radius, cy - radius, 2 * radius, 2 * radius, radius, colour);
}

int Canvas::text_width(std::string_view s, Font font) {
    const Face f = face(font);
    int width = 0;
    for (char c : s) width += f.advance[glyph(c)];
    return width;
}

void Canvas::sliver(int cx, int cy, float inner, float thick, float middle, float half, std::uint32_t colour) {
    const int reach = int(inner + thick) + 2;
    for (int y = -reach; y <= reach; ++y)
        for (int x = -reach; x <= reach; ++x) {
            const float along = (std::atan2(float(-y), float(x)) - middle) / half;
            if (std::abs(along) >= 1) continue;
            const float from = std::hypot(float(x), float(y)) - inner, width = thick * std::sqrt(1 - along * along);
            const float cover = std::clamp(std::min(from, width - from) + .5f, 0.f, 1.f);
            blend(cx + x, cy + y, colour, unsigned(std::lround(cover * 255)));
        }
}

void Canvas::text(int x, int y, std::string_view s, Font font, std::uint32_t colour, Align align) {
    const Face f = face(font);
    if (align != Align::left) x -= align == Align::right ? text_width(s, font) : text_width(s, font) / 2;
    y -= f.cell_h / 2;
    for (char c : s) {
        const std::uint8_t* cell = f.cells + glyph(c) * f.cell_w * f.cell_h;
        for (int j = 0; j < f.cell_h; ++j)
            for (int i = 0; i < f.cell_w; ++i) blend(x + i, y + j, colour, cell[j * f.cell_w + i]);
        x += f.advance[glyph(c)];
    }
}
