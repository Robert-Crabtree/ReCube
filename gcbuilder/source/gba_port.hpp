// A Game Boy Advance in the second controller socket. The game sends it a program over the cable, as with a real one, or
// it runs a cartridge; it has a thread of its own beside the game, and the lower screen shows it.
#pragma once
#include "gcrt/devices.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace gba_port {
// For the engine, once. Nothing is in the socket until plug_in. changed: called on the GBA's thread for a new picture and
// when a program starts or ends.
gcrt::SerialDevice* socket(void (*changed)());
// The link cable. A cartridge plays without it too.
void plug_in(bool in);
bool plugged_in();
bool playing();
// The newest picture, 240x160 XRGB. False when `pixels` has it already; `number` is this caller's own count.
bool picture(std::vector<std::uint32_t>& pixels, std::uint64_t& number);
void set_keys(unsigned keys); // gba::Key bits
void set_audible(bool on);
// A cartridge's file, or nothing. It takes the place of what runs, and is off at first.
void insert(const std::string& rom);
void turn_on();        // a cartridge; without one it is always on, and waits for a program
std::string trouble(); // why the cartridge doesn't start
void restart();        // off and on
// Before the program ends: a save that is still on its way goes onto the card.
void finish();
// GameInfo::sound
void mix(std::int16_t* stereo, std::size_t frames, unsigned rate);
}
