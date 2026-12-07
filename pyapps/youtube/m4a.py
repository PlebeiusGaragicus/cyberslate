"""
m4a.py — YouTube's audio file made one Audiobooks plays and names (docs/proposal-youtube-audio.md).

YouTube's m4a is fragmented (DASH: an empty moov, then a moof + mdat per few seconds); mp4.c reads only a plain
moov's sample tables. remux() writes the same AAC samples, untouched and in order, as a plain M4A: one moov first
(stsd copied, stts/stsc/stsz/stco from the fragments' trun boxes, a chunk per fragment), its tags (©nam the title,
©ART and aART the channel, ©alb the book's title again: abook.c names a book in a
folder by ©alb, an M4B's way; covr a picture) and Nero's chapters (chpl: what mp4.c reads), then one mdat.

The source may be several files that are one stream (the download's pieces, in order): nothing is joined first, the
samples are copied once. Pure Python, no dependencies: tools/youtube-test.py checks it against ffmpeg's fragments
and the host build's abook-index.
"""
import os
import struct
from typing import BinaryIO, Callable


class Joined:
    """Files read as one: their bytes one after another (the pieces of a download)."""
    def __init__(self, paths: "list[str]"):
        self.paths = list(paths)
        self.sizes = [os.path.getsize(p) for p in self.paths]
        self.size = sum(self.sizes)
        self._f: "BinaryIO | None" = None
        self._i = -1

    def read_at(self, off: int, n: int) -> bytes:
        out = []
        base = 0
        for i, s in enumerate(self.sizes):
            if n <= 0: break
            if off < base + s:
                if self._i != i:
                    if self._f: self._f.close()
                    self._f, self._i = open(self.paths[i], "rb"), i
                self._f.seek(off - base)
                b = self._f.read(min(n, base + s - off))
                out.append(b)
                off += len(b)
                n -= len(b)
            base += s
        return b"".join(out)

    def close(self) -> None:
        if self._f: self._f.close()
        self._f, self._i = None, -1


def _boxes(src: Joined, off: int, end: int):
    """(type, start, header length, size) of each box between OFF and END."""
    while off + 8 <= end:
        h = src.read_at(off, 16)
        size, t = struct.unpack(">I4s", h[:8])
        hl = 8
        if size == 1: size, hl = struct.unpack(">Q", h[8:16])[0], 16
        elif size == 0: size = end - off
        if size < hl or off + size > end: raise ValueError("a broken box at %d" % off)
        yield t, off, hl, size
        off += size


def _kids(b: bytes, off: int = 0, end: "int | None" = None) -> "dict[bytes, tuple[int, int]]":
    """A box's children in memory: {type: (payload start, end)} (the first of each type)."""
    end = len(b) if end is None else end
    out: "dict[bytes, tuple[int, int]]" = {}
    while off + 8 <= end:
        size, t = struct.unpack(">I4s", b[off:off + 8])
        hl = 8
        if size == 1: size, hl = struct.unpack(">Q", b[off + 8:off + 16])[0], 16
        elif size == 0: size = end - off
        if size < hl or off + size > end: break
        out.setdefault(t, (off + hl, off + size))
        off += size
    return out


def _box(t: bytes, *parts: bytes) -> bytes:
    body = b"".join(parts)
    return struct.pack(">I4s", 8 + len(body), t) + body


def _full(t: bytes, version: int, flags: int, *parts: bytes) -> bytes:
    return _box(t, struct.pack(">I", version << 24 | flags), *parts)


class Track:
    """What the fragments say: the samples' sizes and durations, each fragment's run of them and where it starts."""
    def __init__(self) -> None:
        self.timescale = 0
        self.stsd = b""                       # (the whole stsd box, as it came)
        self.sizes: "list[int]" = []
        self.durs: "list[int]" = []
        self.runs: "list[tuple[int, int, int]]" = []   # (where its data starts in the source, its bytes, its samples)


def read_fragments(src: Joined) -> Track:
    tr = Track()
    trex_dur = trex_size = 0
    for t, off, hl, size in _boxes(src, 0, src.size):
        if t == b"moov":
            mv = src.read_at(off + hl, size - hl)
            k = _kids(mv)
            if b"mvex" in k:
                mx = _kids(mv, *k[b"mvex"])
                if b"trex" in mx:
                    a, _ = mx[b"trex"]
                    _, _, _, trex_dur, trex_size, _ = struct.unpack(">IIIIII", mv[a:a + 24])
            if b"trak" not in k: raise ValueError("no track")
            tk = _kids(mv, *k[b"trak"])
            md = _kids(mv, *tk[b"mdia"])
            a, _ = md[b"mdhd"]
            ver = mv[a]
            tr.timescale = struct.unpack(">I", mv[a + 20:a + 24] if ver == 1 else mv[a + 12:a + 16])[0]
            st = _kids(mv, *_kids(mv, *md[b"minf"])[b"stbl"])
            a, e = st[b"stsd"]
            tr.stsd = _box(b"stsd", mv[a:e])
        elif t == b"moof":
            mf = src.read_at(off + hl, size - hl)
            k = _kids(mf)
            if b"traf" not in k: continue
            a0, e0 = k[b"traf"]
            tf = _kids(mf, a0, e0)
            a, _ = tf[b"tfhd"]
            fl = struct.unpack(">I", mf[a:a + 4])[0] & 0xFFFFFF
            p = a + 8
            base = off   # (default-base-is-moof, or no base offset: the moof's first byte)
            if fl & 0x01: base = struct.unpack(">Q", mf[p:p + 8])[0]; p += 8
            if fl & 0x02: p += 4
            d_dur, d_size = trex_dur, trex_size
            if fl & 0x08: d_dur = struct.unpack(">I", mf[p:p + 4])[0]; p += 4
            if fl & 0x10: d_size = struct.unpack(">I", mf[p:p + 4])[0]; p += 4
            # every trun of the traf (one in YouTube's; more are read the same way)
            q = a0
            while q + 8 <= e0:
                bs, bt = struct.unpack(">I4s", mf[q:q + 8])
                if bs < 8: break
                if bt == b"trun":
                    r = q + 8
                    vf = struct.unpack(">I", mf[r:r + 4])[0]
                    tfl = vf & 0xFFFFFF
                    n = struct.unpack(">I", mf[r + 4:r + 8])[0]
                    r += 8
                    data = base
                    if tfl & 0x01: data = base + struct.unpack(">i", mf[r:r + 4])[0]; r += 4
                    if tfl & 0x04: r += 4
                    total = 0
                    for _ in range(n):
                        dur, sz = d_dur, d_size
                        if tfl & 0x100: dur = struct.unpack(">I", mf[r:r + 4])[0]; r += 4
                        if tfl & 0x200: sz = struct.unpack(">I", mf[r:r + 4])[0]; r += 4
                        if tfl & 0x400: r += 4
                        if tfl & 0x800: r += 4
                        tr.sizes.append(sz)
                        tr.durs.append(dur)
                        total += sz
                    if n: tr.runs.append((data, total, n))
                q += bs
    if not tr.timescale or not tr.stsd: raise ValueError("no audio track")
    if not tr.runs: raise ValueError("no samples")
    if any(d + n > src.size for d, n, _ in tr.runs): raise ValueError("the file is cut short")
    return tr


def _tag(name: bytes, kind: int, data: bytes) -> bytes:
    return _box(name, _box(b"data", struct.pack(">II", kind, 0), data))


def _udta(title: str, artist: str, album: str, cover: bytes, chaps: "list[tuple[float, str]]") -> bytes:
    tags = []
    if title: tags.append(_tag(b"\xa9nam", 1, title.encode("utf-8")))
    if artist: tags += [_tag(b"\xa9ART", 1, artist.encode("utf-8")), _tag(b"aART", 1, artist.encode("utf-8"))]
    if album: tags.append(_tag(b"\xa9alb", 1, album.encode("utf-8")))
    if cover: tags.append(_tag(b"covr", 14 if cover[:4] == b"\x89PNG" else 13, cover))
    hdlr = _full(b"hdlr", 0, 0, struct.pack(">I4s", 0, b"mdir"), b"appl", b"\0" * 9)
    parts = [_full(b"meta", 0, 0, hdlr, _box(b"ilst", *tags))]
    if chaps:
        c = [struct.pack(">IB", 0, min(len(chaps), 255))]
        for ms, name in chaps[:255]:
            t = name.encode("utf-8")[:255]
            c.append(struct.pack(">QB", int(ms * 10000), len(t)) + t)
        parts.insert(0, _full(b"chpl", 1, 0, *c))
    return _box(b"udta", *parts)


def _moov(tr: Track, offsets: "list[int]", co64: bool, udta: bytes) -> bytes:
    ts, dur = tr.timescale, sum(tr.durs)
    big = dur > 0xFFFFFFFF
    v = 1 if big else 0
    tm = (lambda x: struct.pack(">Q", x)) if big else (lambda x: struct.pack(">I", x))
    zero_t = tm(0) + tm(0)   # (made and changed: not said)
    matrix = struct.pack(">9I", 0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000)
    mvhd = _full(b"mvhd", v, 0, zero_t, struct.pack(">I", ts), tm(dur), struct.pack(">IH", 0x10000, 0x100), b"\0" * 10,
                 matrix, b"\0" * 24, struct.pack(">I", 2))
    tkhd = _full(b"tkhd", v, 3, zero_t, struct.pack(">II", 1, 0), tm(dur), b"\0" * 8, struct.pack(">hhhH", 0, 0, 0x100, 0),
                 matrix, struct.pack(">II", 0, 0))
    mdhd = _full(b"mdhd", v, 0, zero_t, struct.pack(">I", ts), tm(dur), struct.pack(">HH", 0x55C4, 0))
    hdlr = _full(b"hdlr", 0, 0, struct.pack(">I4s", 0, b"soun"), b"\0" * 12, b"SoundHandler\0")
    stts, last, n = [], None, 0   # (runs of equal durations)
    for d in tr.durs:
        if d == last: n += 1
        else:
            if last is not None: stts.append((n, last))
            last, n = d, 1
    stts.append((n, last))
    stsc, prev = [], None   # (a chunk a fragment: an entry where the count changes)
    for i, (_, _, cnt) in enumerate(tr.runs):
        if cnt != prev: stsc.append((i + 1, cnt, 1)); prev = cnt
    stbl = _box(b"stbl", tr.stsd,
                _full(b"stts", 0, 0, struct.pack(">I", len(stts)), b"".join(struct.pack(">II", c, d) for c, d in stts)),
                _full(b"stsc", 0, 0, struct.pack(">I", len(stsc)), b"".join(struct.pack(">III", *e) for e in stsc)),
                _full(b"stsz", 0, 0, struct.pack(">II", 0, len(tr.sizes)), struct.pack(">%dI" % len(tr.sizes), *tr.sizes)),
                _full(b"co64", 0, 0, struct.pack(">I", len(offsets)), struct.pack(">%dQ" % len(offsets), *offsets)) if co64 else
                _full(b"stco", 0, 0, struct.pack(">I", len(offsets)), struct.pack(">%dI" % len(offsets), *offsets)))
    minf = _box(b"minf", _full(b"smhd", 0, 0, b"\0" * 4),
                _box(b"dinf", _full(b"dref", 0, 0, struct.pack(">I", 1), _full(b"url ", 0, 1))), stbl)
    trak = _box(b"trak", tkhd, _box(b"mdia", mdhd, hdlr, minf))
    return _box(b"moov", mvhd, trak, udta)


def remux(paths: "list[str]", out: str, title: str = "", artist: str = "", album: str = "", cover: bytes = b"",
          chaps: "list[tuple[float, str]] | None" = None, step: "Callable[[float], None] | None" = None) -> float:
    """PATHS (one stream, in order) → OUT, a plain M4A with those tags and chapters ([(ms, title)]); the length in ms.
    STEP(fraction) as the samples are copied. Raises ValueError for a file that isn't a fragmented MP4 with audio."""
    src = Joined(paths)
    try:
        tr = read_fragments(src)
        ftyp = _box(b"ftyp", b"M4A ", struct.pack(">I", 0), b"M4A mp42isom")
        udta = _udta(title, artist, album, cover, chaps or [])
        total = sum(n for _, n, _ in tr.runs)
        co64 = False
        for _ in range(2):   # (the moov's size, then the offsets in it: co64 only past 4 GB)
            head = len(ftyp) + len(_moov(tr, [0] * len(tr.runs), co64, udta)) + 16
            if head + total <= 0xFFFFFFFF or co64: break
            co64 = True
        offs, at = [], head
        for _, n, _ in tr.runs: offs.append(at); at += n
        moov = _moov(tr, offs, co64, udta)
        tmp = out + ".part"
        with open(tmp, "wb") as f:
            f.write(ftyp)
            f.write(moov)
            f.write(struct.pack(">I4sQ", 1, b"mdat", 16 + total))   # (a 64-bit size always: the head is 16 bytes)
            done = 0
            for data, n, _ in tr.runs:
                k = 0
                while k < n:
                    b = src.read_at(data + k, min(1 << 20, n - k))
                    if not b: raise ValueError("the file is cut short")
                    f.write(b)
                    k += len(b)
                done += n
                if step: step(done / total)
        os.replace(tmp, out)
        return sum(tr.durs) * 1000.0 / tr.timescale
    finally:
        src.close()
