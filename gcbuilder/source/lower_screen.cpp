#include "lower_screen.hpp"

#include "cartridge.hpp"
#include "driver.hpp"
#include "gba.hpp"
#include "gba_port.hpp"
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
#include <array>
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
    const char* help;
    bool per_game = false;
};
constexpr int kNoStick = 3; // of kSide
enum { kPicture, kBoost, kSkip, kFps, kTemp, kSide, kSize, kSpeed, kSafe, kDriver, kRumble, kCable, kSettings };
bool at_next_start(int n) { return n == kPicture || n == kBoost || n == kSafe || n == kDriver; }
Setting settings[kSettings] = {
    {"picture", "Picture", {"Sharp", "Faster"}, 0, "Faster draws at half the size: blurrier, less work for the graphics chip.", true},
    {"speed_boost", "Speed boost", {"Off", "On"}, 1, "The game waits less for the graphics chip. Turn it off if the picture misbehaves.", true},
    {"skip", "Frame skip", {"Auto", "Off", "1 in 2", "1 in 3", "1 in 4", "1 in 5", "1 in 6"}, 0, nullptr, true}, // skip_help()
    {"show_fps", "Show FPS", {"Off", "On"}, 0, "The speed, at the top of this screen."},
    {"show_temp", "Show temp", {"Off", "On"}, 0, "The processor's temperature, beside the FPS."},
    {"cstick_position", "Touch C-stick", {"Left", "Middle", "Right", "Off"}, 2, "Where the C-stick is on this screen, or Off for none."},
    {"cstick_size", "C-stick size", {"Small", "Medium", "Large"}, 1, "How large the touch C-stick is."},
    {"cstick_sensitivity", "C-stick sensitivity", {"Low", "Normal", "High"}, 1, "High needs a shorter push of the finger."},
    {"safe_drawing", "Safe drawing", {"Off", "On"}, 0, "The slow, plain way to draw.", true},
    {"graphics_driver", "Graphics driver", {"BananaOS's", "ReCube's"}, 1, "ReCube's is made for these games. Try the other one if the picture misbehaves.", true},
    {"rumble", "Rumble", {"Off", "Low", "Normal"}, 0, "How hard the handheld shakes when the game wants it to."},
    {"link_cable", "Link cable", {"Automatic", "Unplugged", "Plugged in"}, 0, "Automatic: plugged in once you tap the icon.", true},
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
    {"map_r", "R", gcrt::PAD_R, kKeyR2, kKeyR2},
    {"map_r_half", "R halfway", 0, 0, 0},
    {"map_z", "Z", gcrt::PAD_Z, kKeyR1, kKeyR1},
    {"map_up", "D-pad up", gcrt::PAD_UP, kKeyUp, kKeyUp},
    {"map_down", "D-pad down", gcrt::PAD_DOWN, kKeyDown, kKeyDown},
    {"map_left", "D-pad left", gcrt::PAD_LEFT, kKeyLeft, kKeyLeft},
    {"map_right", "D-pad right", gcrt::PAD_RIGHT, kKeyRight, kKeyRight},
};
constexpr int kControls = int(std::size(controls)), kHalfL = 6, kHalfR = 8, kZControl = 9;
std::atomic<unsigned> keys_of[kControls]; // the lower screen's thread changes them, the game's reads them
std::atomic<bool> swap_stick{false};      // the D-pad is the stick, and the stick the D-pad
enum { kZOff, kZRight, kZLeft };
std::atomic<int> touch_z{kZOff};           // a button in a top corner of the touch screen, for those who want one
std::atomic<int> touch_does{kZControl};    // and the control it presses
bool controls_changed() {
    bool differs = swap_stick || touch_z != kZOff || touch_does != kZControl;
    for (int n = 0; n < kControls; ++n) differs |= keys_of[n] != controls[n].normal;
    return differs;
}
void reset_controls() {
    for (int n = 0; n < kControls; ++n) keys_of[n] = controls[n].normal;
    swap_stick = false;
    touch_z = kZOff;
    touch_does = kZControl;
}
// The control gets this key alone. What had the key before gets the control's old keys, so that none is lost.
void assign(int control, unsigned key) {
    const unsigned old = keys_of[control];
    if (old == key) return;
    for (int n = 0; n < kControls; ++n)
        if (n != control && keys_of[n] & key) keys_of[n] = (keys_of[n] & ~key) | old;
    keys_of[control] = key;
}
// Up to test 60 R1 was R, R2 was R halfway and Z had no key. Only what differs from normal is written down, so a game whose keys
// were changed around those gets the rest of its old layout written out. The others take the new one.
// Up to test 61 the touch button was there unless it was turned off. It stays where the player chose what it does, and where
// no key is Z.
void keep_old_layouts(std::map<std::string, int>& all) {
    constexpr const char* kMark = "controls_layout";
    const int version = all.contains(kMark) ? all[kMark] : 1;
    if (version >= 3) return;
    const std::pair<const char*, int> old[] = {{"map_r", kKeyR1}, {"map_r_half", kKeyR2}, {"map_z", 0}};
    std::map<std::string, int> kept;
    for (const auto& [key, value] : all) {
        const std::size_t dot = key.rfind(".map_");
        if (dot == std::string::npos || version >= 2) continue;
        bool around = value & (kKeyR1 | kKeyR2);
        for (const auto& [name, keys] : old) around |= key.substr(dot + 1) == name;
        if (around)
            for (const auto& [name, keys] : old) kept.emplace(key.substr(0, dot + 1) + name, keys);
    }
    all.insert(kept.begin(), kept.end()); // what is there already stays
    std::map<std::string, int> shown;
    for (const auto& [key, value] : all)
        if (key.ends_with(".touch_does") || (key.ends_with(".map_z") && !value)) shown.emplace(key.substr(0, key.rfind('.')) + ".touch_z", kZRight);
    all.insert(shown.begin(), shown.end());
    all[kMark] = 3;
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
// A game can see what is in its second controller socket, and some show something else then (Double Dash's first screens do). So
// the Game Boy Advance is there from the start only for Animal Crossing, which sends it the island, else once it is used.
bool game_boy_used = false;
bool cable_in() {
    const int n = settings[kCable].value;
    return n == 2 || (n == 0 && (game_boy_used || game_id.starts_with("GAF")));
}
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
    static const std::vector<int> normal = [] {
        std::vector<int> values;
        for (const Setting& s : settings) values.push_back(s.value);
        return values;
    }();
    for (int n = 0; n < kSettings; ++n) settings[n].value = normal[std::size_t(n)];
    FILE* f = std::fopen((conf_dir() + "/settings.ini").c_str(), "r");
    if (!f) return;
    saved.clear();
    char key[64];
    int value;
    while (std::fscanf(f, " %63[^=]=%d", key, &value) == 2) saved[key] = value;
    std::fclose(f);
    // Up to test 18 there was only a choice for L2 (up to 16, for L1).
    std::erase_if(saved, [](const auto& s) { return s.first.ends_with(".l1_button") || s.first.ends_with(".l2_button"); });
    // Up to test 59 the whole Game Boy Advance was on or off, and off was written down for nearly every game.
    std::erase_if(saved, [](const auto& s) { return s.first.ends_with(".game_boy"); });
    // Up to test 30: Off, which was the normal choice, or 1 in 2 and so on. Off makes way for Auto.
    for (auto at = saved.begin(); at != saved.end();) {
        const std::size_t dot = at->first.rfind(".frame_skip");
        if (dot == std::string::npos) { ++at; continue; }
        if (at->second > 0) saved.emplace(at->first.substr(0, dot) + ".skip", at->second + 1);
        at = saved.erase(at);
    }
    keep_old_layouts(saved);
    for (int n = 0; n < kControls; ++n)
        if (const auto at = saved.find(game_id + "." + controls[n].key); at != saved.end())
            keys_of[n] = unsigned(at->second) & 0xffff;
    if (const auto at = saved.find(game_id + ".swap_stick"); at != saved.end()) swap_stick = at->second != 0;
    if (const auto at = saved.find(game_id + ".touch_z"); at != saved.end()) touch_z = std::clamp(at->second, int(kZOff), int(kZLeft));
    if (const auto at = saved.find(game_id + ".touch_does"); at != saved.end()) touch_does = std::clamp(at->second, 0, kControls - 1);
    for (Setting& s : settings)
        if (const auto at = saved.find(key_of(s)); at != saved.end())
            s.value = std::clamp(at->second, 0, int(s.choices.size()) - 1);
}
// The GBA game that was picked last, per GameCube game, where the list begins: a file's name does not fit in settings.ini.
std::string cartridge_path;
std::string cartridge_file() { return conf_dir() + "/" + game_id + ".cartridge"; }
void load_cartridge() {
    char path[4096] = "";
    if (FILE* f = std::fopen(cartridge_file().c_str(), "r")) {
        path[std::fread(path, 1, sizeof path - 1, f)] = 0;
        std::fclose(f);
    }
    cartridge_path = path;
}
void save_cartridge() {
    const std::string file = cartridge_file(), temp = file + ".tmp";
    if (cartridge_path.empty()) {
        unlink(file.c_str());
        return;
    }
    mkdir(conf_dir().c_str(), 0755);
    FILE* f = std::fopen(temp.c_str(), "w");
    if (!f) return;
    std::fputs(cartridge_path.c_str(), f);
    if (std::fclose(f) == 0) std::rename(temp.c_str(), file.c_str());
}
void save_settings() {
    for (int n = 0; n < kControls; ++n) {
        const std::string key = game_id + "." + controls[n].key;
        if (keys_of[n] == controls[n].normal) saved.erase(key);
        else saved[key] = int(keys_of[n]);
    }
    if (swap_stick) saved[game_id + ".swap_stick"] = 1;
    else saved.erase(game_id + ".swap_stick");
    if (touch_z != kZOff) saved[game_id + ".touch_z"] = touch_z;
    else saved.erase(game_id + ".touch_z");
    if (touch_does != kZControl) saved[game_id + ".touch_does"] = touch_does;
    else saved.erase(game_id + ".touch_does");
    keep_old_layouts(saved); // marks a new file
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
std::atomic<bool> woke{false}; // the inputs are to be opened again
std::atomic<bool> z_down{false}, z_tapped{false}; // tapped: since the game last read the pad
std::atomic<bool> capturing{false};  // the next key pressed goes to captured, not to the menu
std::atomic<unsigned> captured{0};
std::atomic<unsigned> presses{0}, fps{0}, drawn{0};
std::atomic<std::uint16_t> cstick{0x8080};
std::atomic<bool> to_game_boy{false}; // the keys go to the Game Boy Advance, not to the game
int wake = -1;

// One picture in this many is not drawn; 0 draws them all. The game keeps its speed when drawing is what takes too long.
// The engine itself decides with Auto.
unsigned skip_one_in() {
    const int n = settings[kSkip].value;
    return n == 0 ? gcrt::kAutoSkip : n == 1 ? 0 : unsigned(n);
}
void set_skip() {
    std::printf("Settings: frame skip %s\n", settings[kSkip].choices[std::size_t(settings[kSkip].value)]);
    gcrt::set_draw_skip(skip_one_in());
}
std::string skip_help() {
    const unsigned n = skip_one_in();
    if (n == gcrt::kAutoSkip) return "Leaves out pictures only where the game itself would run in slow motion.";
    if (!n) return "Draws every picture, also where that slows the game down.";
    return "Draws " + std::to_string(60 - 60 / n) + " of 60 pictures. 1 in 6 looks smoothest, 1 in 2 helps most.";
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

}

void wake_up() {
    const std::uint64_t one = 1;
    (void)!write(wake, &one, sizeof one);
}
std::uint16_t rumble() {
    static constexpr std::uint16_t strengths[] = {0, 0x5000, 0xFFFF};
    return strengths[settings[kRumble].value];
}

namespace {

// ---- the lower screen's own thread
struct Box {
    int x, y, w, h;
    bool holds(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

class Screen {
public:
    explicit Screen(Panel& panel) : panel_(panel), game_(panel.width(), panel.height()) {}

    [[noreturn]] void run() {
        setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 5); // the game comes first
        inputs_.open();
        draw_all();
        for (;;) {
            if (quick_ && gba_port::playing()) { // the game has sent something while the list was open
                set_menu(false);
                set_view(true);
            }
            if (!menu_open) game_boy_came_or_went();
            panel_.present(game_boy_view_ && !menu_open ? game_ : canvas_); // all that this round changed
            const bool ticking = menu_open || settings[kFps].value || settings[kTemp].value;
            const bool touched = inputs_.wait(wake, ticking ? 1000 : -1);
            if (woke.exchange(false)) {
                inputs_.reopen();
                z_down = z_tapped = false;
                stick_touch();
            }
            if (std::exchange(inputs_.menu_pressed, false)) set_menu(!menu_open);
            const unsigned pressed = presses.exchange(0), key = captured.exchange(0);
            if (menu_open) {
                if (waiting_ >= 0) wait_for_key(key);
                menu_buttons(pressed);
                const bool tapped = touched && menu_touch();
                if (waiting_ >= 0 || key || page_ == kWrong) drawn_minute_ = 0; // counts down, or a report goes on
                const std::time_t minute = std::time(nullptr) / 60;
                if (menu_open && (pressed || tapped || std::exchange(drawn_minute_, minute) != minute)) draw_menu();
            } else {
                const bool switched = touched && game_boy_touch();
                if (menu_open) continue;
                if (touched && !switched && !game_boy_view_) {
                    stick_touch();
                    z_touch();
                }
                if (game_boy_view_) draw_game_boy();
                draw_status();
            }
        }
    }

private:
    Panel& panel_;
    // Everything is laid out for the RG DS Plus's screen, and the panel shrinks it where it is smaller. Only the Game Boy Advance's
    // view has the panel's own pixels, so that its picture stays sharp.
    Canvas canvas_{1024, 768}, base_{1024, 768}, game_;
    Inputs inputs_;

    // The C-stick
    static bool has_stick() { return settings[kSide].value != kNoStick; }
    int radius() const { return 140 + 40 * settings[kSize].value; }
    int centre_x() const { return (canvas_.w * (1 + 2 * settings[kSide].value)) / 6 + (1 - settings[kSide].value) * 60; }
    int centre_y() const { return canvas_.h / 2; }
    int finger_ = -1;
    Box drawn_{};
    float knob_x_ = 0, knob_y_ = 0;
    std::string shown_status_;

    void draw_all() {
        if (game_boy_view_) {
            draw_game_boy_view();
            return;
        }
        base_.rect(0, 0, base_.w, base_.h, kBack);
        if (has_stick()) {
            base_.disc(centre_x(), centre_y(), radius() + 6, kEdge);
            base_.disc(centre_x(), centre_y(), radius(), kRing);
        }
        if (touch_z) draw_z(false);
        draw_icon(base_, false);
        base_.text(icon_box().x + icon_box().w + 20, base_.h - 32, "Anbernic button: settings", Canvas::Font::small, kDim);
        canvas_ = base_;
        shown_status_.clear();
        const int knob = radius() * 45 / 100;
        drawn_ = {centre_x() - knob, centre_y() - knob, 2 * knob, 2 * knob};
        draw_stick();
        panel_.show(canvas_, 0, 0, canvas_.w, canvas_.h);
        draw_status();
    }
    // The Game Boy Advance's view: its picture on the whole screen. A small icon in the bottom left corner, see-through over the
    // picture, switches between it and the C-stick with its Z button, and the keys go with it: to the GBA while it shows and runs.
    // The icon is there in every game. While nothing runs on the GBA it opens the list of cartridges (all of this the owner's wishes).
    bool game_boy_view_ = false, had_game_boy_ = false;
    std::string shown_trouble_;
    std::vector<std::uint32_t> pixels_ = std::vector<std::uint32_t>(240 * 160), on_panel_ = pixels_;
    std::uint64_t picture_ = 0;
    // What lies over the picture, from the icon's top down: how much of the picture shows through, of 256, and what is added.
    struct Over {
        int top = 0, w = 0, h = 0; // of game_
        std::vector<std::uint32_t> through, add;
    } over_;
    Box icon_box() const { return {20, canvas_.h - 104, 124, 84}; }
    void give_keys() {
        const bool to_it = game_boy_view_ && had_game_boy_;
        if (to_game_boy.exchange(to_it) != to_it) gba_port::set_audible(to_it);
    }
    void game_boy_came_or_went() {
        const std::string trouble = gba_port::trouble();
        if (gba_port::playing() == had_game_boy_ && trouble == shown_trouble_) return;
        had_game_boy_ = gba_port::playing();
        shown_trouble_ = trouble;
        if (!had_game_boy_ && !trouble.empty()) { // the cartridge doesn't start: another one, then
            const std::string why = cartridge::name_of(inserted_) + ": " + trouble;
            eject();
            set_view(false);
            open_picker(why);
            return;
        }
        if (!had_game_boy_) game_boy_view_ = false; // it has ended
        give_keys();
        draw_all();
    }
    std::string inserted_; // the cartridge's file
    void eject() {
        gba_port::insert("");
        inserted_.clear();
        shown_trouble_.clear();
        cartridge_path.clear();
        save_cartridge();
    }
    bool quick_ = false; // the list of cartridges, opened with the icon and not from the menu
    std::string why_;    // the last one didn't start
    void open_picker(const std::string& why) {
        game_boy_used = true;
        gba_port::plug_in(cable_in());
        set_menu(true);
        quick_ = true;
        why_ = why;
        open_cartridges();
        draw_menu();
    }
    void set_view(bool game_boy) {
        game_boy_view_ = game_boy;
        if (game_boy) {
            game_boy_used = true;
            gba_port::plug_in(cable_in());
        }
        give_keys();
        cstick = 0x8080;
        z_down = z_tapped = false;
        finger_ = -1;
        knob_x_ = knob_y_ = 0;
        draw_all();
    }
    // Yellow while a program runs that is not on the screen.
    void draw_icon(Canvas& c, bool open) const {
        const Box b = icon_box();
        c.round_rect(b.x, b.y, b.w, b.h, 16, open ? kPicked : kCard);
        const std::uint32_t body = open ? kText : had_game_boy_ ? kStick : kDim;
        const std::uint32_t hole = open ? kPicked : kCard;
        const int x = b.x + b.w / 2, y = b.y + b.h / 2;
        c.round_rect(x - 48, y - 25, 96, 50, 20, body);
        c.round_rect(x - 24, y - 17, 48, 34, 4, hole);
        c.rect(x - 41, y - 3, 13, 5, hole); // the D-pad
        c.rect(x - 37, y - 7, 5, 13, hole);
        c.disc(x + 32, y + 4, 3, hole); // B and A
        c.disc(x + 40, y - 3, 3, hole);
    }
    void draw_game_boy_view() {
        using Font = Canvas::Font;
        using Align = Canvas::Align;
        canvas_.rect(0, 0, canvas_.w, canvas_.h, 0);
        if (!had_game_boy_) {
            const std::string what = "Starting " + cartridge::name_of(inserted_);
            canvas_.text(canvas_.w / 2, canvas_.h / 2 - 30, "Game Boy Advance", Font::large, kText, Align::centre);
            canvas_.text(canvas_.w / 2, canvas_.h / 2 + 30, shortened(what, canvas_.w - 80), Font::small, kDim, Align::centre);
        }
        game_ = canvas_.fitted(game_.w, game_.h);
        make_over({});
        blend_over(over_.top, over_.h);
        panel_.show(game_, 0, 0, game_.w, game_.h);
        std::fill(on_panel_.begin(), on_panel_.end(), ~0u); // no pixel is this
        picture_ = 0;
        draw_game_boy();
        shown_status_.clear();
        draw_status();
    }
    static std::uint32_t mix(std::uint32_t a, std::uint32_t b, std::uint32_t of_b) { // of 256
        const std::uint32_t rb = ((a & 0xff00ff) * (256 - of_b) + (b & 0xff00ff) * of_b) >> 8 & 0xff00ff;
        return rb | (((a & 0xff00) * (256 - of_b) + (b & 0xff00) * of_b) >> 8 & 0xff00);
    }
    // One row of the picture as wide as the screen. Every pixel keeps its sharp edges; a screen pixel that lies on such an edge gets
    // its share of both.
    void widen(const std::uint32_t* from, std::uint32_t* to) const {
        const int w = game_.w;
        for (int n = 0, x = 0; n < 240; ++n) {
            const int end = (n + 1) * w, whole = end / 240;
            std::fill(to + x, to + whole, from[n]);
            x = whole;
            if (const int part = end % 240) to[x++] = mix(from[n + 1], from[n], std::uint32_t(part * 256 / 240));
        }
    }
    bool draw_game_boy() {
        if (!had_game_boy_ || !gba_port::picture(pixels_, picture_)) return false;
        std::array<bool, 161> changed{};
        for (int row = 0; row < 160; ++row) {
            const auto from = pixels_.begin() + std::ptrdiff_t(row) * 240;
            const auto old = on_panel_.begin() + std::ptrdiff_t(row) * 240;
            changed[std::size_t(row)] = !std::equal(from, from + 240, old);
            if (changed[std::size_t(row)]) std::copy_n(from, 240, old);
        }
        std::vector<std::uint32_t> lines[2] = {std::vector<std::uint32_t>(std::size_t(game_.w)), std::vector<std::uint32_t>(std::size_t(game_.w))};
        int holds[2] = {-1, -1};
        const auto wide = [&](int row) {
            auto& line = lines[row & 1];
            if (std::exchange(holds[row & 1], row) != row) widen(&pixels_[std::size_t(row) * 240], line.data());
            return line.data();
        };
        int first = -1; // of the screen's rows that changed and are not on it yet
        const auto show = [&](int end) {
            if (first < 0) return;
            blend_over(first, end - first);
            panel_.show(game_, 0, first, game_.w, end - first);
            first = -1;
        };
        for (int row = 0, y = 0; row < 160; ++row) {
            const int end = (row + 1) * game_.h, whole = end / 160;
            const bool now = changed[std::size_t(row)];
            if (!now) show(y);
            for (; y < whole; ++y) {
                if (!now) continue;
                if (first < 0) first = y;
                std::copy_n(wide(row), game_.w, game_.px.begin() + std::ptrdiff_t(y) * game_.w);
            }
            const int part = end % 160;
            if (!part) continue;
            if (now || changed[std::size_t(row) + 1]) {
                if (first < 0) first = y;
                const std::uint32_t *a = wide(row + 1), *b = wide(row);
                const auto to = game_.px.begin() + std::ptrdiff_t(y) * game_.w;
                for (int x = 0; x < game_.w; ++x) to[x] = mix(a[x], b[x], std::uint32_t(part * 256 / 160));
            }
            ++y;
        }
        show(game_.h);
        return true;
    }
    // Draws the icon and `more` (which returns how far right it goes) for blend_over: on black and on white, which tells how
    // much of each point is covered.
    void make_over(const std::function<int(Canvas&)>& more) {
        constexpr int kShows = 45; // percent
        const Box b = icon_box();
        Canvas on[2] = {Canvas(canvas_.w, canvas_.h), Canvas(canvas_.w, canvas_.h)};
        on[1].rect(0, b.y, canvas_.w, b.h, 0xffffff);
        int right = b.x + b.w;
        for (Canvas& c : on) {
            draw_icon(c, true);
            if (more) right = std::min(std::max(right, more(c)), canvas_.w);
            c = c.fitted(game_.w, game_.h);
        }
        over_.top = (b.y * game_.h + canvas_.h - 1) / canvas_.h; // a row that is only partly white is left out
        over_.w = right = (right * game_.w + canvas_.w - 1) / canvas_.w;
        over_.h = (b.y + b.h) * game_.h / canvas_.h - over_.top;
        over_.through.resize(std::size_t(right) * std::size_t(over_.h));
        over_.add.resize(over_.through.size());
        for (int y = 0; y < over_.h; ++y)
            for (int x = 0; x < right; ++x) {
                const std::size_t from = std::size_t(y + over_.top) * std::size_t(game_.w) + std::size_t(x);
                const std::size_t to = std::size_t(y) * std::size_t(right) + std::size_t(x);
                const std::uint32_t dark = on[0].px[from], cover = 255 - ((on[1].px[from] >> 8 & 255) - (dark >> 8 & 255));
                over_.through[to] = 256 - (cover * 256 * kShows + 25499) / 25500;
                over_.add[to] = 0;
                for (int shift = 0; shift < 24; shift += 8) over_.add[to] |= (dark >> shift & 255) * kShows / 100 << shift;
            }
    }
    // Over the rows of game_ that have just been drawn anew.
    void blend_over(int top, int rows) {
        for (int y = std::max(top, over_.top); y < std::min(top + rows, over_.top + over_.h); ++y) {
            const std::size_t from = std::size_t(y - over_.top) * std::size_t(over_.w);
            const std::uint32_t *through = &over_.through[from], *add = &over_.add[from];
            std::uint32_t* to = &game_.px[std::size_t(y) * std::size_t(game_.w)];
            for (int x = 0; x < over_.w; ++x)
                to[x] = add[x] + (((to[x] & 0xff00ff) * through[x] >> 8 & 0xff00ff) | ((to[x] & 0xff00) * through[x] >> 8 & 0xff00));
        }
    }
    // Returns whether the icon was touched.
    bool game_boy_touch() {
        for (Finger& f : inputs_.fingers) {
            if (!f.pressed || !icon_box().holds(f.x * canvas_.w, f.y * canvas_.h)) continue;
            f.pressed = false;
            if (game_boy_view_ || gba_port::playing()) set_view(!game_boy_view_);
            else open_picker("");
            return true;
        }
        return false;
    }
    // The touch button, Z unless the player gives it something else, is an even arch in the top right or left corner. It does not move with the C-stick, but is in line with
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
        const char* name = controls[touch_does].title;
        base_.arch(z_x(), z_y(), r, (kZThick + 10) * k, kZHalf, kEdge);
        base_.arch(z_x(), z_y(), r, kZThick * k, kZHalf, down ? kZDown : kZ);
        base_.text(z_x(), z_y() - int(r), name, Canvas::text_width(name, Canvas::Font::large) > 170 ? Canvas::Font::small : Canvas::Font::large, kText, Canvas::Align::centre);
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
        if (!has_stick()) return;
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
            if (settings[kSkip].value > 1 || (!settings[kSkip].value && drawn + 1 < fps)) speed += ", " + std::to_string(drawn) + " drawn";
        }
        if (settings[kTemp].value) {
            const int now = temperature();
            heat = now ? std::to_string(now) : "--";
        }
        const std::string status = speed + '/' + heat;
        if ((speed.empty() && heat.empty()) || status == shown_status_) return;
        shown_status_ = status;
        const auto write = [&](Canvas& c, int x, int y, std::uint32_t colour, std::uint32_t behind, int gap) {
            const auto put = [&](const std::string& s) {
                c.text(x, y, s, Canvas::Font::small, colour);
                x += Canvas::text_width(s, Canvas::Font::small);
            };
            put(speed);
            if (!heat.empty()) {
                if (!speed.empty()) x += gap;
                put(heat);
                // The font has no degree sign.
                c.disc(x + 7, y - 8, 5, colour);
                c.disc(x + 7, y - 8, 2, behind);
                x += 15;
                put("C");
            }
            return x;
        };
        if (!game_boy_view_) {
            canvas_.rect(0, 0, canvas_.w, 50, kBack);
            write(canvas_, 24, 26, kDim, kBack, 40);
            panel_.show(canvas_, 0, 0, canvas_.w, 50);
            return;
        }
        // On a plate like the icon's, so that it can be read on any picture.
        Canvas measure(1, 1);
        const Box b = icon_box();
        const int x = b.x + b.w + 12, wide = write(measure, 0, 0, 0, 0, 16) + 32;
        make_over([&](Canvas& c) {
            c.round_rect(x, b.y + 20, wide, 44, 12, kPicked);
            write(c, x + 16, b.y + 42, kText, kPicked, 16);
            return x + wide;
        });
        std::fill(on_panel_.begin() + std::ptrdiff_t(over_.top * 160 / game_.h) * 240, on_panel_.end(), ~0u);
        picture_ = 0;
        if (draw_game_boy()) return;
        game_.rect(0, over_.top, game_.w, game_.h - over_.top, 0);
        blend_over(over_.top, over_.h);
        panel_.show(game_, 0, over_.top, game_.w, game_.h - over_.top);
    }
    void stick_touch() {
        if (!has_stick()) return;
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

    // The menu is a few pages of rows, and one with a cell for each button.
    enum Page { kMenu, kFast, kPad, kWrong, kAdvance, kButtons, kTouchButton, kCartridges, kPages };
    enum What { kSetting, kOpen, kSwap, kReport, kCartridge, kAdvanceAgain, kHome, kQuit, kClose, kBackToMenu };
    struct Item {
        What what;
        int n = 0; // the setting or the page
        const char *title = "", *help = "";
    };
    static const std::vector<Item>& items(int page) {
        static const std::vector<Item> all[] = {
            {{kOpen, kFast, "Speed and picture", "Frame skip, speed boost, sharpness, FPS and temperature."},
             {kOpen, kPad, "Controls", "Your keys, the touch C-stick and the touch button."},
             {kOpen, kAdvance, "Game Boy Advance", "For games that work together with one, on this screen."},
             {kOpen, kWrong, "Picture looks wrong?", "Save a report of it, or try safe drawing."},
             {kHome, 0, "Return to ReCube", "Ends the game and shows your recomps."},
             {kQuit, 0, "Quit to BananaOS", "Ends the game and ReCube."},
             {kClose, 0, "Close", "Back to the game. The Anbernic button does the same."}},
            {{kSetting, kSkip}, {kSetting, kBoost}, {kSetting, kDriver}, {kSetting, kPicture}, {kSetting, kFps}, {kSetting, kTemp}, {kBackToMenu, 0, "Back"}},
            {{kOpen, kButtons, "Buttons", "Which key is which button of the GameCube."},
             {kSwap, 0, "Stick and D-pad", "Swapped: the D-pad moves you, and the stick is the D-pad."},
             {kOpen, kTouchButton, "Touch button", "What the button on this screen does, and its corner."},
             {kSetting, kSide}, {kSetting, kSize}, {kSetting, kSpeed}, {kSetting, kRumble}, {kBackToMenu, 0, "Back"}},
            {{kSetting, kSafe}, {kReport, 0, "Save a report"}, {kBackToMenu, 0, "Back"}},
            {{kSetting, kCable},
             {kCartridge, 0, "Cartridge", "One of your own games from roms/gba, with the save you play it with in BananaOS."},
             {kAdvanceAgain, 0, "Turn it off and on", "If it hangs, or to start over. What it has not saved is lost."},
             {kBackToMenu, 0, "Back"}}};
        return all[page];
    }
    int page_ = kMenu, picked_[kPages]{};
    int confirm_ = 0;            // kHome or kQuit while its question shows
    bool confirm_yes_ = false;   // the button picked there
    // The page of buttons: one cell for each control, then these. waiting_ is the control that waits for its key.
    enum { kReset = kControls, kCellBack, kCells, kCellRows = kCells / 2 };
    static_assert(kCells % 2 == 0);
    int waiting_ = -1;
    std::time_t gives_up_ = 0;
    int tap_ = -1;               // the finger being watched
    float tap_x_ = 0, tap_y_ = 0;

    Box row(int n) const { return {canvas_.w / 2 - 440, 96 + n * 72, 880, 60}; }
    Box answer(bool yes) const { return {canvas_.w / 2 + (yes ? -330 : 30), canvas_.h / 2 + 40, 300, 96}; }

    Box cell(int n) const {
        return {canvas_.w / 2 + (n < kCellRows ? -484 : 8), 96 + n % kCellRows * 62, 476, 54};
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
    // The page of the touch button has the same cells: what it can be, then its place.
    bool on_cells() const { return page_ == kButtons || page_ == kTouchButton; }
    void choose_cell(int n) {
        picked_[page_] = n;
        if (page_ == kTouchButton) {
            if (n == kCellBack) {
                page_ = kPad;
            } else if (n == kReset) {
                touch_z = (touch_z + 1) % 3;
            } else {
                touch_does = n;
                if (!touch_z) touch_z = kZRight;
            }
            return;
        }
        if (n < kControls) {
            waiting_ = n;
            gives_up_ = seconds() + 10;
            captured = 0;
            capturing = true;
        } else if (n == kReset) {
            reset_controls();
        } else {
            page_ = kPad;
        }
    }
    void cell_buttons(unsigned pressed) {
        int& picked = picked_[page_];
        const int rows = kCellRows, row = picked % rows, column = picked - row;
        if (pressed & kUp) picked = column + (row + rows - 1) % rows;
        if (pressed & kDown) picked = column + (row + 1) % rows;
        if (pressed & (kLeft | kRight)) picked = (picked + rows) % kCells;
        if (pressed & kCancel) page_ = kPad;
        else if (pressed & kOk) choose_cell(picked);
    }

    void set_menu(bool open) {
        if (menu_open == open) return;
        stop_waiting();
        page_ = kMenu;
        quick_ = false;
        cstick = 0x8080;
        z_down = z_tapped = false;
        finger_ = tap_ = -1;
        knob_x_ = knob_y_ = 0;
        std::fill(std::begin(picked_), std::end(picked_), 0);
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
        if (n == kDriver) driver::forget();
        if (n == kCable) gba_port::plug_in(cable_in());
    }
    // Left and right change what has a value; A does that too, or what the row says.
    bool change(const Item& item, int by) {
        if (item.what == kSetting) step(item.n, by);
        else if (item.what == kSwap) swap_stick = !swap_stick;
        else return false;
        return true;
    }
    void choose(int n) {
        picked_[page_] = n;
        const Item& item = items(page_)[std::size_t(n)];
        if (change(item, 1)) return;
        switch (item.what) {
        case kOpen:
            page_ = item.n;
            picked_[page_] = page_ == kWrong ? 1 : page_ == kTouchButton ? int(touch_does) : 0; // 1: Save a report
            break;
        case kReport: report::start(conf_dir() + "/..", game_id); break;
        case kCartridge: open_cartridges(); break;
        case kAdvanceAgain: gba_port::restart(); break;
        case kBackToMenu: page_ = kMenu; break;
        case kClose: set_menu(false); break;
        default: confirm_ = item.what, confirm_yes_ = false;
        }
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
        if (on_cells()) {
            cell_buttons(pressed);
            return;
        }
        if (page_ == kCartridges) {
            cartridge_buttons(pressed);
            return;
        }
        if (confirm_) {
            if (pressed & (kLeft | kRight | kUp | kDown)) confirm_yes_ = !confirm_yes_;
            if (pressed & kCancel) finish_confirm(false);
            else if (pressed & kOk) finish_confirm(confirm_yes_);
            return;
        }
        const auto& rows = items(page_);
        const int count = int(rows.size());
        int& picked = picked_[page_];
        if (pressed & kUp) picked = (picked + count - 1) % count;
        if (pressed & kDown) picked = (picked + 1) % count;
        if (pressed & (kLeft | kRight)) change(rows[std::size_t(picked)], pressed & kLeft ? -1 : 1);
        if (pressed & kCancel) {
            if (page_ == kMenu) set_menu(false);
            else page_ = kMenu;
        } else if (pressed & kOk) {
            choose(picked);
        }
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
        if (on_cells()) {
            for (int n = 0; n < kCells; ++n)
                if (tapped(cell(n))) {
                    choose_cell(n);
                    break;
                }
            return true;
        }
        if (page_ == kCartridges) {
            for (int n = 0; n < kListRows; ++n)
                if (tapped(row(n)) && first_game_ + n < listed()) {
                    choose_cartridge(first_game_ + n);
                    return true;
                }
            for (int way : {-1, 1})
                if (tapped(turner(way))) turn_page(way);
            if (quick_ && (tapped(icon_box()) || tapped(turner(0)))) set_menu(false);
            else if (tapped(turner(0))) page_ = kAdvance;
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
        for (int n = 0; n < int(items(page_).size()); ++n)
            if (tapped(row(n))) {
                choose(n);
                break;
            }
        return true;
    }
    // The list of GBA games: none (only from the menu), then the files. The way back is a place below it, and B.
    static constexpr int kListRows = 7;
    std::vector<cartridge::Game> games_;
    int first_game_ = 0;
    int extra() const { return quick_ ? 0 : 1; }
    int listed() const { return int(games_.size()) + extra(); }
    Box turner(int way) const { return {canvas_.w / 2 - 440 + (way + 1) * 300, 96 + kListRows * 72 + 2, 280, 60}; }
    void open_cartridges() {
        games_ = cartridge::find();
        int& picked = picked_[kCartridges] = 0;
        for (int n = 0; n < int(games_.size()); ++n)
            if (games_[std::size_t(n)].path == cartridge_path) picked = n + extra();
        first_game_ = picked / kListRows * kListRows;
        page_ = kCartridges;
    }
    void turn_page(int way) {
        const int next = first_game_ + way * kListRows;
        if (next < 0 || next >= listed()) return;
        first_game_ = picked_[kCartridges] = next;
    }
    void choose_cartridge(int n) {
        if (n < extra()) {
            page_ = kAdvance;
            if (!inserted_.empty()) eject();
            return;
        }
        const std::string path = games_[std::size_t(n - extra())].path;
        if (path != inserted_ || !gba_port::playing()) {
            cartridge_path = inserted_ = path;
            save_cartridge();
            shown_trouble_.clear();
            gba_port::insert(path);
            gba_port::turn_on();
        }
        set_menu(false);
        set_view(true);
    }
    void cartridge_buttons(unsigned pressed) {
        int& picked = picked_[kCartridges];
        const int count = std::max(listed(), 1);
        if (pressed & kUp) picked = (picked + count - 1) % count;
        if (pressed & kDown) picked = (picked + 1) % count;
        if (pressed & (kUp | kDown)) first_game_ = picked / kListRows * kListRows;
        if (pressed & kLeft) turn_page(-1);
        if (pressed & kRight) turn_page(1);
        if (pressed & kCancel) {
            if (quick_) set_menu(false);
            else page_ = kAdvance;
        } else if (pressed & kOk && picked < listed()) {
            choose_cartridge(picked);
        }
    }
    static std::string shortened(std::string s, int width) {
        if (Canvas::text_width(s, Canvas::Font::small) <= width) return s;
        while (!s.empty() && Canvas::text_width(s + "...", Canvas::Font::small) > width) s.pop_back();
        return s + "...";
    }
    void draw_cartridges() {
        using Font = Canvas::Font;
        using Align = Canvas::Align;
        const Box top = row(0);
        canvas_.text(top.x + 8, 52, quick_ ? "Game Boy Advance" : "Cartridge", Font::large, kText);
        canvas_.text(top.x + top.w - 8, 52, std::to_string(games_.size()) + " in roms/gba", Font::small, kDim, Align::right);
        for (int n = first_game_; n < std::min(first_game_ + kListRows, listed()); ++n) {
            const Box b = row(n - first_game_);
            const auto* game = n < extra() ? nullptr : &games_[std::size_t(n - extra())];
            const bool in = game ? game->path == inserted_ : inserted_.empty();
            draw_row(b, n == picked_[kCartridges], false);
            canvas_.text(b.x + 32, b.y + b.h / 2, shortened(game ? game->name : "No cartridge: wait for the GameCube game", b.w - 180), Font::small, kText);
            if (in) canvas_.text(b.x + b.w - 32, b.y + b.h / 2, "In", Font::small, kStick, Align::right);
        }
        for (int way : {-1, 0, 1}) {
            const int next = first_game_ + way * kListRows;
            if (way && (next < 0 || next >= listed())) continue;
            const Box b = turner(way);
            canvas_.round_rect(b.x, b.y, b.w, b.h, 16, kCard);
            canvas_.text(b.x + b.w / 2, b.y + b.h / 2, way < 0 ? "< Page" : way ? "Page >" : "Back", Font::small, kText, Align::centre);
        }
        // Beside the icon, which is in its place here too.
        if (quick_) draw_icon(canvas_, true);
        if (quick_ && games_.empty()) canvas_.text(canvas_.w / 2, canvas_.h / 2 - 60, "No games there yet", Font::large, kText, Align::centre);
        const int middle = canvas_.w / 2, width = canvas_.w - 2 * (icon_box().x + icon_box().w + 16);
        canvas_.text(middle, canvas_.h - 70, shortened(!why_.empty() && quick_ ? why_ : "Put .gba or .zip files in roms/gba.", width), Font::small,
                     !why_.empty() && quick_ ? kStick : kDim, Align::centre);
        if (quick_ && gba_port::plugged_in())
            canvas_.text(middle, canvas_.h - 32, shortened("What the GameCube sends opens here.", width), Font::small, kDim, Align::centre);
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
    void draw_cells() {
        using Font = Canvas::Font;
        using Align = Canvas::Align;
        const bool touch = page_ == kTouchButton;
        canvas_.text(cell(0).x + 8, 52, touch ? "Touch button" : "Buttons", Font::large, kText);
        canvas_.text(cell(kCells - 1).x + cell(0).w - 8, 52, "for this game", Font::small, kDim, Align::right);
        for (int n = 0; n < kCells; ++n) {
            const Box b = cell(n);
            draw_row(b, n == picked_[page_], false);
            const int y = b.y + b.h / 2;
            canvas_.text(b.x + 28, y, n < kControls ? controls[n].title : n == kCellBack ? "Back" : touch ? "Place" : "Reset all controls", Font::small, kText);
            const std::string value = !touch ? (n < kControls ? names_of(keys_of[n]) : "") : n == kReset ? touch_place() : n == touch_does && touch_z ? "This one" : "";
            canvas_.text(b.x + b.w - 24, y, value, Font::small, kStick, Align::right);
        }
        if (touch) {
            canvas_.text(canvas_.w / 2, canvas_.h - 132, "Choose what the button on this screen does.", Font::small, kDim, Align::centre);
            canvas_.text(canvas_.w / 2, canvas_.h - 92, "Place is its corner: Right, Left, or Off for no button.", Font::small, kDim, Align::centre);
            return;
        }
        canvas_.text(canvas_.w / 2, canvas_.h - 132, "Left: the GameCube's button. Right: your key for it.", Font::small, kDim,
                     Align::centre);
        canvas_.text(canvas_.w / 2, canvas_.h - 92, "Choose one, then press the key you want.", Font::small, kDim, Align::centre);
        canvas_.text(canvas_.w / 2, canvas_.h - 36, "In these menus A always chooses and B goes back.", Font::small, kDim,
                     Align::centre);
    }
    void draw_row(const Box& b, bool picked, bool red) {
        canvas_.round_rect(b.x, b.y, b.w, b.h, 16, red ? kRed : picked ? kPicked : kCard);
        if (picked) canvas_.round_rect(b.x, b.y, 12, b.h, 6, kStick);
    }
    static std::string touch_place() { return touch_z == kZRight ? "Right" : touch_z == kZLeft ? "Left" : "Off"; }
    std::string value_of(const Item& item) const {
        switch (item.what) {
        case kSetting: return choice(item.n);
        case kOpen:
            if (item.n == kTouchButton) return (touch_z ? controls[touch_does].title + std::string(", ") : "") + touch_place() + "  >";
            return item.n == kButtons && controls_changed() ? "Changed  >" : ">";
        case kSwap: return swap_stick ? "Swapped" : "Normal";
        case kReport: return report_text();
        case kCartridge: return inserted_.empty() ? "None  >" : shortened(cartridge::name_of(inserted_), 560) + "  >";
        case kAdvanceAgain:
            return gba_port::playing() ? "Running" : gba_port::plugged_in() ? "Waiting for the game" : "Off";
        default: return "";
        }
    }
    void draw_wrapped(int x, int y, int width, const std::string& words) {
        std::string line;
        for (std::size_t at = 0; at < words.size();) {
            const std::size_t end = std::min(words.find(' ', at), words.size());
            const std::string longer = line.empty() ? words.substr(at, end - at) : line + ' ' + words.substr(at, end - at);
            if (!line.empty() && Canvas::text_width(longer, Canvas::Font::small) > width) {
                canvas_.text(x, y, line, Canvas::Font::small, kDim);
                y += 36;
                line.clear();
                continue;
            }
            line = longer;
            at = end + 1;
        }
        canvas_.text(x, y, line, Canvas::Font::small, kDim);
    }
    void draw_rows() {
        using Font = Canvas::Font;
        using Align = Canvas::Align;
        static constexpr const char* titles[] = {"Settings", "Speed and picture", "Controls", "Picture looks wrong?", "Game Boy Advance"};
        const auto& rows = items(page_);
        const Box top = row(0);
        const int left = top.x + 8;
        canvas_.text(left, 52, titles[page_], Font::large, kText);
        for (int n = 0; n < int(rows.size()); ++n) {
            const Item& item = rows[std::size_t(n)];
            const Box b = row(n);
            draw_row(b, n == picked_[page_], item.what == kQuit);
            const int y = b.y + b.h / 2;
            canvas_.text(b.x + 32, y, item.what == kSetting ? settings[item.n].title : item.title, Font::small, kText);
            canvas_.text(b.x + b.w - 32, y, value_of(item), Font::small, kStick, Align::right);
        }
        int y = row(int(rows.size())).y + 24;
        if (page_ == kWrong) {
            static constexpr const char* lines[] = {
                "To save a report:", "1. In the game, get the wrong thing on the screen.",
                "2. Open this page and choose Save a report.", "3. Wait for Saved. The file is in ports/gcbuilder.",
                "It holds parts of the game: don't post it in public.", "",
                "Safe drawing is the slow, plain way to draw. Does it", "make a wrong picture right? That is a useful clue."};
            for (const char* line : lines) {
                canvas_.text(left, y += 42, line, Font::small, line == lines[0] ? kText : kDim);
            }
            return;
        }
        // What the picked row does.
        const Item& item = rows[std::size_t(picked_[page_])];
        const bool setting = item.what == kSetting;
        std::string help = !setting ? item.help : item.n == kSkip ? skip_help() : settings[item.n].help;
        if (page_ != kMenu && item.what != kBackToMenu)
            help += setting && !settings[item.n].per_game ? " For all games." : " For this game.";
        draw_wrapped(left, y, top.w - 16, help);
        if (page_ == kAdvance) {
            static constexpr const char* lines[] = {
                "The small icon in the lower left corner shows what the", "GameCube game has sent, or else your own games.",
                "Tap it again for the GameCube and the C-stick."};
            y += 70;
            for (const char* line : lines) canvas_.text(left, y += 42, line, Font::small, kDim);
        }
        if (page_ != kMenu) return;
        char clock[64];
        const std::time_t now = std::time(nullptr);
        std::tm local{};
        localtime_r(&now, &local);
        std::strftime(clock, sizeof clock, "%a %d %b %Y, %H:%M", &local);
        canvas_.text(top.x + top.w - 8, 52, clock, Font::small, kDim, Align::right);
        canvas_.text(canvas_.w / 2, canvas_.h - 72, "Engine by HammyGameDev", Font::small, kDim, Align::centre);
        canvas_.text(canvas_.w / 2, canvas_.h - 36, "Recomp by Producdevity (gekko-recomp, Starlet)", Font::small, kDim,
                     Align::centre);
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
        if (n == kDriver && driver::gave_way()) return "BananaOS's (automatic)";
        const int now = n == kDriver ? driver::running() : running[n];
        return settings[n].choices[std::size_t(settings[n].value)] +
               std::string(at_next_start(n) && settings[n].value != now ? " (from the next start)" : "");
    }
    void draw_menu() {
        using Font = Canvas::Font;
        using Align = Canvas::Align;
        canvas_.rect(0, 0, canvas_.w, canvas_.h, kBack);
        if (waiting_ >= 0) {
            draw_waiting();
        } else if (on_cells()) {
            draw_cells();
        } else if (page_ == kCartridges) {
            draw_cartridges();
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
            draw_rows();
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
    game_boy_used = false;
    load_settings();
    load_cartridge();
    for (int n = 0; n < kSettings; ++n) running[n] = settings[n].value;
    std::printf("Settings: picture %s, speed boost %s, frame skip %s, safe drawing %s\n",
                settings[kPicture].choices[std::size_t(running[kPicture])], running[kBoost] ? "on" : "off",
                settings[kSkip].choices[std::size_t(running[kSkip])], running[kSafe] ? "on" : "off");
    return {running[kPicture] == 1, running[kBoost] == 1, skip_one_in(), running[kSafe] == 1, running[kDriver] == 1, cable_in()};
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

void woken() {
    if (!live) return;
    woke = true;
    wake_up();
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
    if (to_game_boy) {
        const unsigned way = pressable | swapped_keys(0, pad); // the D-pad and the stick alike
        unsigned gba = 0;
        const auto key = [&](bool on, unsigned bit) { gba |= on ? bit : 0; };
        key(pad.buttons & PAD_A, gba::kA);
        key(pad.buttons & PAD_B, gba::kB);
        key(pad.buttons & PAD_START, gba::kStart);
        key(keys & kKeySelect, gba::kSelect);
        key(pad.buttons & PAD_L || keys & kKeyL1, gba::kL);
        key(pad.buttons & PAD_R || keys & kKeyR1, gba::kR);
        key(pad.buttons & PAD_UP || way & kKeyUp, gba::kUp);
        key(pad.buttons & PAD_DOWN || way & kKeyDown, gba::kDown);
        key(pad.buttons & PAD_LEFT || way & kKeyLeft, gba::kLeft);
        key(pad.buttons & PAD_RIGHT || way & kKeyRight, gba::kRight);
        gba_port::set_keys(gba);
        const bool connected = pad.connected;
        pad = {};
        pad.connected = connected;
        return;
    }
    gba_port::set_keys(0);
    if (SDL_NumJoysticks()) remap(pad, keys);
    if (touch_z && (z_tapped.exchange(false) || z_down)) {
        const int n = touch_does;
        pad.buttons |= controls[n].button;
        const auto pull = [&](std::uint8_t& trigger, unsigned button, int half) {
            trigger = std::max(trigger, std::uint8_t(controls[n].button == button ? 255 : n == half ? 140 : 0));
        };
        pull(pad.trigger_l, PAD_L, kHalfL);
        pull(pad.trigger_r, PAD_R, kHalfR);
    }
    const std::uint16_t c = cstick;
    if (c == 0x8080) return; // no finger on it: the RG DS has a real one, which the engine has read
    pad.cstick_x = static_cast<std::uint8_t>(c >> 8);
    pad.cstick_y = static_cast<std::uint8_t>(c);
}

}
