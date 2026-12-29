// The app's home screen: the recomps, and making new ones from the ROMs in roms/gc.
#pragma once
#include <string>
#include <vector>

namespace home {
enum class Result { exit, play };
// roots: the roms/gc folders. message: shown once on top, about the game that just ended; may be empty.
// folder: the recomp to pick at first, or empty. On play, the one to run.
Result run(const std::vector<std::string>& roots, const std::string& message, std::string& folder);
}
