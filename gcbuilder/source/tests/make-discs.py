# make-discs.py FOLDER: homemade GameCube discs for the tests, as ISO, CISO, GCZ and broken files. No game content.
import os, random, struct, sys, zlib
out = sys.argv[1]; os.makedirs(out + "/sub", exist_ok=True)
SIZE = 24 << 20 # a trimmed copy
def filler(id_, number, sector): # what the real mastering tool writes, compared with a real disc
    M = 0xFFFFFFFF
    n = (int.from_bytes(bytes((id_[2], id_[1], (id_[3] + id_[2]) & 255, (id_[0] + id_[1]) & 255)), "big") ^ number) * 0x260BCD5 & M ^ sector * 0x1EF29123 & M
    b = []
    for _ in range(17):
        w = 0
        for _ in range(32): n = (n * 0x5D588B65 + 1) & M; w = w >> 1 | n & 0x80000000
        b.append(w)
    b[16] ^= b[0] >> 9 ^ b[16] << 23 & M
    for i in range(17, 521): b.append(b[i - 17] << 23 & M ^ b[i - 16] >> 9 ^ b[i - 1])
    def forward():
        for i in range(521): b[i] ^= b[i - 32]
    for _ in range(4): forward()
    o = bytearray()
    while len(o) < 0x8000:
        for w in b: o += bytes((w >> 24, w >> 18 & 255, w >> 8 & 255, w & 255))
        forward()
    return bytes(o[:0x8000])
def disc(id_, title, colour, seed):
    r = random.Random(seed)
    img = bytearray(SIZE)
    for n in range(0x500000 // 0x8000, 0x700000 // 0x8000): img[n * 0x8000:(n + 1) * 0x8000] = filler(id_, 0, n)
    img[0x7f4321:0x7f4325] = b"HERE" # data in no file, which the shrunk copy has to keep
    img[0:6] = id_; struct.pack_into(">I", img, 0x1C, 0xC2339F3D); struct.pack_into(">II", img, 0x2454, 0x800, 0x400)
    hdr = bytearray(0x100); struct.pack_into(">I", hdr, 0, 0x100); struct.pack_into(">I", hdr, 0x48, 0x80003100); struct.pack_into(">I", hdr, 0x90, 32); struct.pack_into(">I", hdr, 0xE0, 0x80003100)
    img[0x20000:0x20120] = bytes(hdr) + struct.pack(">8I", *([0x60000000] * 7 + [0x4E800020]))
    bnr = bytearray(0x1960); bnr[0:4] = b"BNR1"
    for i in range(96 * 32): struct.pack_into(">H", bnr, 0x20 + i * 2, 0x8000 | (colour if (i // 16) % 2 else colour >> 1 & 0x3DEF))
    bnr[0x1820:0x1820 + len(title)] = title; bnr[0x1860:0x1860 + len(title)] = title; bnr[0x18A0:0x18AB] = b"Test Studio"
    files = [(b"opening.bnr", 0x40000, bytes(bnr)), (b"level.dat", 0x900000 + 0x8000, r.randbytes(0x123457)), (b"empty.dat", 0, b""), (b"zero.dat", 0x1000000, bytes(0x50000)), (b"last.dat", SIZE - 0x9001, r.randbytes(0x9001))]
    names, entries = b"", struct.pack(">III", 0x01000000, 0, len(files) + 1)
    for name, at, data in files:
        entries += struct.pack(">III", len(names), at, len(data)); names += name + b"\0"; img[at:at + len(data)] = data if data else img[at:at]
    fst = entries + names; img[0x30000:0x30000 + len(fst)] = fst
    struct.pack_into(">IIII", img, 0x420, 0x20000, 0x30000, len(fst), len(fst))
    return bytes(img)
def ciso(img, block=0x200000):
    head = bytearray(b"CISO" + struct.pack("<I", block) + bytes(0x7FF8)); body = b""
    for n in range((len(img) + block - 1) // block): head[8 + n] = 1; body += img[n * block:(n + 1) * block]
    return bytes(head) + body
def gcz(img, block=0x4000):
    n = (len(img) + block - 1) // block; at, sums, body = [], [], []; pos = 0
    for i in range(n):
        plain = img[i * block:(i + 1) * block].ljust(block, b"\0"); packed = zlib.compress(plain, 9)
        raw = len(packed) >= block - 10
        if raw: packed = plain
        at.append(pos | (1 << 63 if raw else 0)); sums.append(zlib.adler32(packed)); body.append(packed); pos += len(packed)
    return struct.pack("<IIQQII", 0xB10BC001, 0, pos, len(img), block, n) + struct.pack("<%dQ" % n, *at) + struct.pack("<%dI" % n, *sums) + b"".join(body)
a = disc(b"GAAE01", b"Alpha Racing", 0x7C80, 1)
def put(name, data): open(out + "/" + name, "wb").write(data)
put("Alpha Racing (USA).iso", a)
put("Beta Quest (Europe).ciso", ciso(disc(b"GBBP01", b"Beta Quest", 0x03E8, 2)))
put("sub/Gamma v1.1.gcz", gcz(disc(b"GCCE01", b"Gamma", 0x211F, 3)))
put("Delta.nkit.iso", disc(b"GDDE01", b"\x83\x65\x83\x58", 0x7FE0, 4))
wii = bytearray(a[:0x100000]); wii[0x18:0x20] = struct.pack(">II", 0x5D1C9EA3, 0); put("Some Wii Game.iso", wii)
b = gcz(a); put("Broken.gcz", b[:len(b) // 2]); put("Notes.txt", b"hi"); put("Old.wbfs", b"WBFS" + bytes(1000))
put("alpha.plain", a)
