# raw2png.py FOLDER: the panel dumps as PNG.
import sys, glob
from PIL import Image
for f in sorted(glob.glob(sys.argv[1] + "/*.raw")):
    Image.frombuffer("RGB", (1024, 768), open(f, "rb").read(), "raw", "BGRX", 1024 * 4 + 256, 1).save(f[:-3] + "png")
