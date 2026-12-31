// cores.cpp with a pretend request file and pretend counters of the kernel.
#include "../cores.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

#define CHECK(x) \
    if (!(x)) std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x), std::exit(1)

int main(int, char** argv) {
    namespace fs = std::filesystem;
    const fs::path dir = argv[1];
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string device = dir / "latency";
    const auto open_files = [&] {
        int n = 0;
        for (const auto& e : fs::directory_iterator("/proc/self/fd")) {
            std::error_code ec;
            n += fs::read_symlink(e.path(), ec) == fs::absolute(device);
        }
        return n;
    };
    cores::keep_awake(true, device.c_str()); // no such file: says so, goes on
    CHECK(open_files() == 0);
    std::ofstream(device).put(' ');
    cores::keep_awake(true, device.c_str());
    CHECK(open_files() == 1);
    std::int32_t value = 0;
    std::ifstream(device, std::ios::binary).read(reinterpret_cast<char*>(&value), sizeof value);
    CHECK(value == 50);
    cores::keep_awake(false, device.c_str());
    CHECK(open_files() == 0);
    // Resting (state0) is not a deep sleep.
    const auto set = [&](int core, int state, int n) {
        const fs::path at = dir / ("cpu" + std::to_string(core)) / "cpuidle" / ("state" + std::to_string(state));
        fs::create_directories(at);
        std::ofstream(at / "usage") << n << '\n';
    };
    std::fflush(stdout);
    const std::string out = dir / "out";
    const int kept = dup(1);
    CHECK(std::freopen(out.c_str(), "w", stdout));
    cores::log(dir); // no counters at all
    for (int core = 0; core < 4; ++core) set(core, 0, 1000), set(core, 1, 10);
    cores::log(dir);
    for (int core = 0; core < 4; ++core) set(core, 0, 900000);
    usleep(20000);
    cores::log(dir);
    std::fflush(stdout);
    dup2(kept, 1);
    std::string line, all;
    std::ifstream in(out);
    while (std::getline(in, line)) all += line + "\n";
    CHECK(all == "cores: 0.0 deep sleeps a second\n");
    std::printf("cores: ok\n");
}
