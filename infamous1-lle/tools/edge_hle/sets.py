#!/usr/bin/env python3
"""sets.py [spu_regions.c] [spu_hle_edge.h]: the registers of 0xF8B8, read off the region function's text and off
the host code, and the four statements the hand-over rests on. Exit status 1 if one of them does not hold.

The host code runs turns of the loop and then calls the region, which starts at the loop's head and reads its
registers from the context. For the context to be, after k host turns, what the region's locals are after k turns:
  1. the host code writes back every register the loop both carries in and assigns (IN & LOOP);
  2. it writes nothing else, so a register the region reads and the loop does not assign keeps its value;
  3. every register it writes is one the region writes on its way out too (so no register ends with a value the
     region alone would not have given it: LOOP is a subset of OUT);
  4. it reads no register the region does not read at its entry.
A register the loop assigns and does not read at entry (LOOP - IN) needs nothing: the region's last turn assigns it."""
import re, sys
from pathlib import Path
L = Path(__file__).resolve().parents[2]
regc = Path(sys.argv[1]) if len(sys.argv) > 1 else L / "spu/jobmod_2e6aac472eee_ec2c0/spu_regions.c"
hdr = Path(sys.argv[2]) if len(sys.argv) > 2 else L / "spu_hle_edge.h"
src = regc.read_text()
# after --native-only the body is ..._lifted, and the function of the plain name is the wrapper in front of it
m = list(re.finditer(r"static uint32_t \w+_region_0F8B8(_lifted)?\(spu_context\* ctx, uint8_t\* ls, uint32_t csr\)\n\{\n", src))[-1]
body = src[m.end():src.index("\n}\n", m.end())]
turn, rest = re.split(r"^    if \(t\d+\) goto L_0F8C0;\n", body, flags=re.M)
entry = turn[:turn.index("L_0F8B8:")]
IN = {int(x) for x in re.findall(r"^    [rs]\d+ = (?:spr_v\()?ctx->gpr\[(\d+)\]", entry, re.M)}
# the turn's last statements: the registers' new values (after the second computation's closing brace)
tail = turn[turn.rindex("\n    }\n"):]
LOOP = {int(x) for x in re.findall(r"^    r(\d+) = ", tail, re.M)}
OUT = {int(x) for x in re.findall(r"^    ctx->gpr\[(\d+)\] = ", rest, re.M)}
# in the middle of the turn a register is only passed through the regions' barrier (rN = spr_k(rN), the same value)
mid = [l for l in turn[turn.index("L_0F8C0:"):turn.rindex("\n    }\n")].splitlines() if re.match(r"\s+r\d+ = ", l)]
if any(not re.fullmatch(r"\s+r(\d+) = spr_k\(r\1\);", l) for l in mid): raise SystemExit("a register is assigned in the middle of the turn")
h = hdr.read_text()
f = h[h.index("EDGE_I uint32_t edge_turns("):h.index("static __attribute__((noinline, cold)) uint32_t edge_turn_slow")]
HREAD = {int(x) for x in re.findall(r"EDGE_[RW]\((\d+)\)", f)}
HWRITE = {int(x) for x in re.findall(r"EDGE_P\((\d+),", f)}
def fmt(s):
    s = sorted(s); out = []; i = 0
    while i < len(s):
        j = i
        while j + 1 < len(s) and s[j + 1] == s[j] + 1: j += 1
        out.append(str(s[i]) if i == j else f"{s[i]}-{s[j]}"); i = j + 1
    return ",".join(out) or "none"
print("region 0xF8B8 reads at entry (IN, %d):" % len(IN), fmt(IN))
print("the loop assigns every turn (LOOP, %d):" % len(LOOP), fmt(LOOP))
print("  carried, IN & LOOP (%d):" % len(IN & LOOP), fmt(IN & LOOP))
print("  only read, IN - LOOP (%d):" % len(IN - LOOP), fmt(IN - LOOP))
print("  only written, LOOP - IN (%d):" % len(LOOP - IN), fmt(LOOP - IN))
print("the region writes on its way out (OUT, %d):" % len(OUT), fmt(OUT))
print("host code reads (%d):" % len(HREAD), fmt(HREAD))
print("host code writes (%d):" % len(HWRITE), fmt(HWRITE))
ok = True
for what, cond in (("1. host writes == IN & LOOP", HWRITE == (IN & LOOP)), ("2. host writes nothing in IN - LOOP", not (HWRITE & (IN - LOOP))),
                   ("3. LOOP is a subset of OUT", LOOP <= OUT), ("4. host reads only registers in IN", HREAD <= IN)):
    print(("ok    " if cond else "FAILS ") + what); ok &= cond
print("registers the host code never writes that the region does (the last turn's and the epilogue's):", fmt(OUT - HWRITE))
sys.exit(0 if ok else 1)
