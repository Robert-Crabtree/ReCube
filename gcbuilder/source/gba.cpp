#include "gba.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <utility>

extern "C" {
#include <mgba/core/blip_buf.h>
#include <mgba/core/core.h>
#include <mgba/core/log.h>
#include <mgba/core/timing.h>
#include <mgba/gba/core.h>
#include <mgba/internal/arm/arm.h>
#include <mgba/internal/gba/gba.h>
#include <mgba/internal/gba/io.h>
#include <mgba/internal/gba/savedata.h>
#include <mgba/internal/gba/sio.h>
#include <mgba-util/vfs.h>
}

namespace gba {
namespace {

constexpr std::uint32_t kSedo = 0x6f646573, kKawa = 0x6177614b; // the cipher's two words, "sedo" and "Kawa"
constexpr std::uint8_t kSend = 8, kToggle = 16, kReady = 32;    // of JOYSTAT

std::uint32_t word(const std::uint8_t* b) {
    return b[0] | std::uint32_t(b[1]) << 8 | std::uint32_t(b[2]) << 16 | std::uint32_t(b[3]) << 24;
}
void put(std::uint8_t* b, std::uint32_t w) {
    for (int n = 0; n < 4; ++n) b[n] = std::uint8_t(w >> 8 * n);
}

// What the console's own BIOS does while it waits for a program from the cable. The GameCube's side of it is the SDK's
// GBAJoyBoot, which this answers; the length comes from its DSP program (the formula is known from Dolphin's GBA.cpp).
struct Download {
    enum class Step { off, reset, challenge, key, data, check, done } step = Step::off;
    std::vector<std::uint8_t> program;
    std::uint32_t size = 0, at = 0, key = 0, crc = 0;
    static constexpr std::uint32_t kChallenge = 0xa1b2c3d4;

    int command(const std::uint8_t* sent, int size_sent, std::uint8_t* reply) {
        const auto status = [&](std::uint8_t joystat) {
            reply[0] = 0;
            reply[1] = 4;
            reply[2] = joystat;
            return 3;
        };
        switch (sent[0]) {
        case 0xff:
            step = Step::reset;
            return status(kSend);
        case 0x00:
            if (step == Step::reset) step = Step::challenge;
            return status(step == Step::challenge ? kSend | kToggle : step == Step::check ? kSend : 0);
        case 0x14:
            if (step == Step::challenge) {
                put(reply, kChallenge);
                step = Step::key;
            } else if (step == Step::check) {
                put(reply, word(&program[0x1f8]) * word(&program[0x1fc]));
                step = Step::done;
            } else {
                put(reply, 0);
            }
            reply[4] = kToggle;
            return 5;
        case 0x15:
            if (size_sent < 5) return 0;
            reply[0] = kReady | (at & 4 ? kToggle : 0);
            return take(word(sent + 1)) ? 1 : 0;
        }
        return 0;
    }

private:
    bool take(std::uint32_t w) {
        if (step == Step::key) {
            // Bit 9 tells the two words apart; neither has it.
            w ^= w & 0x200 ? kSedo : kKawa;
            size = ((w & 0x7f) | (w >> 8 & 0x7f) << 7 | (w >> 16 & 1) << 14) * 8 + 0x200;
            program.assign(size, 0);
            at = 0;
            key = kChallenge ^ kSedo;
            crc = 0x15a0;
            step = Step::data;
            return true;
        }
        if (step != Step::data) return false;
        if (at >= 0xc0) { // the header before it is not encrypted
            key = key * kKawa + 1;
            w ^= key ^ (0u - (0x2000000 + at)) ^ 0x20796220;
        }
        if (at == size) {
            if (w != (crc | at << 16)) {
                std::printf("GBA: the program arrived damaged\n");
                step = Step::off;
                return false;
            }
            step = Step::check;
            return true;
        }
        if (at >= 0xc0)
            for (std::uint32_t bits = w, n = 0; n < 32; ++n, bits >>= 1) crc = crc >> 1 ^ ((bits ^ crc) & 1 ? 0xa1c1 : 0);
        put(&program[at], w);
        at += 4;
        return true;
    }
};

mLogger quiet{};

}

struct Console::Impl {
    Download download;
    mCore* core = nullptr;
    GBASIODriver link{};
    bool linked = false;     // the program has the cable's registers in the mode for it
    mTimingEvent stop{};
    bool stopped = false;
    std::uint64_t at_ns = 0; // how far the program has run
    Console* owner = nullptr;
    std::vector<color_t> pixels;
    std::vector<std::uint32_t> shown;
    mCoreCallbacks calls{};
    unsigned keys = 0;
    std::vector<std::uint8_t> rom; // of the cartridge
    bool unsaved = false;

    static Impl& of(GBASIODriver* d) {
        return *reinterpret_cast<Impl*>(reinterpret_cast<char*>(d) - offsetof(Impl, link));
    }
    GBA* board() const { return static_cast<GBA*>(core->board); }

    void end() {
        if (!core) return;
        flush();
        GBASIOSetDriver(&board()->sio, nullptr, SIO_JOYBUS);
        mCoreConfigDeinit(&core->config);
        core->deinit(core);
        core = nullptr;
        rom = {};
    }
    void flush() {
        if (!core || rom.empty()) return;
        const GBASavedata& s = board()->memory.savedata;
        if (!unsaved && !s.dirty) return;
        unsaved = false;
        const std::size_t size = GBASavedataSize(&s);
        if (owner->saved && s.data && s.type != SAVEDATA_AUTODETECT && size) owner->saved({s.data, s.data + size});
    }

    // Starts the cartridge in `rom`, or what the cable brought.
    bool begin(std::uint64_t now_ns, const std::vector<std::uint8_t>& save = {}) {
        quiet.log = [](mLogger*, int, mLogLevel, const char*, va_list) {};
        mLogSetDefaultLogger(&quiet);
        core = GBACoreCreate();
        if (!core || !core->init(core)) {
            core = nullptr;
            return false;
        }
        mCoreInitConfig(core, nullptr);
        mCoreConfigSetValue(&core->config, "idleOptimization", "detect");
        mCoreConfigSetIntValue(&core->config, "skipBios", 1);
        mCoreLoadConfig(core);
        pixels.assign(std::size_t(kWidth) * kHeight, 0);
        shown.resize(pixels.size());
        core->setVideoBuffer(core, pixels.data(), kWidth);
        core->setAudioBufferSize(core, 1024);
        calls = {};
        calls.context = this;
        calls.videoFrameEnded = [](void* context) {
            Impl& me = *static_cast<Impl*>(context);
            for (std::size_t n = 0; n < me.pixels.size(); ++n) {
                const std::uint32_t c = me.pixels[n]; // red is the low byte there
                me.shown[n] = (c & 0xff) << 16 | (c & 0xff00) | (c >> 16 & 0xff);
            }
            if (me.owner->picture) me.owner->picture(me.shown.data());
        };
        calls.savedataUpdated = [](void* context) { static_cast<Impl*>(context)->unsaved = true; };
        core->addCoreCallbacks(core, &calls);
        unsaved = false;
        if (rom.empty()) {
            GBALoadMB(board(), VFileMemChunk(download.program.data(), download.program.size()));
        } else if (!core->loadROM(core, VFileFromMemory(rom.data(), rom.size())) ||
                   !core->loadSave(core, VFileMemChunk(save.data(), save.size()))) {
            mCoreConfigDeinit(&core->config);
            core->deinit(core);
            core = nullptr;
            rom = {};
            return false;
        }
        link = {};
        GBASIOJOYCreate(&link);
        link.load = [](GBASIODriver* d) { return of(d).linked = true; };
        link.unload = [](GBASIODriver* d) { return of(d).linked = false, true; };
        core->reset(core);
        GBASIOSetDriver(&board()->sio, &link, SIO_JOYBUS);
        for (int side = 0; side < 2; ++side)
            blip_set_rates(core->getAudioChannel(core, side), core->frequency(core), kSoundRate);
        if (rom.empty()) {
            // The BIOS leaves these for the program: how it was started, and the cable still in its mode.
            core->busWrite8(core, 0x020000c4, 3);
            core->busWrite16(core, 0x04000000 | REG_RCNT, 0xc000);
            // A program has an entry of its own for the cable, where the SDK's handshake is.
            const std::uint32_t entry = 0x020000e0;
            core->writeRegister(core, "pc", &entry);
        }
        core->setKeys(core, keys);
        stop.context = this;
        stop.name = "ReCube";
        stop.callback = [](mTiming*, void* context, std::uint32_t) {
            Impl& me = *static_cast<Impl*>(context);
            me.stopped = true;
            me.board()->earlyExit = true; // else a program that sleeps runs on until something wakes it
        };
        stop.priority = 0x80;
        at_ns = now_ns;
        return true;
    }

    void run(std::uint64_t now_ns) {
        constexpr std::uint64_t kClock = GBA_ARM7TDMI_FREQUENCY, kSecond = 1000000000;
        if (now_ns <= at_ns) return;
        // After a stop of the whole program it does not hurry through what it missed.
        if (now_ns - at_ns > kSecond / 10) at_ns = now_ns - kSecond / 10;
        const std::int32_t cycles = std::int32_t((now_ns - at_ns) * kClock / kSecond);
        if (cycles <= 0) return;
        mTimingDeschedule(core->timing, &stop);
        mTimingSchedule(core->timing, &stop, cycles);
        const std::int32_t from = mTimingCurrentTime(core->timing);
        stopped = false;
        while (!stopped) core->runLoop(core);
        at_ns += std::uint64_t(std::uint32_t(mTimingCurrentTime(core->timing) - from)) * kSecond / kClock;
        if (unsaved) flush();
        if (!rom.empty()) return;
        // Without a cartridge a program that ends itself goes back to waiting for the next.
        const std::uint32_t pc = std::uint32_t(static_cast<ARMCore*>(core->cpu)->gprs[ARM_PC]);
        if (pc >= 0x08000000) {
            std::printf("GBA: the program ended\n");
            end();
            download = {};
        }
    }
};

Console::Console() : impl_(std::make_unique<Impl>()) { impl_->owner = this; }
Console::~Console() { impl_->end(); }

int Console::command(const std::uint8_t* sent, int size, std::uint8_t* reply, std::uint64_t now_ns) {
    Impl& me = *impl_;
    if (me.core) me.run(now_ns);
    if (!me.core) {
        const int bytes = me.download.command(sent, size, reply);
        if (me.download.step == Download::Step::done) {
            std::printf("GBA: a program of %u bytes, %.4s\n", me.download.size,
                        reinterpret_cast<const char*>(&me.download.program[0xac]));
            if (!me.begin(now_ns)) me.download = {};
        }
        return bytes;
    }
    if (!me.linked) return 0;
    std::uint8_t data[8] = {};
    std::copy_n(sent + 1, std::clamp(size - 1, 0, 4), data);
    const int bytes = GBASIOJOYSendCommand(&me.link, static_cast<GBASIOJOYCommand>(sent[0]), data);
    std::copy_n(data, bytes, reply);
    return bytes;
}

void Console::run(std::uint64_t now_ns) {
    if (impl_->core) impl_->run(now_ns);
}
void Console::restart() {
    impl_->end();
    impl_->download = {};
}
bool Console::insert(std::vector<std::uint8_t> rom, std::vector<std::uint8_t> save) {
    restart();
    impl_->rom = std::move(rom);
    impl_->linked = false;
    return !impl_->rom.empty() && impl_->begin(0, save);
}
void Console::flush() { impl_->flush(); }
bool Console::playing() const { return impl_->core; }
void Console::set_keys(unsigned keys) {
    impl_->keys = keys;
    if (impl_->core) impl_->core->setKeys(impl_->core, keys);
}
int Console::sound(std::int16_t* stereo, int frames) {
    mCore* core = impl_->core;
    if (!core) return 0;
    blip_t *left = core->getAudioChannel(core, 0), *right = core->getAudioChannel(core, 1);
    frames = std::min(frames, blip_samples_avail(left));
    blip_read_samples(left, stereo, frames, 1);
    blip_read_samples(right, stereo + 1, frames, 1);
    return frames;
}

}
