// driver_memory.cpp in front of a pretend graphics driver of the kernel. The threads use buffers as Mesa's Panfrost does
// (pan_bo.c): a store of buffers put aside, the oldest given back for good. Each buffer's memory names the buffer, so that a
// mapping of the wrong one shows.
#include "../driver_memory.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
            std::exit(1); \
        } \
    } while (0)

struct Bo {
    std::uint64_t offset, size;
    std::uint32_t name;
    bool dont_need = false;
};
std::mutex m;
int device = -1;
std::map<std::uint32_t, Bo> alive; // by handle
std::set<std::uint32_t> free_handles;
std::multimap<std::uint64_t, std::uint64_t> free_places; // size, offset
std::uint64_t end_of_file = 1 << 20;
std::uint32_t next_handle = 1, next_name = 1;
std::map<void*, std::size_t> mappings;
std::uint64_t calls = 0, maps = 0;
std::uint64_t move_by = 0;
bool parts = false;
struct Job {
    bool fragment;
    std::set<std::uint32_t> uses;
};
std::deque<Job> queue; // not done yet
std::uint64_t listed = 0, waits = 0;
std::atomic<bool> hold{false}; // the kernel takes its time over a job
std::uint64_t memory = ~std::uint64_t{0}; // of the device, less what is put aside with its knowledge

int fake_ioctl(int fd, unsigned long request, ...) {
    va_list list;
    va_start(list, request);
    auto* const a = static_cast<std::uint32_t*>(va_arg(list, void*));
    va_end(list);
    CHECK(fd == device);
    while (request == 0x40286440 && hold) std::this_thread::sleep_for(std::chrono::microseconds(100));
    std::lock_guard<std::mutex> l(m);
    ++calls;
    switch (request) {
    case 0xC0186442: { // create: size, flags, handle, pad, offset
        const std::uint64_t size = a[0];
        std::uint64_t taken = size, at;
        for (const auto& [h, b] : alive) taken += b.dont_need ? 0 : b.size;
        if (taken > memory) {
            errno = ENOMEM;
            return -1;
        }
        if (auto f = free_places.find(size); f != free_places.end()) {
            at = f->second;
            free_places.erase(f);
        } else {
            at = end_of_file;
            end_of_file += size;
            CHECK(ftruncate(device, off_t(end_of_file)) == 0);
        }
        std::uint32_t handle;
        if (!free_handles.empty()) {
            handle = *free_handles.begin();
            free_handles.erase(free_handles.begin());
        } else handle = next_handle++;
        alive[handle] = {at, size, next_name++};
        for (std::uint64_t n = 0; n < size; n += 4096)
            CHECK(pwrite(device, &alive[handle].name, 4, off_t(at + n)) == 4);
        a[2] = handle;
        return 0;
    }
    case 0xC0106443: { // map: handle, flags, offset
        CHECK(alive.count(a[0]));
        const std::uint64_t offset = alive[a[0]].offset + move_by;
        std::memcpy(a + 2, &offset, 8);
        return 0;
    }
    case 0xC00C6448: // madvise: handle, advice, retained
        CHECK(alive.count(a[0]));
        alive[a[0]].dont_need = a[1] == 1;
        a[2] = 1;
        return 0;
    case 0x40086409: { // close
        CHECK(alive.count(a[0]));
        const Bo b = alive[a[0]];
        alive.erase(a[0]);
        free_handles.insert(a[0]);
        free_places.emplace(b.size, b.offset);
        return 0;
    }
    case 0x40286440: { // submit: jobs, in_syncs, in_sync_count, out_sync, handles, handle_count, requirements
        if (!a[0]) return 77;
        std::uint64_t handles;
        std::memcpy(&handles, a + 6, 8);
        Job job{a[9] == 1, {}};
        const auto* h = reinterpret_cast<const std::uint32_t*>(std::uintptr_t(handles));
        for (std::uint32_t n = 0; n < a[8]; ++n) {
            CHECK(alive.count(h[n]));
            job.uses.insert(h[n]);
        }
        listed += a[8];
        queue.push_back(job);
        return 0;
    }
    case 0x40106441: { // wait: handle, pad, timeout
        CHECK(alive.count(a[0]));
        ++waits;
        for (const Job& j : queue)
            if (j.uses.count(a[0])) {
                errno = ETIMEDOUT;
                return -1;
            }
        return 0;
    }
    default: return 77;
    }
}
void* fake_mmap(void* at, std::size_t size, int protection, int flags, int fd, off_t offset) {
    static const auto real = [] {
        return reinterpret_cast<void* (*)(void*, std::size_t, int, int, int, off_t)>(+[](void* p, std::size_t n, int pr,
                                                                                         int f, int d, off_t o) {
            return reinterpret_cast<void*>(syscall(SYS_mmap, p, n, pr, f, d, o));
        });
    }();
    void* p = real(at, size, protection, flags, fd, offset);
    if (fd == device) {
        std::lock_guard<std::mutex> l(m);
        ++calls;
        ++maps;
        mappings[p] = size;
    }
    return p;
}
int fake_munmap(void* at, std::size_t size) {
    {
        std::lock_guard<std::mutex> l(m);
        ++calls;
        if (auto f = mappings.find(at); f != mappings.end()) {
            CHECK(f->second == size || parts);
            mappings.erase(f);
        }
    }
    return int(syscall(SYS_munmap, at, size));
}

struct Buffer {
    std::uint32_t handle = 0, name = 0;
    std::size_t size = 0;
    std::uint32_t* at = nullptr;
};
std::uint32_t name_of(std::uint32_t handle) {
    std::lock_guard<std::mutex> l(m);
    return alive.at(handle).name;
}
Buffer create(std::uint32_t size) {
    std::uint32_t a[6] = {size, 0, 0, 0, 0, 0};
    CHECK(ioctl(device, 0xC0186442, a) == 0);
    return {a[2], name_of(a[2]), size, nullptr};
}
void map(Buffer& b) {
    std::uint32_t a[4] = {b.handle, 0, 0, 0};
    CHECK(ioctl(device, 0xC0106443, a) == 0);
    std::uint64_t offset;
    std::memcpy(&offset, a + 2, 8);
    b.at = static_cast<std::uint32_t*>(mmap(nullptr, b.size, PROT_READ | PROT_WRITE, MAP_SHARED, device, off_t(offset)));
    CHECK(b.at != MAP_FAILED);
    CHECK(b.at[0] == b.name && b.at[(b.size - 4096) / 4] == b.name);
}
void unmap(Buffer& b) {
    CHECK(b.at[0] == b.name);
    CHECK(munmap(b.at, b.size) == 0);
    b.at = nullptr;
}
void advise(const Buffer& b, std::uint32_t advice) {
    std::uint32_t a[3] = {b.handle, advice, 9};
    CHECK(ioctl(device, 0xC00C6448, a) == 0 && a[2] == 1);
}
void close_buffer(const Buffer& b) {
    std::uint32_t a[2] = {b.handle, 0};
    CHECK(ioctl(device, 0x40086409, a) == 0);
}

// One thread's pictures.
void use(unsigned seed, int pictures) {
    std::mt19937 random(seed);
    std::deque<Buffer> store;
    std::vector<Buffer> in_use;
    for (int n = 0; n < pictures; ++n) {
        for (int k = 0; k < 20; ++k) {
            const std::uint32_t size = 4096u << random() % 6;
            Buffer b;
            for (auto s = store.begin(); s != store.end(); ++s)
                if (s->size == size) {
                    b = *s;
                    store.erase(s);
                    advise(b, 0);
                    break;
                }
            if (!b.handle) b = create(size);
            if (random() % 8) map(b);
            in_use.push_back(b);
        }
        while (in_use.size() > 30) {
            Buffer b = in_use[random() % 5];
            for (auto i = in_use.begin(); i != in_use.end(); ++i)
                if (i->handle == b.handle) {
                    in_use.erase(i);
                    break;
                }
            if (random() % 50 == 0) {
                // A shared one: closed at once, now and then before its mapping.
                const bool first = b.at && random() % 2;
                if (first) {
                    std::uint32_t* const at = b.at;
                    close_buffer(b);
                    CHECK(munmap(at, b.size) == 0);
                } else {
                    if (b.at) unmap(b);
                    close_buffer(b);
                }
                continue;
            }
            if (b.at) unmap(b);
            advise(b, 1);
            store.push_back(b);
        }
        while (store.size() > 25) {
            close_buffer(store.front());
            store.pop_front();
        }
    }
    for (Buffer& b : in_use) {
        if (b.at) unmap(b);
        close_buffer(b);
    }
    for (Buffer& b : store) close_buffer(b);
}

double run(bool keep) {
    driver_memory::keep(keep);
    calls = maps = 0;
    std::vector<std::thread> threads;
    for (unsigned n = 0; n < 3; ++n) threads.emplace_back(use, n + 1, 3000);
    for (auto& t : threads) t.join();
    CHECK(alive.empty());
    CHECK(mappings.empty());
    CHECK(driver_memory::stats().mapped == 0);
    return double(calls) / 9000;
}

int submit(bool fragment, const std::vector<std::uint32_t>& handles, std::uint32_t out_sync) {
    const std::uint64_t at = reinterpret_cast<std::uintptr_t>(handles.data());
    std::uint32_t a[10] = {1, 0, 0, 0, 0, out_sync, 0, 0, std::uint32_t(handles.size()), fragment ? 1u : 0u};
    std::memcpy(a + 6, &at, 8);
    return ioctl(device, 0x40286440, a);
}
// A question to the graphics device: it gets there only after the jobs before it.
void arrive() {
    std::uint32_t a[4] = {};
    ioctl(device, 0xC0086446, a);
}
bool idle(std::uint32_t handle) {
    std::uint32_t a[4] = {handle, 0, 0, 0};
    const int r = ioctl(device, 0x40106441, a);
    CHECK(r == 0 || errno == ETIMEDOUT);
    return r == 0;
}
// Passes as Mesa hands them over, and a chip that does the jobs of each kind in order. What the program is told of a
// buffer has to agree with all jobs the driver meant, whether or not the kernel's list was shorter.
void passes() {
    std::mt19937 random(5);
    std::uint32_t heap[6] = {128u << 20, 2 | 1, 0, 0, 0, 0};
    CHECK(ioctl(device, 0xC0186442, heap) == 0);
    std::vector<Buffer> all;
    for (int n = 0; n < 40; ++n) all.push_back(create(4096));
    const Buffer positions = create(4096);
    std::deque<Job> meant;
    std::uint64_t asked = 0, told_idle = 0, said = 0;
    waits = listed = 0;
    for (int n = 0; n < 20000; ++n) {
        const unsigned what = random() % 16;
        if (what < 2) {
            std::vector<std::uint32_t> list;
            for (const Buffer& b : all)
                if (random() % 4 == 0) list.push_back(b.handle);
            const bool draws = random() % 5, compute = random() % 10 == 0;
            if (draws && !compute) list.push_back(heap[2]);
            list.push_back(positions.handle);
            const std::set<std::uint32_t> uses(list.begin(), list.end());
            said += list.size();
            if (compute) {
                CHECK(submit(false, list, 7) == 0);
                arrive();
                CHECK(queue.back().uses == uses);
                meant.push_back({false, uses});
                continue;
            }
            if (draws) {
                CHECK(submit(false, list, 0) == 0);
                arrive();
                CHECK(queue.back().uses == (std::set<std::uint32_t>{heap[2], positions.handle}));
                meant.push_back({false, uses});
                said += list.size();
            }
            CHECK(submit(true, list, 7) == 0);
            arrive();
            CHECK(queue.back().uses == uses);
            meant.push_back({true, uses});
        } else if (what < 6) {
            // The oldest job of either kind, unless one before it shares a buffer with it (the kernel's fences).
            if (queue.empty()) continue;
            std::size_t at = 0;
            if (random() % 2) {
                while (at < queue.size() && queue[at].fragment == queue[0].fragment) ++at;
                if (at == queue.size()) at = 0;
            }
            for (std::size_t k = 0; k < at; ++k)
                for (const auto h : queue[k].uses)
                    if (queue[at].uses.count(h)) at = 0, k = at;
            queue.erase(queue.begin() + std::ptrdiff_t(at));
            meant.erase(meant.begin() + std::ptrdiff_t(at));
        } else {
            const std::uint32_t h = all[random() % all.size()].handle;
            bool busy = false;
            for (const Job& j : meant) busy |= j.uses.count(h) != 0;
            ++asked;
            const bool answer = idle(h);
            CHECK(answer == !busy);
            told_idle += answer;
        }
    }
    CHECK(waits < asked && listed < said * 6 / 10 + said / 10);
    std::printf("buffers listed: %llu of %llu; asked the kernel %llu times of %llu (%llu idle)\n",
                (unsigned long long)listed, (unsigned long long)said, (unsigned long long)waits,
                (unsigned long long)asked, (unsigned long long)told_idle);

    // One that is shared is always asked about.
    std::uint32_t prime[3] = {all[0].handle, 0, 0};
    ioctl(device, 0xC00C642D, prime);
    queue.clear();
    const auto before = waits;
    CHECK(idle(all[0].handle) && waits == before + 1);
    for (const Buffer& b : all) close_buffer(b);
    close_buffer(positions);
    std::uint32_t closed[2] = {heap[2], 0};
    CHECK(ioctl(device, 0x40086409, closed) == 0);
}

// The kernel is slow to take a job. The program goes on, and what depends on the job waits for it.
void slow_kernel() {
    Buffer a = create(4096), b = create(4096), c = create(4096);
    CHECK(submit(false, {a.handle, b.handle}, 7) == 0);
    arrive();
    queue.clear();
    hold = true;
    for (int n = 0; n < 5; ++n) CHECK(submit(n & 1, {a.handle, b.handle}, 7) == 0);
    CHECK(queue.empty());
    CHECK(!idle(a.handle) && queue.empty()); // known to be in use, without a wait
    Buffer d = create(4096);                 // these depend on nothing
    map(d);
    unmap(d);
    CHECK(idle(c.handle));
    const auto after = [](auto&& what) {
        hold = true;
        std::atomic<bool> done{false};
        std::thread t([&] {
            what();
            done = true;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(!done);
        hold = false;
        t.join();
    };
    after(arrive); // as a screen's request for the next picture
    CHECK(queue.size() == 5);
    for (int n = 0; n < 5; ++n) CHECK(queue[std::size_t(n)].fragment == (n & 1)); // in order
    hold = true;
    CHECK(submit(true, {a.handle}, 7) == 0);
    after([&] { close_buffer(a); }); // the job still finds its buffer
    CHECK(queue.size() == 6);
    hold = true;
    CHECK(submit(true, {b.handle}, 7) == 0);
    after([&] {
        std::uint32_t w[4] = {b.handle, 0, 1, 0};
        CHECK(ioctl(device, 0x40106441, w) == -1 && errno == ETIMEDOUT);
    });
    hold = true;
    CHECK(submit(true, {b.handle}, 7) == 0);
    after([&] {
        advise(b, 1);
        driver_memory::relief();
    });
    // A request that has nothing to do with graphics does not wait.
    hold = true;
    CHECK(submit(true, {c.handle}, 7) == 0);
    std::uint32_t other[4] = {};
    ioctl(device, 0x5401, other);
    hold = false;
    arrive();
    for (const Buffer& x : {b, c, d}) close_buffer(x);
    queue.clear();
    CHECK(driver_memory::stats().failed == 0);
}
} // namespace

int main() {
    device = memfd_create("device", 0);
    driver_memory::set_kernel({fake_ioctl, fake_mmap, fake_munmap});
    const double before = run(false);
    CHECK(driver_memory::stats().saved == 0);
    const double after = run(true);
    std::printf("kernel calls per picture: %.1f, now %.1f\n", before, after);
    CHECK(after < 0.35 * before);
    driver_memory::log(9000);

    // Everything else goes through.
    std::uint32_t other[10] = {};
    CHECK(ioctl(device, 0x40286440, other) == 77);

    passes();
    slow_kernel();

    // A mapping of only a part, and a second mapping of the same buffer, are not kept.
    Buffer b = create(1 << 16);
    map(b);
    Buffer twice = b;
    map(twice);
    CHECK(twice.at != b.at);
    unmap(twice);
    unmap(b);
    map(b);
    parts = true;
    CHECK(munmap(b.at, 4096) == 0);
    CHECK(munmap(b.at + 1024, b.size - 4096) == 0);
    parts = false;
    b.at = nullptr;
    map(b);
    unmap(b);

    // A handle that comes back for another buffer without a close that was seen.
    {
        std::lock_guard<std::mutex> l(m);
        alive.erase(b.handle);
        free_handles.insert(b.handle);
    }
    Buffer c = create(1 << 16);
    CHECK(c.handle == b.handle);
    map(c);
    unmap(c);
    close_buffer(c);
    CHECK(mappings.empty());

    // No memory for a new buffer until the kernel hears of those put aside.
    Buffer e = create(1 << 16), f = create(1 << 16);
    advise(e, 1);
    CHECK(!alive[e.handle].dont_need && driver_memory::stats().aside == e.size);
    memory = 2 << 16;
    Buffer g = create(1 << 16);
    CHECK(alive[e.handle].dont_need && !alive[f.handle].dont_need && driver_memory::stats().aside == 0);
    CHECK(driver_memory::stats().refused == 1);
    advise(e, 0);
    CHECK(!alive[e.handle].dont_need);
    memory = ~std::uint64_t{0};
    advise(f, 1);
    driver_memory::relief();
    CHECK(alive[f.handle].dont_need);
    for (const Buffer& x : {e, f, g}) close_buffer(x);

    // The kernel's answer changes: nothing is kept from there on.
    Buffer d = create(1 << 12);
    move_by = 0;
    bool stopped = false;
    for (int n = 0; n < 600 && !stopped; ++n) {
        std::uint32_t a[4] = {d.handle, 0, 0, 0};
        move_by = n ? 4096 : 0;
        CHECK(ioctl(device, 0xC0106443, a) == 0);
        std::uint64_t offset;
        std::memcpy(&offset, a + 2, 8);
        stopped = offset == alive[d.handle].offset + 4096;
    }
    CHECK(stopped);
    std::printf("driver memory: ok\n");
}
