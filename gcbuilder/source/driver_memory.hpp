// Keeps the graphics driver's buffers mapped between their uses. See driver_memory.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <sys/types.h>

namespace driver_memory {

// Any thread: tells the kernel of all buffers put aside, so that it can take their memory back.
void relief();
// Before the first call of the driver. Off, every call goes through as it is.
void keep(bool on);

struct Stats {
    std::uint64_t reused = 0; // buffers that came back with their old mapping
    std::uint64_t saved = 0;  // kernel calls
    std::size_t mapped = 0;   // bytes of mappings the driver does not use at the moment
    std::size_t total = 0;    // bytes of all buffers made since the start and still there
    std::size_t aside = 0;    // of these, put aside without the kernel's knowledge
    std::uint64_t refused = 0; // new buffers the kernel had no memory for at first
    std::uint64_t jobs = 0, listed = 0, left_out = 0; // handed over, their buffers, and of these those left out
    std::uint64_t known_idle = 0;                     // questions answered here
    std::uint64_t handed = 0;       // the number of the last job given to the thread that hands them to the kernel
    std::uint64_t handed_waits = 0; // times something had to wait for it
    std::uint64_t failed = 0;       // jobs the kernel refused
};
Stats stats();
// A line for the log about the time since the last call, or nothing while the driver has not used it. frames: of the
// game, from its start.
void log(std::uint64_t frames);

// What the calls end up at: libc's own functions, or a test's.
struct Kernel {
    int (*ioctl)(int, unsigned long, ...);
    void* (*mmap)(void*, std::size_t, int, int, int, off_t);
    int (*munmap)(void*, std::size_t);
};
void set_kernel(const Kernel& kernel);

} // namespace driver_memory
