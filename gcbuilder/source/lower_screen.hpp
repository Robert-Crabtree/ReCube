// The lower screen: a touch C-stick, and the settings menu behind the Anbernic button.
#pragma once
#include "gcrt/devices.hpp"
#include <cstdint>
#include <string>

class Panel;
struct SDL_Window;

namespace lower_screen {
// Takes the panel SDL's window is not on. error says why not.
bool open_panel(Panel& panel, SDL_Window* window, std::string& error);
// Reads the settings, those of one game included. Before the game starts.
struct Video {
    bool half_size, present_thread;
    unsigned skip_one_in; // of the pictures; 0 draws them all, gcrt::kAutoSkip lets the engine decide
    bool safe_drawing, own_driver;
    bool link_cable; // between the game and the Game Boy Advance
};
Video load(const std::string& game_id);
// Once the game's window is on its panel. Without a second panel all of this does nothing.
void open(SDL_Window* window);
// Game thread, every field.
void field(std::uint64_t field);
void woken(); // GameInfo::woken
// Game thread, every read of the controller: adds the C-stick, or keeps the game's input while the menu is open.
void pad(gcrt::PadState& pad);
// How hard the handheld may shake (GameInfo::rumble).
std::uint16_t rumble();
// Any thread: something for this screen to show has changed.
void wake_up();
}
