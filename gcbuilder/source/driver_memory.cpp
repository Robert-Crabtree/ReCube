// Mesa's Panfrost has a store of graphics buffers and takes many out of it for every picture. It unmaps a buffer that it
// puts aside and maps it again when it takes it out (seen in 25.0.7): two calls to the kernel to give it back, three to
// have it again, and then a page fault for every 4 KB it writes. In Hit & Run that was more than a tenth of the time the
// GL thread had. ioctl, mmap and munmap here stand in front of libc's for the whole program, the driver included, and keep
// a buffer's mapping until the buffer itself is gone.
#include "driver_memory.hpp"

#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <dlfcn.h>
#include <mutex>
#include <sys/mman.h>
#include <unordered_map>

namespace driver_memory {
namespace {

// linux/drm.h and panfrost_drm.h.
struct GemClose {
    std::uint32_t handle, pad;
};
struct PrimeHandle {
    std::uint32_t handle, flags;
    std::int32_t fd;
};
struct GemOpen {
    std::uint32_t name, handle;
    std::uint64_t size;
};
struct CreateBo {
    std::uint32_t size, flags, handle, pad;
    std::uint64_t offset;
};
struct MmapBo {
    std::uint32_t handle, flags;
    std::uint64_t offset;
};
struct Madvise {
    std::uint32_t handle, advice, retained;
};
constexpr unsigned long kGemClose = 0x40086409, kGemOpen = 0xC010640B, kPrimeToHandle = 0xC00C642E;
constexpr unsigned long kCreateBo = 0xC0186442, kMmapBo = 0xC0106443, kMadvise = 0xC00C6448;
constexpr std::uint32_t kDontNeed = 1;
static_assert(sizeof(CreateBo) == 0x18 && sizeof(MmapBo) == 0x10 && sizeof(Madvise) == 0xC && sizeof(GemOpen) == 0x10);

// The kernel is not told of more memory than this being put aside, which it could take back when the rest runs out.
constexpr std::size_t kMostAside = std::size_t{48} << 20;
// The kernel's own answer is compared with ours this often: always at first, then once in so many.
constexpr std::uint64_t kFirstChecks = 256, kLaterChecks = 256;

struct Buffer {
    std::uint64_t offset = 0; // of its mapping in the device file; 0: never asked for
    std::size_t size = 0;     // 0: not created here
    void* at = nullptr;       // its mapping,
    std::size_t mapped = 0;   // this long,
    bool used = false;        // which the driver has at the moment
    bool aside = false;       // put aside, and the kernel does not know
};
using Key = std::uint64_t;
Key key(int fd, std::uint32_t handle) { return std::uint64_t(std::uint32_t(fd)) << 32 | handle; }
// Offsets are whole pages below 2^52.
std::uint64_t place(int fd, std::uint64_t offset) { return std::uint64_t(std::uint32_t(fd)) << 40 ^ offset >> 12; }

std::atomic<bool> enabled{false};
std::mutex lock;
// Never destroyed: the driver's threads outlive main.
auto& buffers = *new std::unordered_map<Key, Buffer>;
auto& by_place = *new std::unordered_map<std::uint64_t, Key>;
auto& by_address = *new std::unordered_map<const void*, Key>; // only of buffers still there
std::size_t aside_bytes = 0;
std::uint64_t answers = 0;
Stats count;

// Ready for calls before main.
Kernel& kernel() {
    static Kernel k = [] {
        Kernel n;
        n.ioctl = reinterpret_cast<int (*)(int, unsigned long, ...)>(dlsym(RTLD_NEXT, "ioctl"));
        n.mmap = reinterpret_cast<void* (*)(void*, std::size_t, int, int, int, off_t)>(dlsym(RTLD_NEXT, "mmap"));
        n.munmap = reinterpret_cast<int (*)(void*, std::size_t)>(dlsym(RTLD_NEXT, "munmap"));
        return n;
    }();
    return k;
}

using Entry = std::unordered_map<Key, Buffer>::iterator;
// A mapping the driver still has is its own from here on.
void forget(Entry e) {
    Buffer& b = e->second;
    if (b.at) {
        by_address.erase(b.at);
        if (!b.used) {
            count.mapped -= b.mapped;
            kernel().munmap(b.at, b.mapped);
        }
    }
    if (b.offset) by_place.erase(place(int(e->first >> 32), b.offset));
    if (b.aside) aside_bytes -= b.size;
    count.total -= b.size;
    buffers.erase(e);
}
void forget(Key k) {
    if (auto e = buffers.find(k); e != buffers.end()) forget(e);
}

int offset_of(int fd, MmapBo* arg) {
    std::lock_guard<std::mutex> l(lock);
    const Key k = key(fd, arg->handle);
    auto e = buffers.find(k);
    const std::uint64_t known = e == buffers.end() ? 0 : e->second.offset;
    const bool check = known && (answers < kFirstChecks || answers % kLaterChecks == 0);
    if (known) ++answers;
    if (known && !check) {
        arg->offset = known;
        ++count.saved;
        return 0;
    }
    const int r = kernel().ioctl(fd, kMmapBo, arg);
    if (r != 0) return r;
    if (known && known != arg->offset) {
        std::printf("driver: buffer %u moved from %llx to %llx; its memory is no longer kept\n", arg->handle,
                    static_cast<unsigned long long>(known), static_cast<unsigned long long>(arg->offset));
        forget(e);
        enabled = false;
        return r;
    }
    if (!known && arg->offset && !(arg->offset & 0xFFF)) {
        // Of a buffer that went away unseen.
        if (auto p = by_place.find(place(fd, arg->offset)); p != by_place.end()) forget(p->second);
        by_place[place(fd, arg->offset)] = k;
        buffers[k].offset = arg->offset;
    }
    return r;
}

void tell_all() {
    for (auto& [k, b] : buffers) {
        if (!b.aside) continue;
        Madvise arg{std::uint32_t(k), kDontNeed, 0};
        kernel().ioctl(int(k >> 32), kMadvise, &arg);
        b.aside = false; // The kernel answers from here on whether it is still there.
        aside_bytes -= b.size;
    }
}

// Whether the kernel need not hear of it.
bool put_aside(int fd, Madvise* arg) {
    std::lock_guard<std::mutex> l(lock);
    auto e = buffers.find(key(fd, arg->handle));
    if (e == buffers.end()) return false;
    Buffer& b = e->second;
    if (arg->advice == kDontNeed) {
        if (b.aside || !b.size || aside_bytes + b.size > kMostAside) return false;
        b.aside = true;
        aside_bytes += b.size;
    } else {
        if (!b.aside) return false;
        b.aside = false;
        aside_bytes -= b.size;
    }
    arg->retained = 1;
    ++count.saved;
    return true;
}

int call(int fd, unsigned long request, void* arg) {
    if (!enabled.load(std::memory_order_relaxed) || !arg) return kernel().ioctl(fd, request, arg);
    switch (request) {
    case kMmapBo: return offset_of(fd, static_cast<MmapBo*>(arg));
    case kMadvise: return put_aside(fd, static_cast<Madvise*>(arg)) ? 0 : kernel().ioctl(fd, request, arg);
    case kCreateBo: {
        int r = kernel().ioctl(fd, request, arg);
        if (r != 0 && errno == ENOMEM) {
            {
                std::lock_guard<std::mutex> l(lock);
                ++count.refused;
                tell_all();
            }
            r = kernel().ioctl(fd, request, arg);
        }
        if (r != 0) return r;
        const auto* made = static_cast<const CreateBo*>(arg);
        std::lock_guard<std::mutex> l(lock);
        forget(key(fd, made->handle));
        buffers[key(fd, made->handle)].size = made->size;
        count.total += made->size;
        return r;
    }
    // The handle may be one from before, of the same buffer, or a new one.
    case kPrimeToHandle:
    case kGemOpen: {
        const int r = kernel().ioctl(fd, request, arg);
        if (r != 0) return r;
        const std::uint32_t handle = request == kGemOpen ? static_cast<const GemOpen*>(arg)->handle
                                                         : static_cast<const PrimeHandle*>(arg)->handle;
        std::lock_guard<std::mutex> l(lock);
        forget(key(fd, handle));
        return r;
    }
    case kGemClose: {
        // The next buffer can get this handle at once, so in one go.
        std::lock_guard<std::mutex> l(lock);
        forget(key(fd, static_cast<const GemClose*>(arg)->handle));
        return kernel().ioctl(fd, request, arg);
    }
    default: return kernel().ioctl(fd, request, arg);
    }
}

void* map(void* at, std::size_t size, int protection, int flags, int fd, off_t offset) {
    if (!enabled.load(std::memory_order_relaxed) || at || fd < 0 || !offset || flags != MAP_SHARED ||
        protection != (PROT_READ | PROT_WRITE))
        return kernel().mmap(at, size, protection, flags, fd, offset);
    std::lock_guard<std::mutex> l(lock);
    auto p = by_place.find(place(fd, std::uint64_t(offset)));
    if (p == by_place.end()) return kernel().mmap(at, size, protection, flags, fd, offset);
    const Key k = p->second;
    Buffer& b = buffers[k];
    if (b.at && !b.used && b.mapped == size) {
        b.used = true;
        count.mapped -= size;
        ++count.reused;
        ++count.saved;
        return b.at;
    }
    void* const got = kernel().mmap(at, size, protection, flags, fd, offset);
    if (got != MAP_FAILED && !b.at) {
        b.at = got;
        b.mapped = size;
        b.used = true;
        by_address[got] = k;
    }
    return got;
}

int unmap(void* at, std::size_t size) {
    if (enabled.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> l(lock);
        if (auto a = by_address.find(at); a != by_address.end()) {
            Buffer& b = buffers[a->second];
            if (b.used && b.mapped == size) {
                b.used = false;
                count.mapped += size;
                ++count.saved;
                return 0;
            }
            if (!b.used) count.mapped -= b.mapped;
            b.at = nullptr;
            b.used = false;
            by_address.erase(a);
        }
    }
    return kernel().munmap(at, size);
}

} // namespace

void keep(bool on) { enabled = on; }
void relief() {
    std::lock_guard<std::mutex> l(lock);
    tell_all();
}
void set_kernel(const Kernel& k) { kernel() = k; }
Stats stats() {
    std::lock_guard<std::mutex> l(lock);
    count.aside = aside_bytes;
    return count;
}
void log(std::uint64_t frames) {
    static Stats before;
    static std::uint64_t frames_before = 0;
    const Stats now = stats();
    if (now.reused != before.reused && frames > frames_before) {
        const double n = double(frames - frames_before);
        std::printf("driver: per frame %.1f buffers taken out of its store with their old mapping, %.1f kernel calls "
                    "saved; %.1f MB mapped and not in use; %zu MB of buffers, %zu MB of them put aside\n",
                    double(now.reused - before.reused) / n, double(now.saved - before.saved) / n,
                    double(now.mapped) / (1 << 20), now.total >> 20, now.aside >> 20);
    }
    if (now.refused != before.refused)
        std::printf("driver: %llu new buffers found no memory at first\n",
                    static_cast<unsigned long long>(now.refused - before.refused));
    before = now;
    frames_before = frames;
}

} // namespace driver_memory

extern "C" {

__attribute__((visibility("default"))) int ioctl(int fd, unsigned long request, ...) noexcept {
    va_list list;
    va_start(list, request);
    void* const arg = va_arg(list, void*);
    va_end(list);
    return driver_memory::call(fd, request, arg);
}
__attribute__((visibility("default"))) void* mmap(void* at, std::size_t size, int protection, int flags, int fd,
                                                  off_t offset) noexcept {
    return driver_memory::map(at, size, protection, flags, fd, offset);
}
__attribute__((visibility("default"))) void* mmap64(void* at, std::size_t size, int protection, int flags, int fd,
                                                    off64_t offset) noexcept {
    return driver_memory::map(at, size, protection, flags, fd, offset);
}
__attribute__((visibility("default"))) int munmap(void* at, std::size_t size) noexcept {
    return driver_memory::unmap(at, size);
}
}
