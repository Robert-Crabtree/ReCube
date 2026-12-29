// The games in roms/gc and the recomps in roms/gc/recomps.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace library {

// The disc's own opening.bnr: 96x32 pixels, a title and a maker.
struct Banner {
    std::vector<std::uint32_t> pixels; // XRGB8888; empty without one
    std::string title, maker;          // empty where they are not plain English letters
};

struct Rom {
    std::string root;       // the roms/gc folder it is under
    std::string path, name; // name: the file's, without its extension
    std::string id;         // GAFE01, with -2 behind it for a second disc
    std::string recomp;     // the folder its recomp goes to
    std::string problem;    // why it cannot be recomped, or empty
    std::uint64_t file_bytes = 0;
    bool recomped = false;
};

struct Recomp {
    std::string folder, name, id;
    std::string disc;            // the file with the game's data
    bool own_data = false;       // disc is in folder
    std::uint64_t data_bytes = 0; // 0: the file is gone
    Banner banner;
};

// Where the game's pictures, music and levels come from when a recomp runs.
enum class Data { shrunk, full, rom };
struct Options {
    bool keep_rom = true;
    Data data = Data::shrunk;
};

// roots: the roms/gc folders, one a card.
std::vector<Rom> find_roms(const std::vector<std::string>& roots);
std::vector<Recomp> find_recomps(const std::vector<std::string>& roots);
Banner read_banner(const std::string& disc);

// What a shrunk copy of the disc takes, more if it has data outside its files. 0 when the disc can't be read.
std::uint64_t shrunk_bytes(const std::string& disc);
// Space the recomp takes beside the ROM as it is now.
std::uint64_t needed_bytes(const Rom& rom, const Options& options, std::uint64_t shrunk);
std::uint64_t free_bytes(const std::string& path);

struct Job {
    std::atomic<double> progress{0};
    std::atomic<const char*> stage{""};
    std::atomic<bool> cancel{false};
};
using Translate = std::function<bool(const std::string& disc, const std::string& folder,
                                     const std::function<void(double)>& progress, std::string& error)>;
// Blocks until the recomp is complete. The ROM goes only after the finished recomp's copy was read back and compared.
// On failure or cancel nothing of the ROM or an earlier recomp has changed. note: something the user should know.
bool make_recomp(const Rom& rom, const Options& options, const Translate& translate, Job& job, std::string& folder,
                 std::string& note, std::string& error);

}
