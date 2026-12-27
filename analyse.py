#!/usr/bin/env python3
"""Reads PICA200 KATs dumps (source/utils/dump.h).

  analyse.py list A.bin                       every record with status, differences and timings
  analyse.py png A.bin OUTDIR [prefix]        one PNG per buffer (depth as grey, stencil apart)
  analyse.py diff A.bin B.bin [--png OUTDIR] [prefix]
                                              the worst channel difference and the pixels beyond the tolerance of A
                                              of every test, and with --png an image of A, B and |A-B| x8
  analyse.py times A.bin [B.bin ...]          guest and host time per test, side by side
"""
import struct
import sys
import zlib
from pathlib import Path

HEADER = struct.Struct("<4I")
RECORD = struct.Struct("<2I64s4I2Q2q4I")
BUF = struct.Struct("<8I")
DUMP_MAGIC, RECORD_MAGIC = 0x4454414B, 0x4345524B
STATUS = ["PASS", "FAIL", "NOANS", "GUARD", "SHAPE", "TIME", "SKIP", "CORR", "UB", "CRASH"]
COLOR_NAMES = ["rgba8", "rgb8", "rgb5a1", "rgb565", "rgba4"]
DEPTH_NAMES = {0: "d16", 2: "d24", 3: "d24s8"}
SYSCLOCK_ARM11 = 268111856


def read_renames():
    """The current id of each old test id (empty for a removed test), from renames.tsv when there is one."""
    out = {}
    path = Path(__file__).resolve().parent / "renames.tsv"
    for line in path.read_text().splitlines() if path.exists() else []:
        if line and not line.startswith("#"):
            old, new = line.split("\t")
            out[old] = new
    return out


RENAMES = read_renames()


def current_id(rid):
    """The current id of a record id of any dump, canary records (canary@<test>) included. Empty when removed."""
    if "@" in rid:
        head, test = rid.split("@", 1)
        test = current_id(test)
        return f"{head}@{test}" if test else ""
    return RENAMES.get(rid, rid)


class Buf:
    def __init__(self, kind, fmt, w, h, nbytes, tol_channel, tol_pixels, data):
        self.kind, self.fmt, self.w, self.h = kind, fmt, w, h
        self.tol_channel, self.tol_pixels, self.data = tol_channel, tol_pixels, data

    @property
    def name(self):
        if self.kind == 2:
            return "pairs16"
        if self.kind == 3:
            return "be16"
        if self.kind == 4:
            return "shadow"
        return COLOR_NAMES[self.fmt] if self.kind == 0 else DEPTH_NAMES.get(self.fmt, "?")

    def bpp(self):
        if self.kind != 1:
            return 4 if self.fmt == 0 else 3 if self.fmt == 1 else 2
        return 2 if self.fmt == 0 else 3 if self.fmt == 2 else 4

    def channels(self, i):
        """Channels of the pixel at memory index i, as in pixel.c."""
        b = self.bpp()
        p = self.data[i * b:(i + 1) * b]
        v16 = p[0] | p[1] << 8
        if self.kind == 2:
            return (p[3] << 8 | p[2], p[1] << 8 | p[0])
        if self.kind == 3:
            return (p[0] << 8 | p[1], p[2] << 8 | p[3])
        if self.kind == 4:
            return (p[0] << 8 | p[1], p[3] * 32)
        if self.kind == 1:
            if self.fmt == 0:
                return (v16,)
            if self.fmt == 2:
                return (v16 | p[2] << 16,)
            return (v16 | p[2] << 16, p[3])
        f = self.fmt
        if f == 0:
            return (p[3], p[2], p[1], p[0])
        if f == 1:
            return (p[2], p[1], p[0])
        if f == 2:
            return (v16 >> 11, v16 >> 6 & 31, v16 >> 1 & 31, v16 & 1)
        if f == 3:
            return (v16 >> 11, v16 >> 5 & 63, v16 & 31)
        return (v16 >> 12, v16 >> 8 & 15, v16 >> 4 & 15, v16 & 15)

    def maxima(self):
        if self.kind in (2, 3):
            return (0xFFFF, 0xFFFF)
        if self.kind == 4:
            return (0xFFFF, 255 * 32)
        if self.kind == 1:
            return (0xFFFF,) if self.fmt == 0 else (0xFFFFFF,) if self.fmt == 2 else (0xFFFFFF, 0xFF)
        return [(255,) * 4, (255,) * 3, (31, 31, 31, 1), (31, 63, 31), (15,) * 4][self.fmt]


class Record:
    def __init__(self, fields, bufs):
        (_, _, rid, self.status, nbufs, self.worst, self.bad, self.guest_build, self.guest_gpu,
         self.host_build, self.host_gpu, self.submits, self.seed, self.index, flags) = fields
        self.ub = bool(flags & 2)
        self.id = rid.split(b"\0")[0].decode()
        self.bufs = bufs


def load(path):
    data = Path(path).read_bytes()
    magic, version, flags, _ = HEADER.unpack_from(data)
    if magic != DUMP_MAGIC:
        sys.exit(f"{path}: not a PICA200 KATs dump")
    records = []
    at = HEADER.size
    while at + RECORD.size <= len(data):
        fields = RECORD.unpack_from(data, at)
        if fields[0] != RECORD_MAGIC or at + fields[1] > len(data):
            break
        p = at + RECORD.size
        bufs = []
        for _ in range(fields[4]):
            kind, fmt, w, h, nbytes, tc, tp, _ = BUF.unpack_from(data, p)
            p += BUF.size
            bufs.append(Buf(kind, fmt, w, h, nbytes, tc, tp, data[p:p + nbytes]))
            p += (nbytes + 3) & ~3
        rec = Record(fields, bufs)
        rec.id = current_id(rec.id)
        if rec.id:
            records.append(rec)
        at += fields[1]
    return flags, records


def tile_index(x, y, w):
    m = 0
    for i in range(3):
        m |= ((x >> i) & 1) << (2 * i) | ((y >> i) & 1) << (2 * i + 1)
    return ((y >> 3) * (w >> 3) + (x >> 3)) * 64 + m


def to_rgb(buf):
    """Rows of RGB bytes, the first memory row at the top (clip space y = +1 at the top)."""
    mx = buf.maxima()
    rows = []
    for y in range(buf.h):
        row = bytearray()
        for x in range(buf.w):
            ch = buf.channels(tile_index(x, y, buf.w))
            if buf.kind in (2, 3, 4):
                row += bytes((ch[0] >> 8, ch[1] * 255 // mx[1], 0))
            elif buf.kind == 1:
                g = ch[0] * 255 // mx[0]
                s = ch[1] if len(ch) > 1 else g
                row += bytes((g, g, s))
            else:
                c = [ch[k] * 255 // mx[k] for k in range(len(ch))]
                row += bytes(c[:3])
        rows.append(row)
    return rows


def write_png(path, rows, scale=4):
    h, w = len(rows), len(rows[0]) // 3
    raw = bytearray()
    for row in rows:
        big = bytearray()
        for x in range(w):
            big += row[3 * x:3 * x + 3] * scale
        for _ in range(scale):
            raw += b"\0" + big

    def chunk(tag, body):
        c = struct.pack(">I", len(body)) + tag + body
        return c + struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", w * scale, h * scale, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    Path(path).write_bytes(png)


def hstack(*images):
    gap = bytearray(b"\x40\x40\x40") * 2
    return [gap.join(rows) for rows in zip(*images)]


def compare(a, b):
    """Worst channel difference and pixels beyond a's tolerance."""
    worst = bad = 0
    for i in range(a.w * a.h):
        d = max(abs(p - q) for p, q in zip(a.channels(i), b.channels(i)))
        worst = max(worst, d)
        bad += d > a.tol_channel
    return worst, bad


def diff_image(a, b):
    mx = a.maxima()
    rows = []
    for y in range(a.h):
        row = bytearray()
        for x in range(a.w):
            i = tile_index(x, y, a.w)
            d = [min(255, abs(p - q) * 255 // m * 8) for p, q, m in zip(a.channels(i), b.channels(i), mx)]
            if len(d) == 4:
                d = [max(d[0], d[3]), max(d[1], d[3]), max(d[2], d[3])]
            row += bytes((d + [d[0]] * 3)[:3])
        rows.append(row)
    return rows


def us(ticks):
    return ticks * 1e6 / SYSCLOCK_ARM11


def cmd_list(path):
    flags, records = load(path)
    print(f"{path}: {len(records)} records, {'Azahar' if flags & 1 else 'hardware'}")
    for r in records:
        bufs = " ".join(f"{b.name}:{b.w}x{b.h}" for b in r.bufs)
        host = f"host {r.host_build / 1e3:8.1f} {r.host_gpu / 1e3:8.1f}us" if r.host_gpu >= 0 else ""
        print(f"{STATUS[r.status]:5} {r.id:48} worst {r.worst:6} bad {r.bad:5}  {bufs:22} "
              f"guest {us(r.guest_build):8.1f} {us(r.guest_gpu):8.1f}us {host}")


def cmd_png(path, outdir, prefix=""):
    _, records = load(path)
    out = Path(outdir)
    out.mkdir(parents=True, exist_ok=True)
    for r in records:
        if r.bufs and r.id.startswith(prefix):
            write_png(out / f"{r.id}.png", hstack(*[to_rgb(b) for b in r.bufs]))


def cmd_diff(path_a, path_b, args):
    png = None
    if "--png" in args:
        png = Path(args[args.index("--png") + 1])
        png.mkdir(parents=True, exist_ok=True)
        args = [a for a in args if a not in ("--png", str(png))]
    prefix = args[0] if args else ""
    _, ra = load(path_a)
    _, rb = load(path_b)
    by_id = {r.id: r for r in rb}
    over = 0
    for r in ra:
        if not r.id.startswith(prefix):
            continue
        o = by_id.get(r.id)
        if o is None:
            print(f"{'ONLY':5} {r.id}")
            continue
        if not r.bufs or not o.bufs:
            print(f"{'NOIMG':5} {r.id:48} {STATUS[r.status]} / {STATUS[o.status]}")
            continue
        parts, failed = [], False
        for a, b in zip(r.bufs, o.bufs):
            if (a.kind, a.fmt, a.w, a.h) != (b.kind, b.fmt, b.w, b.h):
                parts.append(f"{a.name}: shape differs")
                failed = True
                continue
            worst, bad = compare(a, b)
            failed |= bad > a.tol_pixels
            parts.append(f"{a.name} worst {worst} bad {bad} (tol {a.tol_channel}/{a.tol_pixels})")
        over += failed
        print(f"{'OVER' if failed else 'ok':5} {r.id:48} " + "; ".join(parts))
        if png and any(compare(a, b)[0] for a, b in zip(r.bufs, o.bufs)):
            images = []
            for a, b in zip(r.bufs, o.bufs):
                images += [to_rgb(a), to_rgb(b), diff_image(a, b)]
            write_png(png / f"{r.id}.png", hstack(*images))
    print(f"{over} tests beyond tolerance")


def cmd_times(paths):
    runs = [dict((r.id, r) for r in load(p)[1]) for p in paths]
    print(f"{'test':48} " + " ".join(f"{Path(p).stem[:23]:>23}" for p in paths))
    print(f"{'':48} " + " ".join(f"{'guest gpu':>11} {'host gpu':>11}" for _ in paths))
    for rid in runs[0]:
        cells = []
        for run in runs:
            r = run.get(rid)
            if r is None:
                cells.append(f"{'-':>23}")
                continue
            host = f"{r.host_gpu / 1e3:9.1f}us" if r.host_gpu >= 0 else f"{'-':>11}"
            cells.append(f"{us(r.guest_gpu):9.1f}us {host}")
        print(f"{rid:48} " + " ".join(cells))


def main():
    a = sys.argv[1:]
    if a and a[0] in ("-h", "--help"):
        print(__doc__)
        return
    if len(a) <= {"list": 1, "png": 2, "diff": 2, "times": 1}.get(a[0] if a else "", len(a)):
        sys.exit(__doc__)
    if a[0] == "list":
        cmd_list(a[1])
    elif a[0] == "png":
        cmd_png(a[1], a[2], a[3] if len(a) > 3 else "")
    elif a[0] == "diff":
        cmd_diff(a[1], a[2], a[3:])
    else:
        cmd_times(a[1:])


if __name__ == "__main__":
    main()
