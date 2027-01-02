// ReCube: the home screen, and the player for one recomp. Games run through gekko-recomp.
#include "canvas.hpp"
#include "cores.hpp"
#include "driver.hpp"
#include "driver_memory.hpp"
#include "gcrt/frontend.hpp"
#include "gcrt/gcrt.hpp"
#include "gcrt/gx_starlet.hpp"
#include "cartridge.hpp"
#include "gba_port.hpp"
#include "gl_canvas.hpp"
#include "home.hpp"
#include "library.hpp"
#include "lower_screen.hpp"
#include "report.hpp"
#include "translate.hpp"

#include <SDL.h>

#include <cctype>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace {

// The engine takes A, B, X and Y from SDL's south, west, east and north buttons (a, x, b and y in a mapping). On the
// RG DS and the RG DS Plus the button marked A is b1, B b0, X b2 and Y b3. The axes a2 and a3 are the RG DS's right stick,
// which is the C-stick. The Plus has nothing behind them, and they swing with its one stick, so they stay out there. The two
// have the same pad for Linux; only the handheld's name tells them apart, as in BananaOS's own libexec/banana/board.
bool one_stick() {
    std::string name;
    if (const char* board = std::getenv("BANANA_BOARD")) {
        name = board;
    } else if (FILE* f = std::fopen("/proc/device-tree/model", "r")) {
        char text[128];
        name.assign(text, std::fread(text, 1, sizeof text, f));
        std::fclose(f);
    }
    name = name.substr(0, name.find('\0'));
    for (char& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
    const bool one = name.find("plus") != std::string::npos;
    std::printf("Handheld: %s, %s\n", name.empty() ? "unknown" : name.c_str(), one ? "one stick" : "two sticks");
    return one;
}
void set_up_controller() {
    const std::string sticks = one_stick() ? "" : "rightx:a2,righty:a3,";
    setenv("SDL_GAMECONTROLLERCONFIG",
           ("190000004b4800000111000000010000,RG DS,a:b1,x:b0,b:b2,y:b3,back:b8,start:b9,guide:b10,"
           "leftshoulder:b4,rightshoulder:b5,lefttrigger:b6,righttrigger:b7,leftstick:b11,rightstick:b12,"
           "dpup:b13,dpdown:b14,dpleft:b15,dpright:b16,leftx:a0,lefty:a1," + sticks + "platform:Linux,").c_str(),
           1);
    unsetenv("SDL_GAMECONTROLLERCONFIG_FILE");
    setenv("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1", 1); // SDL drops presses when it believes that its window lost the keys
}

// BananaOS keeps the time zone in its settings; its menu hands it on, but a start from elsewhere has none.
void set_up_time_zone() {
    if (std::getenv("TZ")) return;
    FILE* f = std::fopen("/data/banana/settings.conf", "r");
    if (!f) return;
    char line[256], zone[200];
    while (std::fgets(line, sizeof line, f))
        if (std::sscanf(line, " timezone = %199s", zone) == 1) setenv("TZ", zone, 1);
    std::fclose(f);
}

void show_credits() {
    SDL_Window* window = SDL_GL_GetCurrentWindow();
    int w = 0, h = 0;
    SDL_GL_GetDrawableSize(window, &w, &h);
    if (w <= 0 || h <= 0) return;
    // As tall as on the RG DS Plus, and shrunk to the screen: the words don't fit an RG DS's 640 pixels.
    w = 768 * w / h;
    h = 768;
    Canvas c(w, h);
    c.rect(0, 0, w, h, 0x0c0d12);
    c.text(w / 2, h / 2 - 60, "Engine by HammyGameDev", Canvas::Font::large, 0xf2f2f5, Canvas::Align::centre);
    c.text(w / 2, h / 2 + 20, "Recomp by Producdevity", Canvas::Font::large, 0xf2f2f5, Canvas::Align::centre);
    c.text(w / 2, h / 2 + 80, "gekko-recomp, Starlet", Canvas::Font::small, 0x9a9ca8, Canvas::Align::centre);
    GlCanvas screen(window);
    Uint32 start = 0; // counted from the first picture
    do {
        screen.show(c);
        if (!start) start = SDL_GetTicks();
        SDL_PumpEvents();
        SDL_Delay(30);
    } while (SDL_GetTicks() - start < 3000);
}

// Select+Start, held for half a second, quits as the menu does.
void quit_buttons() {
    static int held = 0;
    bool both = false;
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_GameController* c = SDL_GameControllerFromInstanceID(SDL_JoystickGetDeviceInstanceID(i)))
            both |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_BACK) &&
                    SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_START);
    held = both ? held + 1 : 0;
    if (held == 30) raise(SIGTERM);
}

// gcbuilder/games/ID.layout places the game's busiest code together, ID.programs lists its shaders. Both come from
// gekko-recomp's tools, hold no part of the game, and are missing for most games. Without a layout the game's own play
// teaches one, kept in the recomp's folder.
std::string tuning(const std::string& id, const char* kind) {
    std::error_code ec;
    const auto file = std::filesystem::read_symlink("/proc/self/exe", ec).parent_path() / "games" / (id + kind);
    return std::filesystem::exists(file, ec) ? file.string() : std::string();
}

gcrt::GameInfo game_info(const std::string& id, lower_screen::Video video = {}) {
    gcrt::GameInfo game{};
    game.title = "ReCube";
    // European games draw 528 rows.
    game.efb_height = id.size() > 3 && gcrt::pal_disc(id[3]) ? 528 : 480;
    game.render_divisor = video.half_size ? 2 : 1;
    game.draw_skip = video.skip_one_in;
    game.present_thread = game.late_reads = game.far_ahead = video.present_thread;
    game.plain_draws = video.safe_drawing;
    game.layout = tuning(id, ".layout");
    game.program_list = tuning(id, ".programs");
    game.learn_layout = true;
    game.memory_tight = driver_memory::relief;
    static std::string playing;
    playing = id;
    game.stuck = [](const std::string& state, bool crashed) {
        if (crashed) driver::trouble();
        report::save_stuck(".", playing, state, crashed);
    };
    game.display_ready = [] {
        show_credits();
        driver::works();
        lower_screen::open(SDL_GL_GetCurrentWindow());
    };
    game.pad = lower_screen::pad;
    game.rumble = lower_screen::rumble;
    game.woken = lower_screen::woken;
    game.follow_clock = id.starts_with("GAF") || id.starts_with("GAE"); // Animal Crossing
    game.second_socket = gba_port::socket(lower_screen::wake_up);
    game.sound = gba_port::mix;
    game.ending = gba_port::finish;
    gba_port::plug_in(video.link_cable);
    game.retrace = [](std::uint64_t field) {
        quit_buttons();
        lower_screen::field(field);
        if (field == 1800) driver::proven(); // half a minute
        if (field % 1200 == 600) {
            driver_memory::log(gcrt::gx_stats().display_copies);
            cores::log();
        }
    };
    return game;
}

// The launcher starts these by turns, each in a process of its own, so that a game leaves nothing behind.
constexpr int kPlay = 10;

std::string read_choice(const char* path) {
    char folder[4096] = "";
    if (FILE* f = std::fopen(path, "r")) {
        folder[std::fread(folder, 1, sizeof folder - 1, f)] = 0;
        std::fclose(f);
    }
    return folder;
}

// What the crash that just ended the game left beside the log.
std::string crash_report() {
    std::error_code ec;
    const auto now = std::filesystem::file_time_type::clock::now();
    for (const auto& f : std::filesystem::directory_iterator(".", ec)) {
        const std::string name = f.path().filename();
        if (name.starts_with("stuck-") && name.ends_with(".zip") && now - f.last_write_time(ec) < std::chrono::minutes(2))
            return name;
    }
    return {};
}

// home LAST-EXIT-CODE CHOICE-FILE ROMS-GC...
int run_home(int argc, char** argv) {
    std::string message;
    if (argv[2] != std::string("0")) {
        const std::string report = crash_report();
        message = "The game stopped because of an error. The details are in gcbuilder/log.txt" +
                  (report.empty() ? "." : " and gcbuilder/" + report + ".");
    }
    std::string folder = read_choice(argv[3]);
    if (home::run({argv + 4, argv + argc}, message, folder) != home::Result::play) return 0;
    FILE* f = std::fopen(argv[3], "w");
    if (!f) return 1;
    std::fputs(folder.c_str(), f);
    return std::fclose(f) ? 1 : kPlay;
}

// roms/gba on both cards, and BananaOS's saves/gba beside our saves/gc.
void game_boy_folders(const std::string& saves) {
    std::error_code ec;
    const auto app = std::filesystem::read_symlink("/proc/self/exe", ec).parent_path();
    const auto card = app.parent_path().parent_path().parent_path();
    std::vector<std::string> roms{(card / "roms/gba").string()};
    if (std::string second = read_choice("/run/banana/sd2/roms"); !second.empty()) {
        second.erase(std::min(second.find('\n'), second.size()));
        roms.push_back(second + "/gba");
    }
    const std::filesystem::path beside(saves);
    cartridge::set_folders(roms, (beside.filename() == "gc" ? beside.parent_path() / "gba" : card / "saves/gba").string(),
                           (app / "gba-backups").string());
}

// play CHOICE-FILE SAVES [the frontend's options]
int run_play(int argc, char** argv) {
    const std::string path = read_choice(argv[2]);
    const std::size_t slash = path.rfind("/recomps/");
    if (slash != std::string::npos)
        for (const library::Recomp& r : library::find_recomps({path.substr(0, slash)}))
            if (r.folder == path) {
                std::printf("Playing: %s (%s)\n", r.name.c_str(), r.id.c_str());
                std::string disc = r.disc, cache = r.folder;
                std::vector<char*> args{argv[0], disc.data(), argv[3], cache.data()};
                args.insert(args.end(), argv + 4, argv + argc);
                game_boy_folders(argv[3]);
                const lower_screen::Video video = lower_screen::load(r.id);
                driver::use(video.own_driver, argv);
                driver_memory::keep(video.present_thread);
                cores::keep_awake(video.present_thread);
                return gcrt::run_frontend(game_info(r.id, video), int(args.size()), args.data());
            }
    std::printf("No recomp at %s\n", path.c_str());
    return 1;
}

}

bool translate(const std::string& id, const std::string& disc, const std::string& folder,
               const std::function<void(double)>& progress, std::string& error) {
    return gcrt::translate_disc(game_info(id), disc, folder, progress, error);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    set_up_controller();
    set_up_time_zone();
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "home" && argc >= 5) return run_home(argc, argv);
    if (mode == "play" && argc >= 4) return run_play(argc, argv);
    std::printf("Start ReCube.sh instead.\n");
    return 2;
}
