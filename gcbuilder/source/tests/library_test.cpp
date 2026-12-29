// The library on homemade discs: every format reads the same, and what happens to the ROM. Usage: library_test FOLDER.
#include "../library.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <starlet/disc/image.hpp>
#include <starlet/disc/fst.hpp>
namespace fs = std::filesystem;
using namespace library;
static int failures;
static void check(bool ok, const std::string& what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str()); failures += !ok; }
static bool translated = true;
static bool translate(const std::string&, const std::string& folder, const std::function<void(double)>& p, std::string& error) {
    p(1); if (!translated) { error = "test"; return false; }
    std::ofstream(folder + "/X.gcbe") << "code"; return true;
}
static std::string bytes(const std::string& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static bool same_files(const std::string& a, const std::string& b) {
    auto x = starlet::disc::open_disc_image(a), y = starlet::disc::open_disc_image(b);
    starlet::disc::GameVolume v(*x), w(*y);
    if (v.fst() != w.fst() || v.boot() != w.boot() || v.main_dol() != w.main_dol()) return false;
    starlet::disc::FileTable t(v.fst(), 0);
    for (unsigned i = 1; i < t.size(); ++i) {
        std::string p(t.entry(i).length, 0), q(p); v.read(t.entry(i).offset, p.data(), p.size()); w.read(t.entry(i).offset, q.data(), q.size());
        if (p != q) return false;
    }
    return true;
}
int main(int, char** argv) {
    const std::string root = argv[1];
    const auto find = [&](const std::string& name) { for (auto& r : find_roms({root})) if (r.name == name) return r; std::printf("no %s\n", name.c_str()); std::exit(2); };
    const auto recomp = [&](const std::string& name) { for (auto& r : find_recomps({root})) if (r.name == name) return r; return Recomp{}; };
    for (auto& r : find_roms({root})) std::printf("     %-22s %s %8.1f MB  %s\n", r.name.c_str(), r.id.c_str(), r.file_bytes / 1e6, r.problem.c_str());
    check(find_roms({root}).size() == 7 + fs::exists(root + "/Epsilon.rvz"), "finds the games, not other files");
    std::string folder, note, error;
    const auto make = [&](const std::string& name, bool keep, Data data) { Job job; error.clear(); note.clear(); Options o; o.keep_rom = keep; o.data = data; const bool ok = make_recomp(find(name), o, translate, job, folder, note, error); if (!ok) std::printf("     %s\n", error.c_str()); return ok; };
    const std::string alpha = root + "/Alpha Racing (USA).iso", original = bytes(root + "/alpha.plain");
    check(make("Alpha Racing (USA)", true, Data::shrunk) && bytes(alpha) == original, "keep, shrunk: the ROM is untouched");
    Recomp r = recomp("Alpha Racing (USA)");
    check(r.own_data && same_files(r.disc, alpha) && fs::file_size(r.disc) < 3000000, "its copy has every file and is small: " + std::to_string(r.data_bytes));
    { auto x = starlet::disc::open_disc_image(r.disc); char h[5]{}, f[64]; x->read(0x7f4321, h, 4); x->read(0x600000, f, 64);
      check(!std::strcmp(h, "HERE") && std::all_of(f, f + 64, [](char c) { return !c; }), "data outside the files is kept, filler is not"); }
    check(r.banner.title == "Alpha Racing" && r.banner.maker == "Test Studio" && r.id == "GAAE01", "title, maker, ID");
    check(make("Alpha Racing (USA)", true, Data::full) && bytes(recomp("Alpha Racing (USA)").disc) == original, "keep, full: the same bytes; replaces the earlier recomp");
    check(make("Alpha Racing (USA)", true, Data::rom) && recomp("Alpha Racing (USA)").disc == alpha && !recomp("Alpha Racing (USA)").own_data, "use the ROM: points at it");
    fs::rename(alpha, alpha + "x"); check(recomp("Alpha Racing (USA)").data_bytes == 0, "a missing ROM is noticed"); fs::rename(alpha + "x", alpha);
    translated = false; const auto before = recomp("Alpha Racing (USA)");
    check(!make("Alpha Racing (USA)", false, Data::shrunk) && bytes(alpha) == original && recomp("Alpha Racing (USA)").disc == before.disc, "a failed recomp keeps the ROM and the old recomp");
    translated = true;
    { Job job; job.cancel = true; Options o; o.keep_rom = false; check(!make_recomp(find("Alpha Racing (USA)"), o, translate, job, folder, note, error) && bytes(alpha) == original && recomp("Alpha Racing (USA)").disc == before.disc, "stopping keeps both too"); }
    check(make("Alpha Racing (USA)", false, Data::full) && !fs::exists(alpha) && bytes(recomp("Alpha Racing (USA)").disc) == original, "don't keep, full: the ROM moved, the same bytes");
    std::ofstream(alpha, std::ios::binary) << original;
    check(make("Alpha Racing (USA)", false, Data::shrunk) && !fs::exists(alpha), "don't keep, shrunk: the ROM is gone");
    std::ofstream(alpha, std::ios::binary) << original; check(same_files(recomp("Alpha Racing (USA)").disc, alpha), "and the recomp has every file");
    check(make("Beta Quest (Europe)", true, Data::shrunk) && same_files(recomp("Beta Quest (Europe)").disc, root + "/Beta Quest (Europe).ciso"), "CISO");
    check(make("Gamma v1.1", true, Data::shrunk) && same_files(recomp("Gamma v1.1").disc, root + "/sub/Gamma v1.1.gcz"), "GCZ in a folder");
    check(make("Gamma v1.1", true, Data::rom) && recomp("Gamma v1.1").data_bytes, "a ROM in a folder is found from the recomp");
    check(make("Delta", true, Data::shrunk) && recomp("Delta").banner.title.empty() && !recomp("Delta").banner.pixels.empty(), "NKit ISO, Japanese title falls back");
    if (fs::exists(root + "/Epsilon.rvz")) check(make("Epsilon", true, Data::shrunk) && same_files(recomp("Epsilon").disc, alpha), "RVZ");
    fs::create_directories(root + "/other"); fs::copy_file(root + "/Beta Quest (Europe).ciso", root + "/other/Delta.ciso");
    { Job job; for (auto& r : find_roms({root})) if (r.id == "GBBP01" && r.name == "Delta") check(!r.recomped && make_recomp(r, {}, translate, job, folder, note, error), "another game with the same file name"); }
    check(recomp("Delta").id == "GDDE01" && recomp("Delta [GBBP01]").id == "GBBP01", "leaves the first game's recomp alone");
    fs::rename(root + "/recomps/Gamma v1.1", root + "/recomps/Gamma v1.1.old.part"); fs::create_directories(root + "/recomps/Junk.part");
    check(recomp("Gamma v1.1").data_bytes && recomp("Junk").folder.empty(), "a power cut while replacing loses nothing");
    for (auto& e : fs::directory_iterator(root + "/recomps")) if (e.path().string().find(".old") != std::string::npos) check(false, "left over " + e.path().string());
    std::printf("%d failures\n", failures); return failures != 0;
}
