#!/usr/bin/env python3
"""mut.py <stage dir> <built dir> <module .bin> [count] [seed] [cases]: mutation check of t_codec.c.
Makes <count> mutants of the stage's regions.c, one edit each on one line of a merged codec function (the code the
port runs when INFAMOUS1_NATIVE_EDGE=1), builds each (only regions.o again, linked with <built dir>/lifted.o and
t_codec.o from mk.sh) and runs `t_codec fuzz` on it. A mutant is caught when the fuzz reports a difference (or
fails, or stops). One that is not caught is listed with its edit, to be read: an edit on a line no input reaches
(a slow-path recomputation, a leave with nothing pending) or one that changes nothing. Scratch only; nothing in the
tree is written. Niced. T_APPROX=1 (with a built dir from T_APPROX=1 mk.sh) and T_CODEC_FPCR=rn|rzfz pick the float
model and the FPCR the fuzz runs under. Example:
  python3 mut.py work/st1 work/o1 ../../spu/jobmods/jobmod_2e6aac472eee_ec2c0.bin 40 1 1500 [--cover show.txt]"""
import os, random, re, subprocess, sys, tempfile
from pathlib import Path
here = Path(__file__).resolve().parent
R = here.parents[2]
stage, built, mod = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
count = int(sys.argv[4]) if len(sys.argv) > 4 else 30
rng = random.Random(int(sys.argv[5]) if len(sys.argv) > 5 else 1)
cases = sys.argv[6] if len(sys.argv) > 6 else "1500"
# --cover FILE: `llvm-cov show` of regions.c from a fuzz run (see README); lines it never ran are not mutated (the
# defaults of the switches on a computed target, which only an address outside the group would take)
cover = None
if "--cover" in sys.argv:
    cover = set()
    for t in Path(sys.argv[sys.argv.index("--cover") + 1]).read_text().split("\n"):
        m = re.match(r"\s*(\d+)\|\s*([0-9.]+[kMG]?)\|", t)
        if m and m.group(2) not in ("0",): cover.add(int(m.group(1)) - 1)
src = (stage / "regions.c").read_text().split("\n")
FL = ("-O2 -DNDEBUG -std=gnu17 -arch arm64 -w -fno-strict-aliasing -fwrapv -frounding-math -ffp-contract=off "
      "-DSPU_REGIONS_NEON").split()
if os.environ.get("T_APPROX") == "1":       # as mk.sh: the built dir must come from T_APPROX=1 sh mk.sh too
    FL.append("-DSPU_APPROX_FLOAT")
INC = ["-I%s" % (R / "ps3recomp-fork/runtime/spu"), "-I%s" % (R / "ps3recomp-fork/include"), "-I%s" % stage]
# the lines of the merged functions, outside their slow paths (SPR_SLOW blocks are reached only by odd floats)
lines, inmerged, slow = [], False, 0
for i, s in enumerate(src):
    if re.match(r"^static uint32_t \w+_region_[0-9A-F]{5}_merged\(spu_context\* ctx", s): inmerged = True; continue
    if inmerged and s == "}": inmerged = False; continue
    if not inmerged: continue
    if "SPR_SLOW;" in s: slow = 1; continue
    if slow:
        if s.strip() == "}": slow = 0
        continue
    if cover is None or i in cover: lines.append(i)
OPS = []
def op(f): OPS.append(f); return f
@op
def const_bit(s):       # one bit of a constant the compiler folded (a module table, a mask, a shuffle pattern)
    m = list(re.finditer(r"0x([0-9A-F]+)u", s))
    if not m: return None
    x = rng.choice(m); v = int(x.group(1), 16) ^ (1 << rng.randrange(0, 32))
    return s[:x.start()] + "0x%Xu" % v + s[x.end():]
@op
def add_sub(s):          # an add made a subtract (spr_sf(a, b) = b - a)
    return s.replace("spr_a(", "spr_sf(", 1) if "spr_a(" in s else None
@op
def drop_store(s):       # a store left out
    return re.sub(r"spr_st\(.*\);", "(void)0;", s, count=1) if "spr_st(" in s and "ctx->" not in s else None
@op
def conv_scale(s):       # the scale of a float / int conversion
    m = re.search(r"spr_(csflt|cflts|cfltu|cuflt)\((.*), (\d+)\)", s)
    return s[:m.start(3)] + str(int(m.group(3)) + 1) + s[m.end(3):] if m else None
@op
def imm(s):              # an immediate
    m = re.search(r"spr_(ai|ceqi|cgti|andi|shli|sfi|rotmi|rotmai|shlqbii|rotqmbii)\((.*), (-?\d+)\)", s)
    return s[:m.start(3)] + str(int(m.group(3)) ^ 1) + s[m.end(3):] if m else None
@op
def cond(s):             # a branch condition the other way
    if re.search(r"const int t\d+ = .* != 0;", s): return s.replace(" != 0;", " == 0;", 1)
    if re.search(r"const int t\d+ = .* == 0;", s): return s.replace(" == 0;", " != 0;", 1)
    return None
@op
def shuf(s):             # the two sources of a shuffle swapped
    m = re.search(r"spr_shufb\((\w+), (\w+), ", s)
    return s[:m.start()] + "spr_shufb(%s, %s, " % (m.group(2), m.group(1)) + s[m.end():] if m and m.group(1) != m.group(2) else None
@op
def written_back(s):     # a register written back to ctx: another value
    m = re.match(r"(\s*ctx->gpr\[\d+\] = spr_u\()(\w+)(\);)", s)
    return m.group(1) + "spr_ai(%s, 1)" % m.group(2) + m.group(3) if m else None
@op
def sel(s):              # the two sides of a select swapped
    m = re.search(r"spr_sel([bw])\((\w+), (\w+), ", s)
    return s[:m.start()] + "spr_sel%s(%s, %s, " % (m.group(1), m.group(3), m.group(2)) + s[m.end():] if m and m.group(2) != m.group(3) else None
@op
def lean_exact(s):       # a lifted-model float op back in the regions' exact model (the device bug of xv951)
    m = re.search(r"spr_v\(spu_(fa|fs|fm|fma|fms|fnms)_lean\((.*)\)\);", s)
    if not m: return None
    args = re.sub(r"spr_u\((\w+)\)", r"\1", m.group(2))
    return s[:m.start()] + "spr_%s(%s);" % (m.group(1), args) + s[m.end():]
caught = alive = broken = 0
work = Path(tempfile.mkdtemp(prefix="edge_codec_mut_", dir=os.environ.get("TMPDIR", "/tmp")))
tries = 0
while caught + alive < count and tries < count * 50:
    tries += 1
    f = rng.choice(OPS)                     # the edit first, then a line it applies to (each kind as often)
    for _ in range(400):
        i = rng.choice(lines); new = f(src[i])
        if new is not None and new != src[i]: break
    else: continue
    m = list(src); m[i] = new
    (work / "regions.c").write_text("\n".join(m))
    r = subprocess.run(["nice", "-n", "10", "cc"] + FL + INC + ["-c", str(work / "regions.c"), "-o", str(work / "regions.o")], capture_output=True)
    if r.returncode: broken += 1; continue
    subprocess.run(["cc", "-arch", "arm64", str(work / "regions.o"), str(built / "lifted.o"), str(built / "t_codec.o"), "-o", str(work / "t")], check=True)
    seeds = ("11", "12")
    hit = False
    for sd in seeds:
        try:
            r = subprocess.run(["nice", "-n", "10", str(work / "t"), "fuzz", str(mod), cases, sd, "30"], capture_output=True, text=True, timeout=300)
            out = r.stdout + r.stderr
            m2 = re.search(r"cases \(seed \d+, mut \d+/1000\): (\d+) differences", out)
            hit = r.returncode != 0 or not m2 or int(m2.group(1)) > 0
        except subprocess.TimeoutExpired:
            hit = True
        if hit: break
    if hit: caught += 1
    else: alive += 1
    print("%-6s %-12s line %d: %s" % ("caught" if hit else "ALIVE", f.__name__, i + 1, new.strip()[:150]), flush=True)
print("mutants: %d caught, %d not caught (%d did not compile)" % (caught, alive, broken))
