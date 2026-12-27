#!/usr/bin/env python3
"""mut.py <stage dir> <work dir> [count] [seed] [coverage]: how much the fuzz can be trusted.
Single edits to the merged functions of <stage>/regions.c (an operand, a lane, a constant, a store, a jump, a
register left out of a hand-over, the exact path), one at a time; each must make `t_skin fuzz` report a difference
(three-way: lifted, regions, merged). A survivor is printed with its line: it is a gap in the generator or an edit
that changes nothing. One compile at a time, niced.
[coverage]: the text of cov.sh (llvm-cov show of regions.c under this script's own fuzz runs). With it only lines
that those runs execute are edited, and the lines they never execute are counted and printed by kind: an edit to a
line that never runs says nothing about the fuzz."""
import random, re, subprocess, sys, shutil
from pathlib import Path
stage, work = Path(sys.argv[1]), Path(sys.argv[2])
count = int(sys.argv[3]) if len(sys.argv) > 3 else 60
rng = random.Random(int(sys.argv[4]) if len(sys.argv) > 4 else 1)
here = Path(__file__).resolve().parent
M = str(here.parents[1] / "spu/jobmods/jobmod_2e6aac472eee_ec2c0.bin")
work.mkdir(parents=True, exist_ok=True)
src = (stage / "regions.c").read_text().split("\n")
# the lines of the merged functions, without their ways out to other regions
spans = []
i = 0
while i < len(src):
    if re.match(r"^static uint32_t \w+_region_[0-9A-F]{5}_merged\(spu_context\* ctx, uint8_t\* ls, uint32_t csr\)$", src[i]):
        j = i
        while src[j] != "}": j += 1
        spans.append((i, j)); i = j
    i += 1
assert len(spans) == 3, spans
lines = [k for a, b in spans for k in range(a, b)]
if len(sys.argv) > 5:
    cov = {}
    for l in open(sys.argv[5], errors="replace"):
        m = re.match(r"\s*(\d+)\|\s*([0-9.kMGE]*)\|", l)
        if m and m.group(2): cov[int(m.group(1)) - 1] = m.group(2) != "0"
    counted = [k for k in lines if k in cov]
    dead = [k for k in counted if not cov[k]]
    kinds = {}
    for k in dead:
        t = src[k].strip()
        n = "a jump to a piece that no input takes (case .. goto)" if t.startswith("case ") else \
            "the hand-over of a way out that was not taken" if t.startswith("ctx->gpr[") else "other"
        kinds[n] = kinds.get(n, 0) + 1
    print("coverage: %d lines of the merged functions counted, %d never run: %s" % (len(counted), len(dead), kinds), flush=True)
    lines = [k for k in lines if cov.get(k)]

def args_of(call):
    """split the top-level arguments of 'name(a, b, c)'"""
    inner = call[call.index("(") + 1:call.rindex(")")]
    out, depth, cur = [], 0, ""
    for ch in inner:
        if ch == "(": depth += 1
        if ch == ")": depth -= 1
        if ch == "," and depth == 0: out.append(cur.strip()); cur = ""
        else: cur += ch
    out.append(cur.strip())
    return out

def m_fma_swap(l):
    m = re.search(r"(spr_(?:r_)?(?:fma|fms|fnms))\((.*)\);$", l)
    if not m or "spr_max" in l: return None
    a = args_of(m.group(1) + "(" + m.group(2) + ")")
    if len(a) != 3 or a[1] == a[2]: return None
    return l[:m.start()] + "%s(%s, %s, %s);" % (m.group(1), a[0], a[2], a[1])
def m_fm_to_other(l):
    m = re.search(r"= spr_fm\((\w+), (\w+)\);$", l)
    return l[:m.start()] + "= spr_fm(%s, %s);" % (m.group(1), m.group(1)) if m and m.group(1) != m.group(2) else None
def m_shuffle(l):
    m = re.search(r"__builtin_shufflevector\((.*), (\d), (\d), (\d), (\d)\);$", l)
    if not m: return None
    ix = [int(m.group(k)) for k in (2, 3, 4, 5)]; k = rng.randrange(4); ix[k] ^= 1 << rng.randrange(3)
    return l[:m.start()] + "__builtin_shufflevector(%s, %d, %d, %d, %d);" % (m.group(1), *ix)
def m_pshufd(l):
    m = re.search(r"_mm_shuffle_epi32\((\w+), 0x([0-9A-F]{2})\);$", l)
    return l[:m.start()] + "_mm_shuffle_epi32(%s, 0x%02X);" % (m.group(1), int(m.group(2), 16) ^ (1 << rng.randrange(8))) if m else None
def m_drop_store(l):
    return "    (void)0;" if re.match(r"^\s+spr_st\(ls, .*\);$", l) else None
def m_store_addr(l):
    m = re.match(r"^(\s+spr_st\(ls, )(.*), (\w+)\);$", l)
    return "%s(%s) + 16u, %s);" % (m.group(1), m.group(2), m.group(3)) if m else None
def m_load_addr(l):
    m = re.search(r"= spr_ld\(ls, (\w+)\);$", l)
    return l[:m.start()] + "= spr_ld(ls, %s + 16u);" % m.group(1) if m else None
def m_const(l):
    ms = list(re.finditer(r"0x([0-9A-F]+)u", l))
    if not ms or "spr_c(" not in l and "spr_splat(" not in l: return None
    m = rng.choice(ms); v = int(m.group(1), 16) ^ (1 << rng.randrange(32))
    return l[:m.start()] + "0x%Xu" % v + l[m.end():]
def m_goto(l):
    m = re.match(r"^(\s+case 0x[0-9A-F]{5}: goto L_)([0-9A-F]{5});$", l)
    if not m: return None
    t = rng.choice([x for x in ("0E018", "0F0B0", "0E120", "0F1D8", "0E230", "0E818", "0F3A0") if x != m.group(2)])
    return m.group(1) + t + ";"
def m_drop_local(l):
    return "    (void)0;" if re.match(r"^\s+[rs]\d+ = \w+;$", l) else None
def m_drop_flush(l):
    return "    (void)0;" if re.match(r"^\s+ctx->gpr\[\d+\] = spr_u\(\w+\);$", l) else None
def m_canon(l):
    m = re.search(r"= spr_canon\((\w+)\);$", l)
    return l[:m.start()] + "= %s;" % m.group(1) if m else None
def m_no_exact(l):
    return re.sub(r"if \(SPR_UNLIKELY\(.*\)\) \{$", "if (0) {", l) if "SPR_UNLIKELY(spr_bad" in l else None
def m_ai(l):
    m = re.search(r"spr_ai\((\w+), (-?\d+)\)", l)
    return l[:m.start()] + "spr_ai(%s, %d)" % (m.group(1), int(m.group(2)) + rng.choice((-1, 1, 16))) + l[m.end():] if m else None
def m_rot(l):
    m = re.search(r"spr_rotqby_n\((.*), (\w+)\);$", l)
    return l[:m.start()] + "spr_rotqby_n(%s, %s + 1u);" % (m.group(1), m.group(2)) if m else None
def m_selw(l):
    m = re.search(r"spr_selw\((\w+), (\w+), ", l)
    return l[:m.start()] + "spr_selw(%s, %s, " % (m.group(2), m.group(1)) + l[m.end():] if m and m.group(1) != m.group(2) else None
def m_w0(l):
    m = re.search(r"= spr_w0\((r\d+)\);$", l)
    return l[:m.start()] + "= spr_w0(%s) + 16u;" % m.group(1) if m else None
OPS = [m_fma_swap, m_fma_swap, m_fm_to_other, m_shuffle, m_shuffle, m_pshufd, m_drop_store, m_store_addr, m_load_addr, m_const,
       m_goto, m_drop_local, m_drop_local, m_drop_flush, m_canon, m_no_exact, m_ai, m_rot, m_selw, m_w0]

def build(text):
    d = work / "stage"; d.mkdir(exist_ok=True)
    (d / "regions.c").write_text(text)
    if not (d / "lifted.c").exists(): shutil.copy(stage / "lifted.c", d / "lifted.c")
    r = subprocess.run(["sh", str(here / "mk.sh"), str(d), str(work / "out")], capture_output=True, text=True)
    return r.returncode == 0

def fuzz():
    """True when some run reports a difference (or does not end, or dies)"""
    for cases, seed, mut in ((3000, 1, 0), (6000, 2, 30), (6000, 3, 300), (30000, 4, 3)):
        try:
            r = subprocess.run(["nice", "-n", "10", str(work / "out/t_skin"), "fuzz", M, str(cases), str(seed), str(mut)], capture_output=True, text=True, timeout=600)
        except subprocess.TimeoutExpired:
            return "timeout"
        if r.returncode != 0:
            return "caught (%d cases, mut %d)%s" % (cases, mut, "" if " differences" in r.stdout else " [died: %s]" % (r.stderr.strip().split("\n")[-1][:60]))
    return None

done, caught, survivors, by = 0, 0, [], {}
tried = set()
while done < count:
    op = OPS[done % len(OPS)]
    for _ in range(4000):
        k = rng.choice(lines)
        if (op.__name__, k) in tried: continue
        new = op(src[k])
        if new is not None and new != src[k]: break
    else:
        print("no line for", op.__name__); done += 1; continue
    tried.add((op.__name__, k))
    text = list(src); text[k] = new
    if not build("\n".join(text)):
        print("mutant does not compile (%s, line %d): skipped" % (op.__name__, k + 1)); continue
    res = fuzz()
    done += 1
    c = by.setdefault(op.__name__, [0, 0]); c[1] += 1
    if res: caught += 1; c[0] += 1
    else: survivors.append((op.__name__, k + 1, src[k].strip(), new.strip()))
    print("%3d %-14s line %6d: %s" % (done, op.__name__, k + 1, res or "SURVIVED"), flush=True)
    if not res: print("      was: %s\n      now: %s" % (src[k].strip()[:150], new.strip()[:150]), flush=True)
print("mutation: %d of %d caught" % (caught, done))
for n, (a, b) in sorted(by.items()): print("  %-14s %d of %d" % (n, a, b))
for s in survivors: print("  SURVIVOR %s line %d:\n      was: %s\n      now: %s" % s)
