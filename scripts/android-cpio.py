"""Unpack an Android ramdisk (legacy LZ4 or gzip, concatenated cpio) for inspection.
usage: android-cpio.py RAMDISK [NAME_SUFFIX ...]   list entries, print files whose name ends with a suffix
"""
import struct, sys, zlib
MAGIC = bytes.fromhex("02214c18")

def lz4(s):
    o, i, n = bytearray(), 0, len(s)
    while i < n:
        t = s[i]; i += 1; l = t >> 4
        if l == 15:
            while True:
                b = s[i]; i += 1; l += b
                if b != 255: break
        o += s[i:i + l]; i += l
        if i >= n: break
        back = s[i] | s[i + 1] << 8; i += 2; m = t & 15
        if m == 15:
            while True:
                b = s[i]; i += 1; m += b
                if b != 255: break
        m += 4; st = len(o) - back
        o += o[st:st + m] if back >= m else (bytes(o[st:]) * (m // back + 1))[:m]
    return bytes(o)

def unpack(d):
    out, i = [], 0
    while i < len(d):
        if d[i:i + 4] == MAGIC: i += 4
        elif d[i:i + 2] == b"\x1f\x8b":
            z = zlib.decompressobj(31); out.append(z.decompress(d[i:])); i = len(d) - len(z.unused_data)
        else:
            n = struct.unpack_from("<I", d, i)[0] if i + 4 <= len(d) else 0
            if not n or i + 4 + n > len(d): break
            out.append(lz4(d[i + 4:i + 4 + n])); i += 4 + n
    return b"".join(out)

def entries(c):
    i = 0
    while i + 110 <= len(c):
        if c[i:i + 6] != b"070701": i += 4; continue
        f = [int(c[i + 6 + 8 * j:i + 14 + 8 * j], 16) for j in range(13)]
        name = c[i + 110:i + 109 + f[11]].decode(); a = (i + 110 + f[11] + 3) & ~3
        yield name, f[1], c[a:a + f[6]]; i = (a + f[6] + 3) & ~3

if __name__ == "__main__":
    for name, mode, data in entries(unpack(open(sys.argv[1], "rb").read())):
        print("%o %9d %s" % (mode, len(data), name))
        if any(name.endswith(s) for s in sys.argv[2:]): print(data.decode(errors="replace"))
