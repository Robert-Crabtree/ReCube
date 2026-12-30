// A report of a wrong picture, for looking at it on a PC: what the screen showed, the game's drawing commands and data for a
// few pictures, and the end of the log. It holds parts of the game, so it stays on the card until the player sends it.
#pragma once
#include <string>

namespace report {
enum class State { none, recording, packing, saved, failed };
// folder: gcbuilder. Any thread but the game's; false when one is on its way.
bool start(const std::string& folder, const std::string& game_id);
// Guest thread: a game that no longer shows pictures. Copies the console's memory, then packs it on a thread of its own as
// gcbuilder/stuck-ID.zip, in place of an older one. A program about to end by a crash has to wait for it.
void save_stuck(const std::string& folder, const std::string& game_id, const std::string& state, bool wait = false);
State state();
std::string name(); // of the last one saved
}
