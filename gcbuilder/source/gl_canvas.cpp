#include "gl_canvas.hpp"

#include <GLES3/gl31.h>
#include <SDL.h>

GlCanvas::~GlCanvas() {
    glDeleteFramebuffers(1, &frame_);
    glDeleteTextures(1, &texture_);
}

void GlCanvas::show(const Canvas& canvas) {
    int w = 0, h = 0;
    SDL_GL_GetDrawableSize(window_, &w, &h);
    const bool smaller = w > 0 && h > 0 && (w < canvas.w || h < canvas.h); // the RG DS's 640x480
    const Canvas fitted = smaller ? canvas.fitted(w, h) : Canvas(0, 0);
    const Canvas& c = smaller ? fitted : canvas;
    static std::vector<std::uint32_t> rgba;
    rgba.resize(c.px.size());
    for (std::size_t i = 0; i < rgba.size(); ++i) {
        const std::uint32_t p = c.px[i];
        rgba[i] = 0xff000000 | (p & 0xff00) | (p >> 16 & 0xff) | (p & 0xff) << 16;
    }
    if (w_ != c.w || h_ != c.h) {
        glDeleteFramebuffers(1, &frame_);
        glDeleteTextures(1, &texture_);
        w_ = c.w;
        h_ = c.h;
        glGenTextures(1, &texture_);
        glBindTexture(GL_TEXTURE_2D, texture_);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w_, h_);
        glGenFramebuffers(1, &frame_);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, frame_);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture_, 0);
    }
    glBindTexture(GL_TEXTURE_2D, texture_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w_, h_, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, frame_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, w_, h_, 0, h, w, 0, GL_COLOR_BUFFER_BIT, w == w_ && h == h_ ? GL_NEAREST : GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    SDL_GL_SwapWindow(window_);
}
