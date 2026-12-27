#!/usr/bin/env python3
"""Writes what the tests are, from the tables next to this script, as the C table that source/tests/tests.c includes.

  tables.py OUT.h

  tests.tsv     a row per test, in the order of the registration: id, class (spec, quirk, illdef),
                tolerance (channel/pixels), flags (ub, reset_after, crash_emu, or - for none) and description
  values.tsv    the tests whose target holds values: id, set of inputs, scale, offset and operands the test reads
                (t1 to t3, or i1 to i3 from the input registers, - for none)
  inputs.tsv    the sets of inputs, a row per case: set, then the x y z w of each of the three inputs
  coverage.tsv  the registers the tests cover (coverage.py)

Columns are separated by one tab. Lines that start with # are comments, with the text in the last column. Every line has
the same columns, or GitHub does not show the file as a table. A mistake in a table stops the build. The Makefile runs
this, and the other scripts read the tables through it.
"""
import math
import re
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
CLASSES = ("spec", "quirk", "illdef")
FLAGS = ("ub", "reset_after", "crash_emu")
ID_LEN, DESC_LEN, MAX_CASES = 64, 96, 32  # KAT_ID_LEN and KAT_DESC_LEN with the final 0, and 64 cells in a target


class Test:
    def __init__(self, where, order, rid, cls, tol, flags, desc):
        self.where, self.order = where, order
        self.id, self.cls, self.desc = rid, cls, desc
        self.tol = tuple(int(n) for n in tol.split("/"))
        self.flags = [] if flags == "-" else flags.split(",")
        self.ub, self.reset_after, self.crash_emu = (f in self.flags for f in FLAGS)
        self.inputs_name, self.inputs, self.cases = None, [], 0
        self.scale = self.offset = 0.0
        self.inputs_read, self.inputs_direct = 0, False


def fail(where, message):
    sys.exit(f"{where}: {message}")


def rows(name, columns):
    """(where, fields) of every row of a table."""
    for n, line in enumerate((HERE / name).read_text().splitlines(), 1):
        fields = line.split("\t")
        comment = line.startswith("#")
        if len(fields) != columns or not (comment or all(f and f == f.strip() for f in fields)):
            fail(f"{name}:{n}", f"{columns} columns separated by one tab are needed, also in comments")
        if comment:
            continue
        yield f"{name}:{n}", fields


def number(where, text):
    try:
        return struct.unpack("<f", struct.pack("<f", float(text)))[0]
    except (ValueError, OverflowError):
        fail(where, f"not a float: {text}")


def load_inputs():
    sets = {}
    for where, (name, *inputs) in rows("inputs.tsv", 4):
        if not re.fullmatch(r"[a-z][a-z0-9_]*", name):
            fail(where, f"not a name for a set: {name}")
        case = [[number(where, x) for x in i.split()] for i in inputs]
        if any(len(i) != 4 for i in case):
            fail(where, "each input needs x y z w")
        sets.setdefault(name, []).append(case)
        if len(sets[name]) > MAX_CASES:
            fail(where, f"more than {MAX_CASES} cases in {name}")
    return sets


def load_tests():
    tests, groups, last = {}, set(), ""
    for where, fields in rows("tests.tsv", 5):
        rid, cls, tol, flags, desc = fields
        if rid in tests:
            fail(where, f"duplicate test id {rid}")
        if not re.fullmatch(r"[A-Za-z0-9_]+(\.[A-Za-z0-9_]+)*", rid) or len(rid) >= ID_LEN:
            fail(where, f"not an id, or too long: {rid}")
        if cls not in CLASSES or not re.fullmatch(r"\d+/\d+", tol):
            fail(where, f"wrong class or tolerance of {rid}")
        if flags != "-" and not set(flags.split(",")) <= set(FLAGS):
            fail(where, f"unknown flag of {rid}")
        if len(desc.encode()) >= DESC_LEN:
            fail(where, f"too long description of {rid}")
        # Every group is contiguous, so that similar tests run next to each other
        for m in re.finditer(r"\.", rid):
            group = rid[:m.end()]
            if group in groups and not last.startswith(group):
                fail(where, f"group {group} split by {last}")
            groups.add(group)
        tests[rid] = Test(where, len(tests), *fields)
        last = rid
    inputs = load_inputs()
    for where, (rid, name, scale, offset, operands) in rows("values.tsv", 5):
        t = tests.get(rid) or fail(where, f"no test {rid} in tests.tsv")
        if t.cases:
            fail(where, f"second row of {rid}")
        if name not in inputs:
            fail(where, f"no set {name} in inputs.tsv")
        if operands != "-" and not re.fullmatch(r"(t[123] ?)+|(i[123] ?)+", operands):
            fail(where, f"wrong operands of {rid}")
        t.inputs_name, t.inputs, t.cases = name, inputs[name], len(inputs[name])
        t.scale, t.offset = number(where, scale), number(where, offset)
        t.inputs_direct = operands.startswith("i")
        t.inputs_read = sum(1 << int(n) for n in set(re.findall(r"\d", operands)))
    return tests


def load_coverage():
    """(where, pattern, tokens) of every row."""
    return [(where, pattern, tokens.split()) for where, (pattern, tokens) in rows("coverage.tsv", 2)]


def c_float(x):
    if math.isnan(x):
        return '__builtin_nanf("")'
    if math.isinf(x):
        return ("-" if x < 0 else "") + "__builtin_inff()"
    return f"{x!r}f"


def c_string(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def header(tests):
    out = ["// Made by tables.py from the tables. Do not edit", ""]
    for name, cases in {t.inputs_name: t.inputs for t in tests.values() if t.cases}.items():
        out.append(f"static const float inputs_{name}[{len(cases)}][3][4] = {{")
        for case in cases:
            out.append("\t{ " + ", ".join("{ " + ", ".join(map(c_float, i)) + " }" for i in case) + " },")
        out += ["};", ""]
    out.append("kat_test kat_tests[] = {")
    for t in tests.values():
        row = (f"\t{{ .id = {c_string(t.id)}, .cls = KAT_{t.cls.upper()}, "
               f".tol = {{ {t.tol[0]}, {t.tol[1]} }}, " + "".join(f".{f} = true, " for f in t.flags))
        if t.cases:
            row += (f".values = {{ {c_float(t.scale)}, {c_float(t.offset)}, {t.cases}, inputs_{t.inputs_name}, "
                    f"{t.inputs_read}, {str(t.inputs_direct).lower()} }}, ")
        out.append(row + f".desc = {c_string(t.desc)} }},")
    out += ["};", ""]
    return "\n".join(out)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    Path(sys.argv[1]).write_text(header(load_tests()))
