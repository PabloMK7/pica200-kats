#!/usr/bin/env python3
"""Builds romfs/answers.bin from a PICA200 KATs dump of the console, the reference for every answer.

  pack-answers.py DUMP [--keep OLD] [--replace PREFIX ...] [--drop PREFIX ...] [--drop-missing] [--exact] [--first]
                   [-o OUT]

Takes every record of DUMP. OLD is the current romfs/answers.bin unless --keep gives another file (/dev/null for
none). A test that already has an answer in OLD keeps it, unless its id starts with a --replace prefix, and the tests
whose answer would change are listed. Answers of OLD whose test is not in DUMP are kept too, unless --drop-missing is
given. Tests whose id starts with a --drop prefix get no answer. With --exact, --replace and --drop give whole test ids
instead of prefixes. Records with a guard failure or a duplicate id are refused. Records of tests that timed out or
were skipped, and canary records, are left out, so a test that times out on the console has no answer. Every dump is
read with the ids of renames.tsv when there is one, without the tests removed there, so the answers get the current
ids.
"""
import argparse
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import analyse  # noqa: E402

HERE = Path(__file__).parent


DROP = []
FIRST = []
EXACT = []


def matches(rid, prefixes):
    """Whether rid starts with one of prefixes, or with --exact is one of them."""
    return any(rid == p if EXACT else rid.startswith(p) for p in prefixes)


def raw_records(path):
    data = Path(path).read_bytes()
    at = analyse.HEADER.size
    out = {}
    order = []
    while at + analyse.RECORD.size <= len(data):
        fields = analyse.RECORD.unpack_from(data, at)
        if fields[0] != analyse.RECORD_MAGIC:
            break
        rid = analyse.current_id(fields[2].split(b"\0")[0].decode())
        if not rid:
            at += fields[1]
            continue
        if rid in out or (FIRST and rid in order):
            if FIRST:
                at += fields[1]
                continue
            sys.exit(f"{path}: duplicate id {rid}")
        if fields[3] == 3 and not matches(rid, DROP):
            sys.exit(f"{path}: {rid} overwrote the guards")
        # Timed out, skipped, undefined behaviour, crash and canary records (canary@<test>) are no answers
        if fields[3] in (5, 6, 7, 8, 9) or "@" in rid:
            print(f"{path}: not an answer ({analyse.STATUS[fields[3]]}): {rid}")
            at += fields[1]
            continue
        rec = bytearray(data[at:at + fields[1]])
        rec[8:72] = rid.encode().ljust(64, b"\0")
        out[rid] = bytes(rec)
        order.append(rid)
        at += fields[1]
    return order, out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dump")
    ap.add_argument("--keep")
    ap.add_argument("--replace", nargs="*", default=[])
    ap.add_argument("--drop-missing", action="store_true")
    ap.add_argument("--first", action="store_true", help="a repeat=N dump: keep the first record of each test")
    ap.add_argument("--drop", nargs="*", default=[], help="drop the answers whose id starts with one of these")
    ap.add_argument("--exact", action="store_true", help="--replace and --drop give whole ids, not prefixes")
    ap.add_argument("-o", default=str(HERE / "romfs" / "answers.bin"))
    a = ap.parse_args()
    DROP.extend(a.drop)
    if a.exact:
        EXACT.append(True)
    if a.first:
        FIRST.append(True)

    keep_path = a.keep or (a.o if Path(a.o).exists() else None)
    order, new = raw_records(a.dump)
    old = raw_records(keep_path)[1] if keep_path else {}

    def payload(rec):
        """The shape and the pixels of the buffers. Status, timings and tolerances are not part of the answer."""
        out, p = bytearray(), analyse.RECORD.size
        for _ in range(analyse.RECORD.unpack_from(rec)[4]):
            kind, fmt, w, h, nbytes, _, _, _ = analyse.BUF.unpack_from(rec, p)
            p += analyse.BUF.size
            out += struct.pack("<5I", kind, fmt, w, h, nbytes) + rec[p:p + nbytes]
            p += (nbytes + 3) & ~3
        return bytes(out)

    kept = changed = added = 0
    out = bytearray(analyse.HEADER.pack(analyse.DUMP_MAGIC, 1, 0, 0))
    dropped_new = [rid for rid in order if matches(rid, a.drop)]
    for rid in dropped_new:
        print(f"dropped: {rid}")
    order = [rid for rid in order if rid not in dropped_new]
    for rid in order:
        rec = new[rid]
        if rid in old and not matches(rid, a.replace):
            if payload(old[rid]) != payload(rec):
                changed += 1
                print(f"kept old answer, differs: {rid}")
            rec = old[rid]
            kept += 1
        elif rid not in old:
            added += 1
        # Clear status and differences, which belong to the run
        rec = bytearray(rec)
        struct.pack_into("<I", rec, 72, 0)
        struct.pack_into("<2I", rec, 80, 0, 0)
        out += rec
    missing = [rid for rid in raw_records(keep_path)[0] if rid not in new or rid in dropped_new] if keep_path else []
    dropped = [rid for rid in missing if a.drop_missing or matches(rid, a.drop)]
    for rid in dropped:
        if rid not in dropped_new:
            print(f"dropped (not in the dump): {rid}")
    for rid in missing:
        if rid not in dropped:
            out += old[rid]
    total = len(order) + len(missing) - len(dropped)
    Path(a.o).parent.mkdir(parents=True, exist_ok=True)
    Path(a.o).write_bytes(out)
    print(f"{a.o}: {total} answers, {added} new, {kept} kept ({changed} of them differ), "
          f"{len(missing) - len(dropped)} kept from OLD only, {len(dropped)} dropped, {len(out)} bytes")


if __name__ == "__main__":
    main()
