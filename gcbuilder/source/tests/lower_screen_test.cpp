// Drives the lower screen as the engine does, with tests/shim.c in place of the hardware.
#include "../lower_screen.hpp"
#include "../report.hpp"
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
uint8_t* gc_mem; std::uint8_t* gcrt::aram() { return nullptr; }
const GxStats& gcrt::gx_stats() { static GxStats s; s.display_copies += 60; s.drawn_frames += 30; return s; }
static unsigned skip;
void gcrt::set_draw_skip(unsigned one_in) { skip = one_in; }
// The guest memory and the ARAM, which the test does not have: the stuck report reads them, and the test makes none.
uint8_t* gc_mem = nullptr;
std::uint8_t* gcrt::aram() { return nullptr; }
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
enum { kFastY = row(0), kPadY = row(1), kWrongY = row(2), kHomeY = row(3), kQuitY = row(4), kCloseY = row(5) };
enum { kSkipY = row(0), kFpsY = row(3), kTempY = row(4), kFastBackY = row(5) };                                   // Speed and picture
enum { kButtonsY = row(0), kSwapY = row(1), kTouchZY = row(2), kSideY = row(3), kSizeY = row(4), kPadBackY = row(6) }; // Controls
static bool marker() { char p[512]{}; (void)!readlink("/proc/self/exe", p, 500); std::string s(p); s = s.substr(0, s.rfind('/')) + "/conf/quit"; const bool is = !access(s.c_str(), F_OK); unlink(s.c_str()); return is; }
static void ev(int fd, int type, int code, int value) { input_event e{}; e.type = type; e.code = code; e.value = value; (void)!write(fd, &e, sizeof e); }
static void settle() { usleep(120000); }
static void finger(int slot, int x, int y) { ev(touch, EV_ABS, ABS_MT_SLOT, slot); ev(touch, EV_ABS, ABS_MT_TRACKING_ID, 7); ev(touch, EV_ABS, ABS_MT_POSITION_X, x); ev(touch, EV_ABS, ABS_MT_POSITION_Y, y); ev(touch, EV_SYN, 0, 0); settle(); }
static void lift(int slot) { ev(touch, EV_ABS, ABS_MT_SLOT, slot); ev(touch, EV_ABS, ABS_MT_TRACKING_ID, -1); ev(touch, EV_SYN, 0, 0); settle(); }
static void tap(int x, int y) { finger(0, x, y); lift(0); }
static void key(int code) { ev(keys, EV_KEY, code, 1); usleep(20000); ev(keys, EV_KEY, code, 0); settle(); }
static PadState read_pad(unsigned buttons = 0, int x = 128) { PadState p{}; p.connected = true; p.buttons = buttons; p.stick_x = x; p.stick_y = p.cstick_x = p.cstick_y = 128; lower_screen::pad(p); return p; }
static void press(unsigned b) { read_pad(b); settle(); read_pad(); settle(); }
static void check(bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); failures += !ok; }
static void shot(const char* n) { std::string c = "cp " + dir + "/panel " + dir + "/" + n + ".raw"; (void)!system(c.c_str()); }
int main() {
    dir = getenv("SHIM");
    mkfifo((dir + "/touch").c_str(), 0600); mkfifo((dir + "/keys").c_str(), 0600);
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
    finger(3, 793, 474); p = read_pad(); check(abs(p.cstick_x - 128) <= 1 && p.cstick_y == 61, "two thirds down");
    lift(3); p = read_pad(); check(p.cstick_x == 128 && p.cstick_y == 128, "lifting centres it");
    tap(100, 100); check(read_pad().cstick_x == 128, "touch elsewhere does nothing");
    key(BTN_Z); shot("3-menu");
    p = read_pad(PAD_A | PAD_START, 255); check(!p.buttons && p.stick_x == 128 && p.connected, "menu open: the game gets nothing"); 
    settle(); read_pad();
    press(PAD_A); shot("4-fast"); check(!skip, "nothing changed yet"); press(PAD_A); check(!skip, "off"); press(PAD_A); check(skip == 2, "frame skip works at once"); shot("4-skip2");
    for (unsigned n : {3u, 4u, 5u, 6u}) { press(PAD_RIGHT); check(skip == n, "one in more"); } shot("4-skip6");
    press(PAD_RIGHT); check(skip == kAutoSkip, "round to automatic"); press(PAD_LEFT); check(skip == 6, "and back"); press(PAD_LEFT); press(PAD_LEFT); press(PAD_LEFT); check(skip == 3, "1 in 3");
    press(PAD_DOWN); press(PAD_A); press(PAD_DOWN); press(PAD_A); shot("4-video");
    tap(500, kFpsY); shot("4-fps-row"); press(PAD_B); check(!read_pad(PAD_X).buttons, "B goes back a page, not to the game"); read_pad(); shot("4-back");
    press(PAD_DOWN); press(PAD_A); shot("5-controls"); press(PAD_UP); press(PAD_UP); press(PAD_UP); press(PAD_RIGHT); shot("5-large"); press(PAD_DOWN); press(PAD_DOWN); shot("5-back-row"); press(PAD_A); shot("5-menu");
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
        p = with({R1}); check(p.buttons == PAD_R && p.trigger_r == 255 && !p.trigger_l, "R1 is R");
        p = with({R2}); check(!p.buttons && p.trigger_r == 140 && !p.trigger_l, "R2 is R halfway");
        p = with({R1, R2}); check(p.buttons == PAD_R && p.trigger_r == 255, "R on top of R halfway is the full press");
        check(with({A, X}).buttons == (PAD_A | PAD_X) && with({B, Y}).buttons == (PAD_B | PAD_Y), "A, B, X and Y are where they are printed");
        finger(1, 793, 92); shot("z1-down"); finger(3, 1020, 384); p = pad(); check(p.buttons == PAD_Z && p.cstick_x == 228, "Z on the touch screen, with the C-stick held");
        lift(1); p = pad(); check(!(p.buttons & PAD_Z) && p.cstick_x == 228, "lifting ends it"); lift(3); shot("z2-up");
        tap(793, 92); check(pad().buttons == PAD_Z && !pad().buttons, "a tap between two reads still counts, once");
        tap(660, 130); check(pad().buttons == PAD_Z, "its left end counts"); tap(926, 130); check(pad().buttons == PAD_Z, "and its right one");
        tap(540, 100); check(!pad().buttons, "beside it is no Z"); tap(231, 92); check(!pad().buttons, "nor is the other corner");
        finger(1, 793, 92); check(pad().cstick_y == 128, "a finger on Z does not move the C-stick"); finger(3, 793, 384); finger(3, 793, 92); p = pad(); check(p.buttons == PAD_Z && p.cstick_y > 200, "a push of the C-stick may go over Z"); lift(1); check(!pad().buttons, "and does not press it"); lift(3);
        open_pad(); tap(500, kTouchZY); shot("z4-row"); close(); shot("z5-left"); tap(231, 92); check(pad().buttons == PAD_Z, "Left: Z is in the left corner"); tap(793, 92); check(!pad().buttons, "and gone from the right one");
        open_pad(); tap(500, kSideY); close(); shot("z6-both-left"); tap(231, 92); check(pad().buttons == PAD_Z, "moving the C-stick leaves Z where it is");
        open_pad(); tap(500, kTouchZY); tap(500, kTouchZY); close(); shot("z7-stick-left"); tap(793, 92); check(pad().buttons == PAD_Z, "Z on the right, the C-stick on the left");
        open_pad(); tap(500, kSideY); tap(500, kSideY); close();
        open_pad(); tap(500, kTouchZY); tap(500, kTouchZY); tap(500, kButtonsY); shot("c1-normal"); cell(cHalf); shot("c2-wait"); push(L2); shot("c3-set"); close(); shot("z3-off");
        tap(793, 92); check(!pad().buttons, "the touch Z can be turned off");
        check(with({L2}).trigger_r == 140 && with({R2}).trigger_l == 140, "R halfway on L2; L halfway takes R2");
        open_pad(); tap(500, kTouchZY); tap(500, kButtonsY); cell(cZ); push(R2); close(); check(with({R2}).buttons == PAD_Z && !with({R2}).trigger_l, "Z on a key");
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
          check(!system(("grep -q '^GTST01.swap_stick=1$' " + dir2 + " && grep -q '^GTST01.map_r_half=64$' " + dir2 + " && ! grep -q 'map_r=' " + dir2).c_str()), "saved for this game, the changed ones only");
          lower_screen::load("GOLD02"); check(with({Up}).buttons == PAD_UP && with({A}).buttons == PAD_A, "another game has its own");
          lower_screen::load("GTST01"); check(with({B}).buttons == PAD_X && with({Up}).stick_y == 228, "and this one keeps them"); }
        open_controls(); cell(cHalf); shot("c7-wait"); usleep(10500000); shot("c8-gave-up"); push(R2); cell(cReset); shot("c9-reset"); cell(cBack); shot("c10-back"); close();
        check(with({L2}).trigger_l == 140 && with({R2}).trigger_r == 140 && with({A}).buttons == PAD_A && with({Up}).buttons == PAD_UP && with({SDL_CONTROLLER_BUTTON_START}).buttons == PAD_START && !with({L3}).buttons, "Reset");
        SDL_GameControllerClose(c); SDL_JoystickDetachVirtual(n);
    }
    lower_screen::field(60); usleep(500000); lower_screen::field(120); usleep(1300000); shot("6-fps");
    const auto heat = [](const char* n) { FILE* f = fopen((dir + "/temp").c_str(), "w"); fputs(n, f); fclose(f); };
    heat("62345\n"); key(BTN_Z); read_pad(); tap(500, kFastY); tap(500, kTempY); key(BTN_Z); read_pad(); shot("6-fps-temp"); heat("69999\n"); usleep(1300000); shot("6-hotter");
    check(system(("cmp -s " + dir + "/6-fps-temp.raw " + dir + "/6-hotter.raw").c_str()), "the temperature keeps up by itself");
    key(BTN_Z); read_pad(); tap(500, kFastY); tap(500, kFpsY); key(BTN_Z); read_pad(); shot("6-temp"); unlink((dir + "/temp").c_str());
    key(BTN_Z); check(!read_pad(PAD_X).buttons, "open again"); read_pad();
    { input_event e[6]{}; const int v[6][2] = {{ABS_MT_SLOT, 0}, {ABS_MT_TRACKING_ID, 9}, {ABS_MT_POSITION_X, 500}, {ABS_MT_POSITION_Y, kCloseY}, {ABS_MT_TRACKING_ID, -1}, {0, 0}};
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
