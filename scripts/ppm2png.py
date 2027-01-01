"""usage: ppm2png.py IN.ppm OUT.png   convert a binary P6 image, standard library only"""
import struct, sys, zlib
d = open(sys.argv[1], "rb").read()
f, p = [], 0
while len(f) < 4:
    e = p
    while d[e] not in b" \n\t\r": e += 1
    f.append(d[p:e]); p = e + 1
w, h = int(f[1]), int(f[2])
raw = b"".join(b"\0" + d[p + y * w * 3:p + (y + 1) * w * 3] for y in range(h))
c = lambda t, b: struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b))
open(sys.argv[2], "wb").write(b"\x89PNG\r\n\x1a\n" + c(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + c(b"IDAT", zlib.compress(raw)) + c(b"IEND", b""))
print(w, h, "distinct bytes", len(set(d[p:])))
