// The home screen with a stand-in for the translator.
#include "../home.hpp"
#include "../translate.hpp"
#include "gcrt/frontend.hpp"
#include "gcrt/gx_starlet.hpp"
#include "gcrt/runtime.hpp"
#include <cstdio>
#include <unistd.h>
// report.cpp needs them for the file of a game that hangs, which is not tested here.
uint8_t* gc_mem; std::uint8_t* gcrt::aram() { return nullptr; }
const gcrt::GxStats& gcrt::gx_stats() { static GxStats s; return s; }
void gcrt::set_draw_skip(unsigned) {}
bool gcrt::record_frames(const std::string&, unsigned, const std::string&) { return false; }
gcrt::Recording gcrt::recording() { return Recording::none; }
// The guest memory and the ARAM, which the test does not have: the stuck report reads them, and the test makes none.
uint8_t* gc_mem = nullptr;
std::uint8_t* gcrt::aram() { return nullptr; }
bool translate(const std::string&, const std::string&, const std::string&, const std::function<void(double)>& p, std::string& error) {
    for (int i = 0; i < 20; ++i) p(i / 20.), usleep(60000);
    if (access("fail", F_OK) == 0) { error = "cannot find the game's functions"; return false; }
    return true;
}
int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    std::string folder;
    const auto r = home::run({argv[1]}, argc > 2 ? argv[2] : "", folder);
    std::printf("result %d %s\n", int(r), folder.c_str());
}
