// Drives the lower screen as the engine does, with tests/shim.c in place of the hardware.
#include "../lower_screen.hpp"
#include "../canvas.hpp"
#include "../cartridge.hpp"
#include "../gba_port.hpp"
#include "../report.hpp"
#include "gba_boot.hpp"
#include "gcrt/frontend.hpp"
#include "gcrt/gx_starlet.hpp"
#include "gcrt/runtime.hpp"
#include "gcrt/input.hpp"
#include <SDL.h>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <linux/input.h>
#include <initializer_list>
#include <string>
#include <utility>
#include <sys/stat.h>
#include <unistd.h>
using namespace gcrt;
// report.cpp needs them for the file of a game that hangs, which is not tested here.
uint8_t* gc_mem; std::uint8_t* gcrt::aram() { return nullptr; } gcrt::Console gcrt::console;
const GxStats& gcrt::gx_stats() { static GxStats s; s.display_copies += 60; s.drawn_frames += 30; return s; }
static unsigned skip;
void gcrt::set_draw_skip(unsigned one_in) { skip = one_in; }
// A recording that takes half a second.
static std::string recording_to; static bool recording_works = true; static int polls;
bool gcrt::record_frames(const std::string& d, unsigned, const std::string&) { if (!recording_works) return false; recording_to = d; polls = 0; return true; }
Recording gcrt::recording() {
    if (++polls < 4) return Recording::running;
    if (FILE* f = fopen((recording_to + "/gx.trace").c_str(), "wb")) { for (int i = 0; i < 300000; ++i) fputc(unsigned(i) * unsigned(i) >> 7, f); fclose(f); }
    if (FILE* f = fopen((recording_to + "/screen.ppm").c_str(), "wb")) { fputs("P6\n1 1\n255\nabc", f); fclose(f); }
    return Recording::written;
}
static int touch, keys, failures;
static std::string dir;
static volatile sig_atomic_t quits;
static constexpr int row(int n) { return 96 + n * 72 + 30; }
enum { kFastY = row(0), kPadY = row(1), kAdvanceY = row(2), kWrongY = row(3), kHomeY = row(4), kQuitY = row(5), kCloseY = row(6) };
enum { kSkipY = row(0), kFpsY = row(4), kTempY = row(5), kFastBackY = row(6) };                                   // Speed and picture
enum { kButtonsY = row(0), kSwapY = row(1), kTouchZY = row(2), kSideY = row(3), kSizeY = row(4), kRumbleY = row(6), kPadBackY = row(7) }; // Controls
static bool marker() { char p[512]{}; (void)!readlink("/proc/self/exe", p, 500); std::string s(p); s = s.substr(0, s.rfind('/')) + "/conf/quit"; const bool is = !access(s.c_str(), F_OK); unlink(s.c_str()); return is; }
static void ev(int fd, int type, int code, int value) { input_event e{}; e.type = type; e.code = code; e.value = value; (void)!write(fd, &e, sizeof e); }
// Places are the RG DS Plus's. With SHIM_RGDS the panel and its touchscreen have 640x480, and the upper screen a touchscreen too.
static const int across = getenv("SHIM_RGDS") ? 640 : 1024, down_to = getenv("SHIM_RGDS") ? 480 : 768;
static void settle() { usleep(120000); }
static void finger(int slot, int x, int y) { ev(touch, EV_ABS, ABS_MT_SLOT, slot); ev(touch, EV_ABS, ABS_MT_TRACKING_ID, 7); ev(touch, EV_ABS, ABS_MT_POSITION_X, x * across / 1024); ev(touch, EV_ABS, ABS_MT_POSITION_Y, y * down_to / 768); ev(touch, EV_SYN, 0, 0); settle(); }
static void lift(int slot) { ev(touch, EV_ABS, ABS_MT_SLOT, slot); ev(touch, EV_ABS, ABS_MT_TRACKING_ID, -1); ev(touch, EV_SYN, 0, 0); settle(); }
static void tap(int x, int y) { finger(0, x, y); lift(0); }
static void key(int code) { ev(keys, EV_KEY, code, 1); usleep(20000); ev(keys, EV_KEY, code, 0); settle(); }
static PadState read_pad(unsigned buttons = 0, int x = 128) { PadState p{}; p.connected = true; p.buttons = buttons; p.stick_x = x; p.stick_y = p.cstick_x = p.cstick_y = 128; lower_screen::pad(p); return p; }
static void press(unsigned b) { read_pad(b); settle(); read_pad(); settle(); }
static void check(bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); failures += !ok; }
static bool all(const Canvas& c, std::uint32_t colour) { for (auto p : c.px) if (p != colour) return false; return true; }
static void shot(const char* n) { std::string c = "cp " + dir + "/panel " + dir + "/" + n + ".raw"; (void)!system(c.c_str()); }
int main() {
    dir = getenv("SHIM");
    mkfifo((dir + "/touch").c_str(), 0600); mkfifo((dir + "/keys").c_str(), 0600);
    mkfifo((dir + "/touch-top").c_str(), 0600); int top_screen = open((dir + "/touch-top").c_str(), O_RDWR);
    touch = open((dir + "/touch").c_str(), O_RDWR); keys = open((dir + "/keys").c_str(), O_RDWR);
    signal(SIGTERM, [](int) { quits = quits + 1; });
    { const auto v = lower_screen::load("GTST01"); check(!v.half_size && v.skip_one_in == kAutoSkip && v.present_thread, "full picture, automatic frame skip at first"); }
    lower_screen::open(nullptr); usleep(400000);
    shot("1-stick");
    PadState p = read_pad(PAD_A, 200);
    check(p.cstick_x == 128 && p.cstick_y == 128 && p.stick_x == 200 && p.buttons == PAD_A, "left stick moves only the left stick; A passes");
    finger(3, 793, 384); p = read_pad(); check(p.cstick_x == 128 && p.cstick_y == 128, "centre touch is neutral");
    finger(3, 1020, 384); p = read_pad(); check(p.cstick_x == 228 && p.cstick_y == 128, "right"); shot("2-right");
    finger(3, 793, 200); p = read_pad(); check(p.cstick_x == 128 && p.cstick_y == 228, "up is positive");
    finger(3, 793, 474); p = read_pad(); check(abs(p.cstick_x - 128) <= 1 && abs(p.cstick_y - 61) <= 1, "two thirds down");
    lift(3); p = read_pad(); check(p.cstick_x == 128 && p.cstick_y == 128, "lifting centres it");
    finger(3, 1020, 384); lower_screen::woken(); settle(); check(read_pad().cstick_x == 128, "after a sleep no finger is down"); lift(3);
    finger(3, 1020, 384); check(read_pad().cstick_x == 228, "and the touchscreen answers"); lift(3);
    tap(100, 100); check(read_pad().cstick_x == 128, "touch elsewhere does nothing");
    std::swap(touch, top_screen); finger(3, 1020, 384); check(read_pad().cstick_x == 128, "nor does the upper screen"); lift(3); std::swap(touch, top_screen);
    p = PadState{}; p.connected = true; p.stick_x = p.stick_y = 128; p.cstick_x = 200; p.cstick_y = 40; const PadState real_stick = p;
    lower_screen::pad(p); check(p.cstick_x == 200 && p.cstick_y == 40, "a real right stick is the C-stick"); finger(3, 1020, 384); p = real_stick; lower_screen::pad(p); check(p.cstick_x == 228 && p.cstick_y == 128, "a finger on the touch one wins"); lift(3);
    { Canvas c(1024, 768); for (std::size_t i = 0; i < c.px.size(); ++i) c.px[i] = (i / 1024 / 8 + i % 1024 / 8) & 1 ? 0xff8040 : 0;
      const Canvas same = c.fitted(1024, 768), small = c.fitted(640, 480); check(same.px == c.px && small.px[0] == 0 && small.px[5] == 0xff8040 && small.px[5 * 640] == 0xff8040, "a picture that is fitted keeps its places");
      c.rect(0, 0, 1024, 768, 0xfffefd); check(all(c.fitted(640, 480), 0xfffefd) && all(c.fitted(1920, 1080), 0xfffefd), "and its colours"); }
    key(BTN_Z); shot("3-menu");
    p = read_pad(PAD_A | PAD_START, 255); check(!p.buttons && p.stick_x == 128 && p.connected, "menu open: the game gets nothing"); 
    settle(); read_pad();
    press(PAD_A); shot("4-fast"); check(!skip, "nothing changed yet"); press(PAD_A); check(!skip, "off"); press(PAD_A); check(skip == 2, "frame skip works at once"); shot("4-skip2");
    for (unsigned n : {3u, 4u, 5u, 6u}) { press(PAD_RIGHT); check(skip == n, "one in more"); } shot("4-skip6");
    press(PAD_RIGHT); check(skip == kAutoSkip, "round to automatic"); press(PAD_LEFT); check(skip == 6, "and back"); press(PAD_LEFT); press(PAD_LEFT); press(PAD_LEFT); check(skip == 3, "1 in 3");
    press(PAD_DOWN); press(PAD_A); press(PAD_DOWN); press(PAD_DOWN); press(PAD_A); shot("4-video");
    tap(500, kFpsY); shot("4-fps-row"); press(PAD_B); check(!read_pad(PAD_X).buttons, "B goes back a page, not to the game"); read_pad(); shot("4-back");
    press(PAD_DOWN); press(PAD_A); shot("5-controls"); press(PAD_UP); press(PAD_UP); press(PAD_UP); press(PAD_UP); press(PAD_RIGHT); shot("5-large"); press(PAD_DOWN); press(PAD_DOWN); press(PAD_DOWN); shot("5-back-row"); press(PAD_A); shot("5-menu");
    press(PAD_B); check(read_pad(PAD_X).buttons == PAD_X, "B closes; buttons work again");
    {
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1"); SDL_Init(SDL_INIT_GAMECONTROLLER);
        const int n = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 6, 15, 0); SDL_GameController* c = n < 0 ? nullptr : SDL_GameControllerOpen(n);
        check(c, "a pretend pad"); SDL_Joystick* j = SDL_GameControllerGetJoystick(c);
        // Printed letters: SDL's b is X, its x is B. l2 and r2 are axes.
        enum { A = SDL_CONTROLLER_BUTTON_A, X = SDL_CONTROLLER_BUTTON_B, B = SDL_CONTROLLER_BUTTON_X, Y = SDL_CONTROLLER_BUTTON_Y, L1 = SDL_CONTROLLER_BUTTON_LEFTSHOULDER,
               R1 = SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, L3 = SDL_CONTROLLER_BUTTON_LEFTSTICK, Select = SDL_CONTROLLER_BUTTON_BACK, Up = SDL_CONTROLLER_BUTTON_DPAD_UP, Right = SDL_CONTROLLER_BUTTON_DPAD_RIGHT, L2 = 100, R2 };
        int sx = 128, sy = 128;
        const auto set = [&](std::initializer_list<int> held) {
            for (int b = 0; b < 15; ++b) SDL_JoystickSetVirtualButton(j, b, 0);
            bool l2 = false, r2 = false;
            for (int b : held) if (b == L2) l2 = true; else if (b == R2) r2 = true; else SDL_JoystickSetVirtualButton(j, b, 1);
            SDL_JoystickSetVirtualAxis(j, SDL_CONTROLLER_AXIS_TRIGGERLEFT, l2 ? 32767 : -32768); SDL_JoystickSetVirtualAxis(j, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, r2 ? 32767 : -32768); SDL_JoystickUpdate(); };
        // What the engine hands over for the keys held, then what the app makes of it.
        const auto pad = [&] { const auto on = [&](int b) { return SDL_GameControllerGetButton(c, SDL_GameControllerButton(b)) != 0; };
            const auto axis = [&](SDL_GameControllerAxis a) { return SDL_GameControllerGetAxis(c, a) > 24000; };
            PadState p{}; p.connected = true; p.stick_x = sx; p.stick_y = sy; unsigned b = 0;
            for (auto [key, bit] : {std::pair<int, unsigned>{A, PAD_A}, {B, PAD_B}, {X, PAD_X}, {Y, PAD_Y}, {L1, PAD_L}, {R1, PAD_Z}, {SDL_CONTROLLER_BUTTON_START, PAD_START}, {Up, PAD_UP}, {SDL_CONTROLLER_BUTTON_DPAD_DOWN, PAD_DOWN}, {SDL_CONTROLLER_BUTTON_DPAD_LEFT, PAD_LEFT}, {Right, PAD_RIGHT}}) if (on(key)) b |= bit;
            if (axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT)) b |= PAD_L; if (axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) b |= PAD_R;
            p.buttons = b; press_triggers(p); lower_screen::pad(p); return p; };
        const auto with = [&](std::initializer_list<int> held) { set(held); const PadState p = pad(); set({}); return p; };
        const auto push = [&](int b) { set({b}); pad(); settle(); set({}); pad(); settle(); };
        const auto cell = [](int n) { tap(1024 / 2 + (n < 8 ? -484 : 8) + 200, 96 + n % 8 * 62 + 27); };
        enum { cA, cB, cX, cY, cStart, cL, cHalfL, cR, cHalf, cZ, cUp, cDown, cLeft, cRight, cReset, cBack };
        const auto open_pad = [&] { key(BTN_Z); pad(); tap(500, kPadY); };
        const auto open_controls = [&] { open_pad(); tap(500, kButtonsY); };
        const auto close = [&] { key(BTN_Z); pad(); pad(); };
        p = with({L1}); check(p.buttons == PAD_L && p.trigger_l == 255 && !p.trigger_r, "L1 is L");
        p = with({L2}); check(!p.buttons && p.trigger_l == 140 && !p.trigger_r, "L2 is L halfway");
        p = with({R1}); check(p.buttons == PAD_Z && !p.trigger_r && !p.trigger_l, "R1 is Z");
        p = with({R2}); check(p.buttons == PAD_R && p.trigger_r == 255 && !p.trigger_l, "R2 is R");
        check(with({A, X}).buttons == (PAD_A | PAD_X) && with({B, Y}).buttons == (PAD_B | PAD_Y), "A, B, X and Y are where they are printed");
        tap(793, 92); check(!pad().buttons, "no touch button unless it is asked for"); shot("z0-none");
        open_pad(); tap(500, kTouchZY); shot("z0-page"); cell(cZ); close();
        finger(1, 793, 92); shot("z1-down"); finger(3, 1020, 384); p = pad(); check(p.buttons == PAD_Z && p.cstick_x == 228, "Z on the touch screen, with the C-stick held");
        lift(1); p = pad(); check(!(p.buttons & PAD_Z) && p.cstick_x == 228, "lifting ends it"); lift(3); shot("z2-up");
        tap(793, 92); check(pad().buttons == PAD_Z && !pad().buttons, "a tap between two reads still counts, once");
        tap(660, 130); check(pad().buttons == PAD_Z, "its left end counts"); tap(926, 130); check(pad().buttons == PAD_Z, "and its right one");
        tap(540, 100); check(!pad().buttons, "beside it is no Z"); tap(231, 92); check(!pad().buttons, "nor is the other corner");
        finger(1, 793, 92); check(pad().cstick_y == 128, "a finger on Z does not move the C-stick"); finger(3, 793, 384); finger(3, 793, 92); p = pad(); check(p.buttons == PAD_Z && p.cstick_y > 200, "a push of the C-stick may go over Z"); lift(1); check(!pad().buttons, "and does not press it"); lift(3);
        const auto place = [&](int times) { open_pad(); tap(500, kTouchZY); while (times--) cell(cReset); };
        place(1); shot("z4-row"); close(); shot("z5-left"); tap(231, 92); check(pad().buttons == PAD_Z, "Left: Z is in the left corner"); tap(793, 92); check(!pad().buttons, "and gone from the right one");
        open_pad(); tap(500, kSideY); tap(500, kSideY); close(); shot("z6-both-left"); tap(231, 92); check(pad().buttons == PAD_Z, "moving the C-stick leaves Z where it is");
        place(2); close(); shot("z7-stick-left"); tap(793, 92); check(pad().buttons == PAD_Z, "Z on the right, the C-stick on the left");
        open_pad(); tap(500, kSideY); tap(500, kSideY); close();
        // No touch C-stick: the real one still works, and the button too.
        open_pad(); tap(500, kSideY); shot("o1-row"); close(); shot("o2-no-stick"); finger(3, 1020, 384); check(pad().cstick_x == 128, "the touch C-stick can be turned off");
        p = real_stick; lower_screen::pad(p); check(p.cstick_x == 200 && p.cstick_y == 40, "a real one stays"); lift(3); tap(793, 92); check(pad().buttons == PAD_Z, "so does the touch button");
        open_pad(); tap(500, kSideY); tap(500, kSideY); tap(500, kSideY); close(); finger(3, 1020, 384); check(pad().cstick_x == 228, "and on again"); lift(3); pad();
        // What the touch button does.
        place(0); cell(cHalf); shot("t1-half"); close(); shot("t2-half"); finger(1, 793, 92); p = pad(); check(!p.buttons && p.trigger_r == 140 && !p.trigger_l, "the touch button as R halfway"); set({R2}); p = pad(); set({}); check(p.buttons == PAD_R && p.trigger_r == 255, "R on top of it is the full press"); lift(1);
        place(0); cell(cL); close(); tap(793, 92); p = pad(); check(p.buttons == PAD_L && p.trigger_l == 255 && !p.trigger_r, "as L");
        place(0); cell(cDown); close(); shot("t3-down"); tap(793, 92); check(pad().buttons == PAD_DOWN, "as D-pad down");
        lower_screen::load("GOLD02"); tap(793, 92); check(!pad().buttons, "another game has none"); lower_screen::load("GTST01"); tap(793, 92); check(pad().buttons == PAD_DOWN, "this one keeps it");
        place(2); shot("t4-off"); cell(cZ); close(); tap(793, 92); check(pad().buttons == PAD_Z, "choosing something turns it on again");
        place(2); cell(cBack); tap(500, kButtonsY); shot("c1-normal"); cell(cHalf); shot("c2-wait"); push(L2); shot("c3-set"); close(); shot("z3-off");
        tap(793, 92); check(!pad().buttons, "the touch Z can be turned off");
        check(with({L2}).trigger_r == 140 && !with({L2}).trigger_l && with({R2}).buttons == PAD_R, "R halfway on L2, which L halfway loses");
        place(1); cell(cBack); tap(500, kButtonsY); cell(cZ); push(R2); close(); check(with({R2}).buttons == PAD_Z && with({R1}).buttons == PAD_R, "Z and R trade places");
        // With the pad's own buttons: to B, A chooses it, X becomes its key; the two trade places. The X that was captured does nothing else.
        key(BTN_Z); pad(); push(SDL_CONTROLLER_BUTTON_DPAD_DOWN); push(A); push(A); push(SDL_CONTROLLER_BUTTON_DPAD_DOWN); push(A); set({A}); pad(); set({}); pad();
        set({}); pad(); settle(); shot("c4-after-a"); close();
        check(with({A}).buttons == PAD_B && with({B}).buttons == PAD_A, "A chosen as the key for B: A and B trade places");
        open_controls(); cell(cX); push(B); close();
        check(with({B}).buttons == PAD_X && with({X}).buttons == PAD_A, "B as the key for X; X's old key goes to A, and B did not go back");
        open_controls(); cell(cY); push(L3); close(); check(with({L3}).buttons == PAD_Y && !with({Y}).buttons, "the stick's click is Y, Y is free");
        open_controls(); cell(cStart); tap(690 - 400, 470); close(); check(!with({SDL_CONTROLLER_BUTTON_START}).buttons, "No key");
        open_controls(); cell(cZ); tap(690, 470); push(Up); close(); check(with({R2}).buttons == PAD_Z, "Cancel changes nothing");
        open_controls(); cell(cZ); key(BTN_Z); pad(); pad(); push(R1); check(with({R1}).buttons == PAD_R && with({R2}).buttons == PAD_Z, "closing the menu ends the waiting too");
        open_pad(); tap(500, kSwapY); shot("c5-swap-row"); tap(500, kButtonsY); shot("c5-swapped"); close();
        p = with({Up, Right}); check(p.stick_x == 200 && p.stick_y == 200 && !p.buttons, "swapped: the D-pad is the stick");
        p = with({SDL_CONTROLLER_BUTTON_DPAD_LEFT}); check(p.stick_x == 28 && p.stick_y == 128, "a full push");
        sx = 228; sy = 100; p = with({L1}); check(p.buttons == (PAD_RIGHT | PAD_L) && p.stick_x == 128 && p.stick_y == 128, "swapped: the stick is the D-pad");
        sx = sy = 128; open_controls(); cell(cZ); sy = 228; pad(); settle(); sy = 128; pad(); settle(); shot("c6-stick-up"); close();
        sy = 228; check(with({}).buttons == PAD_Z, "a push of the stick can be a key when swapped"); sy = 128;
        { const std::string dir2 = [] { char e[512]{}; (void)!readlink("/proc/self/exe", e, 500); std::string s(e); return s.substr(0, s.rfind('/')) + "/conf/settings.ini"; }();
          check(!system(("grep -q '^GTST01.swap_stick=1$' " + dir2 + " && grep -q '^GTST01.map_r_half=64$' " + dir2 + " && ! grep -q 'map_down=' " + dir2).c_str()), "saved for this game, the changed ones only");
          lower_screen::load("GOLD02"); check(with({Up}).buttons == PAD_UP && with({A}).buttons == PAD_A, "another game has its own");
          lower_screen::load("GTST01"); check(with({B}).buttons == PAD_X && with({Up}).stick_y == 228, "and this one keeps them"); }
        open_controls(); cell(cHalf); shot("c7-wait"); usleep(10500000); shot("c8-gave-up"); push(R2); cell(cReset); shot("c9-reset"); cell(cBack); shot("c10-back"); close();
        check(with({L2}).trigger_l == 140 && with({R2}).trigger_r == 255 && with({R1}).buttons == PAD_Z && with({A}).buttons == PAD_A && with({Up}).buttons == PAD_UP && with({SDL_CONTROLLER_BUTTON_START}).buttons == PAD_START && !with({L3}).buttons, "Reset");
        { // The normal keys changed after test 60. Games whose keys were changed around them keep their whole layout.
          char e[512]{}; (void)!readlink("/proc/self/exe", e, 500); std::string conf(e); conf = conf.substr(0, conf.rfind('/')) + "/conf/settings.ini";
          check(!system(("cp " + conf + " " + conf + ".keep").c_str()), "kept"); FILE* f = fopen(conf.c_str(), "w"); fputs("GOLD03.map_z=32\nGOLD03.map_r=0\nGOLD04.map_a=2\nGOLD04.map_b=1\nGOLD05.touch_z=2\nGOLD06.map_r_half=64\nGOLD06.map_l_half=128\nGOLD07.touch_does=8\nGOLD08.touch_z=0\nGOLD08.touch_does=8\n", f); fclose(f);
          const auto z_r = [&](const char* id, int r1, int r2, int half) { lower_screen::load(id); const PadState a = with({R1}), b = with({R2}); return a.buttons == r1 && b.buttons == r2 && b.trigger_r == half; };
          check(z_r("GOLD03", PAD_Z, 0, 140), "Z on R1, R halfway on R2, as it was"); check(z_r("GOLD04", PAD_Z, PAD_R, 255) && with({A}).buttons == PAD_B, "only A and B changed: the new keys"); check(z_r("GOLD05", PAD_Z, PAD_R, 255), "so has one with the touch button on the left");
          check(z_r("GOLD06", PAD_R, 0, 0) && with({L2}).trigger_r == 140 && with({R2}).trigger_l == 140, "the halfway keys traded: as it was");
          const auto touch = [&](const char* id) { lower_screen::load(id); tap(793, 92); const PadState a = pad(); tap(231, 92); const PadState b = pad(); return a.buttons == PAD_Z ? 'Z' : a.trigger_r == 140 ? 'h' : b.buttons == PAD_Z ? 'l' : a.buttons || b.buttons ? '?' : '-'; };
          check(touch("GOLD03") == '-' && touch("GOLD04") == '-' && touch("GOLD08") == '-', "no touch button where nothing asks for it");
          check(touch("GOLD05") == 'l' && touch("GOLD07") == 'h', "the touch button stays where the player set it up"); check(touch("GOLD06") == 'Z', "and where no key is Z");
          lower_screen::load("GOLD07"); place(2); close(); check(touch("GOLD07") == '-', "turned off, it stays off");
          lower_screen::load("GOLD06"); open_controls(); cell(cReset); cell(cBack); close(); check(touch("GOLD06") == '-', "Reset takes it away"); check(z_r("GOLD06", PAD_Z, PAD_R, 255), "Reset gives it the new keys, also after the next start"); check(z_r("GOLD03", PAD_Z, 0, 140), "the others stay");
          check(!system(("mv " + conf + ".keep " + conf).c_str()), "back"); lower_screen::load("GTST01"); }
        { // A file from test 61: its keys are left alone.
          char e[512]{}; (void)!readlink("/proc/self/exe", e, 500); std::string conf(e); conf = conf.substr(0, conf.rfind('/')) + "/conf/settings.ini";
          check(!system(("cp " + conf + " " + conf + ".keep").c_str()), "kept"); FILE* f = fopen(conf.c_str(), "w"); fputs("controls_layout=2\nGOLD03.map_r_half=64\nGOLD03.map_r=0\nGOLD09.map_z=0\n", f); fclose(f);
          lower_screen::load("GOLD03"); check(with({R1}).buttons == PAD_Z, "test 61's keys stay"); tap(793, 92); check(!pad().buttons, "without the touch button"); lower_screen::load("GOLD09"); tap(793, 92); check(pad().buttons == PAD_Z, "but with it where Z has no key");
          check(!system(("mv " + conf + ".keep " + conf).c_str()), "back"); lower_screen::load("GTST01"); }
        place(0); cell(cZ); close(); // the tests below tap it
        SDL_GameControllerClose(c); SDL_JoystickDetachVirtual(n);
    }
    lower_screen::field(60); usleep(500000); lower_screen::field(120); usleep(1300000); shot("6-fps");
    const auto heat = [](const char* n) { FILE* f = fopen((dir + "/temp").c_str(), "w"); fputs(n, f); fclose(f); };
    heat("62345\n"); key(BTN_Z); read_pad(); tap(500, kFastY); tap(500, kTempY); key(BTN_Z); read_pad(); shot("6-fps-temp"); heat("69999\n"); usleep(1300000); shot("6-hotter");
    check(system(("cmp -s " + dir + "/6-fps-temp.raw " + dir + "/6-hotter.raw").c_str()), "the temperature keeps up by itself");
    key(BTN_Z); read_pad(); tap(500, kFastY); tap(500, kFpsY); key(BTN_Z); read_pad(); shot("6-temp"); unlink((dir + "/temp").c_str());
    key(BTN_Z); check(!read_pad(PAD_X).buttons, "open again"); read_pad();
    { input_event e[6]{}; const int v[6][2] = {{ABS_MT_SLOT, 0}, {ABS_MT_TRACKING_ID, 9}, {ABS_MT_POSITION_X, 500 * across / 1024}, {ABS_MT_POSITION_Y, kCloseY * down_to / 768}, {ABS_MT_TRACKING_ID, -1}, {0, 0}};
      for (int i = 0; i < 5; ++i) e[i].type = EV_ABS, e[i].code = v[i][0], e[i].value = v[i][1]; (void)!write(touch, e, sizeof *e * 5); settle(); }
    read_pad(); check(read_pad(PAD_X).buttons == PAD_X, "a tap down and up at once still counts (Close)");
    key(BTN_MODE); check(!read_pad(PAD_X).buttons, "F opens it too"); read_pad();
    key(BTN_Z); read_pad(); check(read_pad(PAD_X).buttons == PAD_X, "Anbernic closes it");
    {
        const auto wrong = [](int n) { tap(500, 96 + n * 72 + 30); };
        const std::string app = [] { char e[512]{}; (void)!readlink("/proc/self/exe", e, 500); std::string s(e); return s.substr(0, s.rfind('/')); }();
        (void)!system(("rm -f " + app + "/report-*.zip").c_str());
        key(BTN_Z); read_pad(); tap(500, kWrongY); shot("r1-page"); press(PAD_A); shot("r2-recording"); check(report::state() == report::State::recording, "Save a report is picked first; A starts it");
        check(!report::start(app, "GTST01"), "one at a time"); usleep(2500000); shot("r3-saved");
        check(report::state() == report::State::saved && report::name() == "report-GTST01-1.zip", "saved");
        check(!system(("python3 -I -c \"import zipfile,sys; z=zipfile.ZipFile(sys.argv[1]); assert z.testzip() is None; assert z.read('gx.trace')==bytes((i*i%2**32>>7)&255 for i in range(300000)); assert z.read('screen.ppm').endswith(b'abc'); assert 'log.txt' in z.namelist()\" " + app + "/report-GTST01-1.zip").c_str()), "a zip that others read, with the same bytes");
        check(access((app + "/report.tmp").c_str(), F_OK), "nothing else is left behind");
        recording_works = false; wrong(1); check(report::state() == report::State::failed, "a failure says so"); recording_works = true;
        wrong(0); shot("r4-safe"); wrong(2); shot("r5-back"); key(BTN_Z); read_pad(); read_pad();
        check(lower_screen::load("GTST01").safe_drawing, "Safe drawing is kept"); key(BTN_Z); read_pad(); tap(500, kWrongY); wrong(0); press(PAD_B); check(!read_pad(PAD_X).buttons, "B goes back to the menu"); read_pad(); key(BTN_Z); read_pad(); read_pad();
        check(!lower_screen::load("GTST01").safe_drawing, "and can be turned off");
    }
    check(!lower_screen::rumble(), "rumble is off at first"); key(BTN_Z); read_pad(); tap(500, kPadY); tap(500, kRumbleY); const auto low = lower_screen::rumble(); shot("r6-rumble");
    tap(500, kRumbleY); check(low && low < 0x8000 && lower_screen::rumble() == 0xFFFF, "Low, Normal"); tap(500, kRumbleY); check(!lower_screen::rumble(), "and off again"); key(BTN_Z); read_pad(); read_pad();
    {
        const auto pixel = [](int x, int y) { unsigned v = 0; FILE* f = fopen((dir + "/panel").c_str(), "rb"); fseek(f, long(y * down_to / 768) * (across * 4 + 256) + x * across / 1024 * 4, SEEK_SET); (void)!fread(&v, 4, 1, f); fclose(f); return v & 0xffffff; };
        const auto icon = [] { tap(82, 768 - 62); };
        // The homemade programs take up to a tenth of a second to fill the screen, and see the keys only before they begin.
        const auto settle_gba = [] { usleep(400000); };
        check(!lower_screen::load("GTST01").link_cable && lower_screen::load("GAFE01").link_cable, "the cable is plugged in from the start for Animal Crossing only"); lower_screen::load("GTST01"); cartridge::set_folders({dir + "/nowhere"}, dir, dir);
        icon(); shot("g0-empty"); check(read_pad(PAD_X).buttons == 0, "the icon is always there, and opens the list"); read_pad(); press(PAD_UP); press(PAD_A); press(PAD_DOWN); press(PAD_RIGHT); shot("g0-empty2"); press(PAD_B); check(read_pad(PAD_X).buttons == PAD_X, "an empty list: B closes it"); read_pad();
        icon(); icon(); finger(3, 1020, 384); check(read_pad().cstick_x == 228, "the icon closes the list too"); lift(3); icon(); tap(500, 630); finger(3, 1020, 384); check(read_pad().cstick_x == 228, "and so does Back"); lift(3); icon(); key(BTN_Z); finger(3, 1020, 384); check(read_pad().cstick_x == 228, "and the Anbernic button"); lift(3);
        Cable cable{gba_port::socket(lower_screen::wake_up)}; check(!cable.gba->connected(), "the socket is empty at first"); icon(); check(cable.gba->connected(), "the first tap plugs it in"); icon(); check(cable.gba->connected(), "and it stays"); key(BTN_Z); read_pad(); shot("g0-menu"); tap(500, kAdvanceY); shot("g0-page"); key(BTN_Z); read_pad(); read_pad(); shot("g1-icon");
        icon(); check(cable.boot(), "a program over the cable"); settle_gba(); settle_gba(); check(gba_port::playing() && !read_pad(PAD_A).buttons, "it runs, and the open list makes way for it"); read_pad(); shot("g3-view"); icon(); shot("g3-icon-running"); finger(3, 1020, 384); check(read_pad().cstick_x == 228, "the icon again: the C-stick is back"); lift(3); tap(793, 92); check(read_pad().buttons == PAD_Z, "and Z"); read_pad();
        icon(); settle_gba(); shot("g4-picture"); const unsigned none = pixel(500, 300); check(none != 0x14151c && none == pixel(0, 0) && none == pixel(1023, 767) && none == pixel(0, 767) && none == pixel(1023, 0), "its picture fills the screen");
        const unsigned plate = pixel(30, 740); check(plate != none && plate != 0x3a3d4d && plate != 0, "the icon is see-through"); const unsigned plate_before = plate;
        p = read_pad(PAD_A); settle_gba(); const unsigned a = pixel(500, 300); check(!p.buttons && p.connected && a != none, "the icon gives it the buttons, and only it"); check(pixel(30, 740) != plate_before && a == pixel(1023, 767), "and the picture changes behind it"); shot("g5-keys");
        read_pad(PAD_B); settle_gba(); const unsigned b = pixel(500, 300); check(b != none && b != a, "B"); read_pad(PAD_UP); settle_gba(); const unsigned up = pixel(500, 300); PadState st{}; st.connected = true; st.stick_x = 128; st.stick_y = 255; lower_screen::pad(st); settle_gba(); check(up != none && pixel(500, 300) == up && st.stick_y == 128, "the stick is its D-pad too"); read_pad(); settle_gba(); check(pixel(500, 300) == none, "let go");
        key(BTN_Z); read_pad(); shot("g6-menu"); key(BTN_Z); read_pad(); read_pad(); settle_gba(); check(pixel(500, 300) == none, "after the menu it is back"); shot("g7-after");
        icon(); check(read_pad(PAD_A).buttons == PAD_A, "the icon again gives them back"); read_pad(); check(gba_port::playing(), "and it runs on"); icon(); check(!read_pad(PAD_A).buttons, "and again"); read_pad();
        key(BTN_Z); read_pad(); tap(500, kAdvanceY); shot("g8-page"); tap(500, row(2)); settle_gba(); check(!gba_port::playing(), "off and on"); key(BTN_Z); read_pad(); read_pad(); shot("g9-waiting"); check(read_pad(PAD_A).buttons == PAD_A, "nothing runs: the game has the buttons"); read_pad(); finger(3, 1020, 384); check(read_pad().cstick_x == 228, "and the C-stick is back"); lift(3);
        check(cable.boot() && (settle_gba(), gba_port::playing()), "and it takes a program again"); gba_port::restart(); settle_gba();
        // Cartridges: a plain one, one in a zip, and files that are none.
        const std::string gba = dir + "/gba", saves = dir + "/saves/gba", backups = dir + "/gba-backups";
        (void)!system(("rm -rf " + gba + " " + dir + "/saves " + backups + "; mkdir -p '" + gba + "/more games' " + saves).c_str());
        const auto rom = homemade_cartridge(); const auto put = [](const std::string& p, const void* b, size_t n) { FILE* f = fopen(p.c_str(), "wb"); fwrite(b, 1, n, f); fclose(f); };
        put(gba + "/Counter.gba", rom.data(), rom.size()); put(gba + "/broken.gba", "abc", 3); put(gba + "/notes.txt", "abc", 3); put(gba + "/more games/half.zip", "PK", 2);
        for (int n = 0; n < 9; ++n) put(gba + "/Game " + char('1' + n) + ".gba", rom.data(), rom.size());
        (void)!system(("cd " + gba + " && python3 -I -c \"import zipfile; z=zipfile.ZipFile('more games/Zipped.zip','w',zipfile.ZIP_DEFLATED); z.writestr('readme.txt','x'); z.write('Counter.gba','a/Counter.GBA'); z.close()\"").c_str());
        cartridge::set_folders({gba, dir + "/nowhere"}, saves, backups); const auto remembered = [](const char* id) { char p[512]{}; (void)!readlink("/proc/self/exe", p, 500); std::string s(p), got; s = s.substr(0, s.rfind('/')) + "/conf/" + id + ".cartridge"; if (FILE* f = fopen(s.c_str(), "r")) { for (int c; (c = fgetc(f)) != EOF;) got += char(c); fclose(f); } return got; };
        const auto games = cartridge::find(); check(games.size() == 13 && games[0].name == "broken" && games[1].name == "Counter" && games[12].name == "Zipped", "the games, subfolders included");
        std::vector<uint8_t> got; std::string error; check(cartridge::read_rom(games[12].path, got, error) && got == rom, "out of a zip"); check(!cartridge::read_rom(games[0].path, got, error) && !cartridge::read_rom(games[11].path, got, error) && !error.empty(), "what is none says so");
        // A save as BananaOS has it, with something past the 32 KB that the game uses.
        { std::vector<uint8_t> old(128 << 10, 0xff); old[0] = 6; old[1] = 0x55; old[0x10000] = 0x44; put(saves + "/Counter.srm", old.data(), old.size()); }
        const auto byte = [&](const char* name, long at) { FILE* f = fopen((saves + "/" + name).c_str(), "rb"); if (!f) return -1; fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, at, SEEK_SET); const int c = fgetc(f); fclose(f); return n == 128 << 10 ? c : -2; };
        icon(); shot("h1-list"); tap(812, 630); shot("h2-page"); tap(212, 630); check(!gba_port::playing() && byte("Counter.srm", 0) == 6, "looking at the list changes nothing"); check(cable.send(0) == 3, "and the cable still waits for the game");
        tap(500, row(1)); usleep(700000); check(gba_port::playing(), "a tap in the list starts it"); shot("h4-plays"); check(byte("Counter.srm", 0) == 7, "its save, one start more"); check(byte("Counter.srm", 1) == 0x55 && byte("Counter.srm", 0x10000) == 0x44, "and the rest of the file as before");
        check(cable.send(0) == 3 && cable.reply[1] == 4 && cable.send(0x14) == 5 && Cable::word(cable.reply) == 7, "the cartridge answers the cable");
        check(!read_pad(PAD_A).buttons, "it has the buttons"); read_pad();
        key(BTN_Z); read_pad(); tap(500, kAdvanceY); tap(500, row(2)); usleep(900000); shot("h5-again"); check(gba_port::playing() && byte("Counter.srm", 0) == 8, "off and on: another start"); key(BTN_Z); read_pad(); read_pad();
        gba_port::restart(); usleep(60000); gba_port::finish(); check(byte("Counter.srm", 0) == 9, "quitting right after a save keeps it");
        check(!system(("test $(ls " + backups + " | wc -l) = 3 && ls " + saves + " | grep -vq tmp && test $(ls " + saves + " | wc -l) = 1").c_str()), "the saves from before are kept, and nothing is left beside the save");
        check(remembered("GTST01") == gba + "/Counter.gba" && remembered("GOLD02").empty(), "the cartridge is remembered for this game");
        const auto page = [&] { key(BTN_Z); read_pad(); tap(500, kAdvanceY); tap(500, row(1)); }; const auto down = [&] { key(BTN_Z); read_pad(); read_pad(); settle_gba(); };
        page(); shot("h5-menu-list"); press(PAD_UP); press(PAD_A); settle_gba(); check(!gba_port::playing() && remembered("GTST01").empty(), "a broken file"); shot("h6-broken"); check(!read_pad(PAD_X).buttons, "the list is back, and says why"); read_pad();
        press(PAD_RIGHT); shot("h7-second"); tap(500, row(5)); usleep(700000); check(gba_port::playing() && byte("Zipped.srm", 0) == 0, "one from a zip, with a new save"); shot("h8-zip"); icon(); icon(); check(byte("Zipped.srm", 0) == 0, "the icon does not start it anew");
        page(); press(PAD_LEFT); press(PAD_A); down(); check(!gba_port::playing() && remembered("GTST01").empty(), "taken out"); usleep(100000); check(cable.boot() && (settle_gba(), gba_port::playing()), "without one it takes a program again");
        gba_port::restart(); settle_gba(); key(BTN_Z); read_pad(); tap(500, kAdvanceY); tap(500, row(0)); shot("h9-off"); key(BTN_Z); read_pad(); read_pad(); check(!cable.gba->connected(), "the cable can be unplugged"); icon(); tap(500, row(1)); usleep(700000); check(gba_port::playing() && !read_pad(PAD_A).buttons, "and a cartridge plays without it"); read_pad(); page(); tap(500, row(0)); down(); check(!gba_port::playing() && !lower_screen::load("GTST01").link_cable, "unplugged is kept"); finger(3, 1020, 384); check(read_pad().cstick_x == 228, "and the C-stick is back"); lift(3);
    }
    key(BTN_Z); shot("9-rows"); tap(500, kHomeY); shot("8-home"); tap(690, 470); check(!quits, "Cancel does not return");
    marker(); tap(500, kHomeY); tap(1024 / 2 - 330 + 100, 768 / 2 + 90); check(quits == 1 && !marker(), "Return ends the game only");
    quits = 0; tap(690, 470);
    tap(500, kQuitY); shot("7-confirm"); tap(690, 470); check(!quits, "Cancel does not quit");
   
    tap(500, kQuitY); read_pad(); press(PAD_A); check(!quits, "A on the question means Cancel first");
    tap(500, kQuitY); tap(1024 / 2 - 330 + 100, 768 / 2 + 90); check(quits == 1 && marker(), "Quit quits, for good");
    { const auto v = lower_screen::load("GTST01"); check(v.half_size && v.skip_one_in == 3 && !v.present_thread, "the game's own settings are kept"); }
    {
        char exe[512]{}; (void)!readlink("/proc/self/exe", exe, 500); std::string conf(exe); conf = conf.substr(0, conf.rfind('/')) + "/conf/settings.ini";
        FILE* f = fopen(conf.c_str(), "w"); fputs("GOLD01.l1_button=1\nGOLD01.frame_skip=0\nGOLD02.frame_skip=1\n", f); fclose(f);
        check(lower_screen::load("GOLD02").skip_one_in == 2, "an older frame skip is kept"); check(lower_screen::load("GOLD01").skip_one_in == kAutoSkip, "an older Off becomes automatic"); key(BTN_Z); read_pad(); key(BTN_Z); read_pad(); // closing saves
        f = fopen(conf.c_str(), "r"); std::string all; char line[128]; while (fgets(line, sizeof line, f)) all += line; fclose(f);
        check(all.find("_button") == all.npos && all.find("map_") == all.npos && all.find("frame_skip") == all.npos, "an older half-press choice makes way for the new controls");
    }
    std::printf("%d failures\n", failures); std::fflush(stdout); _exit(failures != 0);
}
