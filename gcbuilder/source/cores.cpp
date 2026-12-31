// The game, the graphics commands and the graphics driver each have a thread, and they hand work to each other hundreds of
// times per picture. BananaOS switches a core off entirely when it expects no work for a millisecond. Such a core forgets
// its caches and takes about a fifth of a millisecond to come back, just when the next piece of work arrives. The kernel
// takes a request for the longest delay that is acceptable, for as long as the file stays open; with this one an idle
// core rests without being switched off.
#include "cores.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

namespace cores {
namespace {
constexpr std::int32_t kMicroseconds = 50; // switching off and on takes 220, resting 1

// Of all sleeps deeper than resting (state0), on all cores; -1 when the kernel has none.
long long deep_sleeps(const std::string& folder) {
    long long sum = -1;
    for (int core = 0; core < 16; ++core)
        for (int state = 1; state < 8; ++state) {
            FILE* f = std::fopen((folder + "/cpu" + std::to_string(core) + "/cpuidle/state" + std::to_string(state) + "/usage").c_str(), "r");
            if (!f) break;
            long long n = 0;
            if (std::fscanf(f, "%lld", &n) == 1) sum = (sum < 0 ? 0 : sum) + n;
            std::fclose(f);
        }
    return sum;
}
} // namespace

void keep_awake(bool on, const char* device) {
    static int file = -1;
    if (file >= 0) close(file);
    file = -1;
    if (!on) return;
    file = open(device, O_WRONLY | O_CLOEXEC);
    if (file >= 0 && write(file, &kMicroseconds, sizeof kMicroseconds) == sizeof kMicroseconds) {
        std::printf("cores: kept out of deep sleep\n");
        return;
    }
    std::printf("cores: the system decides about deep sleep (%s)\n", std::strerror(errno));
}

void log(const std::string& folder) {
    using Clock = std::chrono::steady_clock;
    static long long before = -1;
    static Clock::time_point at;
    const long long now = deep_sleeps(folder);
    const auto time = Clock::now();
    if (now >= 0 && before >= 0)
        std::printf("cores: %.1f deep sleeps a second\n",
                    double(now - before) / std::chrono::duration<double>(time - at).count());
    before = now;
    at = time;
}

} // namespace cores
