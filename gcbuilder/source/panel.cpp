#include "panel.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>

namespace {
int call(int fd, unsigned long request, void* arg) {
    int r;
    do r = ioctl(fd, request, arg);
    while (r == -1 && (errno == EINTR || errno == EAGAIN));
    return r;
}
std::uint64_t address(void* p) { return reinterpret_cast<std::uintptr_t>(p); }

struct Connector {
    std::uint32_t id = 0, crtc = 0; // crtc: the one driving it now, or 0
    std::vector<std::uint32_t> encoders;
    std::vector<drm_mode_modeinfo> modes;
    std::string name;
};

bool read_connector(int fd, std::uint32_t id, Connector& out) {
    drm_mode_get_connector c{};
    c.connector_id = id;
    if (call(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || c.connection != 1 || !c.count_modes) return false;
    out.id = id;
    out.modes.resize(c.count_modes);
    out.encoders.resize(c.count_encoders);
    drm_mode_get_connector list{};
    list.connector_id = id;
    list.count_modes = c.count_modes;
    list.modes_ptr = address(out.modes.data());
    list.count_encoders = c.count_encoders;
    list.encoders_ptr = address(out.encoders.data());
    if (call(fd, DRM_IOCTL_MODE_GETCONNECTOR, &list)) return false;
    out.modes.resize(std::min(c.count_modes, list.count_modes));
    out.encoders.resize(std::min(c.count_encoders, list.count_encoders));
    const char* kind = c.connector_type == DRM_MODE_CONNECTOR_DSI     ? "DSI"
                       : c.connector_type == DRM_MODE_CONNECTOR_HDMIA ? "HDMI-A"
                       : c.connector_type == DRM_MODE_CONNECTOR_eDP   ? "eDP"
                                                                      : "other";
    out.name = std::string(kind) + "-" + std::to_string(c.connector_type_id);
    drm_mode_get_encoder e{};
    e.encoder_id = c.encoder_id;
    if (e.encoder_id && !call(fd, DRM_IOCTL_MODE_GETENCODER, &e)) out.crtc = e.crtc_id;
    return !out.modes.empty();
}

const char* env_or(const char* name, const char* fallback) {
    const char* v = std::getenv(name);
    return v && *v ? v : fallback;
}
}

bool Panel::open(int fd, std::string& error) {
    const auto fail = [&](const char* what) {
        error = std::string(what) + ": " + std::strerror(errno);
        return false;
    };
    drm_mode_card_res counts{};
    if (call(fd, DRM_IOCTL_MODE_GETRESOURCES, &counts)) return fail("no display resources");
    std::vector<std::uint32_t> connectors(counts.count_connectors), crtcs(counts.count_crtcs);
    drm_mode_card_res res{};
    res.count_connectors = counts.count_connectors;
    res.connector_id_ptr = address(connectors.data());
    res.count_crtcs = counts.count_crtcs;
    res.crtc_id_ptr = address(crtcs.data());
    if (call(fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) return fail("no display resources");

    const std::string bottom = env_or("BANANA_BOTTOM", "DSI-1");
    Connector panel;
    std::vector<std::uint32_t> used;
    for (std::uint32_t id : connectors) {
        Connector c;
        if (!read_connector(fd, id, c)) continue;
        if (c.name == bottom) panel = c;
        else if (c.crtc) used.push_back(c.crtc);
    }
    errno = ENODEV;
    if (!panel.id) return fail(("no lower panel " + bottom).c_str());
    std::uint32_t crtc = panel.crtc;
    for (std::uint32_t id : panel.encoders) {
        drm_mode_get_encoder e{};
        e.encoder_id = id;
        if (crtc || call(fd, DRM_IOCTL_MODE_GETENCODER, &e)) continue;
        for (std::size_t i = 0; i < crtcs.size() && !crtc; ++i)
            if (e.possible_crtcs >> i & 1 && std::find(used.begin(), used.end(), crtcs[i]) == used.end())
                crtc = crtcs[i];
    }
    errno = EBUSY;
    if (!crtc) return fail("no display controller for the lower panel");

    drm_mode_modeinfo mode = panel.modes.front();
    for (const auto& m : panel.modes)
        if (m.type & DRM_MODE_TYPE_PREFERRED) {
            mode = m;
            break;
        }
    w_ = mode.hdisplay;
    h_ = mode.vdisplay;
    buffers_.assign(1, {});
    if (!make(fd, buffers_[0], error)) return false;
    drm_mode_crtc set{};
    set.crtc_id = crtc;
    set.fb_id = buffers_[0].id;
    set.set_connectors_ptr = address(&panel.id);
    set.count_connectors = 1;
    set.mode = mode;
    set.mode_valid = 1;
    if (call(fd, DRM_IOCTL_MODE_SETCRTC, &set)) return fail("cannot switch the lower panel on");
    fd_ = fd;
    crtc_ = crtc;
    std::string why;
    for (Buffer more; buffers_.size() < 3 && make(fd, more, why); more = {}) buffers_.push_back(more);
    if (buffers_.size() < 3) {
        std::printf("Lower screen: one picture buffer only (%s), it can tear\n", why.c_str());
        buffers_.resize(1);
    }
    return true;
}

bool Panel::make(int fd, Buffer& out, std::string& error) const {
    const auto fail = [&](const char* what) {
        error = std::string(what) + ": " + std::strerror(errno);
        return false;
    };
    drm_mode_create_dumb buffer{};
    buffer.width = std::uint32_t(w_);
    buffer.height = std::uint32_t(h_);
    buffer.bpp = 32;
    if (call(fd, DRM_IOCTL_MODE_CREATE_DUMB, &buffer)) return fail("no picture buffer");
    drm_mode_fb_cmd fb{};
    fb.width = buffer.width;
    fb.height = buffer.height;
    fb.pitch = buffer.pitch;
    fb.bpp = 32;
    fb.depth = 24;
    fb.handle = buffer.handle;
    if (call(fd, DRM_IOCTL_MODE_ADDFB, &fb)) return fail("no picture buffer");
    drm_mode_map_dumb map{};
    map.handle = buffer.handle;
    if (call(fd, DRM_IOCTL_MODE_MAP_DUMB, &map)) return fail("cannot map the picture");
    void* memory = mmap(nullptr, buffer.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, static_cast<off_t>(map.offset));
    if (memory == MAP_FAILED) return fail("cannot map the picture");
    std::memset(memory, 0, buffer.size);
    out = {fb.fb_id, buffer.pitch, static_cast<std::uint8_t*>(memory), 0, 0, 0, 0};
    return true;
}

void Panel::show(const Canvas& canvas, int x, int y, int w, int h) {
    int right = std::min(x + w, canvas.w), bottom = std::min(y + h, canvas.h);
    x = std::max(x, 0);
    y = std::max(y, 0);
    if (x >= right || y >= bottom) return;
    // The panel's pixels that have any of it.
    x = x * w_ / canvas.w;
    y = y * h_ / canvas.h;
    right = (right * w_ + canvas.w - 1) / canvas.w;
    bottom = (bottom * h_ + canvas.h - 1) / canvas.h;
    if (x >= right || y >= bottom) return;
    for (Buffer& b : buffers_) {
        const bool none = b.left >= b.right;
        b.left = none ? x : std::min(b.left, x);
        b.top = none ? y : std::min(b.top, y);
        b.right = none ? right : std::max(b.right, right);
        b.bottom = none ? bottom : std::max(b.bottom, bottom);
    }
}

void Panel::fill(Buffer& b, const Canvas& canvas) const {
    canvas.fit(b.map, b.pitch, w_, h_, b.left, b.top, b.right, b.bottom);
    b.left = b.right = 0;
}

void Panel::present(const Canvas& canvas) {
    if (buffers_.empty() || buffers_[last_].left >= buffers_[last_].right) return;
    if (buffers_.size() == 3) {
        std::size_t next = 0;
        while (next == last_ || next == before_) ++next;
        fill(buffers_[next], canvas);
        // Without an event: SDL reads the events on this descriptor and takes each for one of its own. The kernel refuses a flip while
        // the one before it waits for the refresh, so that an accepted flip also says that `before_` is off the panel.
        drm_mode_crtc_page_flip flip{};
        flip.crtc_id = crtc_;
        flip.fb_id = buffers_[next].id;
        for (int tries = 0; tries < 50; ++tries) {
            if (!call(fd_, DRM_IOCTL_MODE_PAGE_FLIP, &flip)) {
                before_ = std::exchange(last_, next);
                return;
            }
            if (errno != EBUSY) break;
            usleep(2000);
        }
        if (!std::exchange(complained_, true))
            std::printf("Lower screen: no change of pictures (%s), it can tear\n", std::strerror(errno));
    }
    fill(buffers_[last_], canvas); // into the picture on show
}

namespace {
template <std::size_t N> bool has(const unsigned char (&bits)[N], unsigned code) {
    return bits[code / 8] >> (code % 8) & 1;
}
std::uint64_t now_ms() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return std::uint64_t(t.tv_sec) * 1000 + std::uint64_t(t.tv_nsec) / 1000000;
}
}

void Inputs::reopen() {
    for (const Device& d : devices_) ::close(d.fd);
    devices_.clear();
    for (Finger& f : fingers) f.down = f.pressed = false;
    slot_ = 0;
    f_pressed_ms_ = 0;
    menu_pressed = false;
    open();
}

void Inputs::open() {
    for (int n = 0; n < 32; ++n) {
        char path[32];
        std::snprintf(path, sizeof path, "/dev/input/event%d", n);
        const int fd = ::open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned char keys[KEY_MAX / 8 + 1] = {}, axes[ABS_MAX / 8 + 1] = {};
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys);
        ioctl(fd, EVIOCGBIT(EV_ABS, sizeof axes), axes);
        Device d;
        d.fd = fd;
        d.touch = has(axes, ABS_MT_POSITION_X) && has(axes, ABS_MT_POSITION_Y);
        if (d.touch) {
            input_absinfo x{}, y{};
            ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &x);
            ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &y);
            d.min_x = x.minimum;
            d.max_x = std::max(x.maximum, x.minimum + 1);
            d.min_y = y.minimum;
            d.max_y = std::max(y.maximum, y.minimum + 1);
            char link[64], place[4096] = "";
            std::snprintf(link, sizeof link, "/sys/class/input/event%d/device", n);
            d.lower = realpath(link, place) && std::strstr(place, env_or("BANANA_TOUCH", "fe5e0000.i2c"));
            std::printf("Touchscreen: %s, %dx%d%s\n", path, d.max_x, d.max_y, d.lower ? ", the lower screen's" : "");
        } else if (has(keys, BTN_Z) || has(keys, BTN_MODE)) {
            std::printf("Menu button: %s%s%s\n", path, has(keys, BTN_Z) ? ", Anbernic" : "",
                        has(keys, BTN_MODE) ? ", F" : "");
        } else {
            ::close(fd);
            continue;
        }
        devices_.push_back(d);
    }
    // The RG DS has a touchscreen on both screens, the RG DS Plus on the lower one only.
    if (std::any_of(devices_.begin(), devices_.end(), [](const Device& d) { return d.lower; }))
        std::erase_if(devices_, [](const Device& d) {
            if (!d.touch || d.lower) return false;
            ::close(d.fd);
            return true;
        });
}

bool Inputs::wait(int wake_fd, int timeout_ms) {
    std::vector<pollfd> fds{{wake_fd, POLLIN, 0}};
    for (const Device& d : devices_) fds.push_back({d.fd, POLLIN, 0});
    if (poll(fds.data(), fds.size(), timeout_ms) <= 0) return false;
    if (fds[0].revents) {
        std::uint64_t count;
        (void)!read(wake_fd, &count, sizeof count);
    }
    bool changed = false;
    for (std::size_t i = devices_.size(); i-- > 0;) {
        const Device d = devices_[i];
        if (!fds[i + 1].revents) continue;
        input_event events[64];
        ssize_t n;
        while ((n = read(d.fd, events, sizeof events)) > 0)
            for (std::size_t k = 0; k < static_cast<std::size_t>(n) / sizeof *events; ++k) {
                const input_event& e = events[k];
                if (d.touch && e.type == EV_ABS) {
                    if (e.code == ABS_MT_SLOT) slot_ = e.value;
                    if (slot_ < 0 || slot_ >= max_fingers) continue;
                    Finger& f = fingers[slot_];
                    // The kernel sends only what changed, so a lifted finger keeps its place.
                    if (e.code == ABS_MT_TRACKING_ID) {
                        f.down = e.value >= 0;
                        f.pressed |= f.down;
                    }
                    else if (e.code == ABS_MT_POSITION_X) f.x = float(e.value - d.min_x) / float(d.max_x - d.min_x);
                    else if (e.code == ABS_MT_POSITION_Y) f.y = float(e.value - d.min_y) / float(d.max_y - d.min_y);
                    changed = true;
                } else if (!d.touch && e.type == EV_KEY && e.code == BTN_Z && e.value == 1) {
                    menu_pressed = true;
                } else if (!d.touch && e.type == EV_KEY && e.code == BTN_MODE) {
                    // F is held for BananaOS's brightness keys: only a tap counts.
                    if (e.value == 1) f_pressed_ms_ = now_ms();
                    else if (e.value == 0 && now_ms() - f_pressed_ms_ < 400) menu_pressed = true;
                }
            }
        if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { // unplugged
            ::close(d.fd);
            devices_.erase(devices_.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }
    return changed;
}
