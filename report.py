#!/usr/bin/env python3
"""report.py DUMP.bin [OUT.html] [--reference RUN.bin]

A run as one static HTML page, with every image inside it and nothing to load. It shows what Results shows on the
console (source/results.c and ui.c) for every test of the run, in the order of the registry. OUT.html is
DUMP.html next to the dump by default.

The records are found with DUMP.idx, or by going through the dump when it is missing or of another dump. The answers and
expected statuses are those of romfs/, or with --reference the images and statuses of an earlier run, as when the run is
the reference on the console. Descriptions, classes and the inputs of the tests with values are not in a dump. They come
from the tables (tables.py). Draws of a test with the same status and images are shown once.
"""
import argparse
import base64
import html
import math
import mmap
import re
import struct
import sys
import zlib
from collections import Counter
from pathlib import Path

import analyse
import tables
from analyse import BUF, HEADER, RECORD, tile_index

HERE = Path(__file__).resolve().parent

STATUS = analyse.STATUS
PASS, FAIL, NOANS, GUARD, SHAPE, TIME, SKIP, CORR, UB, CRASH = range(10)
EXPECT_NAMES = ["pass", "fail", "noans", "guard", "shape", "time", "skip", "corr", "ub", "crash"]
PLATFORMS = ["console", "software", "opengl", "vulkan"]
COLOR, DEPTH, PAIRS, BE16, SHADOW = range(5)
FLAG_AZAHAR, FLAG_CANARY = 1, 4

# The colours of ui.h and ui.c
BACK, BLACK, WHITE, WITHIN, EMPTY, BAD = 0x404040, 0, 0xFFFFFF, 0x2040A0, 0x303030, 0xF04040
STATUS_COLORS = ["60E060", "FF6060", "F0E060", "FFA040", "E0A080", "C090FF", "B0B0B0", "FF70C0", "60D0F0", "E0C0A0"]
ROW_NAMES = {COLOR: ("Color", "Alpha"), DEPTH: ("Depth", "Stencil"), PAIRS: ("R G", "B A"), BE16: ("Gas 1", "Gas 2"),
             SHADOW: ("Shadow", "Density")}


# Dumps

class Record:
    __slots__ = ("id", "status", "bufs")

    def __init__(self, data, at):
        f = RECORD.unpack_from(data, at)
        self.id = record_id(f[2])
        self.status = f[3]
        self.bufs = []
        p = at + RECORD.size
        for _ in range(f[4]):
            kind, fmt, w, h, size, tol, pixels, _ = BUF.unpack_from(data, p)
            p += BUF.size
            self.bufs.append(analyse.Buf(kind, fmt, w, h, size, tol, pixels, data[p:p + size]))
            p += (size + 3) & ~3

    def key(self):
        return tuple((b.kind, b.fmt, b.w, b.h, b.data) for b in self.bufs)


def record_id(raw):
    """The current id, or the one in the dump for a test that was removed."""
    rid = raw.split(b"\0")[0].decode()
    return analyse.current_id(rid) or rid


def read_index(path, data):
    """(offset, id, status) of every record, from the index. None when it is not of this dump (index.c)."""
    if not path.exists():
        return None
    idx = path.read_bytes()
    if len(idx) < 20:
        return None
    magic, version, size, names, records = struct.unpack_from("<5I", idx)
    if magic != 0x5844494B or version != 1 or size != len(data) or not records or \
            len(idx) != 20 + 64 * names + 8 * records:
        return None
    raw = [idx[20 + 64 * i:84 + 64 * i] for i in range(names)]
    ids = [record_id(r) for r in raw]
    out = []
    for at, packed in struct.iter_unpack("<2I", idx[20 + 64 * names:]):
        if packed & 0xFFFFFF >= names or at + RECORD.size > size:
            return None
        out.append((at, ids[packed & 0xFFFFFF], packed >> 24))
    last = RECORD.unpack_from(data, out[-1][0])
    if last[0] != analyse.RECORD_MAGIC or last[2].split(b"\0")[0] != raw[packed & 0xFFFFFF].split(b"\0")[0]:
        return None
    return out


def scan(data):
    out, at = [], HEADER.size
    while at + RECORD.size <= len(data):
        f = RECORD.unpack_from(data, at)
        if f[0] != analyse.RECORD_MAGIC or f[1] < RECORD.size or f[1] > len(data) - at:
            break
        out.append((at, record_id(f[2]), f[3]))
        at += f[1]
    return out


class Dump:
    def __init__(self, path):
        with open(path, "rb") as f:
            self.data = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        magic, version, self.flags, platform = HEADER.unpack_from(self.data)
        if magic != analyse.DUMP_MAGIC or version != 1:
            sys.exit(f"{path}: not a PICA200 KATs dump")
        self.index = read_index(path.with_suffix(".idx"), self.data)
        self.indexed = self.index is not None
        if not self.indexed:
            self.index = scan(self.data)
        # The last line of the text output sums the run up
        txt = path.with_suffix(".txt")
        ends = re.findall(r"^END (.*)$", txt.read_text(errors="replace"), re.M) if txt.exists() else []
        self.summary = ends[-1].strip() if ends else ""
        info = re.search(r"^INFO (n3ds=.*?)(?: cpu_loop=.*)?$", txt.read_text(errors="replace"), re.M) if txt.exists() else None
        self.console = info[1].split() if info else []
        tool = re.search(r"^INFO (version=\S+)$", txt.read_text(errors="replace"), re.M) if txt.exists() else None
        self.tool = [tool[1]] if tool else []
        self.canary = bool(self.flags & FLAG_CANARY)
        # A dump in Azahar whose header has no platform could be of any renderer
        named = re.search(r"\bplatform=(\w+)", self.summary)
        if platform:
            self.platform = platform - 1
        elif not self.flags & FLAG_AZAHAR:
            self.platform = 0
        else:
            self.platform = PLATFORMS.index(named[1]) if named and named[1] in PLATFORMS else 1

    def record(self, at):
        return Record(self.data, at)


# What the results are compared with

class BuiltIn:
    title = "Answer"

    def __init__(self):
        self.dump = Dump(HERE / "romfs/answers.bin")
        self.at = {}
        for at, rid, _ in self.dump.index:
            self.at.setdefault(rid, at)
        self.expected = {}
        for line in (HERE / "romfs/expect.tsv").read_text().splitlines():
            if line and not line.startswith("#"):
                rid, platform, statuses = line.split("\t")
                self.expected[rid, platform] = statuses

    def answer(self, rid):
        return self.dump.record(self.at[rid]).bufs if rid in self.at else None

    def expect(self, test, platform):
        line = self.expected.get((test.id, PLATFORMS[platform]))
        if line:
            return line
        if test.ub:
            return "ub"
        if test.crash_emu and platform:
            return "crash"
        return "noans" if platform and test.id not in self.at else "pass"


class Reference(BuiltIn):
    title = "Reference"

    def __init__(self, path):
        self.dump = Dump(path)
        self.at = {}
        self.statuses = {}  # sets of (status, whether the canary changed)
        index = self.dump.index
        for i, (at, rid, status) in enumerate(index):
            if "@" in rid or rid.startswith("stress.") or status >= len(STATUS):
                continue
            if status not in (TIME, SKIP, CRASH):
                self.at.setdefault(rid, at)
            corr = i + 1 < len(index) and index[i + 1][1].partition("@")[2] == rid
            seen = self.statuses.setdefault(rid, set())
            seen.add((status, corr))
            if not corr and not self.dump.canary:
                seen.add((status, True))
        if not self.statuses:
            sys.exit(f"{path}: no known answer tests, it cannot be the reference")

    def expect(self, test, platform):
        if test.crash_emu and platform:
            return "crash"
        if test.id not in self.statuses:
            return "ub" if test.ub else "noans"
        out = set()
        for status, corr in self.statuses[test.id]:
            # A test with images passes when it draws them again. One that was not drawn says nothing
            out.add((corr, PASS if status in (PASS, FAIL, NOANS, SHAPE) else status))
            if status in (SKIP, CRASH):
                out.add((corr, NOANS))
        return "|".join(EXPECT_NAMES[s] + ("+corr" if c else "") for c, s in sorted(out))


def expected_ok(want, status, canary):
    """canary is 1 when it changed, 0 when it did not and -1 when that is not known."""
    listed = want.split("|")
    name = EXPECT_NAMES[status]
    return name + ("+corr" if canary == 1 else "") in listed or (canary < 0 and name + "+corr" in listed)


def same_shape(a, b):
    return (a.kind, a.fmt, a.w, a.h) == (b.kind, b.fmt, b.w, b.h)


def judge(got, want):
    """The status, as answers_judge."""
    if want is None:
        return NOANS
    if len(got) != len(want) or not all(map(same_shape, got, want)):
        return SHAPE
    return PASS if all(g.data == w.data or analyse.compare(g, w)[1] <= g.tol_pixels for g, w in zip(got, want)) else FAIL


# The run

class Draws:
    """The draws of a test that gave the same."""
    def __init__(self, record, status, corr, repeat):
        self.record, self.status, self.corr, self.repeat = record, status, corr, repeat
        self.numbers = []


class Entry:
    def __init__(self, rid, test):
        self.id, self.test, self.count = rid, test, 0
        self.stress = rid.startswith("stress.")
        self.draws = []


def build(dump, tests, reference, judge_again):
    entries, raw, last = {}, {}, None  # raw has [offset, status, corr, offset of the repeat] of each draw
    for at, rid, status in dump.index:
        status = status if status < len(STATUS) else FAIL
        if "@" in rid:
            # The canary belongs to the last draw of the test before it
            after = rid.partition("@")[2]
            if after in raw:
                raw[after][-1][2] = True
            continue
        if rid.startswith("stress.") and rid.endswith(".r"):
            if rid[:-2] in raw:
                raw[rid[:-2]][-1][1] = status
                raw[rid[:-2]][-1][3] = at
            continue
        raw.setdefault(rid, []).append([at, status, False, 0])
    for rid, draws in raw.items():
        e = entries[rid] = Entry(rid, tests.get(rid))
        e.count = len(draws)
        same = {}
        for number, (at, status, corr, repeat_at) in enumerate(draws, 1):
            record = dump.record(at)
            repeat = dump.record(repeat_at) if repeat_at else None
            key = (status, corr, record.key(), repeat and repeat.key())
            if key not in same:
                same[key] = Draws(record, status, corr, repeat)
                e.draws.append(same[key])
            same[key].numbers.append(number)
        e.answer = None if e.stress else reference.answer(rid)
        e.expected = "pass" if e.stress else reference.expect(e.test, dump.platform) if e.test else ""
        for d in e.draws:
            finish_draws(d, e, dump, judge_again)
        e.unexpected = any(d.unexpected for d in e.draws)
    # Tests the tables do not have go last, in the order they ran
    return sorted(entries.values(), key=lambda e: e.test.order if e.test else len(tests))


def finish_draws(d, e, dump, judge_again):
    d.got = d.record.bufs
    if e.stress:
        d.want = d.repeat.bufs if d.repeat else []
        d.judged, d.unexpected = True, d.corr or d.status != PASS
        return
    d.want = e.answer or []
    if judge_again and d.got and d.status in (PASS, FAIL, NOANS, SHAPE):
        d.status = judge(d.got, e.answer)
    d.judged = e.test is not None
    canary = 1 if d.corr else 0 if dump.canary and e.test and not e.test.reset_after else -1
    d.unexpected = d.judged and not expected_ok(e.expected, d.status, canary)


# Images

def png(width, pixels):
    """A data URI of rows of 0xRRGGBB pixels, with a palette when it is enough."""
    height = len(pixels) // width
    palette = {c: i for i, c in enumerate(dict.fromkeys(pixels))}
    if len(palette) <= 256:
        kind, plte = 3, b"".join(c.to_bytes(3, "big") for c in palette)
        lines = [bytes(palette[c] for c in pixels[y * width:(y + 1) * width]) for y in range(height)]
    else:
        kind, plte = 2, b""
        lines = [b"".join(c.to_bytes(3, "big") for c in pixels[y * width:(y + 1) * width]) for y in range(height)]

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))

    out = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", width, height, 8, kind, 0, 0, 0))
    if plte:
        out += chunk(b"PLTE", plte)
    out += chunk(b"IDAT", zlib.compress(b"".join(b"\0" + line for line in lines), 9)) + chunk(b"IEND", b"")
    return "data:image/png;base64," + base64.b64encode(out).decode()


def part_values(b, part):
    """The channels of a part of every pixel, by memory index. None when the buffer does not have the part."""
    pixels = [b.channels(i) for i in range(b.w * b.h)]
    if b.kind == COLOR:
        if part == 0:
            return [p[:3] for p in pixels]
        part = 3
    return [(p[part],) for p in pixels] if part < len(pixels[0]) else None


def part_colors(b, part, values, stencil_max):
    if b.kind == COLOR:
        mx = b.maxima()
        if part:
            return [v[0] * 255 // mx[3] * 0x010101 for v in values]
        return [(v[0] * 255 // mx[0]) << 16 | (v[1] * 255 // mx[1]) << 8 | v[2] * 255 // mx[2] for v in values]
    if b.kind == DEPTH:
        if part:
            return [v[0] * 255 // stencil_max * 0x010101 for v in values]
        return [(v[0] >> (8 if b.fmt == 0 else 16)) * 0x010101 for v in values]
    if b.kind == SHADOW:
        return [(v[0] // 32 if part else v[0] >> 8) * 0x010101 for v in values]
    # 16-bit values, the high byte in red and the low one in green
    return [v[0] << 8 for v in values]


def difference(a, b, tol):
    out = []
    for p, q in zip(a, b):
        worst = max(abs(x - y) for x, y in zip(p, q))
        out.append(BLACK if worst == 0 else WITHIN if worst <= tol else WHITE)
    return out


def cross(w, h):
    out = [EMPTY] * (w * h)
    for x in range(w):
        y = x * (h - 1) // (w - 1)
        out[y * w + x] = out[(h - 1 - y) * w + x] = BAD
    return out


GAP = 2


def strip(w, h, images):
    """Result, answer and difference next to each other."""
    rows = []
    for y in range(h):
        for k, image in enumerate(images):
            rows += ([BACK] * GAP if k else []) + image[y * w:(y + 1) * w]
    return png(3 * w + 2 * GAP, rows)


def grid(d, title):
    rows = []  # name, width, height, images
    for i in range(len(d.got) or len(d.want)):
        got = d.got[i] if i < len(d.got) else None
        want = d.want[i] if i < len(d.want) else None
        b = got or want
        if got and want and not same_shape(got, want):
            want = None
        order = [tile_index(x, y, b.w) for y in range(b.h) for x in range(b.w)]
        for part in range(2):
            a = part_values(got, part) if got else None
            c = (a if got and got.data == want.data else part_values(want, part)) if want else None
            if a is None and c is None:
                continue
            most = 1
            if b.kind == DEPTH and part == 1:
                # The stencil only shows with more than one value or a difference
                seen = set(a or ()) | set(c or ())
                if len(seen) == 1:
                    continue
                most = max(1, *(v[0] for v in seen))
            both = a is not None and c is not None
            images = [part_colors(got, part, a, most) if a else None, part_colors(want, part, c, most) if c else None,
                      difference(a, c, got.tol_channel) if both else None]
            images = [[im[k] for k in order] if im else None for im in images]
            rows.append((ROW_NAMES[b.kind][part], b.w, b.h, images))
    if not rows:
        rows = [("Color", 32, 32, [None] * 3), ("Alpha", 32, 32, [None] * 3)]
    out = []
    for name, w, h, (a, c, diff) in rows:
        zoom = 3 if w <= 32 else 2
        uri = strip(w, h, [a or cross(w, h), c or cross(w, h), diff or [EMPTY] * (w * h)])
        width = (3 * w + 2 * GAP) * zoom
        if not out:
            heads = "".join(f"<i style='width:{(w + GAP * (k < 2)) * zoom}px'>{t}</i>"
                            for k, t in enumerate(("Result", title, "Difference")))
            out.append(f"<b></b><div class=heads>{heads}</div>")
        out.append(f"<b>{name}</b><img src='{uri}' width={width} height={h * zoom} "
                   f"alt='{name}, result, {title.lower()} and difference'>")
    return f"<div class=grid>{''.join(out)}</div>"


# The tests with values

def f32(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def value_text(t, u):
    if u in (0, 65535):
        return f"{'>=' if u else '<='}{f32(f32((65536 if u else 0) - t.offset) / t.scale):.0f}"
    value = f32(f32(u - t.offset) / t.scale)
    digits = 2 if t.scale < 512 else 3 if t.scale < 16384 else 4
    while len(text := f"{value:.{digits}f}") > 6 and digits > 0:
        digits -= 1
    return text[:7]


def input_text(f):
    if math.isnan(f):
        return "nan"
    for digits in range(6, -1, -1):
        text = "%.*g" % (digits, f) if digits else "%.0e" % f
        if "e" in text:
            head, exponent = text.split("e")
            text = f"{head}e{int(exponent)}"
        if len(text) <= 6:
            break
    if math.isfinite(f) and abs(f) > 0.5:
        # 1.00001 as 1+1e-5, which rounded would look like 1
        whole = math.copysign(math.floor(abs(f) + 0.5), f)
        rest = f32(f - whole)
        if rest and abs(rest) < 1e-4:
            text = f"{whole:.0f}{'+' if rest > 0 else '-'}{f32(abs(rest) * 1e5):.0f}e-5"
    return text[:7]


def values_table(d, t, title):
    got, want = d.got[0] if d.got else None, d.want[0] if d.want else None
    if got and want and not same_shape(got, want):
        want = None
    both = got and want
    pixels = [[b.channels(i) for i in range(b.w * b.h)] if b else None for b in (got, want)]
    inputs = [n for n in range(1, 4) if t.inputs_read >> n & 1]
    heads = ["Result", title] + [f"Operand {'i' if t.inputs_direct else 't'}{n}" for n in inputs]
    out = ["<table><tr>" + "".join(f"<th colspan=4>{h}</th>" for h in heads) + "</tr><tr>" +
           "<th>x</th><th>y</th><th>z</th><th>w</th>" * len(heads) + "</tr>"]
    seen = set()
    for i in range(t.cases):
        cells = [[], []]
        for k in range(4):
            cell = 2 * i + k // 2
            # Cells go from the bottom of the target up
            at = [tile_index(cell % 8 * 4 + p % 4, (7 - cell // 8) * 4 + p // 4, 32) for p in range(16)]
            seen.update(at)
            shown, worst = at[0], 0
            if both:
                for p in at:
                    diff = abs(pixels[0][p][k & 1] - pixels[1][p][k & 1])
                    if diff > worst:
                        shown, worst = p, diff
            wrong = both and worst > got.tol_channel
            for s in range(2):
                cls = (" class=right" if s else " class=wrong") if wrong else " class=near" if worst else ""
                text = html.escape(value_text(t, pixels[s][shown][k & 1])) if pixels[s] else "none"
                cells[s].append(f"<td{cls}>{text}</td>")
        for n in inputs:
            cells.append([f"<td>{input_text(t.inputs[i][n - 1][k])}</td>" for k in range(4)])
        out.append("<tr>" + "".join("".join(c) for c in cells) + "</tr>")
    out.append("</table>")
    if both and any(p not in seen and pixels[0][p] != pixels[1][p] for p in range(got.w * got.h)):
        out.append("<p class=wrong>Pixels outside the values differ too</p>")
    low, high = value_text(t, 0), value_text(t, 65535)
    out.append(f"<p class=dim>{html.escape(low)} is {low[2:]}, less or NaN. {html.escape(high)} is {high[2:]} or more</p>")
    return "".join(out)


# The page

CSS = """
:root{color-scheme:dark}
body{background:#404040;color:#fff;font:14px/1.35 ui-monospace,Consolas,Menlo,monospace;margin:16px 20px}
h1{font-size:20px;color:#ffe080;margin:0 0 8px}
h2{font-size:16px;color:#ffe080;margin:28px 0 8px;border-top:1px solid #666;padding-top:10px}
.part{border-left:3px solid #8080a0;padding-left:12px;margin:14px 0}
.part>:first-child{margin-top:0}
.part>:last-child{margin-bottom:0}
.verdict{font-size:18px;font-weight:bold}
.legend{margin-top:28px;border-top:1px solid #666;padding-top:10px}
.legend h2{display:inline;border:0;padding:0;margin:0}
.legend summary{margin-bottom:8px}
.takes{max-width:100%}
.takes>article>input{display:none}
.nav{display:flex;gap:6px;margin-bottom:4px;color:#b4b4b4;user-select:none}
.nav .prev,.nav .next{width:24px;height:20px}
.nav label{color:#ffe080;text-align:center;background:#505060;border-radius:3px}
form{position:sticky;top:0;z-index:1;flex-wrap:wrap;gap:4px 24px;align-items:center;background:#303030;
border:1px solid #707080;border-radius:4px;padding:6px 10px;margin:8px 0 0}
form span{display:flex;flex-wrap:wrap;gap:4px 12px}
label{cursor:pointer;white-space:nowrap}
input{margin:0 5px 0 0;vertical-align:-1px}
button{font:inherit;cursor:pointer}
.group,article,.takes{scroll-margin-top:70px}
h3{display:inline;font-size:14px;margin:0;color:#ffe080}
h3 small,.dim{color:#b4b4b4;font-weight:normal}
a{color:inherit}
p{margin:4px 0;overflow-wrap:anywhere}
dl{display:grid;grid-template-columns:7ch 1fr;gap:2px 8px;margin:4px 0 10px}
dl.wide{grid-template-columns:auto 1fr}
dd{margin:0}
ul{list-style:none;margin:0;padding:0 0 0 20px}
summary{cursor:pointer}
.group{border:1px solid #707080;border-radius:4px;background:#0002;padding:6px 10px;margin:10px 0}
.group>.tests{margin-top:8px}
li.leaf{padding-left:16px}
.contents{padding:0}
.tests{display:flex;flex-wrap:wrap;gap:12px;align-items:flex-start}
article{background:#404040;border:1px solid #606070;padding:8px 10px;max-width:100%;box-sizing:border-box}
article.unexpected{border:2px solid #f04040}
article>p{max-width:62ch}
.dim>p{margin:2px 0}
.sub{padding-left:2ch}
article>.scroll{overflow-x:auto;margin-top:6px}
.id{color:#ffe080}
.spec{color:#80c0ff}.quirk{color:#ffa060}.illdef{color:#c080ff}
.sq{display:inline-block;width:9px;height:9px;margin-right:6px}
.good{background:#40d040}.bad{background:#f04040}.unknown{background:#a8a8a8}
.grid{display:grid;grid-template-columns:auto auto;gap:4px 8px;align-items:center;justify-content:start}
.grid b{font-weight:normal;color:#b4b4b4;text-align:right}
.heads{display:flex}.heads i{font-style:normal;color:#b4b4b4;font-size:12px;text-align:center}
img{image-rendering:pixelated;display:block}
table{border-collapse:collapse;font-variant-numeric:tabular-nums}
th{font-weight:normal;color:#b4b4b4;text-align:right}
tr:first-child th{color:#ffe080;text-align:left;padding-left:20px}
td,th{padding:0 0 0 10px;text-align:right;min-width:6ch}
td:nth-child(4n+1),tr+tr th:nth-child(4n+1){padding-left:20px}
.wrong{color:#ff7070}.right{color:#40d040}.near{color:#80c0ff}
""" + "".join(f".s{i}{{color:#{c}}}" for i, c in enumerate(STATUS_COLORS))


def numbers_text(numbers, count):
    """The numbers of the draws that gave a result, as 1-3/5."""
    ranges = []
    for n in numbers:
        if ranges and ranges[-1][1] == n - 1:
            ranges[-1][1] = n
        else:
            ranges.append([n, n])
    text = ", ".join(str(a) if a == b else f"{a}-{b}" for a, b in ranges[:6])
    if len(ranges) > 6:
        text += ", ..."
    return f"{text}/{count}"


def square(judged, unexpected):
    kind = "bad" if unexpected else "good" if judged else "unknown"
    text = {"bad": "unexpected", "good": "expected", "unknown": "not judged"}[kind]
    return f"<span class='sq {kind}' role=img aria-label='{text}' title='{text}'></span>"


def status_text(d):
    return f"<span class=s{d.status}>{STATUS[d.status]}{'+CORR' if d.corr else ''}</span>"


class Filters:
    """The filters of Results on the console, as checkboxes and CSS rules. The draws that pass together share a kind."""
    def __init__(self, entries):
        self.kinds = {}
        for e in entries:
            for d in e.draws:
                d.kind = self.kinds.setdefault((d.unexpected, e.test.cls if e.test else "", d.status, d.corr),
                                               f"k{len(self.kinds)}")

    def css(self):
        # Without :has() everything is shown and the checkboxes are not
        # A test with several results shows the one its arrows chose, or the first that passes when that one does not
        out = ["article,.takes,.group,.contents li,.nav label{display:none}"]
        for (unexpected, cls, status, corr), kind in self.kinds.items():
            need = ["#f-unexpected" if unexpected else "#f-expected"] + [f"#f-{cls}"] * bool(cls)
            need.append(f":is(#f-s{status},#f-s{CORR})" if corr else f"#f-s{status}")
            on = "body" + "".join(f":has({n}:checked)" for n in need)
            chosen = f".{kind}>input:checked"
            out.append(f"{on} :is(article,.takes,.group,.contents li,.nav label).{kind}{{display:block}}"
                       f"{on} .nothing{{display:none}}"
                       f"{on} .takes>.{kind}~article,{on} .nav .{kind}~label{{display:none}}"
                       f"{on} .takes:has(>{chosen})>article{{display:none!important}}"
                       f"{on} .takes:has(>{chosen})>article.{kind}:has(>input:checked){{display:block!important}}")
        return ("form,.nothing{display:none}@supports selector(body:has(a)){form{display:flex}.nothing{display:block}"
                + "".join(out) + "}")

    def form(self):
        def box(name, cls, text):
            return f"<label class='{cls}'><input type=checkbox id=f-{name} checked>{text}</label>"

        classes = {k[1] for k in self.kinds}
        statuses = {k[2] for k in self.kinds} | {CORR for k in self.kinds if k[3]}
        return ("<form autocomplete=off><b>Show</b><span>" + box("expected", "right", "expected") +
                box("unexpected", "wrong", "unexpected") + "</span><span>" +
                "".join(box(c, c, c) for c in CLASS_NOTES if c in classes) + "</span><span>" +
                "".join(box(f"s{k}", f"s{k}", STATUS[k]) for k in STATUS_NOTES if k in statuses) +
                "</span><button type=reset>Show all</button></form>")


def arrow(draws, order, cls, name, text, label):
    """A label for the nearest result of each kind, of which the CSS shows the first that passes the filters."""
    nearest = {}
    for i in order:
        nearest.setdefault(draws[i].kind, i)
    return (f"<span class={cls}>" + "".join(f"<label class={k} for={name}-{i} title='{label}'>{text}</label>"
                                            for k, i in nearest.items()) + "</span>")


def test_boxes(e, number, title):
    """The box of a test, or one per different result with arrows between them."""
    if len(e.draws) == 1:
        return article(e, e.draws[0], title, f" id='{html.escape(e.id, quote=True)}'", "")
    name, count = f"t{number}", len(e.draws)
    start = next((i for i, d in enumerate(e.draws) if d.unexpected), 0)
    out = [f"<div class='takes {' '.join(dict.fromkeys(d.kind for d in e.draws))}' id='{html.escape(e.id, quote=True)}'>"]
    for i, d in enumerate(e.draws):
        nav = (f"<input type=radio name={name} id={name}-{i}{' checked' if i == start else ''} autocomplete=off><div class=nav>"
               + arrow(e.draws, range(i - 1, -1, -1), "prev", name, "&#9664;", "Previous result")
               + f"<span>{numbers_text(d.numbers, e.count)}</span>"
               + arrow(e.draws, range(i + 1, count), "next", name, "&#9654;", "Next result") + "</div>")
        out.append(article(e, d, title, "", nav))
    return "".join(out) + "</div>"


def scaled_text(u, scale):
    """A difference of encoded values in the units of the values, with three significant digits and no exponent."""
    value = u / scale
    digits = max(0, 2 - math.floor(math.log10(value))) if value else 0
    text = f"{value:.{digits}f}"
    return text.rstrip("0").rstrip(".") if "." in text else text


def share_text(count, total):
    """A fraction and its percentage, which is only 0 or 100 when it is exactly that."""
    percent = 100 * count / total
    text = "&lt;0.1" if 0 < percent < 0.1 else "&gt;99.9" if 99.9 < percent < 100 else f"{percent:.1f}".removesuffix(".0")
    return f"{count}/{total} ({text}%)"


def difference_text(got, want, t):
    """How much the result differs from the answer, for each image when there are several. t is the test when it is one with
    values, which are in their units and do not fill the image."""
    def unit(u):
        return scaled_text(u, t.scale) if t else u

    names = [ROW_NAMES[g.kind][0].lower() for g in got]

    def each(values):
        """One value, or that of each image when they are not the same."""
        if len(set(values)) == 1:
            return values[0]
        return ", ".join(f"{v} in {name}" for v, name in zip(values, names))

    counts, most = [], []
    for g, w in zip(got, want):
        worst, bad = (0, 0) if g.data == w.data else analyse.compare(g, w)
        total = g.w * g.h
        if t and bad <= t.cases * 32:
            total = t.cases * 32
        counts.append(share_text(bad, total))
        most.append(unit(worst))
    return (f"<div class=dim><p>Wrong pixels:</p><p class=sub>Count: {each(counts)}</p>"
            f"<p class=sub>Value tolerance: {each([unit(g.tol_channel) for g in got])}</p>"
            f"<p class=sub>Count tolerance: {each([g.tol_pixels for g in got])}</p>"
            f"<p>Max difference: {each(most)}</p></div>")


def article(e, d, title, anchor, nav):
    t = e.test
    desc = t.desc if t else "Random combination of features" if e.stress else "Not in tests.tsv"
    cls = f"<span class={t.cls}>{t.cls}</span> " if t else ""
    expected = f" <span class=dim>(expected {e.expected.upper().replace('|', ' or ')})</span>" if e.expected else ""
    compared = d.got and len(d.got) == len(d.want) and all(map(same_shape, d.got, d.want))
    title = "Repeat" if e.stress else title
    times = f" <span class=dim>x{e.count}</span>" if e.count > 1 else ""
    shown = d.got or d.want
    values = t and t.cases and shown and shown[0].kind == PAIRS
    numbers = difference_text(d.got, d.want, t if values else None) if compared else ""
    body = values_table(d, t, title) if values else grid(d, title)
    return (f"<article{anchor} class='{d.kind}{' unexpected' if d.unexpected else ''}'>{nav}"
            f"<p>{square(d.judged, d.unexpected)}{cls}<span class=id>{html.escape(e.id)}</span>{times}</p>"
            f"<p>{html.escape(desc)}</p><p>{status_text(d)}{expected}</p>"
            f"{numbers}<div class=scroll>{body}</div></article>")


class Group:
    def __init__(self, prefix):
        self.prefix, self.groups, self.entries = prefix, {}, []
        self.total = self.unexpected = self.judged = 0
        self.kinds = {}

    def add(self, e):
        node = self
        parts = e.id.split(".")
        node.count(e)
        for k in range(1, len(parts)):
            prefix = ".".join(parts[:k]) + "."
            node = node.groups.setdefault(prefix, Group(prefix))
            node.count(e)
        node.entries.append(e)

    def count(self, e):
        self.total += 1
        self.unexpected += e.unexpected
        self.judged += e.draws[0].judged
        self.kinds.update((d.kind, None) for d in e.draws)

    def contents(self):
        out = []
        for g in self.groups.values():
            line = (f"{square(g.judged, g.unexpected)}<a href='#g-{html.escape(g.prefix, quote=True)}'>"
                    f"{html.escape(g.prefix)}</a> <span class=dim>{g.total}</span>"
                    + (f" <span class=wrong>{g.unexpected} unexpected</span>" if g.unexpected else ""))
            kinds = " ".join(g.kinds)
            out.append(f"<li class='{kinds}'><details><summary>{line}</summary>{g.contents()}</details></li>" if g.groups else
                       f"<li class='leaf {kinds}'>{line}</li>")
        return f"<ul>{''.join(out)}</ul>"

    def sections(self, title, out):
        if self.prefix:
            wrong = f", <span class=wrong>{self.unexpected} unexpected</span>" if self.unexpected else ""
            out.append(f"<details open class='group {' '.join(self.kinds)}' id='g-{html.escape(self.prefix, quote=True)}'><summary>"
                       f"<h3>{square(self.judged, self.unexpected)}{html.escape(self.prefix)} "
                       f"<small>{self.total} results{wrong}</small></h3></summary>")
        if self.entries:
            out.append("<div class=tests>")
            out += [test_boxes(e, e.number, title) for e in self.entries]
            out.append("</div>")
        for g in self.groups.values():
            g.sections(title, out)
        if self.prefix:
            out.append("</details>")


# What the END line of a run tells besides its counts
CONFIG_KEYS = ("mem", "answers", "expect", "seed")

NOTES = (
    "Test results show the obtained result, the expected answer and the difference. The difference shows white pixels for "
    "those that are different, blue for those that are within tolerance and black for those that are equal. Some tests may "
    "not have a result or an answer, and those show a red cross in its place. There is no result when the test hung the "
    "GPU, was skipped or was not run because it crashes the emulator. There is no answer when the console hangs on the "
    "test, when its result is undefined behaviour that varies between runs, or when its image has another size or format "
    "than the result.",
    "Vertex shader tests show the numeric results and no difference. A wrong value is red with its expected answer in "
    "green, and a value that differs within tolerance is blue.")

STATUS_NOTES = {
    PASS: "The result is the expected answer, within the tolerance of the test.",
    FAIL: "The result differs from the expected answer by more than the tolerance.",
    TIME: "The test hung the GPU, which did not finish in time.",
    UB: "Undefined behaviour. The result depends on earlier draws or varies between runs, so it is not judged.",
    CORR: "An additional modifier to the other result types, shown as PASS+CORR for example. The test left the GPU "
          "corrupted, and a known draw after it came out wrong.",
    GUARD: "The test wrote outside its buffers.",
    SHAPE: "The result has another number of images, size or format than the expected answer.",
    CRASH: "The test was not run because it crashes the emulator.",
    SKIP: "The test was not run because it is listed in pica200-kats.skip.",
    NOANS: "There is no expected answer to compare the result with.",
}
CLASS_NOTES = {
    "spec": "A well defined setup, as applications are expected to use the GPU. It matters most to an emulator.",
    "quirk": "An invalid, incomplete or undefined setup, which an application would only use by mistake, but the GPU gives it a "
             "result that depends on the setup alone. It matters partly to an emulator.",
    "illdef": "An ill-defined setup. The GPU hangs, corrupts something or uses what an earlier draw left. It matters least "
              "to an emulator.",
}
NUMBER_NOTES = {
    "Wrong pixels": "The amount of pixels that differ from the answer, taking into account the value tolerance.",
    "Count": "How many wrong pixels there are.",
    "Value tolerance": "How much any channel of a pixel may differ without the pixel being wrong.",
    "Count tolerance": "How many wrong pixels a result may have without the test failing.",
    "Max difference": "The largest difference of any channel of any pixel, wrong or not.",
}
NUMBERS_LAST = ("The test fails when an image has more wrong pixels than the count tolerance. The value tolerance and the max "
                "difference are in the units of the image, such as 0 to 255 for an 8-bit colour or 0 to 16777215 for a 24-bit "
                "depth. Vertex shader tests have them in the units of the numbers shown.")
STATUS_LAST = ("A result is unexpected when it does not match the stored result type. A known difference with the console "
               "results is an expected FAIL.")


def definitions(items):
    return "<dl>" + "".join(f"<dt class={cls}>{name}</dt><dd>{text}</dd>" for cls, name, text in items) + "</dl>"


def config_text(dump, reference_name):
    values = dict(re.findall(r"(\w+)=(\S+)", dump.summary))
    if reference_name:
        # The answers and statuses of the run itself are not the ones on the page
        values.pop("answers", None)
        values.pop("expect", None)
    out = dump.tool + [f"platform={PLATFORMS[dump.platform]}"] + dump.console
    out += [f"{k}={values[k]}" for k in CONFIG_KEYS if k in values]
    if reference_name:
        out.append(f"reference={reference_name}")
    if "stopped: " in dump.summary:
        out.append(dump.summary[dump.summary.index("stopped: "):])
    return " ".join(out)


def page(path, dump, entries, reference, reference_name):
    filters = Filters(entries)
    root = Group("")
    for number, e in enumerate(entries):
        e.number = number
        root.add(e)
    counts = Counter()
    for e in entries:
        # The draw that stands for a test, its first unexpected one or the first
        d = next((d for d in e.draws if d.unexpected), e.draws[0])
        counts[d.status] += 1
        counts[CORR] += d.corr
    tally = " ".join([f"TOTAL={len(entries)}"] +
                     [f"<span class=s{s}>{STATUS[s]}={counts[s]}</span>" for s in STATUS_NOTES if counts[s]])
    name = html.escape(str(path))
    out = ["<!DOCTYPE html><html lang=en><head><meta charset=utf-8>"
           "<meta name=viewport content='width=device-width,initial-scale=1'>"
           f"<title>PICA200 KATs report for {name}</title><style>{CSS}{filters.css()}</style></head><body><h1>PICA200 KATs report for {name}</h1>",
           f"<p class='verdict {'wrong' if root.unexpected else 'right'}'>UNEXPECTED={root.unexpected}</p>",
           f"<p>{tally}</p>",
           f"<p>{html.escape(config_text(dump, reference_name))}</p>",
           "<details class=legend><summary><h2>Legend</h2></summary>",
           *(f"<p>{note}</p>" for note in NOTES),
           "<div class=part><p>Each test is of one of these classes, which tell how much its result matters.</p>",
           definitions((k, k, v) for k, v in CLASS_NOTES.items()),
           "</div><div class=part><p>Each test has one of these results, and CORR can be added to it.</p>",
           definitions((f"s{k}", STATUS[k], v) for k, v in STATUS_NOTES.items()),
           f"<p>{STATUS_LAST}</p>",
           "</div><div class=part><p>Tests with both a result and an answer show how much they differ.</p>",
           definitions(("'dim sub'" if k.startswith(("Count", "Value")) else "dim", k, v) for k, v in NUMBER_NOTES.items()).replace("<dl>", "<dl class=wide>"),
           f"<p>{NUMBERS_LAST}</p></div>",
           "</details>"]
    out.append(f"<h2>Groups</h2><div class=contents>{root.contents()}</div><h2>Results</h2>{filters.form()}<p class=nothing>No result passes the filter</p>")
    root.sections(reference.title, out)
    out.append("</body></html>\n")
    return "\n".join(out)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("dump", type=Path)
    p.add_argument("out", type=Path, nargs="?")
    p.add_argument("--reference", type=Path, metavar="RUN.bin", help="compare with this run, not with the built-in answers")
    a = p.parse_args()
    path = a.dump.resolve()
    out = a.out or path.with_suffix(".html")
    dump = Dump(path)
    reference = Reference(a.reference.resolve()) if a.reference else BuiltIn()
    # The statuses in a dump are against the reference of its run, 0 for the built-in answers
    judge_again = bool(a.reference) or dump.flags >> 8 != 0
    entries = build(dump, tables.load_tests(), reference, judge_again)
    if not entries:
        sys.exit(f"{path}: no results")
    name = str(a.reference) if a.reference else ""
    out.write_text(page(a.dump, dump, entries, reference, name))
    print(f"{out}: {len(entries)} results, {sum(e.unexpected for e in entries)} unexpected, "
          f"{out.stat().st_size / 1e6:.1f} MB{'' if dump.indexed else ', no index for this dump, read whole'}")


if __name__ == "__main__":
    main()
