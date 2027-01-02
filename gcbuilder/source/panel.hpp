// The lower panel and its touchscreen, driven beside SDL, whose KMSDRM driver only shows the game's window.
#pragma once
#include "canvas.hpp"
#include <string>

class Panel {
public:
    // drm_fd: SDL's, which is the display's master. Leaves the game's panel alone.
    bool open(int drm_fd, std::string& error);
    // Canvases of any size fill the panel. Notes what of this one changed; present puts all of it on the panel at once, at the panel's next refresh.
    void show(const Canvas& canvas, int x, int y, int w, int h);
    void present(const Canvas& canvas);
    int width() const { return w_; }
    int height() const { return h_; }

private:
    struct Buffer {
        std::uint32_t id = 0, pitch = 0;
        std::uint8_t* map = nullptr;
        int left = 0, top = 0, right = 0, bottom = 0; // what it lacks of the canvas, in the panel's pixels
    };
    bool make(int fd, Buffer& buffer, std::string& error) const;
    void fill(Buffer& buffer, const Canvas& canvas) const;
    int fd_ = -1, w_ = 0, h_ = 0;
    std::uint32_t crtc_ = 0;
    // The panel shows `last_`, or still the one before it until its next refresh. Only the third is free to draw in.
    std::vector<Buffer> buffers_;
    std::size_t last_ = 0, before_ = 0;
    bool complained_ = false;
};

struct Finger {
    bool down = false;
    bool pressed = false; // came down since the user of this cleared it, and may be up again
    float x = 0, y = 0; // 0..1 across the panel
};

// The touchscreen, and the Anbernic and F buttons, which SDL's controller does not give a port.
class Inputs {
public:
    static constexpr int max_fingers = 10;
    void open();
    void reopen(); // after a sleep; no finger is down then
    // Waits for input or wake_fd. Returns whether a finger changed.
    bool wait(int wake_fd, int timeout_ms);
    Finger fingers[max_fingers];
    bool menu_pressed = false; // set by wait; the caller clears it

private:
    struct Device {
        int fd = -1;
        bool touch = false;
        bool lower = false; // the lower screen's touchscreen, for certain
        int min_x = 0, max_x = 1, min_y = 0, max_y = 1;
    };
    std::vector<Device> devices_;
    int slot_ = 0;
    std::uint64_t f_pressed_ms_ = 0;
};
