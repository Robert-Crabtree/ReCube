// A Game Boy Advance on the GameCube's link cable, run by mGBA. Without a cartridge it waits for the program that the game
// sends; one with a cartridge answers the cable itself.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace gba {

constexpr int kWidth = 240, kHeight = 160;
enum Key : unsigned { kA = 1, kB = 2, kSelect = 4, kStart = 8, kRight = 16, kLeft = 32, kUp = 64, kDown = 128, kR = 256, kL = 512 };

// The console on its own, by the caller's clock. One thread at a time.
class Console {
public:
    Console();
    ~Console();
    Console(const Console&) = delete;
    // What the GameCube sent, and the answer: its length, or 0 when nothing answers.
    int command(const std::uint8_t* sent, int size, std::uint8_t* reply, std::uint64_t now_ns);
    void run(std::uint64_t now_ns);
    void restart(); // off and on: it waits for a program again, without a cartridge
    // Starts a cartridge, with its save; false when it won't start.
    bool insert(std::vector<std::uint8_t> rom, std::vector<std::uint8_t> save);
    // Shortly after the cartridge's game saved, or on flush(): its save.
    std::function<void(const std::vector<std::uint8_t>&)> saved;
    void flush();
    bool playing() const;
    void set_keys(unsigned keys);
    // Called at the end of each picture, with kWidth * kHeight pixels, XRGB8888.
    std::function<void(const std::uint32_t*)> picture;
    // Takes up to frames stereo samples at kSoundRate; returns how many there were.
    static constexpr unsigned kSoundRate = 32000;
    int sound(std::int16_t* stereo, int frames);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
