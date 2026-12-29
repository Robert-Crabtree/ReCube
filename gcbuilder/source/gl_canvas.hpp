// Shows a Canvas in a window with an OpenGL ES context.
#pragma once
#include "canvas.hpp"

struct SDL_Window;

class GlCanvas {
public:
    explicit GlCanvas(SDL_Window* window) : window_(window) {}
    ~GlCanvas();
    GlCanvas(const GlCanvas&) = delete;
    GlCanvas& operator=(const GlCanvas&) = delete;
    // Fills the window and waits for the display.
    void show(const Canvas& canvas);

private:
    SDL_Window* window_;
    unsigned texture_ = 0, frame_ = 0;
    int w_ = 0, h_ = 0;
};
