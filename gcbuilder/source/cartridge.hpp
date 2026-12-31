// The player's own Game Boy Advance games, from roms/gba, and their saves in BananaOS's saves/gba.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace cartridge {

struct Game {
    std::string name, path;
};
// Where to look, and BananaOS's save folder. backups: where a save goes before ReCube changes it.
void set_folders(std::vector<std::string> roms, std::string saves, std::string backups);
std::vector<Game> find();
std::string name_of(const std::string& path);
// A .gba file, or the first one in a .zip.
bool read_rom(const std::string& path, std::vector<std::uint8_t>& rom, std::string& error);

// The save every emulator of BananaOS uses for this game: NAME.srm, 128 KB with 0xff past the game's own data.
class Save {
public:
    // Empty when there is none yet.
    std::vector<std::uint8_t> open(const std::string& rom_path);
    // The card never holds half a save: it is written beside the old one, which it then replaces.
    bool write(const std::vector<std::uint8_t>& data);

private:
    std::string path_;
    std::vector<std::uint8_t> file_;
    bool kept_ = false; // the save from before this start
};

}
