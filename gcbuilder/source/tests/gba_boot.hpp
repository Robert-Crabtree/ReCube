// The GameCube's side of the cable, as the SDK's GBAJoyBoot does it, and a homemade program for the GBA: it fills the
// screen with one colour, the keys register.
#pragma once
#include "gcrt/devices.hpp"
#include <cstdint>
#include <cstring>
#include <unistd.h>
#include <vector>

struct Cable {
    gcrt::SerialDevice* gba;
    std::uint8_t reply[8] = {};
    static std::uint32_t word(const std::uint8_t* b) { return b[0] | b[1] << 8 | b[2] << 16 | std::uint32_t(b[3]) << 24; }
    int send(std::uint8_t command, std::uint32_t w = 0) {
        const std::uint8_t bytes[5] = {command, std::uint8_t(w), std::uint8_t(w >> 8), std::uint8_t(w >> 16), std::uint8_t(w >> 24)};
        gba->send(bytes, command == 0x15 ? 5 : 1);
        for (int n = 0; n < 40000; ++n, usleep(50))
            if (const int got = gba->receive(reply); got >= 0) return got;
        return -1;
    }
    bool write(std::uint32_t w) { return send(0x15, w) == 1; }

    bool boot() {
        static constexpr std::uint32_t code[] = {
            0xe3a00301, 0xe3a01b01, 0xe3811003, 0xe1c010b0, //       DISPCNT = mode 3, BG2
            0xe2802e13, 0xe1d230b0, 0xe3a04406, 0xe3a05c96, // loop: r3 = KEYINPUT
            0xe0c430b2, 0xe2555001, 0x1afffffc, 0xeafffff7, //       fill the screen with it, go to loop
        };
        std::vector<std::uint8_t> program(0x400);
        std::memcpy(&program[0xac], "TEST", 4);
        std::memcpy(&program[0xe0], code, sizeof code); // where a program from the cable starts
        for (int n = 0x1f8; n < 0x200; ++n) program[std::size_t(n)] = std::uint8_t(n * 7);
        if (send(0) != 3 || send(0xff) != 3 || send(0) != 3 || reply[2] != 0x18 || send(0x14) != 5) return false;
        // The key exchange, which the sound chip does for a game; colour 1, speed 2.
        const std::uint32_t kawa = 0x6177614b, sedo = 0x6f646573, size = std::uint32_t(program.size());
        std::uint32_t key = word(reply) ^ sedo;
        const std::uint32_t units = (size - 0x200) / 8, p = (2 - 1) * 2 | 1 << 4;
        std::uint32_t t1 = ((units << 16 | 0x3f80) & 0x3f80ffff) * 2;
        t1 += std::uint32_t(std::int32_t(std::int8_t(t1 >> 8)) & std::int32_t(units)) << 16;
        const std::uint32_t t2 = ((p & 0xff) << 16) + (t1 & 0xff0000) + (t1 >> 8 & 0xffff00);
        const std::uint32_t t3 = p << 16 | (t2 << 8 & 0xff000000) | t1 >> 16 | 0x80808080;
        if (!write(t3 ^ (t3 & 0x200 ? sedo : kawa))) return false;
        std::uint32_t crc = 0x15a0;
        for (std::uint32_t at = 0; at <= size; at += 4) {
            std::uint32_t w = at < size ? word(&program[at]) : crc | at << 16;
            if (at == 0xc4) w = 1 << 8;
            if (at >= 0xc0 && at < size)
                for (std::uint32_t n = 0, bits = w; n < 32; ++n, bits >>= 1) crc = (bits ^ crc) & 1 ? crc >> 1 ^ 0xa1c1 : crc >> 1;
            if (at >= 0xc0) {
                key = key * kawa + 1;
                w ^= key ^ -(at + 0x2000000) ^ 0x20796220;
            }
            if (!write(w)) return false;
        }
        return send(0x14) == 5 && word(reply) == word(&program[0x1f8]) * word(&program[0x1fc]);
    }
};

// A homemade cartridge: it counts its starts in its save, puts the number on the cable and in the colour that fills the
// screen, with the keys.
inline std::vector<std::uint8_t> homemade_cartridge() {
    static constexpr std::uint32_t code[] = {
        0xe3a0640e, 0xe5d67000, 0xe2877001, 0xe5c67000, 0xe3a00301, 0xe3a01b01,
        0xe3811003, 0xe1c010b0, 0xe2802e13, 0xe3a01903, 0xe1c210b4, 0xe3a01301,
        0xe2811e15, 0xe5817004, 0xe1d230b0, 0xe0233507, 0xe3a04406, 0xe3a05c96,
        0xe0c430b2, 0xe2555001, 0x1afffffc, 0xeafffff7};
    std::vector<std::uint8_t> rom(0x10000);
    const std::uint32_t go = 0xea00002e; // to 0xc0
    std::memcpy(&rom[0], &go, 4);
    std::memcpy(&rom[0xa0], "RECUBE TEST", 11);
    rom[0xb2] = 0x96;
    std::memcpy(&rom[0xc0], code, sizeof code);
    return rom;
}
