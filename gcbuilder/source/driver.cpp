#include "driver.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unistd.h>

namespace driver {
namespace {

namespace fs = std::filesystem;

// How the last start went, and the driver's version: "starting" or, once it had proven itself, "again" until there is a
// picture; then "works", and "proven" after a while; "failed" when there was none.
constexpr const char* kMark = "conf/driver";
bool own = false, settled = false, given_up = false;

fs::path folder() {
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec).parent_path() / "driver";
}

std::string line(const fs::path& path) {
    char text[200] = "";
    if (FILE* f = std::fopen(path.c_str(), "r")) {
        if (!std::fgets(text, sizeof text, f)) text[0] = 0;
        std::fclose(f);
    }
    std::string s = text;
    while (!s.empty() && s.back() == '\n') s.pop_back();
    return s;
}

bool mark(const std::string& state) {
    FILE* f = std::fopen(kMark, "w");
    if (!f) return false;
    std::fprintf(f, "%s %s\n", state.c_str(), line(folder() / "version").c_str());
    const bool written = std::fflush(f) == 0 && fsync(fileno(f)) == 0;
    return std::fclose(f) == 0 && written;
}

// It draws on a Mali through the kernel's Panfrost, nothing else.
bool made_for_this_chip() {
    const char* test = std::getenv("RECUBE_SYS_DRM"); // source/tests
    std::error_code ec;
    for (const auto& card : fs::directory_iterator(test ? test : "/sys/class/drm", ec))
        if (fs::read_symlink(card.path() / "device/driver", ec).filename() == "panfrost") return true;
    return false;
}

void in_front(const char* name, const std::string& path) {
    const char* old = std::getenv(name);
    setenv(name, (old && *old ? path + ":" + old : path).c_str(), 1);
}

}

void use(bool wanted, char** argv) {
    if (std::getenv("RECUBE_DRIVER")) {
        own = true;
        std::printf("Graphics driver: ReCube's, %s\n", line(folder() / "version").c_str());
        return;
    }
    const fs::path dir = folder();
    const std::string version = line(dir / "version"), last = line(kMark);
    const char* why = nullptr;
    if (!wanted) why = "chosen in the menu";
    else if (version.empty()) why = "ReCube's is not there";
    else if (!made_for_this_chip()) why = "ReCube's is for another chip";
    else if (last == "starting " + version || last == "again " + version) why = "no picture came up with ReCube's", mark("failed");
    else if (last == "failed " + version) why = "ReCube's failed before";
    else if (!mark(last == "proven " + version ? "again" : "starting")) why = "conf/driver can't be written";
    if (!why) {
        setenv("RECUBE_DRIVER", "1", 1);
        in_front("LD_LIBRARY_PATH", dir.string());
        setenv("GBM_BACKENDS_PATH", (dir / "gbm").c_str(), 1);
        std::fflush(stdout);
        execv("/proc/self/exe", argv);
        why = "ReCube's did not start";
        mark("failed");
    }
    given_up = wanted;
    std::printf("Graphics driver: BananaOS's, %s\n", why);
}

bool running() { return own; }
bool gave_way() { return given_up; }

void works() {
    if (own) mark(line(kMark).starts_with("again ") ? "proven" : "works");
}

void proven() {
    if (own && !settled && !line(kMark).starts_with("proven ")) mark("proven");
    settled = true;
}

void trouble() {
    if (settled) return;
    settled = true;
    const std::string last = line(kMark);
    if (own && last.starts_with("works ")) mark("failed");
    if (!own && last.starts_with("failed ")) std::remove(kMark);
}

void forget() {
    std::remove(kMark);
    given_up = false;
}

}
