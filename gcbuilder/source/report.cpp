#include "report.hpp"

#include "gcrt/frontend.hpp"
#include "gcrt/runtime.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <zlib.h>

namespace report {
namespace {

namespace fs = std::filesystem;
std::atomic<State> now{State::none};
std::mutex name_mutex;
std::string last_name;

using Bytes = std::vector<std::uint8_t>;

// The last bytes of a file, all of it when it is smaller.
Bytes read_end(const fs::path& path, long most) {
    Bytes bytes;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return bytes;
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f), take = size < most ? size : most;
    std::fseek(f, size - take, SEEK_SET);
    bytes.resize(std::size_t(take > 0 ? take : 0));
    bytes.resize(std::fread(bytes.data(), 1, bytes.size(), f));
    std::fclose(f);
    return bytes;
}

class Zip {
public:
    explicit Zip(const fs::path& path) : file_(std::fopen(path.c_str(), "wb")), good_(file_) {}
    bool add(const std::string& name, const Bytes& bytes) { return add(name, bytes.data(), bytes.size()); }
    // Packed piece by piece straight into the file: a report is often written when memory is nearly used up.
    bool add(const std::string& name, const std::uint8_t* bytes, std::size_t size) {
        return add(name, [&](std::uint8_t* to, std::size_t most) {
            const std::size_t take = std::min(size, most);
            if (take) std::memcpy(to, bytes, take);
            bytes += take, size -= take;
            return take;
        });
    }
    // The last bytes of a file.
    bool add_end(const std::string& name, const fs::path& path, long most) {
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return false;
        std::fseek(f, 0, SEEK_END);
        const long size = std::ftell(f);
        std::fseek(f, size > most ? size - most : 0, SEEK_SET);
        const bool any = add(name, [&](std::uint8_t* to, std::size_t room) {
            const std::size_t take = std::fread(to, 1, std::min(room, std::size_t(most)), f);
            most -= long(take);
            return take;
        });
        std::fclose(f);
        return any;
    }
    // next(to, most) gives the next bytes, 0 at the end. One that changes meanwhile is packed as it was read.
    bool add(const std::string& name, const std::function<std::size_t(std::uint8_t*, std::size_t)>& next) {
        if (!good_) return false;
        z_stream z{};
        if (deflateInit2(&z, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) return good_ = false;
        const std::size_t start = size_;
        write(Bytes(30, 0));
        write(Bytes(name.begin(), name.end()));
        Bytes in(256 * 1024), out(64 * 1024);
        unsigned long crc = crc32(0, nullptr, 0);
        for (bool last = false; !last && good_;) {
            const std::size_t got = next(in.data(), in.size());
            last = !got;
            crc = crc32(crc, in.data(), uInt(got));
            z.next_in = in.data(), z.avail_in = uInt(got);
            do {
                z.next_out = out.data(), z.avail_out = uInt(out.size());
                if (deflate(&z, last ? Z_FINISH : Z_NO_FLUSH) == Z_STREAM_ERROR) good_ = false;
                write(out.data(), out.size() - z.avail_out);
            } while (!z.avail_out && good_);
        }
        const std::size_t packed = z.total_out, whole = z.total_in;
        deflateEnd(&z);
        Bytes entry; // what the local header and the directory have in common
        put(entry, 20, 2), put(entry, 0, 2), put(entry, 8, 2), put(entry, 0, 2), put(entry, 0x21, 2);
        put(entry, crc, 4), put(entry, packed, 4), put(entry, whole, 4), put(entry, name.size(), 2), put(entry, 0, 2);
        put(directory_, 0x02014b50, 4), put(directory_, 20, 2);
        directory_.insert(directory_.end(), entry.begin(), entry.end());
        put(directory_, 0, 2), put(directory_, 0, 2), put(directory_, 0, 2), put(directory_, 0, 4), put(directory_, start, 4);
        directory_.insert(directory_.end(), name.begin(), name.end());
        Bytes head;
        put(head, 0x04034b50, 4);
        head.insert(head.end(), entry.begin(), entry.end());
        if (good_ && (std::fseek(file_, long(start), SEEK_SET) || std::fwrite(head.data(), 1, head.size(), file_) != head.size() ||
                      std::fseek(file_, 0, SEEK_END)))
            good_ = false;
        ++count_;
        return good_;
    }
    bool finish() {
        const std::size_t at = size_, length = directory_.size();
        put(directory_, 0x06054b50, 4), put(directory_, 0, 4), put(directory_, count_, 2), put(directory_, count_, 2);
        put(directory_, length, 4), put(directory_, at, 4), put(directory_, 0, 2);
        write(directory_);
        if (file_ && (std::fflush(file_) || fsync(fileno(file_)))) good_ = false;
        if (file_ && std::fclose(file_)) good_ = false;
        file_ = nullptr;
        return good_;
    }

private:
    static void put(Bytes& to, std::uint64_t value, int bytes) {
        for (int n = 0; n < bytes; ++n) to.push_back(std::uint8_t(value >> 8 * n));
    }
    void write(const Bytes& bytes) { write(bytes.data(), bytes.size()); }
    void write(const std::uint8_t* bytes, std::size_t size) {
        if (good_ && std::fwrite(bytes, 1, size, file_) != size) good_ = false;
        size_ += size;
    }
    FILE* file_;
    bool good_;
    std::size_t size_ = 0;
    unsigned count_ = 0;
    Bytes directory_;
};

bool pack(const fs::path& folder, const fs::path& work, const std::string& game_id) {
    std::error_code ec;
    fs::path to;
    for (int n = 1;; ++n)
        if (to = folder / ("report-" + game_id + "-" + std::to_string(n) + ".zip"); !fs::exists(to, ec)) break;
    std::fflush(stdout);
    if (const auto size = fs::file_size(work / "gx.trace", ec); ec || !size) return false;
    Zip zip(to);
    zip.add_end("gx.trace", work / "gx.trace", 512l << 20);
    if (const Bytes screen = read_end(work / "screen.ppm", 64l << 20); !screen.empty()) zip.add("screen.ppm", screen);
    zip.add("log.txt", read_end(folder / "log.txt", 200000));
    if (!zip.finish()) {
        fs::remove(to, ec);
        return false;
    }
    std::lock_guard<std::mutex> lock(name_mutex);
    last_name = to.filename().string();
    return true;
}

void run(const fs::path folder, const std::string game_id) {
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
    const fs::path work = folder / "report.tmp";
    std::error_code ec;
    while (gcrt::recording() == gcrt::Recording::running) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    now = State::packing;
    // The picture is taken where the frames are shown, a little behind the recording.
    for (int n = 0; n < 50 && !fs::exists(work / "screen.ppm", ec); ++n) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const bool good = gcrt::recording() == gcrt::Recording::written && pack(folder, work, game_id);
    fs::remove_all(work, ec);
    std::printf("Report: %s\n", good ? name().c_str() : "could not be saved");
    now = good ? State::saved : State::failed;
}

}

bool start(const std::string& folder, const std::string& game_id) {
    if (now == State::recording || now == State::packing) return false;
    const fs::path work = fs::path(folder) / "report.tmp";
    std::error_code ec;
    fs::create_directories(work, ec);
    if (!gcrt::record_frames(work.string(), 12, "ReCube " + game_id)) {
        now = State::failed;
        return false;
    }
    now = State::recording;
    std::thread(run, fs::path(folder), game_id).detach();
    return true;
}
void save_stuck(const std::string& folder, const std::string& game_id, const std::string& state, bool wait) {
    // Few games use virtual memory; it can hold a program of its own.
    const std::uint8_t* const paged = gcrt::host(gcrt::kPagedBase);
    std::size_t paged_used = gcrt::wii() ? 0 : gcrt::kPagedSize;
    while (paged_used && !paged[paged_used - 1]) --paged_used;
    std::thread writer([folder = fs::path(folder), game_id, state = Bytes(state.begin(), state.end()),
                 paged, paged_used] {
        static std::mutex one; // a game that hangs may crash while the file of that is written
        std::lock_guard<std::mutex> lock(one);
        setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
        std::error_code ec;
        const fs::path to = folder / ("stuck-" + game_id + ".zip"), part = folder / "stuck.tmp";
        std::fflush(stdout);
        Zip zip(part);
        zip.add("state.txt", state);
        zip.add("log.txt", read_end(folder / "log.txt", 200000));
        if (paged_used) zip.add("paged.bin", paged, paged_used); // from 0x7E000000; early, in case the file is cut short on its way
        zip.add("ram.bin", gcrt::phys(0), gcrt::kRamSize);
        zip.add("aram.bin", gcrt::aram(), 16u << 20);
        const bool good = zip.finish();
        if (good) fs::rename(part, to, ec);
        if (!good || ec) fs::remove(part, ec);
        std::printf("Stuck: %s\n", good ? to.filename().c_str() : "no report, the card may be full");
        std::fflush(stdout);
    });
    if (wait) writer.join();
    else writer.detach();
}
State state() { return now; }
std::string name() {
    std::lock_guard<std::mutex> lock(name_mutex);
    return last_name;
}

}
