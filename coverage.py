#!/usr/bin/env python3
"""Register coverage of the PICA200 KATs, from coverage.tsv.

  coverage.py [--fails PLATFORM] [--regs] [--values] [--untested] [--reserved] [--test ID] [--reg NAME]

Every test of tests.tsv must be matched by at least one row and every row must match a test, register names must be
libctru's (registers.h) and GPU_ values members of its enums (enums.h). The descriptions must be unique and free of
colons, semicolons and em dashes, and a quirk must not vary, hang or corrupt on the console. The errors are printed and
the exit status is 1.

A row of coverage.tsv is a pattern, a tab and registers separated by spaces.

  <pattern>	<register>[.<field>][=<value>[|<value>...]] ...

<pattern> is a test id where * matches any characters (dots too) and {a,b} gives alternatives. A test gets the
registers of every row that matches it. <register> is a libctru GPUREG_* name, <field> a lower case name of a field
of it (free form, used the same way everywhere). <value> is a libctru GPU_* enumerator where one exists, otherwise
a number (decimal, 0x hex or a float) or a word (shader mnemonics such as ADD, swizzles such as xyzw). Several
values joined by | mean the test uses each of them. Registers only written to set a test up are left out.

Without options it checks and prints a summary. --fails PLATFORM lists the tests romfs/expect.tsv expects to fail on
a platform, those of class spec (well defined setups) first, then quirk and illdef, with their descriptions. --regs
lists every register with its fields and the number of tests, --values every value of every field, --untested the
named libctru registers no test covers and the members of each libctru enum no test uses, --reserved the values of
every enumerated field that fit in it but are not documented (FIELDS below) and which of them no test uses, --test ID
the rows of the tests matching ID (a pattern), --reg NAME the tests that cover register NAME.
"""
import argparse
import fnmatch
import re
import sys
from collections import defaultdict
from pathlib import Path

import tables

HERE = Path(__file__).parent
LIBCTRU = Path("/opt/devkitpro/libctru/include/3ds/gpu")
TOKEN = re.compile(r"(GPUREG_\w+)(?:\.([a-z0-9_]+))?(?:=(\S+))?$")
NUMBER = re.compile(r"[-+]?(0x[0-9A-Fa-f]+|\d+(\.\d*)?(e[-+]?\d+)?|\.\d+|inf|nan)$")
WORD = re.compile(r"[A-Za-z][A-Za-z0-9_]*$")

# The enumerated fields, with what they are, their width in bits (3dbrew GPU/Internal_Registers, checked against
# libctru's enums and Azahar's register structures), the documented values, and the covered registers (a pattern) and
# fields (a pattern) that hold them. Fields whose every value is documented are left out
FIELDS = [
    ("cull mode", 2, range(3), "GPUREG_FACECULLING_CONFIG", ""),
    ("scissor mode", 2, (0, 1, 3), "GPUREG_SCISSORTEST_MODE", ""),
    ("output semantic", 5, [*range(0x11), *range(0x12, 0x15), 0x16, 0x17, 0x1F], "GPUREG_SH_OUTMAP_O?", ""),
    ("texture 3 coordinates", 2, range(3), "GPUREG_TEXUNIT_CONFIG", "proctex_coord"),
    ("texture wrap", 3, range(4), "GPUREG_TEXUNIT?_PARAM", "wrap_?"),
    ("texture type", 3, range(6), "GPUREG_TEXUNIT0_PARAM", "type"),
    ("texture format", 4, range(14), "GPUREG_TEXUNIT?_TYPE", ""),
    ("procedural clamp", 3, range(5), "GPUREG_TEXUNIT3_PROCTEX0", "?_clamp"),
    ("procedural colour function", 4, range(10), "GPUREG_TEXUNIT3_PROCTEX0", "rgb_func"),
    ("procedural alpha function", 4, range(10), "GPUREG_TEXUNIT3_PROCTEX0", "alpha_func"),
    ("procedural shift", 2, range(3), "GPUREG_TEXUNIT3_PROCTEX0", "?_shift"),
    ("procedural filter", 3, range(6), "GPUREG_TEXUNIT3_PROCTEX4", "filter"),
    ("procedural table", 4, (0, 2, 3, 4, 5), "GPUREG_PROCTEX_LUT", "table"),
    ("combiner source", 4, (*range(7), 13, 14, 15), "GPUREG_TEXENV?_SOURCE", "*"),
    ("combiner colour operand", 4, (0, 1, 2, 3, 4, 5, 8, 9, 12, 13), "GPUREG_TEXENV?_OPERAND", "rgb*"),
    ("combiner colour operation", 4, range(10), "GPUREG_TEXENV?_COMBINER", "rgb"),
    ("combiner alpha operation", 4, range(10), "GPUREG_TEXENV?_COMBINER", "alpha"),
    ("combiner scale", 2, range(3), "GPUREG_TEXENV?_SCALE", "*"),
    ("fog mode", 3, (0, 1, 5, 7), "GPUREG_TEXENV_UPDATE_BUFFER", "fog_mode"),
    ("fragment operation mode", 2, (0, 1, 3), "GPUREG_COLOR_OPERATION", "mode"),
    ("blend equation", 3, range(5), "GPUREG_BLEND_FUNC", "eq_*"),
    ("blend source factor", 4, range(15), "GPUREG_BLEND_FUNC", "src_*"),
    ("blend destination factor", 4, range(15), "GPUREG_BLEND_FUNC", "dst_*"),
    ("depth format", 2, (0, 2, 3), "GPUREG_DEPTHBUFFER_FORMAT", ""),
    ("colour format", 3, range(5), "GPUREG_COLORBUFFER_FORMAT", ""),
    ("light configuration", 4, (*range(7), 8), "GPUREG_LIGHTING_CONFIG0", "config"),
    ("bump texture unit", 2, range(3), "GPUREG_LIGHTING_CONFIG0", "bump_unit"),
    ("shadow texture unit", 2, range(3), "GPUREG_LIGHTING_CONFIG0", "shadow_unit"),
    ("bump mode", 2, range(3), "GPUREG_LIGHTING_CONFIG0", "bump_mode"),
    ("light LUT table", 5, (0, 1, 3, 4, 5, 6, *range(8, 24)), "GPUREG_LIGHTING_LUT_INDEX", "table"),
    ("light LUT input", 3, range(6), "GPUREG_LIGHTING_LUTINPUT_SELECT", "*"),
    ("light LUT scale", 3, (0, 1, 2, 3, 6, 7), "GPUREG_LIGHTING_LUTINPUT_SCALE", "*"),
    ("attribute count minus one", 4, range(12), "GPUREG_ATTRIBBUFFERS_FORMAT_HIGH", "total"),
    ("fixed attribute index", 4, (*range(12), 15), "GPUREG_FIXEDATTRIB_INDEX", ""),
    ("geometry shader use", 2, (0, 2), "GPUREG_GEOSTAGE_CONFIG", "gs_mode"),
]


def enum_values():
    text = (LIBCTRU / "enums.h").read_text()
    return {m[1]: int(m[2], 0) for m in re.finditer(r"^\s*(GPU_\w+)\s*=\s*(0x[0-9A-Fa-f]+|\d+)", text, re.M)}


def print_reserved(cover):
    enums = enum_values()
    left = total = 0
    for name, width, documented, reg, field in FIELDS:
        used = set()
        for r in cover:
            if not fnmatch.fnmatchcase(r, reg):
                continue
            for f, values in cover[r].items():
                if not fnmatch.fnmatchcase(f, field):
                    continue
                for v in values:
                    if v in enums:
                        used.add(enums[v])
                    elif re.fullmatch(r"0x[0-9A-Fa-f]+|\d+", v):
                        n = int(v, 0)
                        # An output map register holds four semantics
                        used |= {n >> s & 0x1F for s in (0, 8, 16, 24)} if name == "output semantic" else {n}
        reserved = [v for v in range(1 << width) if v not in documented]
        missing = [v for v in reserved if v not in used]
        valid = [v for v in documented if v not in used]
        total += len(reserved)
        left += len(missing)
        print(f"{name} ({reg}{'.' + field if field else ''}, {width} bits): reserved {' '.join(map(str, reserved))}, "
              f"untested {' '.join(map(str, missing)) or 'none'}"
              + (f", documented but untested {' '.join(map(str, valid))}" if valid else ""))
    print(f"{total - left} of {total} reserved values tested")


def libctru():
    regs = {}
    for m in re.finditer(r"#define\s+(GPUREG_\w+)\s+(0x[0-9A-Fa-f]+)", (LIBCTRU / "registers.h").read_text()):
        regs[m[1]] = int(m[2], 16)
    enums = {}
    text = (LIBCTRU / "enums.h").read_text()
    for m in re.finditer(r"typedef\s+enum\s*\{(.*?)\}\s*(\w+)\s*;", text, re.S):
        enums[m[2]] = re.findall(r"^\s*(GPU_\w+)\s*=", m[1], re.M)
    return regs, enums


def expect_rows():
    rows = [line.split("\t") for line in (HERE / "romfs" / "expect.tsv").read_text().splitlines()]
    return [r for r in rows if len(r) == 3 and not r[0].startswith("#")]


def check_tests(tests):
    errors, seen = [], {}
    # A quirk that varies, hangs or corrupts on the console is ill-defined
    bad = {rid for rid, platform, statuses in expect_rows() if platform == "console" and re.search("time|corr", statuses)}
    for t in tests.values():
        if t.desc in seen:
            errors.append(f"{t.where}: same description as {seen[t.desc]}: {t.desc}")
        seen.setdefault(t.desc, t.id)
        if re.search("[:;\u2014]|\\.$", t.desc):
            errors.append(f"{t.where}: punctuation to avoid in a description: {t.desc}")
        if t.cls == "quirk" and (t.ub or t.id in bad):
            errors.append(f"{t.where}: {t.id} varies, hangs or corrupts, but its class is quirk")
    return errors


def print_fails(tests, platform):
    failing = {rid for rid, p, statuses in expect_rows() if p == platform and "fail" in statuses}
    for cls in tables.CLASSES:
        of_class = [t for t in tests.values() if t.cls == cls]
        hits = [t for t in of_class if t.id in failing]
        print(f"{cls}: {len(hits)} of {len(of_class)} tests fail on {platform}")
        for t in hits:
            print(f"  {t.id:<48} {t.desc}")


def expand(pattern):
    m = re.search(r"\{([^{}]*)\}", pattern)
    if not m:
        return [pattern]
    out = []
    for alt in m[1].split(","):
        out += expand(pattern[:m.start()] + alt + pattern[m.end():])
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--fails", choices=["software", "opengl", "vulkan"], metavar="PLATFORM")
    ap.add_argument("--regs", action="store_true")
    ap.add_argument("--values", action="store_true")
    ap.add_argument("--untested", action="store_true")
    ap.add_argument("--reserved", action="store_true")
    ap.add_argument("--test")
    ap.add_argument("--reg")
    a = ap.parse_args()

    tests = tables.load_tests()
    if a.fails:
        print_fails(tests, a.fails)
        return

    regs, enums = libctru()
    members = {v for vs in enums.values() for v in vs}
    ids = list(tests)
    errors = check_tests(tests)
    lines = []  # (where, pattern, [(reg, field, values)])
    for where, pattern, tokens in tables.load_coverage():
        toks = []
        for t in tokens:
            tm = TOKEN.match(t)
            if not tm:
                errors.append(f"{where}: not a register token: {t}")
                continue
            reg, field, values = tm[1], tm[2] or "", tm[3].split("|") if tm[3] else []
            if reg not in regs:
                errors.append(f"{where}: not a libctru register: {reg}")
            for v in values:
                if v.startswith("GPU_"):
                    if v not in members:
                        errors.append(f"{where}: not a libctru enumerator: {v}")
                elif not NUMBER.match(v) and not WORD.match(v):
                    errors.append(f"{where}: not a value: {v}")
            toks.append((reg, field, values))
        lines.append((where, pattern, toks))

    per_test = defaultdict(list)
    for where, pattern, toks in lines:
        hit = False
        for pat in expand(pattern):
            for i in ids:
                if fnmatch.fnmatchcase(i, pat):
                    per_test[i].append((where, toks))
                    hit = True
        if not hit:
            errors.append(f"{where}: {pattern} matches no test")
    for i in ids:
        if i not in per_test:
            errors.append(f"no row in coverage.tsv: {i}")

    cover = defaultdict(lambda: defaultdict(lambda: defaultdict(set)))  # reg -> field -> value -> tests
    for i, entries in per_test.items():
        for _, toks in entries:
            for reg, field, values in toks:
                for v in values or [""]:
                    cover[reg][field][v].add(i)

    if a.test:
        for i in ids:
            if fnmatch.fnmatchcase(i, a.test):
                print(i)
                for where, toks in per_test.get(i, []):
                    print("   ", where, " ".join(r + (f".{f}" if f else "") + ("=" + "|".join(v) if v else "")
                                               for r, f, v in toks))
    if a.reg:
        covering = sorted({t for f in cover.get(a.reg, {}).values() for ts in f.values() for t in ts},
                       key=ids.index)
        print("\n".join(covering))
    if a.regs or a.values:
        for reg in sorted(cover, key=lambda r: regs.get(r, 0)):
            covering = {t for f in cover[reg].values() for ts in f.values() for t in ts}
            print(f"{regs.get(reg, 0):04X} {reg}: {len(covering)} tests")
            for field in sorted(cover[reg]):
                vals = cover[reg][field]
                name = f".{field}" if field else "(register)"
                if a.values:
                    shown = ", ".join(f"{v or '?'} ({len(ts)})" for v, ts in sorted(vals.items()))
                    print(f"      {name}: {shown}")
                else:
                    print(f"      {name}: {len(vals)} values")
    if a.untested:
        named = [r for r in regs if not re.fullmatch(r"GPUREG_[0-9A-F]{4}", r)]
        missing = [r for r in named if r not in cover]
        print(f"named registers without a test ({len(missing)} of {len(named)}):")
        for r in sorted(missing, key=regs.get):
            print(f"  {regs[r]:04X} {r}")
        used = {v for f in cover.values() for vs in f.values() for v in vs}
        print("enum members no test uses:")
        for name, vs in enums.items():
            unused = [v for v in vs if v not in used]
            if unused:
                print(f"  {name}: {' '.join(unused)}")

    if a.reserved:
        print_reserved(cover)

    for e in errors:
        print("ERROR", e, file=sys.stderr)
    if not (a.test or a.reg or a.regs or a.values or a.untested or a.reserved):
        per_class = ", ".join(f"{sum(t.cls == c for t in tests.values())} {c}" for c in tables.CLASSES)
        print(f"{len(ids)} tests ({per_class}), {len(lines)} rows, {len(cover)} registers, {len(errors)} errors")
    sys.exit(1 if errors else 0)


if __name__ == "__main__":
    main()
