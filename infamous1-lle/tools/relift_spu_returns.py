#!/usr/bin/env python3
"""Relift inFAMOUS 1's SPURS task images with every entry they are run from.

Run with Python 3.10+ and --toolkit /path/to/ps3recomp-fork, then rebuild.

Two kinds of entry the plain lift misses, both of which leave the code on
the SPU interpreter:
- Call returns. The firmware can resume at a call's return PC after an
  interrupt or a task switch, so those PCs must be registered even when they
  fall inside a lifted function.
- Functions reached only through pointers. --auto-functions seeds from
  branches, calls and the tables it can see; a function whose address is
  stored in data (spu_0002's 0x9D00, spu_0003's 0x120C0, spu_0004's 0x43A0)
  is left as a gap of unlifted code. Every gap whose bytes decode as code up
  to a real terminator is seeded, repeatedly, until no such gap is left.
The lift is repeated until the set of call returns stops growing, since the
newly seeded code makes calls of its own.
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys

IMAGES = ("spu_0002_at_00691480", "spu_0003_at_006A4E80", "spu_0004_at_006C0B00")
PAD = {"lnop", "nop"}
TERMINATORS = {"bi", "br", "bra", "binz", "biz", "bihnz", "bihz"}


def gap_seeds(toolkit, elf_path):
    sys.path.insert(0, str(toolkit / "tools"))
    from find_spu_functions import detect_functions, parse_elf, pick_text, find_end
    from spu_disasm import disassemble_spu

    buf = elf_path.read_bytes()
    funcs, _ = detect_functions(buf, verbose=False)
    off, va, size = pick_text(parse_elf(buf)["phs"])
    end = va + size
    by = {i.addr: i for i in disassemble_spu(buf[off:off + size], base_addr=va)}

    def codelike(a, b):
        for x in range(a, b, 4):
            i = by.get(x)
            if i is None or i.mnemonic == "stop" or i.mnemonic.startswith("."):
                return False
        return b - a >= 16

    starts = {s for s, _ in funcs}
    spans = list(funcs)
    seeds = []
    while True:
        new = []
        prev = va
        for s, e in sorted(spans) + [(end, end)]:
            if s > prev:
                k = prev
                while k < s and by.get(k) is not None and by[k].mnemonic in PAD:
                    k += 4
                if k < s and codelike(k, min(s, k + 32)):
                    fe = find_end(k, by, sorted(starts | {k}), end)
                    last = by.get(fe - 4)
                    ends_cleanly = fe == s or (last is not None and last.mnemonic in TERMINATORS)
                    if fe <= s and ends_cleanly and codelike(k, fe):
                        new.append(k)
            prev = max(prev, e)
        if not new:
            return sorted(seeds)
        seeds += new
        starts |= set(new)
        spans += [(k, find_end(k, by, sorted(starts), end)) for k in new]


def lift(toolkit, elf, name, output, entries):
    subprocess.run([
        sys.executable, str(toolkit / "tools/spu_lifter.py"), str(elf),
        "--auto-functions", str(elf), "--symbol-prefix", name + "_",
        "-o", str(output), "--extra-funcs", ",".join(hex(x) for x in sorted(entries)),
    ], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--toolkit", required=True, type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    for name in IMAGES:
        output = root / "spu" / name
        elf = root / "spu/images" / (name + ".elf")
        seeds = gap_seeds(args.toolkit.resolve(), elf)
        entries = set(seeds)
        for _ in range(8):
            lift(args.toolkit, elf, name, output, entries)
            source = (output / "spu_recomp.c").read_text()
            returns = {int(x, 16) for x in re.findall(r"spu_link\(0x([0-9A-Fa-f]+)\)", source)}
            if not returns:
                raise SystemExit(f"{name}: no call-return addresses found; refusing an incomplete relift")
            if returns <= entries:
                break
            entries |= returns
        else:
            raise SystemExit(f"{name}: call returns did not settle")
        print(f"{name}: {len(seeds)} pointer-reached functions, "
              f"{len(entries - set(seeds))} call-return entry points")


if __name__ == "__main__":
    main()
