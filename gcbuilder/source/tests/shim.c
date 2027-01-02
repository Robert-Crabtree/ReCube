// LD_PRELOAD: a KMSDRM window, two DSI panels and input devices that do not exist. The lower panel's pixels go to
// $SHIM/panel, touch comes from the FIFO $SHIM/touch, keys from $SHIM/keys. With a FIFO $SHIM/pad there is a pad with the
// RG DS Plus's buttons, which takes pairs of bytes: the button's number, 1 or 0; or 100 and an axis's number, and its place from
// 0 to 255. With SHIM_RGDS set it is the regular RG DS: screens of 640x480, and a touchscreen on the upper one too, $SHIM/touch-top.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <time.h>
#include <linux/input.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <unistd.h>
#define SDL_VIDEO_DRIVER_KMSDRM 1
#include <SDL.h>
#include <SDL_syswm.h>
enum { DRM = 900 };
static pthread_mutex_t drm_lock = PTHREAD_MUTEX_INITIALIZER;
static int panel_fd = -1, touch_fd = -1, top_fd = -1, keys_fd = -1;
static int rgds(void) { return getenv("SHIM_RGDS") != 0; }
static const char* at(const char* name) { static char p[2][512]; static int n; n ^= 1; snprintf(p[n], 512, "%s/%s", getenv("SHIM"), name); return p[n]; }
SDL_bool SDL_GetWindowWMInfo(SDL_Window* w, SDL_SysWMinfo* i) { (void)w; i->subsystem = SDL_SYSWM_KMSDRM; i->info.kmsdrm.drm_fd = DRM; return SDL_TRUE; }
static int open_any(const char* p, int flags, int mode) {
	static int (*real)(const char*, int, ...);
	if (!real) real = dlsym(RTLD_NEXT, "open64");
	if (!strncmp(p, "/dev/input/event", 16)) {
		int n = atoi(p + 16);
		if (n == 0) return touch_fd = real(at("touch"), O_RDWR | O_NONBLOCK);
		if (n == 1) return keys_fd = real(at("keys"), O_RDWR | O_NONBLOCK);
		if (n == 2 && rgds()) return top_fd = real(at("touch-top"), O_RDWR | O_NONBLOCK);
		errno = ENOENT; return -1;
	}
	return real(p, flags, mode);
}
int open(const char* p, int f, ...) { va_list a; va_start(a, f); int m = va_arg(a, int); va_end(a); return open_any(p, f, m); }
int open64(const char* p, int f, ...) { va_list a; va_start(a, f); int m = va_arg(a, int); va_end(a); return open_any(p, f, m); }
// Where the touchscreens are plugged in.
char* realpath(const char* p, char* out) {
	static char* (*real)(const char*, char*);
	if (!real) real = dlsym(RTLD_NEXT, "realpath");
	if (strncmp(p, "/sys/class/input/event", 22)) return real(p, out);
	sprintf(out, "/sys/devices/platform/%s/input", atoi(p + 22) == 0 ? "fe5e0000.i2c" : "fe5c0000.i2c");
	return out;
}
// The processor's temperature is $SHIM/temp.
#undef fopen
#undef fopen64
FILE* fopen64(const char* p, const char* m) {
	static FILE* (*real)(const char*, const char*);
	if (!real) real = dlsym(RTLD_NEXT, "fopen64");
	if (!strcmp(p, "/proc/device-tree/model")) { FILE* f = tmpfile(); fputs(rgds() ? "Anbernic RG DS" : "Anbernic RG DS Plus", f); fputc(0, f); rewind(f); return f; }
	return real(strcmp(p, "/sys/class/thermal/thermal_zone0/temp") ? p : at("temp"), m);
}
FILE* fopen(const char* p, const char* m) { return fopen64(p, m); }
#define PTR(x) ((uint32_t*)(uintptr_t)(x))
// The lower panel: its picture buffers lie one after the other in $SHIM/buffers. A flip takes effect at the next refresh, and until
// then another one is refused. What is on the panel goes to $SHIM/panel; it must not change while it is there.
static int buffers, on_show = -1, coming = -1;
static uint64_t buffer_size, due;
static uint64_t now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000ull + t.tv_nsec / 1000; }
static void put_on(int n) {
	static char *was, *is;
	if (!was) was = calloc(1, buffer_size), is = malloc(buffer_size);
	if (on_show >= 0 && pread(panel_fd, is, buffer_size, on_show * buffer_size) == (ssize_t)buffer_size && memcmp(is, was, buffer_size))
		puts("shim: TORN, the picture changed while it was on the panel"), fflush(stdout), abort();
	if (pread(panel_fd, was, buffer_size, n * buffer_size) < 0) return;
	int f = open_any(at("panel"), O_RDWR | O_CREAT, 0644);
	if (pwrite(f, was, buffer_size, 0) < 0) puts("shim: no panel file");
	close(f); on_show = n; coming = -1;
}
static void refresh(void) { if (getenv("SHIM_NO_FLIP")) { static int t; if (++t % 8) return; int n = on_show; on_show = -1; put_on(n); return; } if (coming >= 0 && now_us() >= due) put_on(coming); }
static void* refreshing(void* x) { for (;;) { usleep(2000); pthread_mutex_lock(&drm_lock); refresh(); pthread_mutex_unlock(&drm_lock); } return x; }
static int drm(unsigned long r, void* a) {
	switch (r) {
	case DRM_IOCTL_MODE_GETRESOURCES: { struct drm_mode_card_res* c = a;
		if (c->connector_id_ptr) { PTR(c->connector_id_ptr)[0] = 50; PTR(c->connector_id_ptr)[1] = 51; }
		if (c->crtc_id_ptr) { PTR(c->crtc_id_ptr)[0] = 70; PTR(c->crtc_id_ptr)[1] = 71; }
		c->count_connectors = c->count_crtcs = 2; return 0; }
	case DRM_IOCTL_MODE_GETCONNECTOR: { struct drm_mode_get_connector* c = a;
		if (c->count_modes && c->modes_ptr) { struct drm_mode_modeinfo* m = (void*)(uintptr_t)c->modes_ptr; memset(m, 0, sizeof *m); m->hdisplay = rgds() ? 640 : 1024; m->vdisplay = rgds() ? 480 : 768; m->type = DRM_MODE_TYPE_PREFERRED; }
		if (c->count_encoders && c->encoders_ptr) PTR(c->encoders_ptr)[0] = c->connector_id + 10;
		c->count_modes = c->count_encoders = 1; c->connection = 1; c->connector_type = DRM_MODE_CONNECTOR_DSI;
		c->connector_type_id = c->connector_id - 49; c->encoder_id = c->connector_id == 51 ? 61 : 0; return 0; }
	case DRM_IOCTL_MODE_GETENCODER: { struct drm_mode_get_encoder* e = a; e->crtc_id = e->encoder_id == 61 ? 70 : 0; e->possible_crtcs = 3; return 0; }
	case DRM_IOCTL_MODE_CREATE_DUMB: { struct drm_mode_create_dumb* d = a; d->pitch = d->width * 4 + 256; d->size = (uint64_t)d->pitch * d->height; d->handle = 5 + buffers++; buffer_size = d->size;
		if (panel_fd < 0) panel_fd = open_any(at("buffers"), O_RDWR | O_CREAT | O_TRUNC, 0644);
		return ftruncate(panel_fd, buffers * d->size); }
	case DRM_IOCTL_MODE_ADDFB: ((struct drm_mode_fb_cmd*)a)->fb_id = ((struct drm_mode_fb_cmd*)a)->handle + 4; return 0;
	case DRM_IOCTL_MODE_MAP_DUMB: ((struct drm_mode_map_dumb*)a)->offset = (((struct drm_mode_map_dumb*)a)->handle - 5) * buffer_size; return 0;
	case DRM_IOCTL_MODE_SETCRTC: { struct drm_mode_crtc* c = a; printf("shim: SETCRTC crtc %u connector %u fb %u %dx%d\n", c->crtc_id, *PTR(c->set_connectors_ptr), c->fb_id, c->mode.hdisplay, c->mode.vdisplay); put_on(c->fb_id - 9);
		pthread_t t; pthread_create(&t, 0, refreshing, 0);
		return 0; }
	case DRM_IOCTL_MODE_PAGE_FLIP: { struct drm_mode_crtc_page_flip* f = a;
		if (getenv("SHIM_NO_FLIP") || f->flags || f->crtc_id != 71 || f->fb_id < 9 || f->fb_id >= 9u + buffers) break;
		if (coming >= 0) { errno = EBUSY; return -1; }
		coming = f->fb_id - 9; due = (now_us() / 16667 + 1) * 16667; return 0; }
	}
	errno = EINVAL; return -1;
}
int ioctl(int fd, unsigned long r, ...) {
	static int (*real)(int, unsigned long, ...);
	va_list v; va_start(v, r); void* a = va_arg(v, void*); va_end(v);
	if (!real) real = dlsym(RTLD_NEXT, "ioctl");
	if (fd == DRM) { pthread_mutex_lock(&drm_lock); int k = drm(r, a), e = errno; pthread_mutex_unlock(&drm_lock); errno = e; return k; }
	if (fd < 0 || (fd != touch_fd && fd != keys_fd && fd != top_fd)) return real(fd, r, a);
	unsigned char* b = a;
	if (_IOC_NR(r) == 0x20 + EV_KEY && fd == keys_fd) b[BTN_Z / 8] |= 1 << BTN_Z % 8, b[BTN_MODE / 8] |= 1 << BTN_MODE % 8;
	if (_IOC_NR(r) == 0x20 + EV_ABS && fd != keys_fd) b[ABS_MT_POSITION_X / 8] |= 3 << ABS_MT_POSITION_X % 8;
	if (_IOC_NR(r) == 0x40 + ABS_MT_POSITION_X) ((struct input_absinfo*)a)->maximum = rgds() ? 639 : 1023;
	if (_IOC_NR(r) == 0x40 + ABS_MT_POSITION_Y) ((struct input_absinfo*)a)->maximum = rgds() ? 479 : 767;
	return 0;
}
void* mmap64(void* p, size_t n, int prot, int flags, int fd, off64_t o) {
	static void* (*real)(void*, size_t, int, int, int, off64_t);
	if (!real) real = dlsym(RTLD_NEXT, "mmap64");
	return real(p, n, prot, flags, fd == DRM ? panel_fd : fd, o);
}
void* mmap(void* p, size_t n, int prot, int flags, int fd, off_t o) { return mmap64(p, n, prot, flags, fd, o); }
int SDL_PollEvent(SDL_Event* e) {
	static int (*real)(SDL_Event*);
	static SDL_Joystick* pad;
	static int fd = -2, dead;
	static long long before;
	/* A pad that no longer answers once the program was stopped, until SDL's controller support is started anew. */
	long long now = now_us();
	if (before && now - before > 1500000 && getenv("SHIM_SLEEPY_PAD")) { dead = 1; printf("shim: pad dead\n"); }
	before = now;
	if (pad && SDL_WasInit(SDL_INIT_GAMECONTROLLER) && !SDL_NumJoysticks()) { close(fd); fd = -2; pad = 0; dead = 0; }
	if (!real) real = dlsym(RTLD_NEXT, "SDL_PollEvent");
	if (fd == -2 && SDL_WasInit(SDL_INIT_GAMECONTROLLER) && (fd = open_any(at("pad"), O_RDWR | O_NONBLOCK, 0)) >= 0) {
		int n = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 4, 17, 0);
		char id[64], map[1024];
		const char* config = getenv("SDL_GAMECONTROLLERCONFIG"); /* the app's own, for the real pad */
		const char* rest = config ? strchr(config, ',') : ",RG DS Plus,a:b1,x:b0,b:b2,y:b3,back:b8,start:b9,dpup:b13,dpdown:b14,dpleft:b15,dpright:b16,leftx:a0,lefty:a1,";
		SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(n), id, sizeof id);
		snprintf(map, sizeof map, "%s%s", id, rest);
		SDL_GameControllerAddMapping(map);
		pad = SDL_JoystickOpen(n);
		printf("shim: pad %s, mapping from the %s\n", pad ? "on" : SDL_GetError(), config ? "app" : "test");
	}
	unsigned char b[2];
	if (pad && read(fd, b, 2) == 2 && !dead) {
		if (b[0] < 100) SDL_JoystickSetVirtualButton(pad, b[0], b[1]);
		else SDL_JoystickSetVirtualAxis(pad, b[0] - 100, (b[1] - 128) * 255);
	}
	return real(e);
}
