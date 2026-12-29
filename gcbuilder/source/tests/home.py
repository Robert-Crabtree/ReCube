# home.py BUILD-FOLDER: goes through the home screen with a pad and leaves pictures of both screens in BUILD-FOLDER/home.
import os, shutil, struct, subprocess, sys, time
from PIL import Image
s = os.path.abspath(sys.argv[1]); here = os.path.dirname(os.path.abspath(__file__)); out = s + "/home"
shutil.rmtree(out, ignore_errors=True); os.makedirs(out)
for f in ("touch", "keys", "pad"):
    if not os.path.exists(f"{s}/{f}"): os.mkfifo(f"{s}/{f}")
shutil.rmtree(s + "/gc", ignore_errors=True); subprocess.run([sys.executable, "-I", here + "/make-discs.py", s + "/gc"], check=True); os.remove(s + "/gc/alpha.plain")
x = subprocess.Popen(["Xvfb", ":77", "-screen", "0", "1024x768x24", "-nocursor"], stderr=subprocess.DEVNULL); time.sleep(1)
env = dict(os.environ, DISPLAY=":77", SHIM=s, LD_PRELOAD=s + "/shim.so", GCB_WINDOWED="1", LIBGL_ALWAYS_SOFTWARE="1", SDL_VIDEO_X11_FORCE_EGL="1")
t = open(s + "/pad", "r+b", buffering=0); n = 0
def start(*a): 
    p = subprocess.Popen([s + "/hometest", s + "/gc", *a], env=env, stdout=subprocess.PIPE, text=True, cwd=s); time.sleep(1.2); return p
def press(button, times=1):
    for _ in range(times):
        for v in (1, 0): t.write(bytes((button, v))); time.sleep(.07)
def shot(name):
    global n; n += 1; time.sleep(.25)
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "x11grab", "-video_size", "1024x768", "-i", ":77", "-frames:v", "1", out + "/t.png"], check=True)
    low = Image.frombuffer("RGB", (1024, 768), open(s + "/panel", "rb").read(), "raw", "BGRX", 1024 * 4 + 256, 1)
    assert low.getcolors() == [(1024 * 768, (0x4a,) * 3)], "the lower screen is not plain grey"
    both = Image.new("RGB", (1024, 1546), "white"); both.paste(Image.open(out + "/t.png").convert("RGB"), (0, 0)); both.paste(low, (0, 778)); both.save(f"{out}/{n:02}-{name}.png")
def until(done, secs=40):
    end = time.time() + secs
    while not done():
        assert time.time() < end, "the recomp never finished"
        time.sleep(.1)
    time.sleep(.6)
rom = s + "/gc/Alpha Racing (USA).iso"; beta = s + "/gc/recomps/Beta Quest (Europe)/recomp.ini"
UP, DOWN, LEFT, RIGHT, A, B = 13, 14, 15, 16, 1, 0 # as the RG DS Plus numbers them
try:
    p = start(); shot("empty"); press(A); shot("roms")
    press(B); press(A); press(DOWN, 2); press(A); shot("broken")
    press(UP, 2); press(A); shot("options"); press(UP, 2); press(RIGHT); shot("dont-keep")
    press(DOWN); press(A); shot("dont-keep-full"); press(DOWN); press(A); time.sleep(.4); shot("working"); until(lambda: not os.path.exists(rom)); shot("ready")
    press(A); shot("recomps"); assert not os.path.exists(rom)
    press(DOWN); press(A); press(A); press(A); until(lambda: os.path.exists(beta)); press(A); shot("two")
    press(A, 1); print(p.communicate(timeout=5)[0])
    p = start("The game stopped because of an error. The details are in gcbuilder/log.txt."); shot("after-error")
    press(DOWN, 2); press(A, 3); time.sleep(.3); press(B); time.sleep(.5); shot("stopped"); press(B); shot("back")
    press(UP); press(A); print(p.communicate(timeout=5)[0])
finally:
    p.kill(); x.kill()
