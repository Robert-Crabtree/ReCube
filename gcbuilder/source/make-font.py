# Writes font.bin for canvas.cpp from DejaVu Sans Bold (free licence, see DejaVu's LICENSE).
import sys
from PIL import Image, ImageDraw, ImageFont
out = bytearray()
for size in (28, 46):
    font = ImageFont.truetype(sys.argv[1], size)
    chars = [chr(c) for c in range(32, 127)]
    ascent, descent = font.getmetrics()
    w, h = max(font.getbbox(c)[2] for c in chars) + 1, ascent + descent
    out += bytes([w, h]) + bytes(round(font.getlength(c)) for c in chars)
    for c in chars:
        cell = Image.new("L", (w, h))
        ImageDraw.Draw(cell).text((0, 0), c, 255, font)
        out += cell.tobytes()
open(sys.argv[2], "wb").write(out)
