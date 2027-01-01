"""List or extract members of a remote zip with HTTP range requests.
usage: zip-peek.py URL            list members
       zip-peek.py URL OUT NAME.. extract members (by suffix) into OUT
"""
import io, os, sys, urllib.request, zipfile

class Remote(io.RawIOBase):
    def __init__(self, url):
        self.url, self.pos = url, 0
        # A one-byte GET also works for signed links, which reject HEAD.
        with urllib.request.urlopen(urllib.request.Request(url, headers={"Range": "bytes=0-0"}), timeout=30) as r:
            self.size = int(r.headers["Content-Range"].split("/")[1])
    def seekable(self): return True
    def readable(self): return True
    def tell(self): return self.pos
    def seek(self, off, whence=0):
        self.pos = off + (0, self.pos, self.size)[whence]
        return self.pos
    def readinto(self, buf):
        n = min(len(buf), self.size - self.pos)
        if n <= 0: return 0
        rng = {"Range": f"bytes={self.pos}-{self.pos + n - 1}"}
        with urllib.request.urlopen(urllib.request.Request(self.url, headers=rng), timeout=60) as r:
            if r.status != 206: raise OSError("server ignored the range request")
            data = r.read(n)
        buf[:len(data)] = data
        self.pos += len(data)
        return len(data)

z = zipfile.ZipFile(io.BufferedReader(Remote(sys.argv[1]), 4 << 20))
if len(sys.argv) < 4:
    for i in z.infolist(): print(f"{i.file_size:>12} {i.compress_size:>12} {i.filename}")
else:
    os.makedirs(sys.argv[2], exist_ok=True)
    for want in sys.argv[3:]:
        for i in z.infolist():
            if os.path.basename(i.filename) == want:
                out = os.path.join(sys.argv[2], os.path.basename(i.filename))
                with z.open(i) as s, open(out, "wb") as d:   # zipfile checks the CRC at EOF
                    while chunk := s.read(4 << 20): d.write(chunk)
                print(out, i.file_size)
