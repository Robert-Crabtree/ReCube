#include "home.hpp"

#include "canvas.hpp"
#include "gl_canvas.hpp"
#include "library.hpp"
#include "lower_screen.hpp"
#include "panel.hpp"
#include "translate.hpp"

#include <SDL.h>
#include <starlet/host/wake.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <sys/stat.h>
#include <thread>

namespace home {
namespace {

using Font = Canvas::Font;
using Align = Canvas::Align;
constexpr std::uint32_t kBack = 0x14151c, kCard = 0x22242e, kPicked = 0x3a3d4d, kText = 0xf2f2f5, kDim = 0x9a9ca8,
                        kGold = 0xf5c518, kRed = 0xff8078, kGreen = 0x57c878, kLower = 0x4a4a4a;
constexpr int kW = 1024, kH = 768;

enum class Key { none, up, down, left, right, ok, back };

std::string size_text(std::uint64_t bytes) {
    char s[32];
    if (bytes >= 1000000000) std::snprintf(s, sizeof s, "%.1f GB", double(bytes) / 1e9);
    else std::snprintf(s, sizeof s, "%.0f MB", std::max(1.0, double(bytes) / 1e6));
    return s;
}

std::string fit(std::string s, int width, Font font) {
    if (Canvas::text_width(s, font) <= width) return s;
    while (!s.empty() && Canvas::text_width(s + "...", font) > width) s.pop_back();
    return s + "...";
}

std::vector<std::string> wrap(const std::string& text, int width) {
    std::vector<std::string> lines(1);
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t end = std::min(text.find(' ', at), text.size());
        const std::string word = text.substr(at, end - at), longer = lines.back().empty() ? word : lines.back() + " " + word;
        if (Canvas::text_width(longer, Font::small) > width && !lines.back().empty()) lines.push_back(word);
        else lines.back() = longer;
        at = end + 1;
    }
    for (std::string& line : lines) line = fit(line, width, Font::small);
    return lines;
}

void draw_banner(Canvas& c, const library::Banner& b, int x, int y, int scale) {
    if (b.pixels.empty()) return c.rect(x, y, 96 * scale, 32 * scale, kPicked);
    for (int j = 0; j < 32; ++j)
        for (int i = 0; i < 96; ++i) c.rect(x + i * scale, y + j * scale, scale, scale, b.pixels[std::size_t(j) * 96 + i]);
}

struct Row {
    std::string text, note;
    const library::Banner* banner = nullptr;
    std::uint32_t colour = kText;
};

class App {
public:
    App(const std::vector<std::string>& roots, const std::string& message) : roots_(roots), message_(message) {
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMECONTROLLER) != 0) return;
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
        const char* windowed = std::getenv("GCB_WINDOWED"); // for the tests; 640x480 gives a window like the RG DS's screen
        int w = kW, h = kH;
        if (windowed) std::sscanf(windowed, "%dx%d", &w, &h);
        window_ = SDL_CreateWindow("ReCube", 0, 0, windowed ? w : 0, windowed ? h : 0,
                                   SDL_WINDOW_OPENGL | (windowed ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP));
        if (window_) context_ = SDL_GL_CreateContext(window_);
        if (!context_) return;
        SDL_GL_SetSwapInterval(1);
        SDL_ShowCursor(SDL_DISABLE);
        top_ = std::make_unique<GlCanvas>(window_);
        top_->show(canvas_); // SDL switches its panel on here, before the lower one looks for a free controller
        std::string error;
        if (lower_screen::open_panel(panel_, window_, error)) {
            Canvas plain(panel_.width(), panel_.height());
            plain.rect(0, 0, plain.w, plain.h, kLower);
            panel_.show(plain, 0, 0, plain.w, plain.h);
            panel_.present(plain);
        } else {
            std::printf("Home: no lower screen, %s\n", error.c_str());
        }
    }
    ~App() {
        if (worker_.joinable()) {
            job_->cancel = true;
            worker_.join();
        }
        top_.reset();
        if (context_) SDL_GL_DeleteContext(context_);
        if (window_) SDL_DestroyWindow(window_);
        SDL_Quit();
    }

    Result run(std::string& folder) {
        if (!context_) {
            std::printf("Home: no display: %s\n", SDL_GetError());
            return Result::exit;
        }
        load_recomps(folder);
        for (;;) {
            draw();
            const Key key = next_key();
            if (quit_) return Result::exit;
            if (key == Key::none) continue;
            if (const auto result = press(key)) {
                folder = chosen_;
                return *result;
            }
        }
    }

private:
    enum class Page { recomps, roms, options, working, message };

    std::vector<std::string> roots_;
    std::string message_, chosen_;
    SDL_Window* window_ = nullptr;
    SDL_GLContext context_ = nullptr;
    Canvas canvas_{kW, kH};
    std::unique_ptr<GlCanvas> top_;
    Panel panel_;
    bool quit_ = false;

    Page page_ = Page::recomps;
    std::vector<library::Recomp> recomps_;
    std::vector<library::Rom> roms_;
    int picked_ = 0, rom_picked_ = 0;

    library::Rom rom_;
    library::Banner rom_banner_;
    std::uint64_t shrunk_ = 0, free_ = 0;
    library::Options options_;

    std::unique_ptr<library::Job> job_;
    std::thread worker_;
    std::atomic<bool> finished_{false};
    bool ok_ = false;
    std::string folder_, note_, error_;

    // ---- input
    Key held_ = Key::none;
    Uint32 repeat_at_ = 0;

    static Key button_key(int button) {
        // SDL's a and x are the buttons marked A and B: see set_up_controller.
        switch (button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: return Key::up;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return Key::down;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return Key::left;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return Key::right;
        case SDL_CONTROLLER_BUTTON_A:
        case SDL_CONTROLLER_BUTTON_START: return Key::ok;
        case SDL_CONTROLLER_BUTTON_X: return Key::back;
        default: return Key::none;
        }
    }
    static Key stick_key(int axis, int value) {
        if (std::abs(value) < 20000) return Key::none;
        if (axis == SDL_CONTROLLER_AXIS_LEFTY) return value < 0 ? Key::up : Key::down;
        if (axis == SDL_CONTROLLER_AXIS_LEFTX) return value < 0 ? Key::left : Key::right;
        return Key::none;
    }
    Key hold(Key key) {
        held_ = key == Key::ok || key == Key::back ? Key::none : key;
        repeat_at_ = SDL_GetTicks() + 400;
        return key;
    }
    int stick_axis_ = -1;
    starlet::host::WakeWatch wake_{1500000000};
    // The next press, or none after a while so that a progress bar moves on.
    Key next_key() {
        for (const Uint32 until = SDL_GetTicks() + 100; !SDL_TICKS_PASSED(SDL_GetTicks(), until);) {
            if (wake_.woke() > 0) {
                // The pad as it was before the sleep may be dead. SDL reports it anew, and it is opened below.
                unsigned users = 0;
                for (; SDL_WasInit(SDL_INIT_GAMECONTROLLER) && users < 16; ++users) SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
                for (; users; --users) SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
                held_ = Key::none;
                stick_axis_ = -1;
            }
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_QUIT) quit_ = true;
                else if (e.type == SDL_CONTROLLERDEVICEADDED) SDL_GameControllerOpen(e.cdevice.which);
                else if (e.type == SDL_CONTROLLERBUTTONDOWN) return hold(button_key(e.cbutton.button));
                else if (e.type == SDL_CONTROLLERBUTTONUP) held_ = Key::none;
                else if (e.type == SDL_CONTROLLERAXISMOTION && e.caxis.axis <= SDL_CONTROLLER_AXIS_LEFTY) {
                    const Key key = stick_key(e.caxis.axis, e.caxis.value);
                    if (key != Key::none && stick_axis_ < 0) {
                        stick_axis_ = e.caxis.axis;
                        return hold(key);
                    }
                    if (e.caxis.axis == stick_axis_ && std::abs(e.caxis.value) < 12000) {
                        stick_axis_ = -1;
                        held_ = Key::none;
                    }
                }
            }
            if (quit_) return Key::none;
            SDL_Delay(8);
            if (held_ != Key::none && SDL_TICKS_PASSED(SDL_GetTicks(), repeat_at_)) {
                repeat_at_ = SDL_GetTicks() + 110;
                return held_;
            }
        }
        return Key::none;
    }

    // ---- behaviour
    void load_recomps(const std::string& select = "") {
        recomps_ = library::find_recomps(roots_);
        picked_ = 0;
        for (std::size_t i = 0; i < recomps_.size(); ++i)
            if (recomps_[i].folder == select) picked_ = int(i);
        page_ = Page::recomps;
    }
    int count() const {
        switch (page_) {
        case Page::recomps: return int(recomps_.size()) + 2;
        case Page::roms: return int(roms_.size()) + 1;
        case Page::options: return 4;
        default: return 1;
        }
    }
    int& cursor() { return page_ == Page::roms ? rom_picked_ : picked_; }

    std::optional<Result> press(Key key) {
        message_.clear();
        if (page_ == Page::working) {
            if (key == Key::back) job_->cancel = true;
            return {};
        }
        if (key == Key::up) cursor() = (cursor() + count() - 1) % count();
        if (key == Key::down) cursor() = (cursor() + 1) % count();
        switch (page_) {
        case Page::recomps: return press_recomps(key);
        case Page::roms: press_roms(key); break;
        case Page::options: press_options(key); break;
        case Page::message:
            if (key == Key::ok || key == Key::back) load_recomps(folder_);
            break;
        case Page::working: break;
        }
        return {};
    }
    std::optional<Result> press_recomps(Key key) {
        if (key != Key::ok) return {};
        if (picked_ == int(recomps_.size()) + 1) return Result::exit;
        if (picked_ == int(recomps_.size())) {
            for (const std::string& root : roots_) mkdir(root.c_str(), 0755);
            roms_ = library::find_roms(roots_);
            rom_picked_ = 0;
            page_ = Page::roms;
            return {};
        }
        const library::Recomp& r = recomps_[std::size_t(picked_)];
        if (!r.data_bytes) {
            message_ = "The game's file is missing: " + r.disc.substr(r.disc.rfind('/') + 1) +
                       ". Put it back, or make the recomp again.";
            return {};
        }
        chosen_ = r.folder;
        return Result::play;
    }
    void press_roms(Key key) {
        if (key == Key::back || (key == Key::ok && rom_picked_ == int(roms_.size()))) return load_recomps();
        if (key != Key::ok) return;
        const library::Rom& rom = roms_[std::size_t(rom_picked_)];
        if (!rom.problem.empty()) {
            message_ = rom.problem;
            return;
        }
        rom_ = rom;
        rom_banner_ = library::read_banner(rom.path);
        shrunk_ = library::shrunk_bytes(rom.path);
        free_ = library::free_bytes(rom.root);
        if (!shrunk_) {
            message_ = "This disc file is damaged: its file list can't be read.";
            return;
        }
        options_ = {};
        picked_ = 2;
        page_ = Page::options;
    }
    void press_options(Key key) {
        using library::Data;
        const int by = key == Key::left ? 2 : key == Key::right || key == Key::ok ? 1 : 0;
        if (key == Key::back || (key == Key::ok && picked_ == 3)) {
            page_ = Page::roms;
        } else if (picked_ == 0 && by) {
            options_.keep_rom = !options_.keep_rom;
            if (!options_.keep_rom && options_.data == Data::rom) options_.data = Data::shrunk;
        } else if (picked_ == 1 && by) {
            const int choices = options_.keep_rom ? 3 : 2;
            options_.data = static_cast<Data>((int(options_.data) + (by == 2 ? choices - 1 : 1)) % choices);
        } else if (picked_ == 2 && key == Key::ok) {
            if (library::needed_bytes(rom_, options_, shrunk_) > free_) {
                message_ = "There is not enough free space on the card for this.";
                return;
            }
            start();
        }
    }
    void start() {
        job_ = std::make_unique<library::Job>();
        finished_ = false;
        note_.clear();
        error_.clear();
        page_ = Page::working;
        std::printf("Recomp: %s, keep ROM %d, data %d\n", rom_.path.c_str(), options_.keep_rom, int(options_.data));
        worker_ = std::thread([this] {
            const auto translate_it = [this](auto&&... rest) { return translate(rom_.id, rest...); };
            ok_ = library::make_recomp(rom_, options_, translate_it, *job_, folder_, note_, error_);
            finished_ = true;
        });
    }

    // ---- pictures
    void draw() {
        if (page_ == Page::working && finished_) {
            worker_.join();
            std::printf("Recomp: %s\n", ok_ ? "done" : error_.c_str());
            if (!ok_) folder_.clear();
            page_ = Page::message;
        }
        canvas_.rect(0, 0, kW, kH, kBack);
        switch (page_) {
        case Page::recomps: draw_recomps(); break;
        case Page::roms: draw_roms(); break;
        case Page::options: draw_options(); break;
        case Page::working: draw_working(); break;
        case Page::message: draw_message(); break;
        }
        if (!message_.empty()) {
            const auto lines = wrap(message_, 860);
            const int h = 40 + int(lines.size()) * 38;
            const int y = kH - 90 - h;
            canvas_.round_rect(48, y - 4, 928, h + 8, 20, kBack);
            canvas_.round_rect(52, y, 920, h, 16, kPicked);
            for (std::size_t i = 0; i < lines.size(); ++i)
                canvas_.text(kW / 2, y + 39 + int(i) * 38, lines[i], Font::small, kGold, Align::centre);
        }
        if (canvas_.px != shown_ || start_frames_ > 0) {
            --start_frames_;
            top_->show(canvas_);
            shown_ = canvas_.px;
        }
    }
    std::vector<std::uint32_t> shown_;
    int start_frames_ = 10; // the first pictures can be lost while the display switches

    void title(const std::string& text, const std::string& right = "") {
        canvas_.text(40, 48, text, Font::large, kText);
        if (!right.empty()) canvas_.text(kW - 40, 50, right, Font::small, kDim, Align::right);
    }
    void footer(const std::string& text) { canvas_.text(kW / 2, kH - 32, text, Font::small, kDim, Align::centre); }
    // Scrolls to keep the picked row in sight.
    void list(const std::vector<Row>& rows, int picked, int top, int height, int bottom) {
        const int fits = std::max(1, (bottom - top) / height), n = int(rows.size());
        const int first = std::clamp(picked - fits / 2, 0, std::max(0, n - fits));
        for (int i = first; i < std::min(n, first + fits); ++i) {
            const Row& r = rows[std::size_t(i)];
            const int y = top + (i - first) * height, h = height - 10, middle = y + h / 2;
            canvas_.round_rect(40, y, kW - 80, h, 14, i == picked ? kPicked : kCard);
            if (i == picked) canvas_.round_rect(40, y, 12, h, 6, kGold);
            int x = 72;
            if (r.banner) {
                draw_banner(canvas_, *r.banner, x, middle - 32, 2);
                x += 192 + 24;
            }
            const int right = kW - 64, note = Canvas::text_width(r.note, Font::small);
            canvas_.text(right, middle, r.note, Font::small, i == picked ? kGold : kDim, Align::right);
            canvas_.text(x, middle, fit(r.text, right - note - 24 - x, Font::small), Font::small, r.colour);
        }
        if (first > 0) canvas_.text(kW / 2, top - 14, "^", Font::small, kDim, Align::centre);
        if (first + fits < n) canvas_.text(kW / 2, bottom + 2, "more below", Font::small, kDim, Align::centre);
    }

    void draw_recomps() {
        title("ReCube", "Your recomps");
        std::vector<Row> rows;
        for (const library::Recomp& r : recomps_)
            rows.push_back({r.name, r.data_bytes ? "" : "file missing", &r.banner, r.data_bytes ? kText : kDim});
        rows.push_back({"+  New recomp", "", nullptr, kGold});
        rows.push_back({"Exit", "", nullptr, kText});
        if (recomps_.empty())
            canvas_.text(40, 116, "No recomps yet. Your games go in roms/gc.", Font::small, kDim);
        list(rows, picked_, recomps_.empty() ? 150 : 104, 92, kH - 100);
        canvas_.text(kW / 2, kH - 60, "Engine by HammyGameDev", Font::small, kDim, Align::centre);
        canvas_.text(kW / 2, kH - 26, "Recomp by Producdevity (gekko-recomp, Starlet)", Font::small, kDim, Align::centre);
    }
    void draw_roms() {
        title("New recomp", "Games in roms/gc");
        std::vector<Row> rows;
        for (const library::Rom& r : roms_)
            rows.push_back({r.name, !r.problem.empty() ? "can't be used" : r.recomped ? "has a recomp" : size_text(r.file_bytes),
                            nullptr, r.problem.empty() ? kText : kDim});
        rows.push_back({"Back", "", nullptr, kText});
        if (roms_.empty()) {
            canvas_.text(40, 116, "There are no GameCube games in roms/gc.", Font::small, kText);
            canvas_.text(40, 156, "It reads ISO, GCM, CISO, GCZ and RVZ files.", Font::small, kDim);
        }
        list(rows, rom_picked_, roms_.empty() ? 196 : 104, 72, kH - 76);
        footer("A: choose     B: back");
    }
    void draw_options() {
        using library::Data;
        title("New recomp");
        draw_banner(canvas_, rom_banner_, 40, 96, 3);
        const std::string name = rom_banner_.title.empty() ? rom_.name : rom_banner_.title;
        canvas_.text(352, 122, fit(name, 632, Font::small), Font::small, kText);
        canvas_.text(352, 164, rom_.id + ", ROM file " + size_text(rom_.file_bytes), Font::small, kDim);
        list({{"Keep the ROM file", options_.keep_rom ? "Yes" : "No"},
              {"Game data in the recomp", options_.data == Data::shrunk ? "Shrunk copy"
                                          : options_.data == Data::full ? "Full copy"
                                                                        : "Use the ROM file"},
              {"Start", "", nullptr, kGreen},
              {"Back", ""}},
             picked_, 206, 72, 500);
        const std::uint64_t needed = library::needed_bytes(rom_, options_, shrunk_);
        std::string about = options_.data == Data::rom      ? "The recomp plays from the ROM, so the ROM has to stay where it is."
                            : options_.data == Data::shrunk ? "The recomp gets its own copy. Only parts that are surely empty padding are left out."
                                                            : "The recomp gets the whole disc file.";
        int y = 512;
        for (const std::string& line : wrap(about, kW - 80)) canvas_.text(40, y, line, Font::small, kDim), y += 36;
        if (!options_.keep_rom) {
            const char* what = options_.data == Data::full ? "The ROM file moves out of roms/gc into the recomp."
                                                           : "The ROM file is deleted afterwards. A shrunk copy can't be turned back into it.";
            for (const std::string& line : wrap(what, kW - 80)) canvas_.text(40, y, line, Font::small, kRed), y += 36;
        }
        if (rom_.recomped) canvas_.text(40, y, "This replaces the recomp you already have.", Font::small, kDim), y += 36;
        canvas_.text(40, y, "Needs about " + size_text(needed) + ". Free on the card: " + size_text(free_) + ".", Font::small,
                     needed > free_ ? kRed : kDim);
        footer("Left/Right: change     A: choose     B: back");
    }
    void draw_working() {
        const double progress = std::clamp(job_->progress.load(), 0.0, 1.0);
        canvas_.text(kW / 2, 220, fit(rom_.name, 900, Font::small), Font::small, kText, Align::centre);
        canvas_.text(kW / 2, 300, job_->cancel ? "Stopping" : job_->stage.load(), Font::small, kGold, Align::centre);
        canvas_.round_rect(162, 356, 700, 44, 14, kCard);
        canvas_.round_rect(166, 360, std::max(28, int(692 * progress)), 36, 12, kGreen);
        canvas_.text(kW / 2, 450, std::to_string(int(progress * 100)) + "%", Font::large, kText, Align::centre);
        footer("Please leave the handheld on.     B: stop");
    }
    void draw_message() {
        canvas_.text(kW / 2, 250, ok_ ? "Recomp ready" : "No recomp made", Font::large, ok_ ? kGreen : kRed, Align::centre);
        int y = 340;
        for (const std::string& line : wrap(!ok_ ? error_ : note_.empty() ? rom_.name : note_, 880))
            canvas_.text(kW / 2, y, line, Font::small, kText, Align::centre), y += 40;
        footer("A: go to your recomps");
    }

};

}

Result run(const std::vector<std::string>& roots, const std::string& message, std::string& folder) {
    App app(roots, message);
    return app.run(folder);
}

}
