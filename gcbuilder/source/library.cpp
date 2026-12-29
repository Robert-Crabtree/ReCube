#include "library.hpp"

#include <starlet/disc/fst.hpp>
#include <starlet/disc/image.hpp>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <memory>
#include <sys/statvfs.h>
#include <unistd.h>
#include <utility>

namespace library {
namespace fs = std::filesystem;
namespace disc = starlet::disc;
namespace {

constexpr std::uint64_t kBlock = 0x10000, kCisoHeader = 0x8000, kDisc = 1459978240;
constexpr std::size_t kCisoBlocks = kCisoHeader - 8;

std::uint32_t be32(const std::uint8_t* p) {
    return std::uint32_t{p[0]} << 24 | std::uint32_t{p[1]} << 16 | std::uint32_t{p[2]} << 8 | p[3];
}
std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
bool ends_with(const std::string& s, const char* end) {
    const std::size_t n = std::strlen(end);
    return s.size() >= n && !s.compare(s.size() - n, n, end);
}

// A disc file's name without its extension, or "" for any other file.
std::string game_name(const std::string& file) {
    for (const char* e : {".nkit.iso", ".nkit.gcz", ".iso", ".gcm", ".ciso", ".gcz", ".rvz", ".wia", ".wbfs", ".tgc"})
        if (ends_with(lower(file), e)) return file.substr(0, file.size() - std::strlen(e));
    return "";
}

struct Failure {
    std::string why;
};
[[noreturn]] void fail(const std::string& what) {
    throw Failure{errno ? what + " (" + std::strerror(errno) + ")" : what};
}

// The blocks that hold the disc's header, program, file table or files. The rest is padding.
std::vector<bool> used_blocks(disc::DiscImage& image) {
    disc::GameVolume volume(image);
    std::vector<bool> used(static_cast<std::size_t>((std::max(image.size(), kDisc) + kBlock - 1) / kBlock));
    const auto mark = [&](std::uint64_t from, std::uint64_t bytes) {
        for (std::uint64_t b = from / kBlock; bytes && b <= (from + bytes - 1) / kBlock && b < used.size(); ++b)
            used[static_cast<std::size_t>(b)] = true;
    };
    std::uint8_t loader[0x20];
    volume.read(0x2440, loader, sizeof loader);
    mark(0, 0x2460 + std::uint64_t{be32(loader + 0x14)} + be32(loader + 0x18));
    const auto boot = volume.boot();
    mark(be32(&boot[0x420]), volume.main_dol().size());
    const auto table = volume.fst();
    mark(be32(&boot[0x424]), table.size());
    // Read by hand: FileTable refuses some names a real disc may have.
    const std::uint64_t entries = table.size() >= 12 ? be32(&table[8]) : 0;
    if (!entries || entries * 12 > table.size()) throw disc::DiscError("damaged game file table");
    for (std::size_t i = 1; i < entries; ++i)
        if (!table[i * 12]) mark(be32(&table[i * 12 + 4]), be32(&table[i * 12 + 8]));
    return used;
}

std::uint64_t block_bytes(const disc::DiscImage& image, std::uint64_t n) {
    return n * kBlock >= image.size() ? 0 : std::min(kBlock, image.size() - n * kBlock);
}

// The filler Nintendo's mastering tool puts between files, for one 0x8000-byte sector.
constexpr std::size_t kSector = 0x8000;
void filler(const std::vector<std::uint8_t>& head, std::uint32_t sector, std::uint8_t* out) {
    const auto id = [&](int i) { return std::uint32_t{head[std::size_t(i)]}; };
    std::uint32_t n = (id(2) << 24 | id(1) << 16 | ((id(3) + id(2)) & 0xff) << 8 | ((id(0) + id(1)) & 0xff)) ^ id(6);
    n = (n * 0x260BCD5u) ^ (sector * 0x1EF29123u);
    std::uint32_t words[17];
    for (std::uint32_t& w : words) {
        w = 0;
        for (int i = 0; i < 32; ++i) {
            n = n * 0x5D588B65u + 1;
            w = w >> 1 | (n & 0x80000000u);
        }
    }
    words[16] ^= words[0] >> 9 ^ words[16] << 23;
    std::uint8_t seed[sizeof words];
    for (std::size_t i = 0; i < sizeof seed; ++i) seed[i] = static_cast<std::uint8_t>(words[i / 4] >> (24 - 8 * (i % 4)));
    disc::JunkGenerator(seed).generate(out, kSector);
}
// Nothing but zeros, 0xFF (some tools blank padding with it) and filler. at: where on the disc, a multiple of kSector.
bool is_padding(const std::vector<std::uint8_t>& head, std::uint64_t at, const std::uint8_t* data, std::size_t size) {
    constexpr std::size_t kPiece = 32;
    std::vector<std::uint8_t> expected;
    for (std::size_t from = 0; from < size; from += kSector) {
        bool generated = false;
        for (std::size_t o = from; o < std::min(size, from + kSector); o += kPiece) {
            const std::uint8_t *p = data + o, *end = data + std::min(size, o + kPiece);
            if ((*p == 0 || *p == 0xff) && std::all_of(p, end, [&](std::uint8_t v) { return v == *p; })) continue;
            if (!std::exchange(generated, true)) {
                expected.resize(kSector);
                filler(head, static_cast<std::uint32_t>((at + from) / kSector), expected.data());
            }
            if (std::memcmp(p, &expected[o - from], static_cast<std::size_t>(end - p))) return false;
        }
    }
    return true;
}

class Output {
public:
    explicit Output(const std::string& path) : fd_(::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644)) {
        if (fd_ < 0) fail("Cannot write to the card");
    }
    ~Output() {
        if (fd_ >= 0) ::close(fd_);
    }
    void write(const std::uint8_t* data, std::size_t size) {
        while (size) {
            const auto n = ::write(fd_, data, size);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) fail("Cannot write to the card");
            data += n;
            size -= static_cast<std::size_t>(n);
        }
    }
    void rewind() {
        if (::lseek(fd_, 0, SEEK_SET) != 0) fail("Cannot write to the card");
    }
    // Onto the card, and out of memory so that a check reads the card.
    void finish() {
        if (::fsync(fd_)) fail("Cannot write to the card");
        ::posix_fadvise(fd_, 0, 0, POSIX_FADV_DONTNEED);
        const int fd = std::exchange(fd_, -1);
        if (::close(fd)) fail("Cannot write to the card");
    }

private:
    int fd_;
};

void stop_if_cancelled(const Job& job) {
    if (job.cancel) throw Failure{"Stopped."};
}

void copy_file(const std::string& from, const std::string& to, Job& job, double start, double end) {
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> in(std::fopen(from.c_str(), "rb"), std::fclose);
    if (!in) fail("Cannot read the ROM");
    const double total = std::max(1.0, double(fs::file_size(from)));
    std::vector<std::uint8_t> a(1 << 20), b(1 << 20);
    const double middle = start + (end - start) * .6;
    std::uint64_t done = 0;
    job.stage = "Copying the game's data";
    {
        Output out(to);
        while (const std::size_t n = std::fread(a.data(), 1, a.size(), in.get())) {
            stop_if_cancelled(job);
            out.write(a.data(), n);
            job.progress = start + (middle - start) * double(done += n) / total;
        }
        if (std::ferror(in.get())) fail("Cannot read the ROM");
        out.finish();
    }
    job.stage = "Checking the copy";
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> copy(std::fopen(to.c_str(), "rb"), std::fclose);
    if (!copy) fail("Cannot read the copy back");
    std::rewind(in.get());
    done = 0;
    for (;;) {
        stop_if_cancelled(job);
        const std::size_t n = std::fread(a.data(), 1, a.size(), in.get());
        const std::size_t m = std::fread(b.data(), 1, b.size(), copy.get());
        errno = 0;
        if (n != m || std::memcmp(a.data(), b.data(), n)) fail("The copy does not match the ROM; the card may be failing");
        if (!n) break;
        job.progress = middle + (end - middle) * double(done += n) / total;
    }
}

void shrink(const std::string& from, const std::string& to, Job& job, double start, double end) {
    const auto image = disc::open_disc_image(from);
    std::vector<bool> used = used_blocks(*image);
    if (used.size() > kCisoBlocks) throw Failure{"The disc is too large."};
    double total = double(used.size());
    std::vector<std::uint8_t> head(8);
    image->read(0, head.data(), head.size());
    std::size_t extra = 0;
    const double middle = start + (end - start) * .6;
    std::vector<std::uint8_t> header(kCisoHeader), a(kBlock), b(kBlock);
    std::memcpy(header.data(), "CISO", 4);
    for (int i = 0; i < 4; ++i) header[4 + std::size_t(i)] = static_cast<std::uint8_t>(kBlock >> (8 * i));
    double done = 0;
    job.stage = "Copying the game's data";
    {
        Output out(to);
        out.write(header.data(), header.size());
        for (std::size_t n = 0; n < used.size(); ++n) {
            const auto bytes = static_cast<std::size_t>(block_bytes(*image, n));
            job.progress = start + (middle - start) * ++done / total;
            if (!bytes) continue;
            stop_if_cancelled(job);
            image->read(n * kBlock, a.data(), bytes);
            // A few games read places that are in no file. Whatever is not surely padding stays.
            if (!used[n]) {
                if (is_padding(head, n * kBlock, a.data(), bytes)) continue;
                used[n] = true;
                ++extra;
            }
            std::fill(a.begin() + static_cast<std::ptrdiff_t>(bytes), a.end(), std::uint8_t{0});
            if (std::all_of(a.begin(), a.end(), [](std::uint8_t v) { return !v; })) continue;
            header[8 + n] = 1;
            out.write(a.data(), a.size());
        }
        out.rewind();
        out.write(header.data(), header.size());
        out.finish();
    }
    std::printf("Shrunk copy: %zu blocks of 64 KB outside the game's files kept, the rest is padding\n", extra);
    job.stage = "Checking the copy";
    const auto copy = disc::open_disc_image(to);
    done = 0;
    total = std::max<double>(1, double(std::count(used.begin(), used.end(), true)));
    for (std::size_t n = 0; n < used.size(); ++n) {
        const auto bytes = static_cast<std::size_t>(block_bytes(*image, n));
        if (!used[n] || !bytes) continue;
        stop_if_cancelled(job);
        image->read(n * kBlock, a.data(), bytes);
        copy->read(n * kBlock, b.data(), bytes);
        errno = 0;
        if (std::memcmp(a.data(), b.data(), bytes)) fail("The copy does not match the ROM; the card may be failing");
        job.progress = middle + (end - middle) * ++done / total;
    }
}

std::vector<std::uint8_t> banner_file(const std::string& path) {
    try {
        const auto image = disc::open_disc_image(path);
        disc::GameVolume volume(*image);
        const disc::FileTable table(volume.fst(), volume.shift());
        const auto at = table.resolve("/opening.bnr");
        if (!at || table.entry(*at).directory || table.entry(*at).length < 0x1960) return {};
        std::vector<std::uint8_t> bytes(0x1960);
        volume.read(table.entry(*at).offset, bytes.data(), bytes.size());
        return bytes;
    } catch (const disc::DiscError&) {
        return {};
    }
}

std::string plain_text(const std::uint8_t* p, std::size_t size) {
    std::string s(reinterpret_cast<const char*>(p), strnlen(reinterpret_cast<const char*>(p), size));
    for (char& c : s) {
        if (c == '\n' || c == '\r') c = ' ';
        if (c < 32 || c > 126) return ""; // the app's font has English letters only
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

Banner parse_banner(const std::vector<std::uint8_t>& bytes) {
    Banner b;
    if (bytes.size() < 0x1960 || (std::memcmp(bytes.data(), "BNR1", 4) && std::memcmp(bytes.data(), "BNR2", 4))) return b;
    b.pixels.resize(96 * 32);
    const std::uint8_t* p = &bytes[0x20]; // RGB5A3, in 4x4 tiles
    for (int ty = 0; ty < 32; ty += 4)
        for (int tx = 0; tx < 96; tx += 4)
            for (int i = 0; i < 16; ++i, p += 2) {
                const unsigned v = unsigned(p[0]) << 8 | p[1];
                unsigned red, green, blue, alpha = 255;
                if (v & 0x8000) {
                    red = (v >> 10 & 31) * 255 / 31;
                    green = (v >> 5 & 31) * 255 / 31;
                    blue = (v & 31) * 255 / 31;
                } else {
                    alpha = (v >> 12 & 7) * 255 / 7;
                    red = (v >> 8 & 15) * 17 * alpha / 255;
                    green = (v >> 4 & 15) * 17 * alpha / 255;
                    blue = (v & 15) * 17 * alpha / 255;
                }
                b.pixels[std::size_t(ty + i / 4) * 96 + std::size_t(tx + i % 4)] = red << 16 | green << 8 | blue;
            }
    b.title = plain_text(&bytes[0x1860], 0x40);
    if (b.title.empty()) b.title = plain_text(&bytes[0x1820], 0x20);
    b.maker = plain_text(&bytes[0x18a0], 0x40);
    return b;
}

std::string read_text(const fs::path& path) {
    std::string s;
    if (std::FILE* f = std::fopen(path.c_str(), "rb")) {
        char buffer[4096];
        while (const std::size_t n = std::fread(buffer, 1, sizeof buffer, f)) s.append(buffer, n);
        std::fclose(f);
    }
    return s;
}
std::string value_of(const std::string& text, const std::string& key) {
    const std::size_t at = ("\n" + text).find("\n" + key + "=");
    if (at == std::string::npos) return "";
    const std::size_t from = at + key.size() + 1;
    return text.substr(from, text.find('\n', from) - from);
}

fs::path recomps_folder(const fs::path& root) { return root / "recomps"; }

}

std::vector<Rom> find_roms(const std::vector<std::string>& roots) {
    std::vector<Rom> roms;
    for (const std::string& root : roots) {
        std::error_code ec;
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            const std::string file = it->path().filename().string();
            std::error_code ignored;
            if (it->is_directory(ignored)) {
                if (it.depth() >= 3 || file[0] == '.' || (it.depth() == 0 && lower(file) == "recomps"))
                    it.disable_recursion_pending();
                continue;
            }
            Rom rom;
            rom.root = root;
            rom.name = game_name(file);
            if (rom.name.empty() || file[0] == '.') continue;
            rom.path = it->path().string();
            rom.file_bytes = it->file_size(ignored);
            try {
                const auto image = disc::open_disc_image(rom.path);
                std::uint8_t head[0x20];
                image->read(0, head, sizeof head);
                for (int i = 0; i < 6; ++i) rom.id += std::isalnum(head[i]) ? static_cast<char>(head[i]) : '_';
                if (head[6]) rom.id += "-" + std::to_string(head[6] + 1);
                if (be32(head + 0x1c) != 0xc2339f3d) rom.problem = "This is not a GameCube game.";
            } catch (const std::exception& e) {
                const std::string low = lower(file);
                rom.problem = ends_with(low, ".wbfs") || ends_with(low, ".tgc")
                                  ? "This file type can't be read yet. Convert it to RVZ or ISO with Dolphin."
                                  : std::string("Can't be read: ") + e.what();
            }
            // Another game with the same file name keeps its recomp, which may hold the only copy of its data.
            fs::path folder = recomps_folder(root) / rom.name;
            const std::string there = value_of(read_text(folder / "recomp.ini"), "id");
            if (!there.empty() && there != rom.id) folder += " [" + rom.id + "]";
            rom.recomp = folder.string();
            rom.recomped = fs::exists(folder / "recomp.ini", ignored);
            roms.push_back(std::move(rom));
        }
    }
    std::sort(roms.begin(), roms.end(), [](const Rom& a, const Rom& b) { return lower(a.name) < lower(b.name); });
    return roms;
}

std::vector<Recomp> find_recomps(const std::vector<std::string>& roots) {
    std::vector<Recomp> recomps;
    for (const std::string& root : roots) {
        std::error_code ec;
        std::vector<fs::path> replaced; // a power cut came between the old recomp and its new version
        for (fs::directory_iterator it(recomps_folder(root), ec), end; !ec && it != end; it.increment(ec))
            if (ends_with(it->path().string(), ".old.part")) replaced.push_back(it->path());
        for (const fs::path& p : replaced) {
            const fs::path name = p.parent_path() / p.stem().stem();
            if (!fs::exists(name, ec)) fs::rename(p, name, ec);
        }
        ec.clear();
        for (fs::directory_iterator it(recomps_folder(root), ec), end; !ec && it != end; it.increment(ec)) {
            const std::string text = read_text(it->path() / "recomp.ini");
            if (text.empty() || ends_with(it->path().string(), ".part")) continue;
            Recomp r;
            r.folder = it->path().string();
            r.name = it->path().filename().string();
            r.id = value_of(text, "id");
            const std::string data = value_of(text, "disc");
            r.own_data = data.find('/') == std::string::npos;
            r.disc = (it->path() / data).lexically_normal().string();
            std::error_code missing;
            const std::uint64_t bytes = fs::file_size(r.disc, missing);
            r.data_bytes = missing ? 0 : bytes;
            const std::string banner = read_text(it->path() / "opening.bnr");
            r.banner = parse_banner({banner.begin(), banner.end()});
            recomps.push_back(std::move(r));
        }
    }
    std::sort(recomps.begin(), recomps.end(),
              [](const Recomp& a, const Recomp& b) { return lower(a.name) < lower(b.name); });
    return recomps;
}

Banner read_banner(const std::string& path) { return parse_banner(banner_file(path)); }

std::uint64_t shrunk_bytes(const std::string& path) {
    try {
        const auto image = disc::open_disc_image(path);
        const std::vector<bool> used = used_blocks(*image);
        return kCisoHeader + kBlock * static_cast<std::uint64_t>(std::count(used.begin(), used.end(), true));
    } catch (const disc::DiscError&) {
        return 0;
    }
}

namespace {
// Shrinking a compressed ROM would make it larger.
bool worth_shrinking(const Rom& rom, std::uint64_t shrunk) { return shrunk && shrunk < rom.file_bytes; }
}

std::uint64_t needed_bytes(const Rom& rom, const Options& o, std::uint64_t shrunk) {
    constexpr std::uint64_t code = 48u << 20; // the translation and the shaders the game builds up
    if (o.data == Data::shrunk && worth_shrinking(rom, shrunk)) return shrunk + code;
    return code + (o.keep_rom && o.data != Data::rom ? rom.file_bytes : 0);
}

std::uint64_t free_bytes(const std::string& path) {
    struct statvfs s{};
    return statvfs(path.c_str(), &s) ? 0 : std::uint64_t{s.f_bavail} * s.f_frsize;
}

bool make_recomp(const Rom& rom, const Options& o, const Translate& translate, Job& job, std::string& folder,
                 std::string& note, std::string& error) {
    const fs::path done = rom.recomp, part = rom.recomp + ".part", old = rom.recomp + ".old.part";
    bool swapped = false;
    try {
        errno = 0;
        const std::uint64_t shrunk = shrunk_bytes(rom.path);
        if (free_bytes(fs::path(rom.path).parent_path().string()) < needed_bytes(rom, o, shrunk))
            throw Failure{"There is not enough free space on the card."};
        // Left by a power cut. Neither holds the only copy of a game: the ROM moves last.
        fs::remove_all(part);
        fs::remove_all(old);
        fs::create_directories(part);

        const bool shrinking = o.data == Data::shrunk && worth_shrinking(rom, shrunk);
        const bool copying = shrinking || (o.data != Data::rom && o.keep_rom);
        const bool moving = o.data != Data::rom && !copying; // the ROM file itself becomes the recomp's data
        job.stage = "Recompiling the game's code";
        const double code_share = copying ? .15 : 1;
        std::string why;
        if (!translate(rom.path, part.string(), [&](double f) { job.progress = f * code_share; }, why))
            throw Failure{"This game's code can't be recomped yet: " + why};
        stop_if_cancelled(job);

        const std::string file = fs::path(rom.path).filename().string();
        std::string data = shrinking ? "game.ciso" : "game" + file.substr(rom.name.size());
        if (shrinking) shrink(rom.path, (part / data).string(), job, code_share, 1);
        else if (copying) copy_file(rom.path, (part / data).string(), job, code_share, 1);
        else if (!moving) data = fs::path(rom.path).lexically_relative(done).string();

        const std::vector<std::uint8_t> banner = banner_file(rom.path);
        if (!banner.empty()) {
            Output out((part / "opening.bnr").string());
            out.write(banner.data(), banner.size());
            out.finish();
        }
        {
            const std::string text = "id=" + rom.id + "\ndisc=" + data + "\n";
            Output out((part / "recomp.ini").string());
            out.write(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
            out.finish();
        }
        job.stage = "Finishing";
        stop_if_cancelled(job);
        if (fs::exists(done)) fs::rename(done, old);
        fs::rename(part, done);
        swapped = true;
        if (moving) fs::rename(rom.path, done / data);
        ::sync();
        std::error_code ec;
        fs::remove_all(old, ec);
        if (shrinking && !o.keep_rom && (!fs::remove(rom.path, ec) || ec))
            note = "The ROM file could not be deleted: " + ec.message();
        folder = done.string();
        job.progress = 1;
        return true;
    } catch (const Failure& f) {
        error = f.why;
    } catch (const std::exception& e) {
        error = e.what();
    }
    std::error_code ec;
    if (swapped) fs::remove_all(done, ec);
    fs::remove_all(part, ec);
    if (!fs::exists(done, ec) && fs::exists(old, ec)) fs::rename(old, done, ec);
    return false;
}

}
