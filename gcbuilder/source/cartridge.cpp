#include "cartridge.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <zlib.h>

extern char** environ;

namespace cartridge {
namespace {

namespace fs = std::filesystem;
std::vector<std::string> rom_folders;
std::string save_folder, backup_folder;
constexpr std::size_t kMostRom = 32 << 20, kSaveFile = 128 << 10, kBackups = 5;

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
bool read_file(const std::string& path, std::vector<std::uint8_t>& bytes, std::size_t most) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    bool ok = !ec && size <= most;
    if (ok) {
        bytes.resize(std::size_t(size));
        ok = std::fread(bytes.data(), 1, bytes.size(), f) == bytes.size();
    }
    std::fclose(f);
    return ok;
}
bool write_file(const std::string& path, const std::vector<std::uint8_t>& bytes) {
    const int f = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (f < 0) return false;
    std::size_t done = 0;
    while (done < bytes.size()) {
        const ssize_t n = ::write(f, bytes.data() + done, bytes.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += std::size_t(n);
    }
    const bool ok = done == bytes.size() && fsync(f) == 0;
    return close(f) == 0 && ok;
}
unsigned word(const std::vector<std::uint8_t>& b, std::size_t at, int bytes) {
    unsigned v = 0;
    for (int n = 0; n < bytes; ++n) v |= unsigned(b[at + std::size_t(n)]) << 8 * n;
    return v;
}
bool part(FILE* f, long at, std::size_t size, std::vector<std::uint8_t>& bytes) {
    bytes.resize(size);
    return std::fseek(f, at, SEEK_SET) == 0 && std::fread(bytes.data(), 1, size, f) == size;
}
bool unzip(FILE* f, std::vector<std::uint8_t>& rom, std::string& error) {
    error = "this zip file is damaged";
    if (std::fseek(f, 0, SEEK_END)) return false;
    const long length = std::ftell(f), tail = std::min(length, 65557L);
    std::vector<std::uint8_t> end, list, head, packed;
    if (tail < 22 || !part(f, length - tail, std::size_t(tail), end)) return false;
    std::size_t at = end.size() - 22;
    while (std::memcmp(&end[at], "PK\5\6", 4))
        if (!at--) return false;
    const unsigned list_size = word(end, at + 12, 4), list_at = word(end, at + 16, 4);
    if (list_size > std::size_t(length) || !part(f, long(list_at), list_size, list)) return false;
    for (at = 0; at + 46 <= list.size() && !std::memcmp(&list[at], "PK\1\2", 4);) {
        const unsigned name = word(list, at + 28, 2), method = word(list, at + 10, 2), crc = word(list, at + 16, 4),
                       from = word(list, at + 20, 4), to = word(list, at + 24, 4), where = word(list, at + 42, 4);
        if (at + 46 + name > list.size()) return false;
        const bool wanted = lower(std::string(list.begin() + long(at + 46), list.begin() + long(at + 46 + name))).ends_with(".gba");
        at += 46 + name + word(list, at + 30, 2) + word(list, at + 32, 2);
        if (!wanted) continue;
        if (to > kMostRom || from > std::size_t(length) || !part(f, long(where), 30, head) || std::memcmp(head.data(), "PK\3\4", 4) ||
            !part(f, long(where) + 30 + long(word(head, 26, 2)) + long(word(head, 28, 2)), from, packed))
            return false;
        if (method == 0) {
            rom = std::move(packed);
        } else if (method == 8) {
            rom.resize(to);
            z_stream z{};
            if (inflateInit2(&z, -15) != Z_OK) return false;
            z.next_in = packed.data();
            z.avail_in = from;
            z.next_out = rom.data();
            z.avail_out = to;
            const int result = inflate(&z, Z_FINISH);
            inflateEnd(&z);
            if (result != Z_STREAM_END || z.total_out != to) return false;
        } else {
            error = "this kind of zip file can't be read";
            return false;
        }
        return rom.size() == to && crc32(0, rom.data(), to) == crc;
    }
    error = "there is no .gba file in this zip";
    return false;
}

}

void set_folders(std::vector<std::string> roms, std::string saves, std::string backups) {
    rom_folders = std::move(roms);
    save_folder = std::move(saves);
    backup_folder = std::move(backups);
}

std::string name_of(const std::string& path) { return fs::path(path).stem().string(); }

std::vector<Game> find() {
    std::vector<Game> games;
    for (const std::string& root : rom_folders) {
        std::error_code ec;
        fs::recursive_directory_iterator at(root, fs::directory_options::follow_directory_symlink | fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && at != end; at.increment(ec)) {
            const fs::path& p = at->path();
            std::error_code gone;
            if (p.filename().string().starts_with(".") || at.depth() > 4) {
                if (at->is_directory(gone)) at.disable_recursion_pending();
                continue;
            }
            const std::string kind = lower(p.extension().string());
            if ((kind == ".gba" || kind == ".zip") && at->is_regular_file(gone)) games.push_back({p.stem().string(), p.string()});
        }
    }
    std::sort(games.begin(), games.end(), [](const Game& a, const Game& b) {
        const std::string x = lower(a.name), y = lower(b.name);
        return x != y ? x < y : a.path < b.path;
    });
    return games;
}

bool read_rom(const std::string& path, std::vector<std::uint8_t>& rom, std::string& error) {
    rom.clear();
    if (lower(path).ends_with(".zip")) {
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return error = "the file is gone", false;
        const bool ok = unzip(f, rom, error);
        std::fclose(f);
        if (!ok) return false;
    } else if (!read_file(path, rom, kMostRom)) {
        return error = access(path.c_str(), F_OK) ? "the file is gone" : "the file can't be read, or is too large", false;
    }
    // Every cartridge has this byte in its header, or the console would not start it.
    if (rom.size() < 0x200 || rom[0xb2] != 0x96) return error = "this is no Game Boy Advance game", false;
    return true;
}

std::vector<std::uint8_t> Save::open(const std::string& rom_path) {
    path_ = save_folder + "/" + name_of(rom_path) + ".srm";
    file_.clear();
    kept_ = false;
    // BananaOS's own script brings over a save from before it kept them all in one folder.
    constexpr const char* kSeed = "/usr/libexec/banana/gba-seed";
    if (access(path_.c_str(), F_OK) && !access(kSeed, X_OK)) {
        std::string rom = rom_path;
        char* const args[] = {const_cast<char*>(kSeed), rom.data(), nullptr};
        pid_t child;
        if (!posix_spawn(&child, kSeed, nullptr, nullptr, args, environ))
            while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
    }
    if (!read_file(path_, file_, 1 << 20)) {
        file_.clear();
        // One that is there but can't be read is never written over.
        if (!access(path_.c_str(), F_OK)) {
            std::printf("GBA: the save %s can't be read, so nothing will be saved\n", path_.c_str());
            path_.clear();
        }
    }
    return file_;
}

bool Save::write(const std::vector<std::uint8_t>& data) {
    if (path_.empty() || data.empty()) return false;
    std::vector<std::uint8_t> file = file_;
    file.resize(std::max({file.size(), data.size(), kSaveFile}), 0xff);
    std::copy(data.begin(), data.end(), file.begin());
    if (file == file_) return true;
    std::error_code ec;
    if (!kept_ && !file_.empty()) {
        fs::create_directories(backup_folder, ec);
        char stamp[32];
        const std::time_t now = std::time(nullptr);
        std::tm local{};
        localtime_r(&now, &local);
        std::strftime(stamp, sizeof stamp, " %Y-%m-%d %H-%M-%S.srm", &local);
        const std::string name = fs::path(path_).stem().string();
        if (!write_file(backup_folder + "/" + name + stamp, file_)) std::printf("GBA: no backup of the save could be made\n");
        std::vector<fs::path> old;
        for (const auto& f : fs::directory_iterator(backup_folder, ec)) {
            const std::string n = f.path().filename().string();
            if (n.starts_with(name) && n.size() == name.size() + std::strlen(stamp)) old.push_back(f.path());
        }
        std::sort(old.begin(), old.end());
        for (std::size_t n = 0; n + kBackups < old.size(); ++n) fs::remove(old[n], ec);
    }
    kept_ = true;
    fs::create_directories(save_folder, ec);
    const std::string temp = path_ + ".recube." + std::to_string(getpid()) + ".tmp";
    if (!write_file(temp, file) || std::rename(temp.c_str(), path_.c_str())) {
        unlink(temp.c_str());
        std::printf("GBA: the save %s could not be written\n", path_.c_str());
        return false;
    }
    if (const int d = ::open(save_folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); d >= 0) {
        fsync(d);
        close(d);
    }
    file_ = std::move(file);
    std::printf("GBA: saved\n");
    return true;
}

}
