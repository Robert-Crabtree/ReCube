// Plain CPU drawing into XRGB8888 pixels.
#pragma once
#include <cstdint>
#include <string_view>
#include <vector>

struct Canvas {
    int w, h;
    std::vector<std::uint32_t> px;
    Canvas(int width, int height) : w(width), h(height), px(static_cast<std::size_t>(width) * height) {}

    void rect(int x, int y, int rw, int rh, std::uint32_t colour);
    void round_rect(int x, int y, int rw, int rh, int radius, std::uint32_t colour);
    void disc(int cx, int cy, int radius, std::uint32_t colour);
    // A strip of even thickness along the top of a circle, with round ends, half radians to each side.
    void arch(int cx, int cy, float radius, float thick, float half, std::uint32_t colour);
    enum class Font { small, large };
    enum class Align { left, centre, right };
    // y is the text's vertical middle.
    void text(int x, int y, std::string_view s, Font font, std::uint32_t colour, Align align = Align::left);
    static int text_width(std::string_view s, Font font);
    // Everything here is drawn for the RG DS Plus's 1024x768. This makes it fit other screens: each pixel gets the mean of what it
    // covers. Writes only the given part of a w x h picture, whose top left pixel is `to`.
    void fit(std::uint8_t* to, std::size_t pitch, int w, int h, int left, int top, int right, int bottom) const;
    Canvas fitted(int w, int h) const;

private:
    void blend(int x, int y, std::uint32_t colour, unsigned alpha);
};
