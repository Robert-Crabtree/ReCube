// The lower panel and its touchscreen, driven beside SDL, whose KMSDRM driver only shows the game's window.
#pragma once
#include "canvas.hpp"
#include <string>

class Panel {
public:
    // drm_fd: SDL's, which is the display's master. Leaves the game's panel alone.
    bool open(int drm_fd, std::string& error);
    void show(const Canvas& canvas, int x, int y, int w, int h);
    int width() const { return w_; }
    int height() const { return h_; }

private:
    int w_ = 0, h_ = 0;
    std::uint32_t pitch_ = 0;
    std::uint8_t* map_ = nullptr;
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
    // Waits for input or wake_fd. Returns whether a finger changed.
    bool wait(int wake_fd, int timeout_ms);
    Finger fingers[max_fingers];
    bool menu_pressed = false; // set by wait; the caller clears it

private:
    struct Device {
        int fd;
        bool touch;
        int min_x = 0, max_x = 1, min_y = 0, max_y = 1;
    };
    std::vector<Device> devices_;
    int slot_ = 0;
    std::uint64_t f_pressed_ms_ = 0;
};
