#!/opt/homebrew/bin/python3.14
"""mutate.py <work dir> [cases] [jobs] [i,j,...]: how much the fuzz can be trusted.
Each entry is one single-edit bug put into a copy of spu_hle_edge.h; the fuzz (build_fuzz.sh with EDGE_SRC) must
fail for every one of them. Prints one line per mutant and the count caught. The work dir (outside the repository)
gets one build per mutant."""
import os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

here = Path(__file__).resolve().parent
L = here.parents[1]
SRC = (L / "spu_hle_edge.h").read_text()
BIN = L / "spu/jobmods/jobmod_2e6aac472eee_ec2c0.bin"
M = [
 ("t1: plus the product", "const V t1 = edge_fnms(r90, r93, r94, slow);", "const V t1 = edge_fma(r90, r93, r94, slow);"),
 ("t5: r44 turned by one word", "const V t5 = vextq_u32(r44, r44, 2);", "const V t5 = vextq_u32(r44, r44, 1);"),
 ("t6: select the other way", "const V t6 = spr_selb(r49, r53, r87);", "const V t6 = spr_selb(r53, r49, r87);"),
 ("t9: sources swapped", "const V t9 = edge_tbl(r52, r44, ix29[t2 & 15u]);", "const V t9 = edge_tbl(r44, r52, ix29[t2 & 15u]);"),
 ("t9: mask turned 8 more", "const V t9 = edge_tbl(r52, r44, ix29[t2 & 15u]);", "const V t9 = edge_tbl(r52, r44, ix29[(t2 + 8u) & 15u]);"),
 ("t15: r28's mask for r32's", "const V t15 = edge_tbl(r58, r61, ix32);", "const V t15 = edge_tbl(r58, r61, ix28);"),
 ("t16: the smaller for the larger", "const V t16 = edge_sel(r51, r30, t8);", "const V t16 = edge_sel(r30, r51, t8);"),
 ("t17: r39 left out", "const V t17 = edge_tbl(r56, r39, ix32);", "const V t17 = edge_tbl(r56, r56, ix32);"),
 ("t18: the smaller for the larger", "const V t18 = edge_sel(r82, r31, t14);", "const V t18 = edge_sel(r31, r82, t14);"),
 ("t19: 16 bytes a turn", "const V t19 = spr_ai(r41, 32);", "const V t19 = spr_ai(r41, 16);"),
 ("t20: r89 left out", "const V t20 = edge_tbl(r88, r89, ix28);", "const V t20 = edge_tbl(r88, r88, ix28);"),
 ("t21: compare with r53", "const V t21 = edge_fcgt(r51, t6, slow);", "const V t21 = edge_fcgt(r51, r53, slow);"),
 ("t23: shifted by 3", "const uint64_t h23 = h22 << 4 | l22 >> 60, l23 = l22 << 4;", "const uint64_t h23 = h22 << 4 | l22 >> 60, l23 = l22 << 3;"),
 ("t28: halfwords run into each other", "(__builtin_bswap64(h27) << 4) & 0xFFF0FFF0FFF0FFF0ull, l28", "(__builtin_bswap64(h27) << 4) & 0xFFFFFFFFFFFFFFF0ull, l28"),
 ("t25: or for xor", "const V t25 = spr_xor(t24, r37);", "const V t25 = spr_or(t24, r37);"),
 ("t26: r32's mask for r40's", "const V t26 = edge_tbl(t15, r62, ix40);", "const V t26 = edge_tbl(t15, r62, ix32);"),
 ("t29: r34 turned by three words", "const V t29 = vextq_u32(r34, r34, 2);", "const V t29 = vextq_u32(r34, r34, 3);"),
 ("t30: compare with r93", "const V t30 = spr_ceq(r94, t24);", "const V t30 = spr_ceq(r93, t24);"),
 ("t32: r33 not looked at", "const V t32 = spr_and(t25, keep33);", "const V t32 = t25;"),
 ("t32: kept when r33 says shift it out", "const V keep33 = spr_splat(sh33 ? 0u : 0xFFFFFFFFu);", "const V keep33 = spr_splat(0xFFFFFFFFu);"),
 ("t36: or for orc", "const V t36 = spr_orc(t30, r95);", "const V t36 = spr_or(t30, r95);"),
 ("t40: halves swapped", "const V t40 = EDGE_B13(r83, r84);", "const V t40 = EDGE_B13(r84, r83);"),
 ("t43: halves swapped", "const V t43 = EDGE_B13(r54, r55);", "const V t43 = EDGE_B13(r55, r54);"),
 ("t46: compare the other way", "const V t46 = edge_fcgt(r82, t7, slow);", "const V t46 = edge_fcgt(t7, r82, slow);"),
 ("t48: halves swapped", "const V t48 = EDGE_B13(r85, r86);", "const V t48 = EDGE_B13(r86, r85);"),
 ("t49: sources swapped", "const V t49 = edge_tbl(t17, t20, ix7);", "const V t49 = edge_tbl(t20, t17, ix7);"),
 ("t51: sources swapped", "const V t51 = edge_tbl(t36, t32, ix32);", "const V t51 = edge_tbl(t32, t36, ix32);"),
 ("t54: compare with 0", "const V t54 = spr_ceqi(t26, -1);", "const V t54 = spr_ceqi(t26, 0);"),
 ("t57: minus r5", "const V t57 = edge_fa(t50, r5, slow);", "const V t57 = edge_fs(t50, r5, slow);"),
 ("t61: sources swapped", "const V t61 = edge_tbl(t54, r2, ix28);", "const V t61 = edge_tbl(r2, t54, ix28);"),
 ("t62: compare the other way", "const V t62 = edge_fcgt(t16, r50, slow);", "const V t62 = edge_fcgt(r50, t16, slow);"),
 ("t68: the other difference", "const V t68 = edge_fs(r51, r53, slow);", "const V t68 = edge_fs(r53, r51, slow);"),
 ("t70: r82 for r81", "const V t70 = edge_fs(r81, r23, slow);", "const V t70 = edge_fs(r82, r23, slow);"),
 ("t71: sources swapped", "const V t71 = edge_tbl(t51, t61, ix7);", "const V t71 = edge_tbl(t61, t51, ix7);"),
 ("t77: > -2", "vcgtq_u32(t72, vdupq_n_u32(0xFFFFFFFDu))", "vcgtq_u32(t72, vdupq_n_u32(0xFFFFFFFEu))"),
 ("t80: sign kept", "const V t80 = spr_andc(t79, r22);", "const V t80 = t79;"),
 ("t82: r25 left out", "const V t82 = spr_or(t77, r25);", "const V t82 = t77;"),
 ("t89: t82 left out", "const V t89 = spr_and(t82, t71);", "const V t89 = t71;"),
 ("t96: t49 left out", "const V t96 = spr_or(t89, t49);", "const V t96 = t89;"),
 ("t105: the top byte's bit only", "spr_and(t96, vdupq_n_u32(0x80808080u))", "spr_and(t96, vdupq_n_u32(0x80000000u))"),
 ("t107: difference for sum", "const V t107 = edge_fa(t86, t80, slow);", "const V t107 = edge_fs(t86, t80, slow);"),
 ("t113: r43 left out", "const V t113 = spr_and(t4, r43);", "const V t113 = t4;"),
 ("t119: t113 left out", "const V t119 = spr_andc(t109, t113);", "const V t119 = t109;"),
 ("t121: r96 left out", "const V t121 = spr_and(r97, r96);", "const V t121 = r97;"),
 ("t123: 16 bytes a triangle", "const V t123 = spr_andi(t119, 8);", "const V t123 = spr_andi(t119, 16);"),
 ("t127: t16 for t18", "const V t127 = edge_fcgt(t18, r48, slow);", "const V t127 = edge_fcgt(t16, r48, slow);"),
 ("t131: half the scale", "const V t131 = spr_cflts(t18, 172);", "const V t131 = spr_cflts(t18, 171);"),
 ("t134: not canonical", "const V t134 = spr_cflts(t133, 172);", "const V t134 = spr_cflts(t57, 173);"),
 ("vertex: the next one", "const V t97  = edge_ld(ls, a28 + s8);", "const V t97  = edge_ld(ls, a28 + s8 + 16u);"),
 ("vertex: word 0 for word 2", "const V t103 = edge_ld(ls, c23 + s8);", "const V t103 = edge_ld(ls, a23 + s8);"),
 ("vertex: index shifted by 12", "const V t114 = edge_ld(ls, (a23 >> 16) + s8);", "const V t114 = edge_ld(ls, (a23 >> 12) + s8);"),
 ("vertex: third index is the first", "const V t124 = edge_ld(ls, (uint32_t)(h28 >> 16) + s8);", "const V t124 = edge_ld(ls, (uint32_t)(h28 >> 32) + s8);"),
 ("vertex: third index of the low half from the high", "const V t136 = edge_ld(ls, (uint32_t)(l23 >> 16) + s8);", "const V t136 = edge_ld(ls, (uint32_t)(h23 >> 16) + s8);"),
 ("t99: r15's shuffle", "const V t99  = EDGE_S6(t97, t98);", "const V t99  = EDGE_S15(t97, t98);"),
 ("t104: r14's shuffle", "const V t104 = EDGE_S17(t102, t103);", "const V t104 = EDGE_S14(t102, t103);"),
 ("t120: sources swapped", "const V t120 = EDGE_S18(t108, t99);", "const V t120 = EDGE_S18(t99, t108);"),
 ("t130: turned the other way", "const V t130 = vextq_u32(t123, t123, 1);", "const V t130 = vextq_u32(t123, t123, 3);"),
 ("t142: second triangle not counted", "const V t142 = spr_a(t130, t129);", "const V t142 = t129;"),
 ("t144: t18 for t16", "const V t144 = spr_cflts(t16, 172);", "const V t144 = spr_cflts(t18, 172);"),
 ("t147: sources swapped", "const V t147 = EDGE_S57(t99, t108);", "const V t147 = EDGE_S57(t108, t99);"),
 ("t148: halves swapped", "const V t148 = EDGE_B13(t112, t122);", "const V t148 = EDGE_B13(t122, t112);"),
 ("t149: the first mask again", "const V t149 = edge_tbl(t9, t5, ix29[t140 & 15u]);", "const V t149 = edge_tbl(t9, t5, ix29[t2 & 15u]);"),
 ("t153: difference for sum", "const V t153 = edge_fa(t117, t107, slow);", "const V t153 = edge_fs(t117, t107, slow);"),
 ("t155: r60 left out", "const V t155 = spr_and(t134, r60);", "const V t155 = t134;"),
 ("t160: the other difference", "const V t160 = spr_sf(t155, t144);", "const V t160 = spr_sf(t144, t155);"),
 ("t161: t29 for r34", "const V t161 = edge_tbl(t149, r34, ix29[t151 & 15u]);", "const V t161 = edge_tbl(t149, t29, ix29[t151 & 15u]);"),
 ("t164: r0 left out", "const V t164 = spr_and(t121, r0);", "const V t164 = t121;"),
 ("t166: or for and", "const V t166 = spr_and(t160, t162);", "const V t166 = spr_or(t160, t162);"),
 ("t168: r35 times, plus r26", "const V t168 = edge_fma(t153, r26, r35, slow);", "const V t168 = edge_fma(t153, r35, r26, slow);"),
 ("t169: third mask for the fourth", "const V t169 = edge_tbl(t161, t29, ix29[t158 & 15u]);", "const V t169 = edge_tbl(t161, t29, ix29[t151 & 15u]);"),
 ("t171: fourth triangle not counted", "const V t171 = spr_a(t146, t143);", "const V t171 = t146;"),
 ("t173: the larger for the smaller", "const V t173 = edge_sel(t148, t147, t170);", "const V t173 = edge_sel(t147, t148, t170);"),
 ("range: results not tested", "if (EDGE_UNLIKELY(vmaxvq_u32(m) >= SPR_LIM || vmaxvq_u32(c) >= 0xFF000000u))", "if (EDGE_UNLIKELY(vmaxvq_u32(c) >= 0xFF000000u))"),
 ("range: compares' operands not tested", "if (EDGE_UNLIKELY(vmaxvq_u32(m) >= SPR_LIM || vmaxvq_u32(c) >= 0xFF000000u))", "if (EDGE_UNLIKELY(vmaxvq_u32(m) >= SPR_LIM))"),
 ("range: t153 and t168 not tested", "            m = spr_max(m, spr_max(spr_mag(t153), spr_mag(t168)));\n", ""),
 ("range: t1 and t12 not tested", "V m = spr_max(spr_mag(t1), spr_mag(t12));", "V m = spr_splat(0u);"),
 ("range: t148 and t147 not tested", "            c = spr_max(c, spr_max(spr_mag(t148), spr_mag(t147)));\n", ""),
 ("range: FLT_MAX itself let through", "vmaxvq_u32(m) >= SPR_LIM ||", "vmaxvq_u32(m) > SPR_LIM ||"),
 ("store: the first left out", "        edge_st(ls, t2 + s3, t9);\n", ""),
 ("store: the second a quadword on", "edge_st(ls, t140 + s3, t149);", "edge_st(ls, t140 + s3 + 16u, t149);"),
 ("store: the fourth where the third goes", "edge_st(ls, t158 + s3, t169);", "edge_st(ls, t151 + s3, t169);"),
 ("store: before the range test", "        const V t174 = edge_sel(t154, t120, t172);\n", "        const V t174 = edge_sel(t154, t120, t172);\n        edge_st(ls, t2 + s3, t9);\n"),
 ("carry: r34 from r38", "const V n34 = r59, n44 = r38, n80 = r41;", "const V n34 = r38, n44 = r38, n80 = r41;"),
 ("carry: r80 the new r41", "const V n34 = r59, n44 = r38, n80 = r41;", "const V n34 = r59, n44 = r38, n80 = t19;"),
 ("carry: r94 not canonical", "r94 = t178;", "r94 = t168;"),
 ("carry: r88 and r89 swapped", "r87 = t170; r88 = t62;  r89 = t127;", "r87 = t170; r88 = t127; r89 = t62;"),
 ("carry: r39 from t133", "r38 = t27;  r39 = t138;", "r38 = t27;  r39 = t133;"),
 ("carry: r53 from t147", "r52 = t169; r53 = t148;", "r52 = t169; r53 = t147;"),
 ("carry: r95 from t160", "r94 = t178; r95 = t166;", "r94 = t178; r95 = t160;"),
 ("back: r97 not written", "EDGE_P(97, r97);", ""),
 ("back: r24 not written", "EDGE_P(24, r24); ", ""),
 ("back: r59 not written", "EDGE_P(59, r59); ", ""),
 ("entry: r29 not tested", "        d = vorrq_u32(d, veorq_u32(EDGE_R(29), EDGE_K29));\n", ""),
 ("entry: r7 not tested", "        d = vorrq_u32(d, veorq_u32(EDGE_R(7), EDGE_K7));\n", ""),
 ("entry: r13 not tested", "        d = vorrq_u32(d, veorq_u32(EDGE_R(13), EDGE_K13));\n", ""),
 ("entry: r57 not tested", "        d = vorrq_u32(d, veorq_u32(EDGE_R(57), EDGE_K57));\n", ""),
 ("entry: any r33 taken", "if (EDGE_UNLIKELY(sh33 - 1u < 15u)) { *why = EDGE_WHY_SHIFT; return 0; }", ""),
 ("entry: the last turn taken too", "    while ((last_too || spr_w0(r80) != 0u) && turns < max) {", "    while ((last_too || turns == 0u || spr_w0(r80) != 0u) && turns < max) {",
                                      "    if (!last_too && EDGE_W(80) == 0u) return 0;\n", ""),
 ("slow: a plain sum", "return slow ? spr_r_fa(a, b) : edge_seen(spr_fa(a, b));", "return edge_seen(spr_fa(a, b));"),
 ("slow: a plain difference", "return slow ? spr_r_fs(a, b) : edge_seen(spr_fs(a, b));", "return edge_seen(spr_fs(a, b));"),
 ("slow: a plain multiply-add", "return slow ? spr_r_fma(a, b, c) : edge_seen(spr_fma(a, b, c));", "return edge_seen(spr_fma(a, b, c));"),
 ("slow: a plain multiply-subtract", "return slow ? spr_r_fnms(a, b, c) : edge_seen(spr_fnms(a, b, c));", "return edge_seen(spr_fnms(a, b, c));"),
 ("slow: a plain compare", "if (slow) return spr_r_fcgt(a, b); edge_seen_c(a, b);", "edge_seen_c(a, b);"),
 ("compare: >=", '__asm__("fcmgt %0.4s, %1.4s, %2.4s"', '__asm__("fcmge %0.4s, %1.4s, %2.4s"'),
 ("tbl: no byte swap in the index", "vdupq_n_u8(0x9F)), vdupq_n_u8(3));", "vdupq_n_u8(0x9F)), vdupq_n_u8(0));"),
 ("shuffle r14: last two swapped", "#define EDGE_S14(a, b) EDGE_SW(a, b, 1, 5, 0, 4)", "#define EDGE_S14(a, b) EDGE_SW(a, b, 1, 5, 4, 0)"),
 ("shuffle r17: r15's", "#define EDGE_S17(a, b) EDGE_SW(a, b, 3, 7, 2, 6)", "#define EDGE_S17(a, b) EDGE_SW(a, b, 2, 6, 3, 7)"),
 ("shuffle r18: a's words first", "#define EDGE_S18(a, b) EDGE_SW(a, b, 6, 7, 0, 1)", "#define EDGE_S18(a, b) EDGE_SW(a, b, 0, 1, 6, 7)"),
 ("mask r7: one byte of the index", "const uint8x16_t ix7 = edge_ix(EDGE_K7),", "const uint8x16_t ix7 = edge_ix(spr_c(0x00011313u, 0x04051617u, 0x08091A1Bu, 0x0C0D1E1Fu)),"),
 ("mask r40: one byte of the index", "ix40 = edge_ix(EDGE_K40);", "ix40 = edge_ix(spr_c(0x00011000u, 0x04051404u, 0x08091808u, 0x0E0D1C0Cu));"),
 ("mask r28: one byte of the index", "ix28 = edge_ix(EDGE_K28),", "ix28 = edge_ix(spr_c(0x80800010u, 0x80800414u, 0x80800818u, 0x8080081Cu)),"),
 ("mask r32: one byte of the index", "ix32 = edge_ix(EDGE_K32),", "ix32 = edge_ix(spr_c(0x00108080u, 0x04148080u, 0x08198080u, 0x0C1C8080u)),"),
 ("mask r29: one word of the index", "ix29[n] = edge_ix(spr_rotqby_n(EDGE_K29, n));", "ix29[n] = edge_ix(spr_rotqby_n(spr_c(0x10111213u, 0x14151617u, 0x00010203u, 0x04050606u), n));"),
 ("load: not rounded down", "return EDGE_V(vrev32q_u8(vld1q_u8(ls + (a & 0x3FFF0u))));", "return EDGE_V(vrev32q_u8(vld1q_u8(ls + (a & 0x3FFFFu))));"),
 ("store: not rounded down", "vst1q_u8(ls + (a & 0x3FFF0u), vrev32q_u8(EDGE_U8(v)));", "vst1q_u8(ls + (a & 0x3FFFFu), vrev32q_u8(EDGE_U8(v)));"),
 ("indices: second quadword from r42 + 16", "ls + ((t10 + s45) & 0x3FFF0u);", "ls + ((t10 + s42 + 16u) & 0x3FFF0u);"),
 ("indices: not rounded down", "ls + ((t10 + s42) & 0x3FFF0u);", "ls + ((t10 + s42) & 0x3FFFFu);"),
]

# Edits that change nothing a register or local store ever shows: the fuzz must NOT fail for these (it would be
# reporting differences that are not there).
EQUIV = [
 ("t23: no bits from the low half (the 4 bits end below the 16 that are shifted out)", "const uint64_t h23 = h22 << 4 | l22 >> 60, l23 = l22 << 4;", "const uint64_t h23 = h22 << 4, l23 = l22 << 4;"),
 ("t77: > -4 (t26's last byte is its first: never 0xFFFFFFFE)", "vcgtq_u32(t72, vdupq_n_u32(0xFFFFFFFDu))", "vcgtq_u32(t72, vdupq_n_u32(0xFFFFFFFCu))"),
 ("tbl: mask bytes 0x80 as indices (those bytes of t15, t17, t20, t51, t61 are never picked)", "vandq_u8(EDGE_U8(mask), vdupq_n_u8(0x9F))", "vandq_u8(EDGE_U8(mask), vdupq_n_u8(0x1F))"),
 ("t17: sources swapped (only the four bytes' top bits, or-ed, are used)", "const V t17 = edge_tbl(r56, r39, ix32);", "const V t17 = edge_tbl(r39, r56, ix32);"),
 ("range: t6 and t7 not tested (t50 = max(t6, r51) goes into the sum t57, t52 into t60: a NaN or +inf there puts the sum out of range, and a -inf loses to r51, itself tested, as the SPU's -2^128 does)", "            c = spr_max(c, spr_max(spr_mag(t6), spr_mag(t7)));\n", ""),
 ("mask r40: last byte from t15's byte 13 (t26's words are only asked 'all ones?' and 'all zeros?', and bytes 12 and 13 are both among the three asked)", "ix40 = edge_ix(EDGE_K40);", "ix40 = edge_ix(spr_c(0x00011000u, 0x04051404u, 0x08091808u, 0x0C0D1C0Du));"),
 ("slow: the exact turn not taken (the rest of the loop is then the region's: slower, the same result)", "{ return edge_turns(ctx, ls, why, 1, 1, 0); }", "{ return edge_turns(ctx, ls, why, 0, 1, 0); }"),
]
if os.environ.get("MUTATE_EQUIV"): M = EQUIV

def one(i):
    m = M[i]
    src = SRC
    for a, b in zip(m[1::2], m[2::2]):
        if src.count(a) != 1:
            return i, "BAD EDIT (%d matches)" % src.count(a)
        src = src.replace(a, b)
    d = work / ("m%03d" % i)
    d.mkdir(parents=True, exist_ok=True)
    (d / "spu_hle_edge.h").write_text(src)
    env = dict(os.environ, EDGE_SRC=str(d / "spu_hle_edge.h"))
    r = subprocess.run(["sh", str(here / "build_fuzz.sh"), str(d), "-DEDGE_SELFTEST"], env=env, capture_output=True, text=True)
    if r.returncode != 0:
        return i, "BUILD FAILED: " + (r.stdout + r.stderr)[-300:]
    try:
        r = subprocess.run([str(d / "fuzz"), str(BIN), str(cases), "7"], capture_output=True, text=True, timeout=120 + cases // 200)
    except subprocess.TimeoutExpired:
        return i, "caught: the loop does not end (time limit)"
    why = [l for l in r.stderr.splitlines() if "MISMATCH" in l or "fuzz: turn" in l]
    res = ("caught: " + (why[0][:130] if why else "status %d" % r.returncode)) if r.returncode != 0 else "NOT CAUGHT"
    if not os.environ.get("MUTATE_KEEP"):
        for f in d.rglob("*"):
            if f.is_file(): f.unlink()
    return i, res

work = Path(sys.argv[1])
cases = int(sys.argv[2]) if len(sys.argv) > 2 else 30000
jobs = int(sys.argv[3]) if len(sys.argv) > 3 else 6
only = [int(x) for x in sys.argv[4].split(",")] if len(sys.argv) > 4 else range(len(M))
caught = 0
with ThreadPoolExecutor(jobs) as ex:
    for i, res in ex.map(one, only):
        print("%3d %-48s %s" % (i, M[i][0], res), flush=True)
        caught += res.startswith("caught")
print("%d of %d caught (%d cases each, seed 7)" % (caught, len(only), cases))
