#!/opt/homebrew/bin/python3.14
"""mutate.py <work dir> [cases] [jobs] [i,j,...]: how much the fuzz can be trusted.
Each entry is one single-edit bug put into a copy of spu_hle_cull.h; the fuzz (build_fuzz.sh with CULL_SRC) must
fail for every one of them. Prints one line per mutant and the count caught. The work dir (outside the repository)
gets one build per mutant."""
import subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

here = Path(__file__).resolve().parent
L = here.parents[1]
SRC = (L / "spu_hle_cull.h").read_text()
BIN = L / "spu/jobmods/jobmod_50f371dc382d_e3d90.bin"
M = [
 ("first4: the smaller products", "const V m = spr_selw(b, a, g);                  /* r11 */", "const V m = spr_selw(a, b, g);"),
 ("first4: x + (y + z)", "const V s = cull_fa(cull_fa(spr_k(cull_lane(m, 0)), spr_k(cull_lane(m, 1)), slow), spr_k(cull_lane(m, 2)), slow);    /* r51 */",
                          "const V s = cull_fa(spr_k(cull_lane(m, 0)), cull_fa(spr_k(cull_lane(m, 1)), spr_k(cull_lane(m, 2)), slow), slow);"),
 ("first4: compare the other way", "cull_fcgt(spr_k(cull_lane(pl, 3)), s, slow));     /* r43 */", "cull_fcgt(s, spr_k(cull_lane(pl, 3)), slow));"),
 ("first4: three planes", "for (int k = 0; k < 4; k++) {", "for (int k = 0; k < 3; k++) {"),
 ("first4: plane.z for plane.w", "cull_fcgt(spr_k(cull_lane(pl, 3)), s, slow));     /* r43 */", "cull_fcgt(spr_k(cull_lane(pl, 2)), s, slow));"),
 ("first4: big planes on the plain operations", "any = cull_first4_slow(in->p, in->minw, in->maxw);", "any = cull_first4(in->p, in->minw, in->maxw, 0);"),
 ("node fast: >= for > (in)", "vcgtz_f32(d), vcltz_f32(d)", "vcgez_f32(d), vcltz_f32(d)"),
 ("node fast: <= for < (behind)", "vcgtz_f32(d), vcltz_f32(d)", "vcgtz_f32(d), vclez_f32(d)"),
 ("node fast: larger and smaller swapped", "hi = vbslq_f32(g, a, b), lo = vbslq_f32(g, b, a);", "hi = vbslq_f32(g, b, a), lo = vbslq_f32(g, a, b);"),
 ("node fast: (y + z) + x", "float32x2_t s = vadd_f32(x, y);\n    __asm__(\"\" : \"+w\"(s));\n    s = vadd_f32(s, z);", "float32x2_t s = vadd_f32(y, z);\n    __asm__(\"\" : \"+w\"(s));\n    s = vadd_f32(s, x);"),
 ("node fast: fused multiply-add", "s = vadd_f32(s, z);", "s = vfma_f32(s, vdup_laneq_f32(pf, 2), vzip1_f32(vget_high_f32(vbslq_f32(g, fmax, fmin)), vget_high_f32(vbslq_f32(g, fmin, fmax)))); (void)z;"),
 ("node fast: minus plane.z", "vsub_f32(s, vdup_laneq_f32(pf, 3))", "vsub_f32(s, vdup_laneq_f32(pf, 2))"),
 ("node fast: min for both corners", "b = vmulq_f32(pf, fmax);", "b = vmulq_f32(pf, fmin);"),
 ("node slow: smaller and larger swapped", "const V lo = spr_selw(a, b, g);                 /* r52: the smaller products */", "const V lo = spr_selw(b, a, g);"),
 ("node slow: in from the larger sum", "const V dlo = spr_r_fs(slo, w);                 /* r38 */", "const V dlo = spr_r_fs(shi, w);"),
 ("node slow: an unchecked product", "const V a = spr_r_fm(p, spr_k(minw));           /* r56 */", "const V a = spr_fm(p, spr_k(minw));"),
 ("node slow: an unchecked sum", "const V dhi = spr_r_fs(shi, w);                 /* r32 */", "const V dhi = spr_fs(shi, w);"),
 ("node slow: an unchecked compare", "const uint32_t out = spr_w0(spr_r_fcgt(zero, spr_k(dhi)));", "const uint32_t out = spr_w0(spr_fcgt(zero, spr_k(dhi)));"),
 ("node slow: behind from the smaller sum", "spr_r_fcgt(zero, spr_k(dhi))", "spr_r_fcgt(zero, spr_k(dlo))"),
 ("walk: outside link from word 1", "const uint32_t l = spr_ldk(ls, n + 0x10u, 0);\n                n += l << 5;", "const uint32_t l = spr_ldk(ls, n + 0x10u, 1);\n                n += l << 5;"),
 ("walk: empty stack says in", "if (!cnt) return 0;                                 /* 0x4A20 -> 0x4918 */", "if (!cnt) return 1;"),
 ("walk: pop one too high", "n = spr_ldw(ls, a, cnt << 2);", "n = spr_ldw(ls, a + 4u, (cnt + 1u) << 2);"),
 ("walk: pushed node off by half", "spr_insw1(n + (l << 5), old, a)", "spr_insw1(n + (l << 4), old, a)"),
 ("walk: push without the store", "spr_st(ls, a, spr_insw1(n + (l << 5), old, a));     /* 0x4A74 */", "(void)old;"),
 ("walk: push without the old quadword", "const V old = spr_ld(ls, a);                        /* 0x4A6C */", "const V old = spr_splat(0u);"),
 ("walk: end of the list says out", "if (!l2) return 1;                                          /* 0x4A84 */", "if (!l2) return 0;"),
 ("walk: next link from word 0", "const uint32_t l2 = spr_ldk(ls, n + 0x10u, 1);", "const uint32_t l2 = spr_ldk(ls, n + 0x10u, 0);"),
 ("walk: links counted in 16 bytes", "n += l2 << 5;", "n += l2 << 4;"),
 ("walk: straddler pushes nothing", "if (l) {\n                const uint32_t a = stk + (cnt << 2);\n                const V old", "if (0) {\n                const uint32_t a = stk + (cnt << 2);\n                const V old"),
 ("plane bound 2^100", "#define CULL_LIM_PLANE CULL_LIM(60)", "#define CULL_LIM_PLANE CULL_LIM(100)"),
 ("box bound 2^100", "#define CULL_LIM_BOX   CULL_LIM(36)", "#define CULL_LIM_BOX   CULL_LIM(100)"),
 ("4778: no back chain", "spr_st(ls, sp + 0xFFFFFEE0u, spr_v(ctx->gpr[1]));", ""),
 ("4778: back chain one quadword off", "spr_st(ls, sp + 0xFFFFFEE0u, spr_v(ctx->gpr[1]));", "spr_st(ls, sp + 0xFFFFFEF0u, spr_v(ctx->gpr[1]));"),
 ("4778: back chain is the new stack pointer", "spr_st(ls, sp + 0xFFFFFEE0u, spr_v(ctx->gpr[1]));", "spr_st(ls, sp + 0xFFFFFEE0u, spr_ai(spr_v(ctx->gpr[1]), -288));"),
 ("4778: back chain before the box is read", "    const V bmax = spr_ld(ls, box + 0x10u);\n    const V bmin = spr_ld(ls, box);\n", "    spr_st(ls, sp + 0xFFFFFEE0u, spr_v(ctx->gpr[1]));\n    const V bmax = spr_ld(ls, box + 0x10u);\n    const V bmin = spr_ld(ls, box);\n"),
 ("4778: back chain after the tree is read", "    spr_st(ls, sp + 0xFFFFFEE0u, spr_v(ctx->gpr[1]));\n", "", "    in.stk = sp - 288u + 32u;\n", "    in.stk = sp - 288u + 32u;\n    spr_st(ls, sp + 0xFFFFFEE0u, spr_v(ctx->gpr[1]));\n"),
 ("4778: first link from word 0", "const uint32_t l0 = spr_ldk(ls, n0 + 0x10u, 1);", "const uint32_t l0 = spr_ldk(ls, n0 + 0x10u, 0);"),
 ("4778: fourth plane is the third", "in.p[3] = spr_ld(ls, n3);", "in.p[3] = spr_ld(ls, n2);"),
 ("4778: r3 in lane 0 only", "ctx->gpr[3] = spr_u(spr_splat(r3));", "ctx->gpr[3] = spr_u(spr_s(r3));"),
 ("4778: pending stack one quadword up", "in.stk = sp - 288u + 32u;", "in.stk = sp - 288u + 48u;"),
 ("4778: takes a stack pointer off by 4", "if (CULL_UNLIKELY(sp & 0xFu)) return 0;", "if (CULL_UNLIKELY(sp & 0x3u)) return 0;"),
 ("4778: return address masked", "    ctx->gpr[3] = spr_u(spr_splat(r3));\n    ctx->pc = ctx->gpr[0]._u32[0];", "    ctx->gpr[3] = spr_u(spr_splat(r3));\n    ctx->pc = ctx->gpr[0]._u32[0] & 0x3FFFCu;"),
 ("4778: max box read from +0x20", "const V bmax = spr_ld(ls, box + 0x10u);", "const V bmax = spr_ld(ls, box + 0x20u);"),
 ("7AE0: centre x unsigned", "spr_c(cull_shl(CULL_S(1), sc)", "spr_c(cull_shl(CULL_B(1), sc)"),
 ("7AE0: centre z by the extent's shift", "const uint32_t cz = cull_shl(CULL_S(3), sc)", "const uint32_t cz = cull_shl(CULL_S(3), se)"),
 ("7AE0: extent y signed", "cull_shl(CULL_B(6), se)", "cull_shl(CULL_S(6), se)"),
 ("7AE0: scale 2^-19", "spr_k(spr_csflt(ci, 155))", "spr_k(spr_csflt(ci, 154))"),
 ("7AE0: lane 3 zero", "cull_shl(CULL_S(2), sc), cz, cz);", "cull_shl(CULL_S(2), sc), cz, 0u);"),
 ("7AE0: r63 not written", "ctx->gpr[63] = spr_u(spr_splat(3u));", ""),
 ("7AE0: max one quadword off", "spr_st(ls, out + 0x10u, hi);", "spr_st(ls, out + 0x20u, hi);"),
 ("7AE0: min and max swapped", "spr_st(ls, out + 0x10u, hi);\n    spr_st(ls, out, lo);", "spr_st(ls, out + 0x10u, lo);\n    spr_st(ls, out, hi);"),
 ("7AE0: shift count mod 32", "n &= 0x3Fu; return n > 31u ? 0u : a << n;", "n &= 0x1Fu; return a << n;"),
 ("7AE0: takes any stack pointer", "if (CULL_UNLIKELY(sp & 0xCu)) return 0;", ""),
 ("7AE0: record bytes not wrapped at the end of local store", "#define CULL_B(k) ((uint32_t)ls[(rec + (k)) & 0x3FFFFu])", "#define CULL_B(k) ((uint32_t)ls[(rec & 0x3FFFFu) + (k)])"),
]

def one(i):
    m = M[i]
    src = SRC
    for a, b in zip(m[1::2], m[2::2]):
        if src.count(a) != 1:
            return i, "BAD EDIT (%d matches)" % src.count(a)
        src = src.replace(a, b)
    d = work / ("m%02d" % i)
    d.mkdir(parents=True, exist_ok=True)
    (d / "spu_hle_cull.h").write_text(src)
    import os
    env = dict(os.environ, CULL_SRC=str(d / "spu_hle_cull.h"))
    r = subprocess.run(["sh", str(here / "build_fuzz.sh"), str(d)], env=env, capture_output=True, text=True)
    if r.returncode != 0:
        return i, "BUILD FAILED: " + (r.stdout + r.stderr)[-300:]
    try:
        r = subprocess.run([str(d / "fuzz"), str(BIN), str(cases), "7"], capture_output=True, text=True, timeout=60 + cases // 500)
    except subprocess.TimeoutExpired:
        return i, "caught: the walk does not end (time limit)"
    why = [l for l in r.stderr.splitlines() if "MISMATCH" in l or "fuzz: case" in l]
    return i, ("caught: " + (why[0][:150] if why else "status %d" % r.returncode)) if r.returncode != 0 else "NOT CAUGHT"

work = Path(sys.argv[1])
cases = int(sys.argv[2]) if len(sys.argv) > 2 else 100000
jobs = int(sys.argv[3]) if len(sys.argv) > 3 else 6
only = [int(x) for x in sys.argv[4].split(",")] if len(sys.argv) > 4 else range(len(M))
caught = 0
with ThreadPoolExecutor(jobs) as ex:
    for i, res in ex.map(one, only):
        print("%2d %-52s %s" % (i, M[i][0], res), flush=True)
        caught += res.startswith("caught")
print("%d of %d caught (%d cases each, seed 7)" % (caught, len(only), cases))
