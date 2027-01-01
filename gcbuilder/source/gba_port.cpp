#include "gba_port.hpp"

#include "cartridge.hpp"
#include "gba.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>

namespace gba_port {
namespace {

std::uint64_t now_ns() {
    return std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch()).count());
}

std::atomic<bool> is_playing{false}, audible{false}, plugged{false};
std::atomic<unsigned> held{0};

// From the GBA's thread to the one that plays the sound; written and read under its lock, briefly.
struct Sound {
    static constexpr std::size_t kMost = 6400, kStart = 1600; // 200 and 50 ms
    std::mutex lock;
    std::vector<std::int16_t> stereo; // oldest first
    bool flowing = false;
    double at = 0; // between the two oldest frames

    void add(const std::int16_t* s, std::size_t frames) {
        std::lock_guard hold(lock);
        if (stereo.size() / 2 + frames > kMost) stereo.erase(stereo.begin(), stereo.end() - std::ptrdiff_t(kStart * 2));
        stereo.insert(stereo.end(), s, s + frames * 2);
    }
    void clear() {
        std::lock_guard hold(lock);
        stereo.clear();
        flowing = false;
    }
    void mix(std::int16_t* out, std::size_t frames, unsigned rate) {
        std::lock_guard hold(lock);
        const std::size_t have = stereo.size() / 2;
        if (!flowing && have < kStart) return;
        flowing = true;
        const double step = double(gba::Console::kSoundRate) / rate;
        for (std::size_t n = 0; n < frames; ++n, at += step) {
            const std::size_t from = std::size_t(at);
            if (from + 1 >= have) { // it ran dry: gather a little before it goes on
                stereo.clear();
                at = 0;
                flowing = false;
                return;
            }
            for (std::size_t side = 0; side < 2; ++side) {
                const double a = stereo[from * 2 + side], b = stereo[from * 2 + 2 + side];
                out[n * 2 + side] =
                    std::int16_t(std::clamp(out[n * 2 + side] + a + (b - a) * (at - double(from)), -32768., 32767.));
            }
        }
        const std::size_t used = std::min(std::size_t(at), have);
        stereo.erase(stereo.begin(), stereo.begin() + std::ptrdiff_t(used * 2));
        at -= double(used);
    }
} sound;

struct Port final : gcrt::SerialDevice {
    void (*changed)() = nullptr;
    std::mutex lock;
    std::condition_variable wake;
    // The command on the cable, and its answer.
    enum { kNone, kSent, kAnswered } step = kNone;
    std::uint8_t command[8] = {}, answer[8] = {};
    unsigned size = 0;
    int answer_size = 0;
    std::vector<std::uint32_t> pixels = std::vector<std::uint32_t>(240 * 160);
    std::uint64_t pictures = 0;
    // What the other threads ask for.
    bool again = false, turn = false, change = false, last = false, finished = false;
    std::string rom, trouble;
    std::condition_variable written;

    bool connected() const override { return plugged; }

    void send(const std::uint8_t* bytes, unsigned count) override {
        {
            std::lock_guard hold(lock);
            size = std::min<unsigned>(count, sizeof command);
            std::memcpy(command, bytes, size);
            step = kSent;
        }
        wake.notify_one();
    }
    int receive(std::uint8_t* reply) override {
        std::lock_guard hold(lock);
        if (step == kSent) return -1;
        if (step == kNone) return 0;
        step = kNone;
        std::memcpy(reply, answer, std::size_t(answer_size));
        return answer_size;
    }

    bool put_in(gba::Console& console, const std::string& path, cartridge::Save& save) {
        std::vector<std::uint8_t> bytes;
        std::string error;
        if (cartridge::read_rom(path, bytes, error)) {
            std::printf("GBA: %s, %zu KB\n", cartridge::name_of(path).c_str(), bytes.size() / 1024);
            if (console.insert(std::move(bytes), save.open(path))) return true;
            error = "it doesn't start";
        }
        std::printf("GBA: %s: %s\n", cartridge::name_of(path).c_str(), error.c_str());
        {
            std::lock_guard hold(lock);
            trouble = error;
        }
        changed();
        return false;
    }

    [[noreturn]] void run() {
        gba::Console console;
        std::string in; // the cartridge
        bool on = false;
        cartridge::Save save;
        console.saved = [&](const std::vector<std::uint8_t>& data) {
            if (save.write(data)) return;
            std::lock_guard hold(lock);
            trouble = "its save could not be written";
        };
        console.picture = [this](const std::uint32_t* p) {
            {
                std::lock_guard hold(lock);
                std::copy_n(p, pixels.size(), pixels.begin());
                ++pictures;
            }
            changed();
        };
        std::vector<std::int16_t> samples(2048 * 2);
        for (;;) {
            std::uint8_t bytes[8] = {}, reply[8] = {};
            unsigned count = 0;
            bool off = false, start = false, end = false;
            {
                std::unique_lock hold(lock);
                const auto called = [this] { return step == kSent || again || turn || change || last; };
                if (console.playing()) wake.wait_for(hold, std::chrono::milliseconds(4), called);
                else wake.wait(hold, called);
                if (step == kSent) count = size, std::memcpy(bytes, command, count);
                if (std::exchange(change, false)) in = rom, on = false, off = true, trouble.clear();
                if (std::exchange(again, false)) off = true, on = !in.empty(), trouble.clear();
                if (std::exchange(turn, false) && !on && !in.empty()) on = start = true;
                start |= off && on;
                end = last;
            }
            if (off && console.playing()) {
                std::printf("GBA: turned off\n");
                console.restart();
            }
            if (start && !put_in(console, in, save)) on = false;
            if (end) {
                console.flush();
                std::lock_guard hold(lock);
                last = false;
                finished = true;
                written.notify_all();
            }
            console.set_keys(held);
            if (count) {
                // A cartridge that is off does not answer.
                const int got = in.empty() || on ? console.command(bytes, int(count), reply, now_ns()) : 0;
                std::lock_guard hold(lock);
                answer_size = std::clamp(got, 0, int(sizeof answer));
                std::memcpy(answer, reply, sizeof answer);
                step = kAnswered;
            } else {
                console.run(now_ns());
            }
            while (const int frames = console.sound(samples.data(), int(samples.size() / 2)))
                if (audible) sound.add(samples.data(), std::size_t(frames));
            if (is_playing.exchange(console.playing()) != console.playing()) changed();
        }
    }
};
Port* port = nullptr;

}

gcrt::SerialDevice* socket(void (*changed)()) {
    if (!port) port = new Port; // for as long as the program runs
    port->changed = changed;
    return port;
}
// Its thread, from the first time that something needs it.
static void start() {
    static std::once_flag once;
    std::call_once(once, [] { std::thread([] { port->run(); }).detach(); });
}
void plug_in(bool in) {
    if (!port || plugged.exchange(in) == in) return;
    std::printf("GBA: %s the second controller socket\n", in ? "plugged into" : "taken out of");
    if (in) start();
}
bool plugged_in() { return plugged; }
bool playing() { return is_playing; }
bool picture(std::vector<std::uint32_t>& pixels, std::uint64_t& number) {
    if (!port) return false;
    std::lock_guard hold(port->lock);
    if (number == port->pictures) return false;
    number = port->pictures;
    pixels = port->pixels;
    return true;
}
void set_keys(unsigned keys) { held = keys; }
void set_audible(bool on) {
    if (audible.exchange(on) && !on) sound.clear();
}
namespace {
template <class F> void ask(F what) {
    if (!port) return;
    {
        std::lock_guard hold(port->lock);
        what(*port);
    }
    port->wake.notify_one();
}
}
void insert(const std::string& rom) { ask([&](Port& p) { p.rom = rom, p.change = true, p.turn = false, p.trouble.clear(); }); }
void turn_on() {
    if (!port) return;
    start();
    ask([](Port& p) { p.turn = true; });
}
void restart() { ask([](Port& p) { p.again = true; }); }
std::string trouble() {
    if (!port) return {};
    std::lock_guard hold(port->lock);
    return port->trouble;
}
void finish() {
    if (!port || !is_playing) return;
    ask([](Port& p) { p.last = true; });
    std::unique_lock hold(port->lock);
    port->written.wait_for(hold, std::chrono::seconds(1), [] { return port->finished; });
}
void mix(std::int16_t* stereo, std::size_t frames, unsigned rate) {
    if (audible && is_playing && rate) sound.mix(stereo, frames, rate);
}

}
