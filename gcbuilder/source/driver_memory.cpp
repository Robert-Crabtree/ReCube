// Mesa's Panfrost has a store of graphics buffers and takes many out of it for every picture. It unmaps a buffer that it
// puts aside and maps it again when it takes it out (seen in 25.0.7): two calls to the kernel to give it back, three to
// have it again, and then a page fault for every 4 KB it writes. In Hit & Run that was more than a tenth of the time the
// GL thread had. ioctl, mmap and munmap here stand in front of libc's for the whole program, the driver included, and keep
// a buffer's mapping until the buffer itself is gone.
//
// Two more things the driver need not ask the kernel for: every drawing pass is handed over as two jobs, each with the list
// of all buffers it uses, and the kernel looks up, locks and marks each one twice (submit()); and whether a buffer is still
// in use, although a buffer handed over later is known to be done with (idle()).
//
// Handing over a job takes the kernel a tenth or more of the GL thread's time. A thread of its own does it, on a core that
// has nothing else to do, in the same order (Handover). Whoever asks the kernel something that depends on such a job waits
// until it is there.
#include "driver_memory.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <dlfcn.h>
#include <mutex>
#include <sys/mman.h>
#include <thread>
#include <unordered_map>
#include <vector>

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
struct Submit {
    std::uint64_t jobs, in_syncs;
    std::uint32_t in_sync_count, out_sync;
    std::uint64_t handles;
    std::uint32_t handle_count, requirements;
};
struct WaitBo {
    std::uint32_t handle, pad;
    std::int64_t timeout;
};
constexpr unsigned long kGemClose = 0x40086409, kGemOpen = 0xC010640B, kPrimeToHandle = 0xC00C642E;
constexpr unsigned long kCreateBo = 0xC0186442, kMmapBo = 0xC0106443, kMadvise = 0xC00C6448;
constexpr unsigned long kSubmit = 0x40286440, kWaitBo = 0x40106441, kHandleToPrime = 0xC00C642D;
constexpr std::uint32_t kDontNeed = 1, kHeap = 2, kFragment = 1; // of Madvise, CreateBo, Submit
static_assert(sizeof(CreateBo) == 0x18 && sizeof(MmapBo) == 0x10 && sizeof(Madvise) == 0xC && sizeof(GemOpen) == 0x10 &&
              sizeof(Submit) == 0x28 && sizeof(WaitBo) == 0x10);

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
    bool shared = false;      // with another program or device, whose work on it is not seen here
    std::uint64_t vertex = 0, fragment = 0; // the number of the last job of each kind that uses it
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
// The graphics chip does the jobs of one kind of one file in the order they are handed over.
struct Done {
    std::uint64_t vertex = 0, fragment = 0;
};
auto& done = *new std::unordered_map<int, Done>;
std::uint64_t jobs = 0;
std::mutex order; // of handing over, with the numbers. Taken before lock.
// The driver's one buffer that grows, by file: the vertex jobs of all passes write it and the fragment jobs read it.
auto& heaps = *new std::unordered_map<int, std::uint32_t>;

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

// Jobs on their way to the kernel.
struct Handover {
    struct Item {
        int fd = -1;
        Submit job{};
        std::vector<std::uint32_t> handles;
        std::uint64_t number = 0;
    };
    static constexpr std::size_t kMost = 64;
    std::mutex mutex;
    std::condition_variable work, empty;
    std::deque<Item> items;
    std::vector<std::vector<std::uint32_t>> spare;
    bool running = false;
    std::atomic<std::uint64_t> last{0}, given{0}; // numbers of the last job put here, and of the last the kernel has
    std::atomic<std::uint64_t> failed{0};
    std::atomic<int> error{0};

    void start() {
        running = true;
        std::thread([this] {
            std::unique_lock<std::mutex> l(mutex);
            for (;;) {
                work.wait(l, [this] { return !items.empty(); });
                Item item = std::move(items.front());
                items.pop_front();
                l.unlock();
                item.job.handles = reinterpret_cast<std::uintptr_t>(item.handles.data());
                int r;
                do r = kernel().ioctl(item.fd, kSubmit, &item.job);
                while (r == -1 && (errno == EINTR || errno == EAGAIN));
                if (r != 0) {
                    error = r == -1 ? errno : r;
                    ++failed;
                }
                l.lock();
                given.store(item.number, std::memory_order_release);
                if (spare.size() < 16) spare.push_back(std::move(item.handles));
                empty.notify_all();
            }
        }).detach();
    }
    void put(int fd, const Submit& job, const std::uint32_t* handles, std::uint32_t n, std::uint64_t number) {
        std::unique_lock<std::mutex> l(mutex);
        if (!running) start();
        empty.wait(l, [this] { return items.size() < kMost; });
        Item item;
        if (!spare.empty()) {
            item.handles = std::move(spare.back());
            spare.pop_back();
        }
        item.fd = fd;
        item.job = job;
        item.handles.assign(handles, handles + n);
        item.number = number;
        items.push_back(std::move(item));
        last.store(number, std::memory_order_release);
        l.unlock();
        work.notify_one();
    }
    // Waits until the kernel has this job and all before it.
    void wait_for(std::uint64_t number) {
        if (given.load(std::memory_order_acquire) >= number) return;
        ++waits;
        std::unique_lock<std::mutex> l(mutex);
        empty.wait(l, [&] { return given.load(std::memory_order_relaxed) >= number; });
    }
    void wait_for_all() { wait_for(last.load(std::memory_order_acquire)); }
    std::atomic<std::uint64_t> waits{0};
};
auto& handover = *new Handover;
// The requests of the kernel's graphics and shared-buffer interfaces ('d' and 'b'), to any device: a screen waits for the
// jobs that draw its picture, so the kernel has to know them.
bool graphics(unsigned long request) {
    const auto type = request >> 8 & 0xFF;
    return type == 'd' || type == 'b';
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
        handover.wait_for(std::max(b.vertex, b.fragment));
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

// Whether every job that uses the buffer is known to be done.
bool idle(int fd, const WaitBo& arg, Done& last) {
    std::lock_guard<std::mutex> l(lock);
    last = {};
    const auto e = buffers.find(key(fd, arg.handle));
    if (e == buffers.end() || !e->second.size || e->second.shared) return false;
    last = {e->second.vertex, e->second.fragment};
    const Done& d = done[fd];
    if (last.vertex > d.vertex || last.fragment > d.fragment) return false;
    ++count.saved;
    ++count.known_idle;
    return true;
}
int wait(int fd, WaitBo* arg) {
    Done last;
    if (idle(fd, *arg, last)) return 0;
    const std::uint64_t newest = std::max(last.vertex, last.fragment);
    if (newest > handover.given.load(std::memory_order_acquire) && !arg->timeout) {
        errno = ETIMEDOUT; // Not even with the kernel yet.
        return -1;
    }
    // One whose jobs are not all seen here: last is empty.
    if (newest) handover.wait_for(newest);
    else handover.wait_for_all();
    const int r = kernel().ioctl(fd, kWaitBo, arg);
    if (r == 0) {
        std::lock_guard<std::mutex> l(lock);
        Done& d = done[fd];
        d.vertex = std::max(d.vertex, last.vertex);
        d.fragment = std::max(d.fragment, last.fragment);
    }
    return r;
}

// Mesa hands over a pass's vertex job and at once its fragment job, with the same list, the heap second to last. Only the
// buffers in the list hold the fragment job back until the vertex job is done, and keep themselves from being used again.
// The heap alone does the first, for this pass and against the one before. The fragment job, which ends last, does the
// second for all. The vertex job gets no fence to give (out_sync) exactly when a fragment job follows.
int submit(int fd, const Submit* arg) {
    std::lock_guard<std::mutex> in_order(order);
    const auto* const handles = reinterpret_cast<const std::uint32_t*>(std::uintptr_t(arg->handles));
    const std::uint32_t n = handles ? arg->handle_count : 0;
    const bool fragment = arg->requirements & kFragment;
    std::uint32_t first = 0;
    std::uint64_t job;
    {
        std::lock_guard<std::mutex> l(lock);
        if (!fragment && !arg->out_sync && n > 2)
            if (const auto h = heaps.find(fd); h != heaps.end() && h->second == handles[n - 2]) first = n - 2;
        job = ++jobs;
        for (std::uint32_t i = first; i < n; ++i)
            if (const auto e = buffers.find(key(fd, handles[i])); e != buffers.end())
                (fragment ? e->second.fragment : e->second.vertex) = job;
        ++count.jobs;
        count.listed += n;
        count.left_out += first;
    }
    Submit less = *arg;
    less.handles += first * sizeof(std::uint32_t);
    less.handle_count = n - first;
    if (handles && !arg->in_sync_count) {
        handover.put(fd, less, handles + first, n - first, job);
        return 0;
    }
    handover.wait_for_all();
    return kernel().ioctl(fd, kSubmit, &less);
}

int call(int fd, unsigned long request, void* arg) {
    if (request == kCreateBo && arg && static_cast<const CreateBo*>(arg)->flags & kHeap) {
        const int r = kernel().ioctl(fd, request, arg);
        if (r == 0) {
            std::lock_guard<std::mutex> l(lock);
            heaps[fd] = static_cast<const CreateBo*>(arg)->handle;
        }
        return r;
    }
    if (!enabled.load(std::memory_order_relaxed) || !arg) {
        if (graphics(request)) handover.wait_for_all(); // from before it was switched off
        return kernel().ioctl(fd, request, arg);
    }
    switch (request) {
    case kSubmit: return submit(fd, static_cast<const Submit*>(arg));
    case kWaitBo: return wait(fd, static_cast<WaitBo*>(arg));
    case kHandleToPrime: {
        handover.wait_for_all();
        std::lock_guard<std::mutex> l(lock);
        if (auto e = buffers.find(key(fd, static_cast<const PrimeHandle*>(arg)->handle)); e != buffers.end())
            e->second.shared = true;
        return kernel().ioctl(fd, request, arg);
    }
    case kMmapBo: return offset_of(fd, static_cast<MmapBo*>(arg));
    case kMadvise:
        if (put_aside(fd, static_cast<Madvise*>(arg))) return 0;
        handover.wait_for_all();
        return kernel().ioctl(fd, request, arg);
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
        const Key k = key(fd, static_cast<const GemClose*>(arg)->handle);
        // The kernel needs the handle for the jobs still to come.
        if (const auto e = buffers.find(k); e != buffers.end() && e->second.size && !e->second.shared)
            handover.wait_for(std::max(e->second.vertex, e->second.fragment));
        else handover.wait_for_all();
        forget(k);
        return kernel().ioctl(fd, request, arg);
    }
    default:
        if (graphics(request)) handover.wait_for_all();
        return kernel().ioctl(fd, request, arg);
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
    count.handed = handover.last;
    count.handed_waits = handover.waits;
    count.failed = handover.failed;
    return count;
}
void log(std::uint64_t frames) {
    static Stats before;
    static std::uint64_t frames_before = 0;
    const Stats now = stats();
    if (now.saved != before.saved && frames > frames_before) {
        const double n = double(frames - frames_before);
        std::printf("driver: per frame %.1f buffers taken out of its store with their old mapping, %.1f kernel calls "
                    "saved; %.1f MB mapped and not in use; %zu MB of buffers, %zu MB of them put aside\n",
                    double(now.reused - before.reused) / n, double(now.saved - before.saved) / n,
                    double(now.mapped) / (1 << 20), now.total >> 20, now.aside >> 20);
    }
    if (now.jobs != before.jobs && frames > frames_before) {
        const double n = double(frames - frames_before);
        std::printf("driver: per frame %.1f jobs with %.0f buffers, %.0f of them not listed twice; %.1f buffers known to be "
                    "idle; waited %.1f times for the handing over\n",
                    double(now.jobs - before.jobs) / n, double(now.listed - before.listed) / n,
                    double(now.left_out - before.left_out) / n, double(now.known_idle - before.known_idle) / n,
                    double(now.handed_waits - before.handed_waits) / n);
    }
    if (now.failed != before.failed)
        std::printf("driver: the kernel refused %llu jobs: %s\n", static_cast<unsigned long long>(now.failed - before.failed),
                    std::strerror(handover.error));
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
