#include "lower_screen.hpp"

#include "gcrt/gx_starlet.hpp"
#include "gcrt/input.hpp"
#include "panel.hpp"
#include "report.hpp"

#include <SDL.h>
#ifndef SDL_VIDEO_DRIVER_KMSDRM
#define SDL_VIDEO_DRIVER_KMSDRM 1 // the build machine's SDL headers leave the fields out; the union's size is fixed
#endif
#include <SDL_syswm.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <map>
#include <string>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <thread>
#include <tuple>
#include <utility>
#include <unistd.h>

namespace lower_screen {
namespace {

constexpr std::uint32_t kBack = 0x14151c, kCard = 0x22242e, kPicked = 0x3a3d4d, kText = 0xf2f2f5, kDim = 0x9a9ca8,
                        kRing = 0x2b2e3a, kEdge = 0x4a4e60, kStick = 0xf5c518, kStickDown = 0xffdc5a,
                        kStickText = 0x4a3a00, kZ = 0x6f57c4, kZDown = 0x9d88f0, kRed = 0xb3362f, kGreen = 0x2f7d4f;

// ---- settings, one "name=value" a line in conf/settings.ini
struct Setting {
    const char *key, *title;
    std::vector<const char*> choices;
    int value;
    bool per_game = false;
};
// The last ones are on the page "Picture looks wrong?".
enum { kPicture, kBoost, kSkip, kFps, kTemp, kSide, kSize, kSpeed, kMain, kSafe = kMain, kSettings };
bool at_next_start(int n) { return n == kPicture || n == kBoost || n == kSafe; }
Setting settings[kSettings] = {
    {"picture", "Picture", {"Sharp", "Faster"}, 0, true},
    {"speed_boost", "Speed boost", {"Off", "On"}, 1, true},
    {"frame_skip", "Frame skip", {"Off", "On"}, 0, true},
    {"show_fps", "Show FPS", {"Off", "On"}, 0},
    {"show_temp", "Show temp", {"Off", "On"}, 0},
    {"cstick_position", "C-stick position", {"Left", "Middle", "Right"}, 2},
    {"cstick_size", "C-stick size", {"Small", "Medium", "Large"}, 1},
    {"cstick_sensitivity", "C-stick sensitivity", {"Low", "Normal", "High"}, 1},
    {"safe_drawing", "Safe drawing", {"Off", "On"}, 0, true},
};

// ---- which key does what, per game. A key is a bit; a GameCube button holds the keys that press it.
enum Key : unsigned {
    kKeyA = 1, kKeyB = 2, kKeyX = 4, kKeyY = 8, kKeyL1 = 16, kKeyR1 = 32, kKeyL2 = 64, kKeyR2 = 128, kKeySelect = 256,
    kKeyStart = 512, kKeyL3 = 1024, kKeyR3 = 2048, kKeyUp = 4096, kKeyDown = 8192, kKeyLeft = 16384, kKeyRight = 32768
};
constexpr const char* key_names[] = {"A", "B", "X", "Y", "L1", "R1", "L2", "R2", "Select", "Start", "Stick click", "R3",
                                     "D-pad up", "D-pad down", "D-pad left", "D-pad right"};
constexpr const char* swapped_names[] = {"Stick up", "Stick down", "Stick left", "Stick right"}; // for the last four
struct Control {
    const char *key, *title;
    std::uint16_t button; // 0: a trigger pulled partway, short of its click. Super Mario Sunshine sprays with R halfway.
    unsigned normal;
    unsigned engine; // the engine's own mapping, which a pad comes with
};
constexpr Control controls[] = {
    {"map_a", "A", gcrt::PAD_A, kKeyA, kKeyA},
    {"map_b", "B", gcrt::PAD_B, kKeyB, kKeyB},
    {"map_x", "X", gcrt::PAD_X, kKeyX, kKeyX},
    {"map_y", "Y", gcrt::PAD_Y, kKeyY, kKeyY},
    {"map_start", "Start", gcrt::PAD_START, kKeyStart, kKeyStart},
    {"map_l", "L", gcrt::PAD_L, kKeyL1, kKeyL1 | kKeyL2},
    {"map_l_half", "L halfway", 0, kKeyL2, 0},
    {"map_r", "R", gcrt::PAD_R, kKeyR1, kKeyR2},
    {"map_r_half", "R halfway", 0, kKeyR2, 0},
    {"map_z", "Z", gcrt::PAD_Z, 0, kKeyR1}, // the touch screen has one
    {"map_up", "D-pad up", gcrt::PAD_UP, kKeyUp, kKeyUp},
    {"map_down", "D-pad down", gcrt::PAD_DOWN, kKeyDown, kKeyDown},
    {"map_left", "D-pad left", gcrt::PAD_LEFT, kKeyLeft, kKeyLeft},
    {"map_right", "D-pad right", gcrt::PAD_RIGHT, kKeyRight, kKeyRight},
};
constexpr int kControls = int(std::size(controls)), kHalfL = 6, kHalfR = 8;
std::atomic<unsigned> keys_of[kControls]; // the lower screen's thread changes them, the game's reads them
std::atomic<bool> swap_stick{false};      // the D-pad is the stick, and the stick the D-pad
enum { kZOff, kZRight, kZLeft };
std::atomic<int> touch_z{kZRight}; // a Z button in a top corner of the touch screen
bool controls_changed() {
    bool differs = swap_stick || touch_z != kZRight;
    for (int n = 0; n < kControls; ++n) differs |= keys_of[n] != controls[n].normal;
    return differs;
}
void reset_controls() {
    for (int n = 0; n < kControls; ++n) keys_of[n] = controls[n].normal;
    swap_stick = false;
    touch_z = kZRight;
}
// The control gets this key alone. What had the key before gets the control's old keys, so that none is lost.
void assign(int control, unsigned key) {
    const unsigned old = keys_of[control];
    if (old == key) return;
    for (int n = 0; n < kControls; ++n)
        if (n != control && keys_of[n] & key) keys_of[n] = (keys_of[n] & ~key) | old;
    keys_of[control] = key;
}
std::string names_of(unsigned keys) {
    std::string all;
    for (int n = 0; n < int(std::size(key_names)); ++n)
        if (keys >> n & 1) {
            if (!all.empty()) all += ", ";
            all += n >= 12 && swap_stick ? swapped_names[n - 12] : key_names[n];
        }
    return all.empty() ? "No key" : all;
}

std::string game_id;
int running[kSettings]{}; // what the game started with; the picture and the speed boost change at its next start
std::map<std::string, int> saved; // the whole file, other games' lines too
std::string key_of(const Setting& s) { return s.per_game ? game_id + "." + s.key : s.key; }
std::string conf_dir() {
    char path[4096];
    const ssize_t n = readlink("/proc/self/exe", path, sizeof path);
    const std::string exe(path, n > 0 ? static_cast<std::size_t>(n) : 0);
    return exe.substr(0, exe.rfind('/') + 1) + "conf";
}
void load_settings() {
    reset_controls();
    FILE* f = std::fopen((conf_dir() + "/settings.ini").c_str(), "r");
    if (!f) return;
    char key[64];
    int value;
    while (std::fscanf(f, " %63[^=]=%d", key, &value) == 2) saved[key] = value;
    std::fclose(f);
    // Up to test 18 there was only a choice for L2 (up to 16, for L1).
    std::erase_if(saved, [](const auto& s) { return s.first.ends_with(".l1_button") || s.first.ends_with(".l2_button"); });
    for (int n = 0; n < kControls; ++n)
        if (const auto at = saved.find(game_id + "." + controls[n].key); at != saved.end())
            keys_of[n] = unsigned(at->second) & 0xffff;
    if (const auto at = saved.find(game_id + ".swap_stick"); at != saved.end()) swap_stick = at->second != 0;
    if (const auto at = saved.find(game_id + ".touch_z"); at != saved.end()) touch_z = std::clamp(at->second, int(kZOff), int(kZLeft));
    for (Setting& s : settings)
        if (const auto at = saved.find(key_of(s)); at != saved.end())
            s.value = std::clamp(at->second, 0, int(s.choices.size()) - 1);
}
void save_settings() {
    for (int n = 0; n < kControls; ++n) {
        const std::string key = game_id + "." + controls[n].key;
        if (keys_of[n] == controls[n].normal) saved.erase(key);
        else saved[key] = int(keys_of[n]);
    }
    if (swap_stick) saved[game_id + ".swap_stick"] = 1;
    else saved.erase(game_id + ".swap_stick");
    if (touch_z != kZRight) saved[game_id + ".touch_z"] = touch_z;
    else saved.erase(game_id + ".touch_z");
    const std::string dir = conf_dir(), path = dir + "/settings.ini", temp = path + ".tmp";
    mkdir(dir.c_str(), 0755);
    FILE* f = std::fopen(temp.c_str(), "w");
    if (!f) return;
    for (const Setting& s : settings) saved[key_of(s)] = s.value;
    for (const auto& [key, value] : saved) std::fprintf(f, "%s=%d\n", key.c_str(), value);
    if (std::fclose(f) == 0) std::rename(temp.c_str(), path.c_str());
}

// ---- shared with the game thread
enum : unsigned { kUp = 1, kDown = 2, kLeft = 4, kRight = 8, kOk = 16, kCancel = 32 };
std::atomic<bool> live{false}, menu_open{false};
std::atomic<bool> z_down{false}, z_tapped{false}; // tapped: since the game last read the pad
std::atomic<bool> capturing{false};  // the next key pressed goes to captured, not to the menu
std::atomic<unsigned> captured{0};
std::atomic<unsigned> presses{0}, fps{0}, drawn{0};
std::atomic<std::uint16_t> cstick{0x8080};
int wake = -1;
void wake_up() {
    const std::uint64_t one = 1;
    (void)!write(wake, &one, sizeof one);
}

// Half the pictures, for a game that wants 60: it keeps its speed when drawing is what takes too long.
void set_skip() {
    std::printf("Settings: frame skip %s\n", settings[kSkip].value ? "on" : "off");
    gcrt::set_draw_rate(settings[kSkip].value ? 30 : 0);
}

long number(const char* path) {
    long n = 0;
    if (FILE* f = std::fopen(path, "r")) {
        if (std::fscanf(f, "%ld", &n) != 1) n = 0;
        std::fclose(f);
    }
    return n;
}
// Of the processor, in degrees Celsius; 0 when unknown.
int temperature() { return int(number("/sys/class/thermal/thermal_zone0/temp") / 1000); }
// The clocks and the heat, for the log: a hot handheld slows itself down.
void log_clocks() {
    static const std::string gpu = [] {
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator("/sys/class/devfreq", ec))
            if (e.path().string().ends_with(".gpu")) return e.path().string() + "/cur_freq";
        return std::string();
    }();
    std::printf("Clocks: CPU %ld MHz, GPU %ld MHz, %d C\n",
                number("/sys/devices/system/cpu/cpufreq/policy0/scaling_cur_freq") / 1000, number(gpu.c_str()) / 1000000,
                temperature());
}

// ---- the lower screen's own thread
struct Box {
    int x, y, w, h;
    bool holds(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

class Screen {
public:
    Screen(Panel& panel)
        : panel_(panel), canvas_(panel.width(), panel.height()), base_(panel.width(), panel.height()) {}

    [[noreturn]] void run() {
        setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 5); // the game comes first
        inputs_.open();
        draw_all();
        for (;;) {
            const bool ticking = menu_open || settings[kFps].value || settings[kTemp].value;
            const bool touched = inputs_.wait(wake, ticking ? 1000 : -1);
            if (std::exchange(inputs_.menu_pressed, false)) set_menu(!menu_open);
            const unsigned pressed = presses.exchange(0), key = captured.exchange(0);
            if (menu_open) {
                if (waiting_ >= 0) wait_for_key(key);
                menu_buttons(pressed);
                const bool tapped = touched && menu_touch();
                if (waiting_ >= 0 || key || wrong_page_) drawn_minute_ = 0; // counts down, or a report goes on
                const std::time_t minute = std::time(nullptr) / 60;
                if (menu_open && (pressed || tapped || std::exchange(drawn_minute_, minute) != minute)) draw_menu();
            } else {
                if (touched) {
                    stick_touch();
                    z_touch();
                }
                draw_status();
            }
        }
    }

private:
    Panel& panel_;
    Canvas canvas_, base_;
    Inputs inputs_;

    // The C-stick
    int radius() const { return 140 + 40 * settings[kSize].value; }
    int centre_x() const { return (canvas_.w * (1 + 2 * settings[kSide].value)) / 6 + (1 - settings[kSide].value) * 60; }
    int centre_y() const { return canvas_.h / 2; }
    int finger_ = -1;
    Box drawn_{};
    float knob_x_ = 0, knob_y_ = 0;
    std::string shown_status_;

    void draw_all() {
        base_.rect(0, 0, base_.w, base_.h, kBack);
        base_.disc(centre_x(), centre_y(), radius() + 6, kEdge);
        base_.disc(centre_x(), centre_y(), radius(), kRing);
        if (touch_z) draw_z(false);
        base_.text(24, base_.h - 32, "Anbernic button: settings", Canvas::Font::small, kDim);
        canvas_ = base_;
        shown_status_.clear();
        const int knob = radius() * 45 / 100;
        drawn_ = {centre_x() - knob, centre_y() - knob, 2 * knob, 2 * knob};
        draw_stick();
        panel_.show(canvas_, 0, 0, canvas_.w, canvas_.h);
        draw_status();
    }
    // The Z button is an even arch in the top right or left corner. It does not move with the C-stick, but is in line with
    // one on its side.
    static constexpr float kZInner = 236, kZThick = 70, kZHalf = .46f, kZUp = 1.5708f;
    static constexpr int kZX = 793, kZY = 363; // of 1024x768
    int z_x() const { return (touch_z == kZLeft ? 1024 - kZX : kZX) * canvas_.w / 1024; }
    int z_y() const { return kZY * canvas_.h / 768; }
    float z_scale() const { return canvas_.h / 768.f; }
    Box z_box() const {
        const int reach = int((kZInner + kZThick) * z_scale()) + 8, wide = int(reach * std::sin(kZHalf + .2f));
        const int left = std::max(z_x() - wide, 0), top = std::max(z_y() - reach, 0);
        return {left, top, std::min(z_x() + wide, canvas_.w) - left, reach / 2};
    }
    bool on_z(const Finger& f) const {
        if (!touch_z) return false;
        const float x = f.x * canvas_.w - z_x(), y = z_y() - f.y * canvas_.h, out = std::hypot(x, y) / z_scale() - kZInner;
        return out > -12 && out < kZThick + 40 && std::abs(std::atan2(y, x) - kZUp) < kZHalf + .2f;
    }
    void draw_z(bool down) {
        const float k = z_scale(), r = (kZInner + kZThick / 2) * k;
        base_.arch(z_x(), z_y(), r, (kZThick + 10) * k, kZHalf, kEdge);
        base_.arch(z_x(), z_y(), r, kZThick * k, kZHalf, down ? kZDown : kZ);
        base_.text(z_x(), z_y() - int(r), "Z", Canvas::Font::large, kText, Canvas::Align::centre);
    }
    void z_touch() {
        bool down = false;
        for (int n = 0; n < Inputs::max_fingers; ++n) {
            Finger& f = inputs_.fingers[n];
            if (n == finger_ || !on_z(f)) continue;
            down |= f.down;
            if (std::exchange(f.pressed, false)) z_tapped = true;
        }
        if (z_down.exchange(down) == down) return;
        draw_z(down);
        const Box b = z_box();
        for (int row = b.y; row < b.y + b.h; ++row)
            std::copy_n(&base_.px[std::size_t(row) * canvas_.w + b.x], b.w, &canvas_.px[std::size_t(row) * canvas_.w + b.x]);
        draw_stick(); // the knob may reach over it
        panel_.show(canvas_, b.x, b.y, b.w, b.h);
    }
    // Redraws the knob's old place and its new one.
    void draw_stick() {
        const int knob = radius() * 45 / 100;
        const int x = centre_x() + int(std::lround(knob_x_ * (radius() - knob / 2)));
        const int y = centre_y() + int(std::lround(knob_y_ * (radius() - knob / 2)));
        const Box now{x - knob, y - knob, 2 * knob, 2 * knob};
        for (int row = std::max(drawn_.y, 0); row < std::min(drawn_.y + drawn_.h, canvas_.h); ++row)
            for (int i = std::max(drawn_.x, 0); i < std::min(drawn_.x + drawn_.w, canvas_.w); ++i) {
                const std::size_t at = static_cast<std::size_t>(row) * canvas_.w + i;
                canvas_.px[at] = base_.px[at];
            }
        canvas_.disc(x, y, knob, finger_ >= 0 ? kStickDown : kStick);
        canvas_.text(x, y, "C", Canvas::Font::large, kStickText, Canvas::Align::centre);
        const Box old = std::exchange(drawn_, now);
        const int left = std::min(old.x, now.x), top = std::min(old.y, now.y);
        panel_.show(canvas_, left, top, std::max(old.x, now.x) + now.w - left, std::max(old.y, now.y) + now.h - top);
    }
    // The top line: "58 fps   62 (degrees) C", or either alone.
    void draw_status() {
        std::string speed, heat;
        if (settings[kFps].value) {
            speed = std::to_string(fps) + " fps";
            if (settings[kSkip].value) speed += ", " + std::to_string(drawn) + " drawn";
        }
        if (settings[kTemp].value) {
            const int now = temperature();
            heat = now ? std::to_string(now) : "--";
        }
        const std::string status = speed + '/' + heat;
        if ((speed.empty() && heat.empty()) || status == shown_status_) return;
        shown_status_ = status;
        canvas_.rect(0, 0, canvas_.w, 50, kBack);
        int x = 24;
        const auto put = [&](const std::string& s) {
            canvas_.text(x, 26, s, Canvas::Font::small, kDim);
            x += canvas_.text_width(s, Canvas::Font::small);
        };
        put(speed);
        if (!heat.empty()) {
            if (!speed.empty()) x += 40;
            put(heat);
            // The font has no degree sign.
            canvas_.disc(x + 7, 18, 5, kDim);
            canvas_.disc(x + 7, 18, 2, kBack);
            x += 15;
            put("C");
        }
        panel_.show(canvas_, 0, 0, canvas_.w, 50);
    }
    void stick_touch() {
        const auto at = [&](int n) {
            const Finger& f = inputs_.fingers[n];
            return std::pair{f.x * canvas_.w - centre_x(), f.y * canvas_.h - centre_y()};
        };
        if (finger_ >= 0 && !inputs_.fingers[finger_].down) finger_ = -1;
        for (int n = 0; n < Inputs::max_fingers && finger_ < 0; ++n)
            if (const auto [x, y] = at(n); inputs_.fingers[n].down && !on_z(inputs_.fingers[n]) && std::hypot(x, y) < radius() * 1.3f) finger_ = n;
        float x = 0, y = 0;
        if (finger_ >= 0) {
            static constexpr float travel[] = {1.f, .75f, .5f}; // of the radius, for a full push
            std::tie(x, y) = at(finger_);
            const float full = radius() * travel[settings[kSpeed].value];
            const float length = std::hypot(x, y) / full;
            const float scale = length < .12f ? 0 : 1 / (full * std::max(length, 1.f));
            x *= scale;
            y *= scale;
        }
        // 100 is a full push on the console; up is positive there.
        cstick = static_cast<std::uint16_t>((128 + std::lround(x * 100)) << 8 | (128 - std::lround(y * 100)));
        const bool moved = x != knob_x_ || y != knob_y_, pressed = finger_ >= 0;
        if (!moved && pressed == drawn_pressed_) return;
        knob_x_ = x;
        knob_y_ = y;
        drawn_pressed_ = pressed;
        draw_stick();
    }
    bool drawn_pressed_ = false;
    std::time_t drawn_minute_ = 0; // of the menu's clock; 0 draws it

    // The menu: the settings, then these
    enum { kPad = kMain, kWrong, kHome, kQuit, kClose, kRows };
    // The page "Picture looks wrong?"
    enum { kWrongSafe, kWrongReport, kWrongBack, kWrongRows };
    bool wrong_page_ = false;
    int wrong_picked_ = 0;
    int picked_ = 0;
    int confirm_ = 0;            // kHome or kQuit while its question shows
    bool confirm_yes_ = false;   // the button picked there
    // The controls page: one cell for each control, then these. waiting_ is the control that waits for its key.
    enum { kTouchZ = kControls, kSwap, kReset, kBackToMenu, kCells, kCellRows = kCells / 2 };
    static_assert(kCells % 2 == 0);
    bool controls_page_ = false;
    int cell_picked_ = 0, waiting_ = -1;
    std::time_t gives_up_ = 0;
    int tap_ = -1;               // the finger being watched
    float tap_x_ = 0, tap_y_ = 0;

    Box row(int n) const { return {canvas_.w / 2 - 440, 80 + n * 46, 880, 42}; }
    Box answer(bool yes) const { return {canvas_.w / 2 + (yes ? -330 : 30), canvas_.h / 2 + 40, 300, 96}; }

    Box cell(int n) const {
        return {canvas_.w / 2 + (n < kCellRows ? -484 : 8), 84 + n % kCellRows * 58, 476, 52};
    }

    static std::time_t seconds() {
        timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        return t.tv_sec;
    }
    void stop_waiting() {
        waiting_ = -1;
        capturing = false;
        captured = 0;
    }
    void wait_for_key(unsigned key) {
        if (key) assign(waiting_, key);
        if (key || seconds() >= gives_up_) stop_waiting();
    }
    void choose_cell(int n) {
        cell_picked_ = n;
        if (n < kControls) {
            waiting_ = n;
            gives_up_ = seconds() + 10;
            captured = 0;
            capturing = true;
        } else if (n == kSwap) {
            swap_stick = !swap_stick;
        } else if (n == kTouchZ) {
            touch_z = (touch_z + 1) % 3;
        } else if (n == kReset) {
            reset_controls();
        } else {
            controls_page_ = false;
        }
    }
    void controls_buttons(unsigned pressed) {
        const int rows = kCellRows, row = cell_picked_ % rows, column = cell_picked_ - row;
        if (pressed & kUp) cell_picked_ = column + (row + rows - 1) % rows;
        if (pressed & kDown) cell_picked_ = column + (row + 1) % rows;
        if (pressed & (kLeft | kRight)) cell_picked_ = (cell_picked_ + rows) % kCells;
        if (pressed & kCancel) controls_page_ = false;
        else if (pressed & kOk) choose_cell(cell_picked_);
    }

    Box wrong_row(int n) const { return {canvas_.w / 2 - 440, 96 + n * 72, 880, 60}; }
    void choose_wrong(int n) {
        wrong_picked_ = n;
        if (n == kWrongSafe) step(kSafe, 1);
        else if (n == kWrongReport) report::start(conf_dir() + "/..", game_id);
        else wrong_page_ = false;
    }
    void wrong_buttons(unsigned pressed) {
        if (pressed & kUp) wrong_picked_ = (wrong_picked_ + kWrongRows - 1) % kWrongRows;
        if (pressed & kDown) wrong_picked_ = (wrong_picked_ + 1) % kWrongRows;
        if (pressed & (kLeft | kRight) && wrong_picked_ == kWrongSafe) step(kSafe, 1);
        if (pressed & kCancel) wrong_page_ = false;
        else if (pressed & kOk) choose_wrong(wrong_picked_);
    }

    void set_menu(bool open) {
        if (menu_open == open) return;
        stop_waiting();
        controls_page_ = wrong_page_ = false;
        cstick = 0x8080;
        z_down = z_tapped = false;
        finger_ = tap_ = -1;
        knob_x_ = knob_y_ = 0;
        picked_ = 0;
        confirm_ = 0;
        presses = 0;
        menu_open = open;
        drawn_minute_ = 0;
        // A finger still down on the one is not a push of the other.
        for (Finger& f : inputs_.fingers) f.down = f.pressed = false;
        if (open) return;
        save_settings();
        draw_all();
    }
    void step(int n, int by) {
        const int count = int(settings[n].choices.size());
        settings[n].value = (settings[n].value + by + count) % count;
        if (n == kSkip) set_skip();
    }
    void choose(int n) {
        picked_ = n;
        if (n < kMain) step(n, 1);
        else if (n == kWrong) wrong_page_ = true, wrong_picked_ = kWrongReport;
        else if (n == kPad) controls_page_ = true, cell_picked_ = 0;
        else if (n == kClose) set_menu(false);
        else confirm_ = n, confirm_yes_ = false;
    }
    void finish_confirm(bool yes) {
        if (!yes) {
            confirm_ = 0;
            return;
        }
        save_settings();
        std::printf("Settings: %s\n", confirm_ == kQuit ? "quit" : "return to ReCube");
        // The launcher goes back to the home screen after a game, unless it finds this.
        if (confirm_ == kQuit)
            if (FILE* f = std::fopen((conf_dir() + "/quit").c_str(), "w")) std::fclose(f);
        kill(getpid(), SIGTERM); // the engine writes the memory card, then ends
    }
    void menu_buttons(unsigned pressed) {
        if (!pressed || waiting_ >= 0) return;
        if (controls_page_) {
            controls_buttons(pressed);
            return;
        }
        if (wrong_page_) {
            wrong_buttons(pressed);
            return;
        }
        if (confirm_) {
            if (pressed & (kLeft | kRight | kUp | kDown)) confirm_yes_ = !confirm_yes_;
            if (pressed & kCancel) finish_confirm(false);
            else if (pressed & kOk) finish_confirm(confirm_yes_);
            return;
        }
        if (pressed & kUp) picked_ = (picked_ + kRows - 1) % kRows;
        if (pressed & kDown) picked_ = (picked_ + 1) % kRows;
        if (picked_ < kMain && pressed & (kLeft | kRight)) step(picked_, pressed & kLeft ? -1 : 1);
        if (pressed & kCancel) set_menu(false);
        else if (pressed & kOk) choose(picked_);
    }
    // A tap acts when the finger lifts, if it is still on what it touched first. Returns whether one ended.
    bool menu_touch() {
        if (tap_ < 0) {
            for (int n = 0; n < Inputs::max_fingers && tap_ < 0; ++n)
                if (std::exchange(inputs_.fingers[n].pressed, false)) {
                    tap_ = n;
                    tap_x_ = inputs_.fingers[n].x * canvas_.w;
                    tap_y_ = inputs_.fingers[n].y * canvas_.h;
                }
            if (tap_ < 0) return false;
        }
        const Finger& f = inputs_.fingers[tap_];
        if (f.down) return false;
        tap_ = -1;
        const auto tapped = [&](const Box& b) {
            return b.holds(tap_x_, tap_y_) && b.holds(f.x * canvas_.w, f.y * canvas_.h);
        };
        if (waiting_ >= 0) {
            const bool none = tapped(answer(true));
            if (none) keys_of[waiting_] = 0;
            if (none || tapped(answer(false))) stop_waiting();
            return true;
        }
        if (controls_page_) {
            for (int n = 0; n < kCells; ++n)
                if (tapped(cell(n))) {
                    choose_cell(n);
                    break;
                }
            return true;
        }
        if (wrong_page_) {
            for (int n = 0; n < kWrongRows; ++n)
                if (tapped(wrong_row(n))) {
                    choose_wrong(n);
                    break;
                }
            return true;
        }
        if (confirm_) {
            for (bool yes : {false, true})
                if (tapped(answer(yes))) {
                    finish_confirm(yes);
                    break;
                }
            return true;
        }
        for (int n = 0; n < kRows; ++n)
            if (tapped(row(n))) {
                choose(n);
                break;
            }
        return true;
    }
    void draw_waiting() {
        using Font = Canvas::Font;
        using Align = Canvas::Align;
        const int x = canvas_.w / 2, y = canvas_.h / 2;
        canvas_.text(x, y - 170, std::string("Press the key for ") + controls[waiting_].title, Font::large, kText, Align::centre);
        canvas_.text(x, y - 100, "Now: " + names_of(keys_of[waiting_]), Font::small, kStick, Align::centre);
        canvas_.text(x, y - 50, "If another button has that key, the two trade places.", Font::small, kDim, Align::centre);
        canvas_.text(x, y + 190, "Back in " + std::to_string(std::max<long>(gives_up_ - seconds(), 0)), Font::small, kDim,
                     Align::centre);
        for (bool none : {false, true}) {
            const Box b = answer(none);
            canvas_.round_rect(b.x, b.y, b.w, b.h, 18, kPicked);
            canvas_.text(b.x + b.w / 2, b.y + b.h / 2, none ? "No key" : "Cancel", Font::small, kText, Align::centre);
        }
    }
    void draw_controls() {
        using Font = Canvas::Font;
        using Align = Canvas::Align;
        canvas_.text(cell(0).x + 8, 44, "Controls", Font::large, kText);
        canvas_.text(cell(kCells - 1).x + cell(0).w - 8, 44, "for this game", Font::small, kDim, Align::right);
        for (int n = 0; n < kCells; ++n) {
            const Box b = cell(n);
            canvas_.round_rect(b.x, b.y, b.w, b.h, 16, n == cell_picked_ ? kPicked : kCard);
            if (n == cell_picked_) canvas_.round_rect(b.x, b.y, 12, b.h, 6, kStick);
            const int y = b.y + b.h / 2;
            canvas_.text(b.x + 28, y, n < kControls ? controls[n].title
                                      : n == kSwap  ? "Stick and D-pad"
                                      : n == kTouchZ ? "Touch Z button"
                                      : n == kReset ? "Reset all to normal"
                                                    : "Back",
                         Font::small, kText);
            if (n <= kSwap)
                canvas_.text(b.x + b.w - 24, y,
                             n < kControls  ? names_of(keys_of[n])
                             : n == kTouchZ ? std::string(touch_z == kZRight ? "Right" : touch_z == kZLeft ? "Left" : "Off")
                                            : std::string(swap_stick ? "Swapped" : "Normal"),
                             Font::small, kStick, Align::right);
        }
        canvas_.text(canvas_.w / 2, canvas_.h - 124, "Left: the GameCube's button. Right: your key for it.", Font::small, kDim,
                     Align::centre);
        canvas_.text(canvas_.w / 2, canvas_.h - 88, "Choose one, then press the key you want.", Font::small, kDim, Align::centre);
        canvas_.text(canvas_.w / 2, canvas_.h - 36, "In these menus A always chooses and B goes back.", Font::small, kDim,
                     Align::centre);
    }
    void draw_wrong() {
        using Font = Canvas::Font;
        using Align = Canvas::Align;
        const int x = canvas_.w / 2;
        canvas_.text(wrong_row(0).x + 8, 52, "Picture looks wrong?", Font::large, kText);
        for (int n = 0; n < kWrongRows; ++n) {
            const Box b = wrong_row(n);
            canvas_.round_rect(b.x, b.y, b.w, b.h, 16, n == wrong_picked_ ? kPicked : kCard);
            if (n == wrong_picked_) canvas_.round_rect(b.x, b.y, 12, b.h, 6, kStick);
            const int y = b.y + b.h / 2;
            canvas_.text(b.x + 32, y, n == kWrongSafe ? settings[kSafe].title : n == kWrongReport ? "Save a report" : "Back",
                         Font::small, kText);
            if (n != kWrongBack)
                canvas_.text(b.x + b.w - 32, y, n == kWrongSafe ? choice(kSafe) : report_text(), Font::small, kStick, Align::right);
        }
        static constexpr const char* lines[] = {
            "To save a report:", "1. In the game, get the wrong thing on the screen.",
            "2. Open this page and choose Save a report.", "3. Wait for Saved. The file is in ports/gcbuilder.",
            "It holds parts of the game: don't post it in public.", "",
            "Safe drawing is the slow, plain way to draw. Does it", "make a wrong picture right? That is a useful clue."};
        int y = wrong_row(kWrongRows).y + 40;
        for (const char* line : lines) {
            canvas_.text(x - 432, y, line, Font::small, y == wrong_row(kWrongRows).y + 40 ? kText : kDim);
            y += 42;
        }
    }
    static std::string report_text() {
        switch (report::state()) {
        case report::State::recording: return "Recording...";
        case report::State::packing: return "Saving...";
        case report::State::saved: return "Saved: " + report::name();
        case report::State::failed: return "Could not be saved";
        default: return "";
        }
    }
    static std::string choice(int n) {
        return settings[n].choices[std::size_t(settings[n].value)] +
               std::string(at_next_start(n) && settings[n].value != running[n] ? " (from the next start)" : "");
    }
    void draw_menu() {
        using Font = Canvas::Font;
        using Align = Canvas::Align;
        canvas_.rect(0, 0, canvas_.w, canvas_.h, kBack);
        if (waiting_ >= 0) {
            draw_waiting();
        } else if (controls_page_) {
            draw_controls();
        } else if (wrong_page_) {
            draw_wrong();
        } else if (confirm_) {
            const int x = canvas_.w / 2, y = canvas_.h / 2;
            canvas_.text(x, y - 110, confirm_ == kQuit ? "Quit to BananaOS?" : "Return to ReCube?", Font::large, kText, Align::centre);
            canvas_.text(x, y - 40, "Anything you haven't saved in the game is lost.", Font::small, kDim,
                         Align::centre);
            for (bool yes : {false, true}) {
                const Box b = answer(yes);
                if (yes == confirm_yes_) canvas_.round_rect(b.x - 6, b.y - 6, b.w + 12, b.h + 12, 24, kText);
                canvas_.round_rect(b.x, b.y, b.w, b.h, 18, !yes ? kPicked : confirm_ == kQuit ? kRed : kGreen);
                canvas_.text(b.x + b.w / 2, b.y + b.h / 2, !yes ? "Cancel" : confirm_ == kQuit ? "Quit" : "Return", Font::small, kText,
                             Align::centre);
            }
        } else {
            const Box top = row(0);
            canvas_.text(top.x + 8, 52, "Settings", Font::large, kText);
            char clock[64];
            const std::time_t now = std::time(nullptr);
            std::tm local{};
            localtime_r(&now, &local);
            std::strftime(clock, sizeof clock, "%a %d %b %Y, %H:%M", &local);
            canvas_.text(top.x + top.w - 8, 52, clock, Font::small, kDim, Align::right);
            for (int n = 0; n < kRows; ++n) {
                const Box b = row(n);
                canvas_.round_rect(b.x, b.y, b.w, b.h, 16, n == kQuit ? kRed : n == picked_ ? kPicked : kCard);
                if (n == picked_) canvas_.round_rect(b.x, b.y, 12, b.h, 6, kStick);
                const int y = b.y + b.h / 2;
                canvas_.text(b.x + 32, y, n < kMain    ? settings[n].title
                                          : n == kPad  ? "Controls"
                                          : n == kWrong ? "Picture looks wrong?"
                                          : n == kHome ? "Return to ReCube"
                                          : n == kQuit ? "Quit to BananaOS"
                                                       : "Close",
                             Font::small, kText);
                if (n == kPad)
                    canvas_.text(b.x + b.w - 32, y, controls_changed() ? "Changed" : "Normal", Font::small, kStick, Align::right);
                if (n < kMain) canvas_.text(b.x + b.w - 32, y, choice(n), Font::small, kStick, Align::right);
            }
            canvas_.text(canvas_.w / 2, canvas_.h - 72, "Engine by HammyGameDev", Font::small, kDim, Align::centre);
            canvas_.text(canvas_.w / 2, canvas_.h - 36, "Recomp by Producdevity (gekko-recomp, Starlet)", Font::small,
                         kDim, Align::centre);
        }
        panel_.show(canvas_, 0, 0, canvas_.w, canvas_.h);
    }
};

}

bool open_panel(Panel& panel, SDL_Window* window, std::string& error) {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_KMSDRM) {
        error = std::string("the display driver is ") + SDL_GetCurrentVideoDriver();
        return false;
    }
    return panel.open(info.info.kmsdrm.drm_fd, error);
}

Video load(const std::string& id) {
    game_id = id;
    load_settings();
    for (int n = 0; n < kSettings; ++n) running[n] = settings[n].value;
    std::printf("Settings: picture %s, speed boost %s, frame skip %s, safe drawing %s\n",
                settings[kPicture].choices[std::size_t(running[kPicture])], running[kBoost] ? "on" : "off",
                running[kSkip] ? "on" : "off", running[kSafe] ? "on" : "off");
    return {running[kPicture] == 1, running[kBoost] == 1, running[kSkip] == 1, running[kSafe] == 1};
}

void open(SDL_Window* window) {
    wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    static Panel panel;
    std::string error;
    if (!open_panel(panel, window, error)) {
        std::printf("Lower screen: off, %s\n", error.c_str());
        return;
    }
    std::printf("Lower screen: %dx%d\n", panel.width(), panel.height());
    std::thread([] {
        static Screen screen(panel);
        live = true;
        screen.run();
    }).detach();
}

void field(std::uint64_t field) {
    static std::uint64_t copies = 0, pictures = 0;
    static std::time_t second = 0;
    if (field % 1200 == 600) log_clocks();
    if (field % 60) return;
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    static double last = 0;
    const double now = double(t.tv_sec) + t.tv_nsec / 1e9;
    const std::uint64_t total = gcrt::gx_stats().display_copies, seen = gcrt::gx_stats().drawn_frames;
    const double seconds = std::max(now - last, .001);
    if (second++) {
        fps = unsigned(std::lround(double(total - copies) / seconds));
        drawn = unsigned(std::lround(double(seen - pictures) / seconds));
    }
    copies = total;
    pictures = seen;
    last = now;
}

// The keys held now; 0 without a controller. Printed letters: main.cpp maps the pad so that SDL's b is X and its x is B.
static unsigned held_keys() {
    static constexpr std::pair<SDL_GameControllerButton, unsigned> buttons[] = {
        {SDL_CONTROLLER_BUTTON_A, kKeyA}, {SDL_CONTROLLER_BUTTON_X, kKeyB}, {SDL_CONTROLLER_BUTTON_B, kKeyX},
        {SDL_CONTROLLER_BUTTON_Y, kKeyY}, {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, kKeyL1},
        {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, kKeyR1}, {SDL_CONTROLLER_BUTTON_BACK, kKeySelect},
        {SDL_CONTROLLER_BUTTON_START, kKeyStart}, {SDL_CONTROLLER_BUTTON_LEFTSTICK, kKeyL3},
        {SDL_CONTROLLER_BUTTON_RIGHTSTICK, kKeyR3}, {SDL_CONTROLLER_BUTTON_DPAD_UP, kKeyUp},
        {SDL_CONTROLLER_BUTTON_DPAD_DOWN, kKeyDown}, {SDL_CONTROLLER_BUTTON_DPAD_LEFT, kKeyLeft},
        {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, kKeyRight}};
    unsigned keys = 0;
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_GameController* c = SDL_GameControllerFromInstanceID(SDL_JoystickGetDeviceInstanceID(i))) {
            for (const auto& [button, key] : buttons)
                if (SDL_GameControllerGetButton(c, button)) keys |= key;
            if (SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 24000) keys |= kKeyL2;
            if (SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 24000) keys |= kKeyR2;
        }
    return keys;
}

// With the stick and the D-pad swapped, a push of the stick is the D-pad's key.
static unsigned swapped_keys(unsigned keys, const gcrt::PadState& pad) {
    keys &= ~(kKeyUp | kKeyDown | kKeyLeft | kKeyRight);
    if (pad.stick_y > 178) keys |= kKeyUp;
    if (pad.stick_y < 78) keys |= kKeyDown;
    if (pad.stick_x < 78) keys |= kKeyLeft;
    if (pad.stick_x > 178) keys |= kKeyRight;
    return keys;
}

static void remap(gcrt::PadState& pad, const unsigned held) {
    unsigned keys = held;
    if (swap_stick) {
        keys = swapped_keys(held, pad);
        const int x = bool(held & kKeyRight) - bool(held & kKeyLeft), y = bool(held & kKeyUp) - bool(held & kKeyDown);
        const int push = x && y ? 72 : 100; // the console's stick has an eight-sided rim
        pad.stick_x = static_cast<std::uint8_t>(128 + x * push);
        pad.stick_y = static_cast<std::uint8_t>(128 + y * push);
    }
    std::uint16_t buttons = pad.buttons;
    for (const Control& c : controls)
        if (held & c.engine) buttons &= static_cast<std::uint16_t>(~c.button);
    for (int n = 0; n < kControls; ++n)
        if (keys & keys_of[n]) buttons |= controls[n].button;
    pad.buttons = buttons;
    pad.trigger_l = buttons & gcrt::PAD_L ? 255 : keys & keys_of[kHalfL] ? 140 : 0;
    pad.trigger_r = buttons & gcrt::PAD_R ? 255 : keys & keys_of[kHalfR] ? 140 : 0;
}

void pad(gcrt::PadState& pad) {
    using namespace gcrt;
    if (!live) return;
    static bool draining = false; // the press that closed the menu is not the game's
    static unsigned held = 0, held_before = 0;
    unsigned buttons = 0;
    const unsigned keys = held_keys();
    const unsigned pressable = swap_stick ? swapped_keys(keys, pad) : keys;
    const auto map = [&](bool on, unsigned bit) { buttons |= on ? bit : 0; };
    map(pad.buttons & PAD_UP || pad.stick_y > 188, kUp);
    map(pad.buttons & PAD_DOWN || pad.stick_y < 68, kDown);
    map(pad.buttons & PAD_LEFT || pad.stick_x < 68, kLeft);
    map(pad.buttons & PAD_RIGHT || pad.stick_x > 188, kRight);
    map(pad.buttons & PAD_A, kOk);
    map(pad.buttons & PAD_B, kCancel);
    if (menu_open) {
        const unsigned key = pressable & ~held_before;
        if (capturing) {
            if (key && draining && capturing.exchange(false)) {
                captured = key & -key;
                wake_up();
            }
        } else if (const unsigned fresh = draining ? buttons & ~held : 0) {
            presses |= fresh;
            wake_up();
        }
        draining = true;
    } else if (draining && !buttons && !pad.buttons && !keys) {
        draining = false;
    }
    held = buttons;
    held_before = pressable;
    if (draining) {
        const bool connected = pad.connected;
        pad = {};
        pad.connected = connected;
        return;
    }
    if (SDL_NumJoysticks()) remap(pad, keys);
    if (touch_z && (z_tapped.exchange(false) || z_down)) pad.buttons |= PAD_Z;
    const std::uint16_t c = cstick;
    pad.cstick_x = static_cast<std::uint8_t>(c >> 8);
    pad.cstick_y = static_cast<std::uint8_t>(c);
}

}
