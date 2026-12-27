#!/usr/bin/env python3
"""Expected statuses of the tests per platform, in romfs/expect.tsv (read by source/expect.c).

  expect.py update PLATFORM DUMP [DUMP ...] [--prefix P ...] [--add]
  expect.py check PLATFORM DUMP [--no-canary]
  expect.py show [PLATFORM]

Each dump is judged again against the current romfs/answers.bin, as the tool judges a run, so a dump from before
an answer change gives the statuses the run would have now. A test's status is the record's status (pass, fail,
noans, guard, shape, time, skip, ub, crash) with "+corr" when the canary drawn after it changed. update writes,
for every test of the dumps (whose id starts with a --prefix), the statuses seen in all of them as alternatives,
and no line when that is only the default, which is ub for undefined behaviour, crash for one that crashes the
emulator, noans on an emulator platform when there is no answer, pass otherwise. The platform's other lines are
kept. --add keeps the alternatives a test already had. check prints the tests whose status is not expected and the
result the tool would give. --no-canary is for a dump of a run with canary=0, whose corruption is unknown.
"""
import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import analyse  # noqa: E402
import tables  # noqa: E402

HERE = Path(__file__).parent
EXPECT = HERE / "romfs" / "expect.tsv"
ANSWERS = HERE / "romfs" / "answers.bin"
PLATFORMS = ["console", "software", "opengl", "vulkan"]
NAMES = ["pass", "fail", "noans", "guard", "shape", "time", "skip", "corr", "ub", "crash"]
HEADER = """# PICA200 KATs expected statuses (expect.py, source/expect.c). Each line holds a test id, a platform and the statuses
# separated by |, each a status with +corr when the canary after the test changes. A test without a line expects
# ub (undefined behaviour), crash (crashes the emulator, on Azahar), noans (no answer, on Azahar) or pass.
"""


def answers():
    return {r.id: r for r in analyse.load(ANSWERS)[1]}


def judge(rec, want):
    """The status the tool gives the record against the answer want (None without one)."""
    if rec.status in (3, 5, 6, 8, 9):
        return NAMES[rec.status]
    if rec.ub:
        return "ub"
    if want is None:
        return "noans"
    if len(want.bufs) != len(rec.bufs):
        return "shape"
    status = "pass"
    for g, w in zip(rec.bufs, want.bufs):
        if (g.kind, g.fmt, g.w, g.h) != (w.kind, w.fmt, w.w, w.h):
            return "shape"
        if analyse.compare(g, w)[1] > g.tol_pixels:
            status = "fail"
    return status


def results(path, ans):
    """[id, status] for every test record of a dump, in its order."""
    out = []
    for rec in analyse.load(path)[1]:
        if "@" in rec.id:
            if rec.id.startswith("canary@") and rec.status == 7 and out and out[-1][0] == rec.id[7:]:
                out[-1][1] += "+corr"
            continue
        status = judge(rec, ans.get(rec.id))
        out.append([rec.id, status])
    return out


def default(rid, status, platform, ans, ub):
    if ub:
        return "ub"
    if status.startswith("crash"):
        return "crash"
    if platform != "console" and rid not in ans:
        return "noans"
    return "pass"


def read_expect():
    lines = []
    if EXPECT.exists():
        for line in EXPECT.read_text().splitlines():
            if line and not line.startswith("#"):
                rid, platform, statuses = line.split("\t")
                lines.append((rid, platform, statuses))
    return lines


def write_expect(lines):
    order = {p: i for i, p in enumerate(PLATFORMS)}
    lines = sorted(lines, key=lambda line: order.get(line[1], len(PLATFORMS)))
    EXPECT.write_text(HEADER + "".join(f"{r}\t{p}\t{s}\n" for r, p, s in lines))


def undefined(path):
    return {rec.id: rec.ub for rec in analyse.load(path)[1] if "@" not in rec.id}


def matches(got, want, canary_known):
    """As expect_ok in source/expect.c. A canary that was not drawn, or was drawn after a reset, tells nothing."""
    if not canary_known:
        got = got.removesuffix("+corr")
    alts = want.split("|")
    if got in alts:
        return True
    return not canary_known and got + "+corr" in alts


def cmd_update(a):
    ans = answers()
    seen, order, ub = {}, [], {}
    for path in a.dumps:
        ub.update(undefined(path))
        for rid, status in results(path, ans):
            if a.prefix and not any(rid.startswith(p) for p in a.prefix):
                continue
            if rid not in seen:
                seen[rid] = []
                order.append(rid)
            if status not in seen[rid]:
                seen[rid].append(status)
    old = read_expect()
    kept = [line for line in old if line[1] != a.platform or line[0] not in seen]
    previous = {line[0]: line[2].split("|") for line in old if line[1] == a.platform}
    new = []
    for rid in order:
        statuses = seen[rid]
        if a.add:
            statuses = previous.get(rid, []) + [s for s in statuses if s not in previous.get(rid, [])]
        if statuses != [default(rid, statuses[0], a.platform, ans, ub.get(rid))]:
            new.append((rid, a.platform, "|".join(statuses)))
    write_expect(kept + new)
    print(f"{EXPECT}: {len(new)} lines for {a.platform} ({len(seen)} tests), {len(kept)} other lines kept")


def cmd_check(a):
    ans = answers()
    want = {line[0]: line[2] for line in read_expect() if line[1] == a.platform}
    ub = undefined(a.dump)
    reset_after = {t.id for t in tables.load_tests().values() if t.reset_after}
    unexpected = 0
    for rid, status in results(a.dump, ans):
        w = want.get(rid) or default(rid, status, a.platform, ans, ub.get(rid))
        if not matches(status, w, not a.no_canary and rid not in reset_after):
            unexpected += 1
            print(f"UNEXP {rid:48} got {status} expected {w}")
    print(f"result={'failed' if unexpected else 'ok'} unexpected={unexpected}")
    return 1 if unexpected else 0


def cmd_show(a):
    for rid, platform, statuses in read_expect():
        if not a.platform or platform == a.platform:
            print(f"{platform:9} {rid:48} {statuses}")


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    u = sub.add_parser("update")
    u.add_argument("platform", choices=PLATFORMS)
    u.add_argument("dumps", nargs="+")
    u.add_argument("--prefix", nargs="*", default=[])
    u.add_argument("--add", action="store_true")
    c = sub.add_parser("check")
    c.add_argument("platform", choices=PLATFORMS)
    c.add_argument("dump")
    c.add_argument("--no-canary", action="store_true")
    s = sub.add_parser("show")
    s.add_argument("platform", nargs="?")
    a = ap.parse_args()
    return {"update": cmd_update, "check": cmd_check, "show": cmd_show}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
