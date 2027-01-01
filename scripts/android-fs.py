"""Read files from the logical ext4 partitions inside out/android/system.img (read-only).
usage: android-fs.py ls   PARTITION [PATH]     recursive listing
       android-fs.py cat  PARTITION PATH
       android-fs.py get  PARTITION PATH DEST  extract a file or a directory tree
"""
import os, struct, sys
IMG = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "out", "android", "system.img")

def logical(f, want):
    f.seek(512); h = f.read(92)
    lba, n, sz = struct.unpack_from("<QII", h, 72)
    f.seek(lba * 512); t = f.read(n * sz)
    base = next(struct.unpack_from("<Q", t, i * sz + 32)[0] * 512 for i in range(n)
                if t[i * sz + 56:i * sz + 128].decode("utf-16le").rstrip("\0") == "super")
    f.seek(base + 4096 * 3); m = f.read(1 << 18)
    if struct.unpack_from("<I", m)[0] != 0x414C5030: raise SystemExit("bad super metadata")
    T = m[struct.unpack_from("<I", m, 8)[0]:]
    (po, pn, ps), (eo, en, es) = (struct.unpack_from("<III", m, 80 + 12 * i) for i in range(2))
    for i in range(pn):
        p = T[po + i * ps:]
        if p[:36].rstrip(b"\0").decode() == want:
            first, count = struct.unpack_from("<II", p, 40)
            if count != 1: raise SystemExit("only single-extent partitions are supported")
            size, kind, sector, _ = struct.unpack_from("<QIQI", T, eo + first * es)
            return base + sector * 512
    raise SystemExit("no logical partition " + want)

class Ext4:
    def __init__(self, f, base):
        self.f, self.base = f, base
        s = self.at(1024, 1024)
        if s[56:58] != b"\x53\xef": raise SystemExit("not ext4")
        self.bs = 1024 << struct.unpack_from("<I", s, 24)[0]
        self.first = struct.unpack_from("<I", s, 20)[0]
        self.ipg = struct.unpack_from("<I", s, 40)[0]
        self.isz = struct.unpack_from("<H", s, 88)[0]
        self.dsz = struct.unpack_from("<H", s, 254)[0] if struct.unpack_from("<I", s, 96)[0] & 0x80 else 32
    def at(self, off, n): self.f.seek(self.base + off); return self.f.read(n)
    def inode(self, n):
        g, i = divmod(n - 1, self.ipg)
        d = self.at((self.first + 1) * self.bs + g * self.dsz, self.dsz)
        t = struct.unpack_from("<I", d, 8)[0] | (struct.unpack_from("<I", d, 40)[0] << 32 if self.dsz >= 64 else 0)
        return self.at(t * self.bs + i * self.isz, self.isz)
    def extents(self, node):
        _, n, _, depth = struct.unpack_from("<HHHH", node)
        for i in range(n):
            a, b, c, d = struct.unpack_from("<IHHI", node, 12 + 12 * i)
            if depth: yield from self.extents(self.at((struct.unpack_from("<I", node, 16 + 12 * i)[0] | struct.unpack_from("<H", node, 20 + 12 * i)[0] << 32) * self.bs, self.bs))
            else: yield a, b & 0x7FFF if b > 32768 else b, c << 32 | d
    def data(self, ino):
        size = struct.unpack_from("<I", ino, 4)[0] | struct.unpack_from("<I", ino, 108)[0] << 32
        mode, flags = struct.unpack_from("<H", ino)[0], struct.unpack_from("<I", ino, 32)[0]
        if mode >> 12 == 10 and size < 60: return ino[40:40 + size]
        out = bytearray(size)
        if flags & 0x80000: runs = self.extents(ino[40:100])
        else:   # block maps, used by deduplicated Android images
            runs = self.blocks(ino, -(-size // self.bs))
        for lb, n, pb in runs:
            o = lb * self.bs
            if o < size and pb: out[o:min(size, o + n * self.bs)] = self.at(pb * self.bs, min(n * self.bs, size - o))
        return bytes(out)
    def blocks(self, ino, total):
        p = self.bs // 4
        def table(b, level):
            if not b: yield from (0 for _ in range(p ** level)); return
            for x in struct.unpack(f"<{p}I", self.at(b * self.bs, self.bs)):
                if level == 1: yield x
                else: yield from table(x, level - 1)
        def every():
            w = struct.unpack_from("<15I", ino, 40)
            yield from w[:12]
            for level in (1, 2, 3): yield from table(w[11 + level], level)
        for i, b in zip(range(total), every()): yield i, 1, b
    def names(self, ino):
        d, o = self.data(ino), 0
        while o + 8 <= len(d):
            n, rl, nl, _ = struct.unpack_from("<IHBB", d, o)
            if n and d[o + 8:o + 8 + nl] not in (b".", b".."): yield d[o + 8:o + 8 + nl].decode(), n
            if rl < 8: break
            o += rl
    def find(self, path):
        n = 2
        for part in filter(None, path.split("/")):
            n = dict(self.names(self.inode(n))).get(part) or sys.exit("not found: " + path)
        return n
    def walk(self, path, n):
        ino = self.inode(n); kind = struct.unpack_from("<H", ino)[0] >> 12
        yield path, kind, ino
        if kind == 4:
            for name, k in sorted(self.names(ino)): yield from self.walk(path.rstrip("/") + "/" + name, k)

if __name__ == "__main__":
    op, part, *rest = sys.argv[1:]
    with open(IMG, "rb") as f:
        fs = Ext4(f, logical(f, part)); path = "/" + (rest[0] if rest else "").strip("/")
        if op == "cat": sys.stdout.buffer.write(fs.data(fs.inode(fs.find(path))))
        else:
            for p, kind, ino in fs.walk(path, fs.find(path)):
                if op == "ls":
                    print("%s %9d %s%s" % ({4: "d", 8: "-", 10: "l"}.get(kind, "?"), struct.unpack_from("<I", ino, 4)[0], p,
                                           " -> " + fs.data(ino).decode() if kind == 10 else ""))
                elif op == "get":
                    rel = p[len(path):].strip("/"); to = os.path.join(rest[1], *rel.split("/")) if rel else rest[1]
                    if kind == 4: os.makedirs(to, exist_ok=True)
                    elif kind == 8:
                        os.makedirs(os.path.dirname(to) or ".", exist_ok=True)
                        with open(to, "wb") as o: o.write(fs.data(ino))
