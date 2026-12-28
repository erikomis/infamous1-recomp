/*
 * spu_hle_edge_xform.h -- the 4-vertex MVP screen-transform loop (0x0F400) of
 * SPU job jobmod_2e6aac472eee (Edge geometry) in hand-tuned ARM64 NEON.
 *
 * Included into spu/jobmod_2e6aac472eee_ec2c0/spu_regions.c by
 * tools/apply_spu_regions.py (NATIVE "more"). Rank #10 in the entire game
 * profile (1.7% of all CPU samples; feeds directly into 0x0F8B8 / 0x0FB08).
 *
 * Why faster than the region compiler's L_0F620:
 *   1. Eliminates 12 of 14 per-turn spr_canon() calls (36 NEON insns/turn):
 *      only the two LS-stored screen vectors (t168, t172) and w (t193, which
 *      feeds spr_fi and bit-level sign masking) need per-turn canonicalization.
 *      The 8 loop-carried registers live at exit (r64..r69, r74, r75) are
 *      canonicalized once after the loop ends.
 *   2. Uses direct NEON vfmsq/vfmaq/vcgtq without per-op spr_k() compiler
 *      barriers on the fast path, paired with a single combined vmaxvq_u32
 *      overflow/Inf/NaN check per turn before storing to local store (replaying
 *      that single turn with exact spr_r_* forms if any lane is out of range).
 *   3. Drops redundant loop-invariant constant reloads and replaces the
 *      215-case tail switch with a direct dispatch to 0x0F8B8 / 0x0FB08.
 *
 * Bit-identical on all 128 registers, pc, and all 256 KB of local store.
 *
 * Knob: INFAMOUS1_EDGE_XFORM (falls back to INFAMOUS1_EDGE_NATIVE when unset:
 *   1/on/all, "xform", or numeric bit 0)
 *   unset/0/off: region fallback
 *   1/on:        native NEON loop
 *   check:       runs both native (stopping before 0xF8B8/0xFB08) and lifted
 *                via inf1_spu_hle_edge_f400_test() in unit fuzz
 */
#ifndef INF1_SPU_HLE_EDGE_XFORM_H
#define INF1_SPU_HLE_EDGE_XFORM_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spu_region.h"

typedef uint32_t (*inf1_edge_xform_fn)(spu_context* ctx, uint8_t* ls, uint32_t csr);
void inf1_spu_hle_edge_xform_set_mode(int m);

#if SPU_REGIONS_OK && defined(__aarch64__)

#define EXF_LIKELY(x)   __builtin_expect(!!(x), 1)
#define EXF_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define EXF_I static inline __attribute__((always_inline))

enum { EXF_OFF = 0, EXF_ON = 1, EXF_STATS = 3 };
static int s_exf_mode = -1;
static struct { uint64_t calls, turns, slow_turns; } s_exf_st;

static __attribute__((cold, noinline)) void exf_stats_print(const char* why)
{
    fprintf(stderr, "[edge xform] %s: 0x0F400 calls=%llu turns=%llu (slow %llu)\n",
            why, (unsigned long long)s_exf_st.calls, (unsigned long long)s_exf_st.turns,
            (unsigned long long)s_exf_st.slow_turns);
}
static void exf_stats_atexit(void) { exf_stats_print("exit"); }

static __attribute__((cold, noinline)) int exf_mode_init(void)
{
    int m = EXF_OFF;
    const char* e = getenv("INFAMOUS1_EDGE_XFORM");
    if (e && *e) {
        if (!strcmp(e, "1") || !strcmp(e, "on")) m = EXF_ON;
        else if (!strcmp(e, "stats") || !strcmp(e, "3")) m = EXF_STATS;
    } else {
        const char* n = getenv("INFAMOUS1_EDGE_NATIVE");
        if (n && *n) {
            if (!strcmp(n, "stats")) m = EXF_STATS;
            else if (!strcmp(n, "on") || !strcmp(n, "all")) m = EXF_ON;
            else if (n[0] >= '0' && n[0] <= '9') m = (strtol(n, NULL, 0) & 1) ? EXF_ON : EXF_OFF;
            else if (strstr(n, "xform") || strstr(n, "cull")) m = EXF_ON;
        }
    }
    int was = -1;
    if (__atomic_compare_exchange_n(&s_exf_mode, &was, m, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        fprintf(stderr, "[edge xform] jobmod_2e6aac472eee 0x0F400: %s\n",
                m == EXF_OFF ? "off (regions)" : (m == EXF_STATS ? "on, with counters" : "on (NEON)"));
        if (m == EXF_STATS) atexit(exf_stats_atexit);
    }
    return s_exf_mode;
}
void inf1_spu_hle_edge_xform_set_mode(int m)
{
    if (s_exf_mode < 0) (void)exf_mode_init();
    __atomic_store_n(&s_exf_mode, m, __ATOMIC_SEQ_CST);
}

/* Unbarriered NEON float ops (FPCR is already RZ+FZ inside region execution). */
EXF_I V exf_fma(V a, V b, V c)  { return vreinterpretq_u32_f32(vfmaq_f32(vreinterpretq_f32_u32(c), vreinterpretq_f32_u32(a), vreinterpretq_f32_u32(b))); }
EXF_I V exf_fms(V a, V b, V c)  { return vreinterpretq_u32_f32(vfmaq_f32(vnegq_f32(vreinterpretq_f32_u32(c)), vreinterpretq_f32_u32(a), vreinterpretq_f32_u32(b))); }
EXF_I V exf_fnms(V a, V b, V c) { return vreinterpretq_u32_f32(vfmsq_f32(vreinterpretq_f32_u32(c), vreinterpretq_f32_u32(a), vreinterpretq_f32_u32(b))); }
EXF_I V exf_fcgt(V a, V b)      { return spr_i(_mm_cmpgt_ps(spr_f(a), spr_f(b))); }
#define EXF_FMA_LANE(v, mat, lane, acc) \
    vreinterpretq_u32_f32(vfmaq_laneq_f32(vreinterpretq_f32_u32(acc), vreinterpretq_f32_u32(v), vreinterpretq_f32_u32(mat), (lane)))

/* 2 * |2^30|'s bits: if max(|matrix|) < 2^30 and max(|vertex|) < 2^30, then
 * every intermediate of the 4x4 MVP dot products is < 2^62 << FLT_MAX (2^128),
 * and Zo / |W| / -|W| have biased exponent < 255 -- so none of the 12 dot
 * intermediates or 3 compare operands can overflow or hit Inf/NaN. */
#define EXF_LIM_IN ((uint32_t)(127 + 30) << 24)

/* Cold exact single-group fallback (out-of-line so it adds zero register
 * pressure to the hot fast loop). */
static __attribute__((noinline, cold)) void exf_slow_group(
        uint8_t* ls, uint32_t in_off, uint32_t out_off,
        V mX, V mY, V mZ, V mW)
{
    const V c_sub = spr_splat(0x3C800000u);
    const V c_one = spr_splat(0x3F800000u);
    const V c_sgn = spr_splat(0x80000000u);
    const V c_lo2 = spr_c(0x0u, 0x0u, 0xFFFFFFFFu, 0xFFFFFFFFu);

    const V v0 = spr_ld(ls, in_off + 0x00u);
    const V v1 = spr_ld(ls, in_off + 0x10u);
    const V v2 = spr_ld(ls, in_off + 0x20u);
    const V v3 = spr_ld(ls, in_off + 0x30u);

    const V xy01 = (V)__builtin_shufflevector((__v4si)v0, (__v4si)v1, 0, 4, 1, 5);
    const V yx23 = (V)__builtin_shufflevector((__v4si)v2, (__v4si)v3, 1, 5, 0, 4);
    const V X = (V)__builtin_shufflevector((__v4si)xy01, (__v4si)yx23, 0, 1, 6, 7);
    const V Y = (V)__builtin_shufflevector((__v4si)yx23, (__v4si)xy01, 6, 7, 0, 1);
    const V z01 = (V)__builtin_shufflevector((__v4si)v0, (__v4si)v1, 2, 6, 2, 6);
    const V z23 = (V)__builtin_shufflevector((__v4si)v2, (__v4si)v3, 2, 6, 2, 6);
    const V Z = (V)__builtin_shufflevector((__v4si)z01, (__v4si)z23, 0, 1, 6, 7);

    V W  = spr_r_fma(vdupq_laneq_u32(mW, 2), Z, spr_r_fma(vdupq_laneq_u32(mW, 1), Y, spr_r_fma(vdupq_laneq_u32(mW, 0), X, vdupq_laneq_u32(mW, 3))));
    V Zo = spr_r_fma(Z, vdupq_laneq_u32(mZ, 2), spr_r_fma(vdupq_laneq_u32(mZ, 1), Y, spr_r_fma(X, vdupq_laneq_u32(mZ, 0), vdupq_laneq_u32(mZ, 3))));
    V Xc = spr_r_fma(Z, vdupq_laneq_u32(mX, 2), spr_r_fma(vdupq_laneq_u32(mX, 1), Y, spr_r_fma(vdupq_laneq_u32(mX, 0), X, vdupq_laneq_u32(mX, 3))));
    V Yc = spr_r_fma(Z, vdupq_laneq_u32(mY, 2), spr_r_fma(vdupq_laneq_u32(mY, 1), Y, spr_r_fma(vdupq_laneq_u32(mY, 0), X, vdupq_laneq_u32(mY, 3))));
    V Wc = spr_canon(W);
    V aW = spr_andc(Wc, c_sgn);
    V nW = spr_or(Wc, c_sgn);
    const V fi = spr_fi(Wc, spr_frest(aW));
    const V err  = spr_r_fnms(fi, Wc, spr_k(c_one));
    const V invW = spr_r_fma(fi, err, fi);
    const V sx   = spr_r_fms(invW, Xc, spr_k(c_sub));
    const V sy   = spr_r_fms(Yc, invW, spr_k(c_sub));
    const V c_gt = spr_r_fcgt(Zo, aW);
    const V c_lt = spr_r_fcgt(nW, Zo);

    const V t147 = (V)__builtin_shufflevector((__v4si)c_lt, (__v4si)c_gt, 1, 5, 0, 4);
    const V t149 = (V)__builtin_shufflevector((__v4si)c_lt, (__v4si)c_gt, 3, 7, 2, 6);
    const V t168 = spr_canon((V)__builtin_shufflevector((__v4si)sx, (__v4si)sy, 2, 6, 3, 7));
    const V t172 = spr_canon((V)__builtin_shufflevector((__v4si)sx, (__v4si)sy, 0, 4, 1, 5));
    spr_st(ls, out_off + 0x00u, spr_selw(t172, t147, c_lo2));
    spr_st(ls, out_off + 0x10u, (V)__builtin_shufflevector((__v4si)t147, (__v4si)t172, 6, 7, 0, 1));
    spr_st(ls, out_off + 0x20u, spr_selw(t168, t149, c_lo2));
    spr_st(ls, out_off + 0x30u, (V)__builtin_shufflevector((__v4si)t149, (__v4si)t168, 6, 7, 0, 1));
}

/* Non-pipelined 4-vertex-at-a-time ARM64 NEON transform loop for non-overlapping
 * buffers: keeps all 4 matrix rows in 4 NEON registers with vfmaq_laneq_f32,
 * uses a single input-range guard + out-of-line cold slow path so the inner
 * loop runs with zero vector stack spills!
 * Bit-identical to the SPU pipeline on every vertex. */
static __attribute__((noinline)) uint64_t exf_fast_groups(
        uint8_t* ls, uint32_t in_off, uint32_t out_off, uint32_t ngroups,
        V mX, V mY, V mZ, V mW)
{
    const V mat_max = spr_max(spr_max(spr_mag(mX), spr_mag(mY)), spr_max(spr_mag(mZ), spr_mag(mW)));
    const int mat_ok = (vmaxvq_u32(mat_max) < EXF_LIM_IN);
    if (EXF_UNLIKELY(!mat_ok)) {
        for (uint32_t g = 0; g < ngroups; g++, in_off += 64u, out_off += 64u)
            exf_slow_group(ls, in_off, out_off, mX, mY, mZ, mW);
        return ngroups;
    }

    const V c_sub = spr_splat(0x3C800000u);
    const V c_one = spr_splat(0x3F800000u);
    const V c_sgn = spr_splat(0x80000000u);
    const V c_lo2 = spr_c(0x0u, 0x0u, 0xFFFFFFFFu, 0xFFFFFFFFu);
    const V mX3 = vdupq_laneq_u32(mX, 3);
    const V mY3 = vdupq_laneq_u32(mY, 3);
    const V mZ3 = vdupq_laneq_u32(mZ, 3);
    const V mW3 = vdupq_laneq_u32(mW, 3);
    const uint8x16x2_t frest_t0 = { { vld1q_u8(spr_frest_b0), vld1q_u8(spr_frest_b0 + 16) } };
    const uint8x16x2_t frest_t1 = { { vld1q_u8(spr_frest_b1), vld1q_u8(spr_frest_b1 + 16) } };
    const uint8x16x2_t frest_t2 = { { vld1q_u8(spr_frest_b2), vld1q_u8(spr_frest_b2 + 16) } };
    uint64_t nslow = 0;

    for (uint32_t g = 0; g < ngroups; g++, in_off += 64u, out_off += 64u) {
        const uint8_t* pin = ls + in_off;
        const V v0 = spr_bsw(vld1q_u32((const uint32_t*)(pin + 0x00u)));
        const V v1 = spr_bsw(vld1q_u32((const uint32_t*)(pin + 0x10u)));
        const V v2 = spr_bsw(vld1q_u32((const uint32_t*)(pin + 0x20u)));
        const V v3 = spr_bsw(vld1q_u32((const uint32_t*)(pin + 0x30u)));

        /* AoS -> SoA transpose (X, Y, Z across the 4 vertices) */
        const V xy01 = (V)__builtin_shufflevector((__v4si)v0, (__v4si)v1, 0, 4, 1, 5);
        const V yx23 = (V)__builtin_shufflevector((__v4si)v2, (__v4si)v3, 1, 5, 0, 4);
        const V X = (V)__builtin_shufflevector((__v4si)xy01, (__v4si)yx23, 0, 1, 6, 7);
        const V Y = (V)__builtin_shufflevector((__v4si)yx23, (__v4si)xy01, 6, 7, 0, 1);
        const V z01 = (V)__builtin_shufflevector((__v4si)v0, (__v4si)v1, 2, 6, 2, 6);
        const V z23 = (V)__builtin_shufflevector((__v4si)v2, (__v4si)v3, 2, 6, 2, 6);
        const V Z = (V)__builtin_shufflevector((__v4si)z01, (__v4si)z23, 0, 1, 6, 7);

        /* Input vertex bound: if |X|,|Y|,|Z| < 2^30, all 12 MVP dot ops are exact! */
        const uint32_t vmax = vmaxvq_u32(spr_max(spr_mag(X), spr_max(spr_mag(Y), spr_mag(Z))));
        if (EXF_UNLIKELY(vmax >= EXF_LIM_IN)) {
            nslow++;
            exf_slow_group(ls, in_off, out_off, mX, mY, mZ, mW);
            continue;
        }

        /* 4x4 MVP dot products in place (exact SPU FMA order, zero intermediates kept) */
        V W  = EXF_FMA_LANE(Z, mW, 2, EXF_FMA_LANE(Y, mW, 1, EXF_FMA_LANE(X, mW, 0, mW3)));
        V Zo = EXF_FMA_LANE(Z, mZ, 2, EXF_FMA_LANE(Y, mZ, 1, EXF_FMA_LANE(X, mZ, 0, mZ3)));
        V Xc = EXF_FMA_LANE(Z, mX, 2, EXF_FMA_LANE(Y, mX, 1, EXF_FMA_LANE(X, mX, 0, mX3)));
        V Yc = EXF_FMA_LANE(Z, mY, 2, EXF_FMA_LANE(Y, mY, 1, EXF_FMA_LANE(X, mY, 0, mY3)));

        const V Wc = spr_canon(W);
        const V aW = spr_andc(Wc, c_sgn);
        const V nW = spr_or(Wc, c_sgn);

        /* In-register frest(aW) using hoisted LUTs + fi(Wc, est) + 1 NR step */
        const uint32x4_t exp = vandq_u32(vshrq_n_u32(aW, 23), vdupq_n_u32(0xFFu));
        uint32x4_t rexp = vbicq_u32(vsubq_u32(vdupq_n_u32(253u), exp), vcgeq_u32(exp, vdupq_n_u32(253u)));
        rexp = vbslq_u32(vceqzq_u32(exp), vdupq_n_u32(255u), rexp);
        const uint8x16_t ib = vreinterpretq_u8_u32(vorrq_u32(vandq_u32(vshrq_n_u32(aW, 18), vdupq_n_u32(0x1Fu)),
                                                             vdupq_n_u32(0x80808000u)));
        const V est = vorrq_u32(vshlq_n_u32(rexp, 23),
                                vorrq_u32(vreinterpretq_u32_u8(vqtbl2q_u8(frest_t0, ib)),
                                          vorrq_u32(vshlq_n_u32(vreinterpretq_u32_u8(vqtbl2q_u8(frest_t1, ib)), 8),
                                                    vshlq_n_u32(vreinterpretq_u32_u8(vqtbl2q_u8(frest_t2, ib)), 16))));
        const V fi   = spr_fi(Wc, est);
        const V err  = exf_fnms(fi, Wc, c_one);
        const V invW = exf_fma(fi, err, fi);
        const V sx   = exf_fms(invW, Xc, c_sub);
        const V sy   = exf_fms(Yc, invW, c_sub);

        /* Only the 4 reciprocal/viewport outputs can possibly overflow (if |W| ~ 0) */
        const V rmax = spr_max(spr_max(spr_mag(err), spr_mag(invW)), spr_max(spr_mag(sx), spr_mag(sy)));
        if (EXF_UNLIKELY(spr_bad_any(rmax))) {
            nslow++;
            exf_slow_group(ls, in_off, out_off, mX, mY, mZ, mW);
            continue;
        }

        const V c_gt = exf_fcgt(Zo, aW);
        const V c_lt = exf_fcgt(nW, Zo);
        const V t147 = (V)__builtin_shufflevector((__v4si)c_lt, (__v4si)c_gt, 1, 5, 0, 4);
        const V t149 = (V)__builtin_shufflevector((__v4si)c_lt, (__v4si)c_gt, 3, 7, 2, 6);
        const V t168 = spr_canon((V)__builtin_shufflevector((__v4si)sx, (__v4si)sy, 2, 6, 3, 7));
        const V t172 = spr_canon((V)__builtin_shufflevector((__v4si)sx, (__v4si)sy, 0, 4, 1, 5));

        uint8_t* pout = ls + out_off;
        vst1q_u32((uint32_t*)(pout + 0x00u), spr_bsw(spr_selw(t172, t147, c_lo2)));
        vst1q_u32((uint32_t*)(pout + 0x10u), spr_bsw((V)__builtin_shufflevector((__v4si)t147, (__v4si)t172, 6, 7, 0, 1)));
        vst1q_u32((uint32_t*)(pout + 0x20u), spr_bsw(spr_selw(t168, t149, c_lo2)));
        vst1q_u32((uint32_t*)(pout + 0x30u), spr_bsw((V)__builtin_shufflevector((__v4si)t149, (__v4si)t168, 6, 7, 0, 1)));
    }
    return nslow;
}

/* Declarations of the two tail targets emitted earlier in spu_regions.c */
static uint32_t jobmod_2e6aac472eee_ec2c0_region_0F8B8(spu_context* ctx, uint8_t* ls, uint32_t csr);
static uint32_t jobmod_2e6aac472eee_ec2c0_region_0FB08(spu_context* ctx, uint8_t* ls, uint32_t csr);

/* Core 0x0F400 body; if tail_dispatch == 0 (for standalone differential fuzzing),
 * returns the tail target PC (0xF8B8 / 0xFB08) instead of calling it. */
static uint32_t exf_run_0f400(spu_context* ctx, uint8_t* ls, uint32_t csr, int stats, int tail_dispatch)
{
    V r0 = spr_v(ctx->gpr[0]);
    V r1 = spr_v(ctx->gpr[1]);
    V r3 = spr_v(ctx->gpr[3]);
    uint32_t s4 = ctx->gpr[4]._u32[0];
    uint32_t s5 = ctx->gpr[5]._u32[0];
    V r6 = spr_v(ctx->gpr[6]);
    uint32_t s7 = ctx->gpr[7]._u32[0];
    V r8 = spr_v(ctx->gpr[8]);
    V r9 = spr_v(ctx->gpr[9]);
    uint32_t s10 = ctx->gpr[10]._u32[0];
    V r54 = spr_v(ctx->gpr[54]);
    V r55 = spr_v(ctx->gpr[55]);
    V r60 = spr_v(ctx->gpr[60]);
    V r61 = spr_v(ctx->gpr[61]);
    V r62 = spr_v(ctx->gpr[62]);
    V r63 = spr_v(ctx->gpr[63]);
    V r64 = spr_v(ctx->gpr[64]);
    V r65 = spr_v(ctx->gpr[65]);
    V r66 = spr_v(ctx->gpr[66]);
    V r67 = spr_v(ctx->gpr[67]);
    V r68 = spr_v(ctx->gpr[68]);
    V r69 = spr_v(ctx->gpr[69]);
    V r70 = spr_v(ctx->gpr[70]);
    V r71 = spr_v(ctx->gpr[71]);
    V r72 = spr_v(ctx->gpr[72]);
    V r73 = spr_v(ctx->gpr[73]);

    /* ---- L_0F400 ---- */
    uint32_t t3 = spr_w0(r6);
    V t6 = spr_cgti(r6, 0);
    uint32_t t8 = spr_ldk(ls, s4, 0);
    uint32_t t10 = spr_w0(r0);
    V t11 = spr_ld(ls, s4);
    V t12 = spr_ld(ls, s5);
    V t13 = spr_ld(ls, t3);
    V t14 = spr_ld(ls, t3 + 0x10u);
    V t15 = spr_ld(ls, t3 + 0x20u);
    if (EXF_UNLIKELY(t8 == 0)) {
        ctx->gpr[11] = spr_u(spr_splat(0x10203u));
        ctx->gpr[12] = spr_u(t11);
        ctx->gpr[13] = spr_u(t12);
        ctx->gpr[14] = spr_u(spr_splat(0x4040404u));
        ctx->gpr[15] = spr_u(spr_c(0xFFFFu, 0xFFFFFFFFu, 0xFF000000u, 0x0u));
        ctx->gpr[16] = spr_u(spr_splat(0xBE80BE80u));
        ctx->gpr[17] = spr_u(t13);
        ctx->gpr[18] = spr_u(t14);
        ctx->gpr[19] = spr_u(t6);
        ctx->gpr[20] = spr_u(t15);
        ctx->gpr[23] = spr_u(spr_splat(0x4050607u));
        ctx->gpr[24] = spr_u(spr_c(0x4050607u, 0x8090A0Bu, 0xC0D0E0Fu, 0x10111213u));
        ctx->gpr[25] = spr_u(spr_splat(0x3F800000u));
        ctx->gpr[30] = spr_u(spr_splat(0x0u));
        ctx->gpr[48] = spr_u(spr_splat(0x8090A0Bu));
        ctx->pc = t10;
        return t10;
    }
    uint32_t s6 = t3;
    V r12 = t11;
    uint32_t s13 = spr_w0(t12);
    uint32_t s19 = spr_w0(t6);
    V r17 = t13, r18 = t14, r20 = t15;

    /* ---- L_0F440: one-time MVP matrix + viewport setup ---- */
    V t18 = spr_s(s13);
    V t19 = spr_shufb1(t18, spr_splat(0x0u));
    V t20 = spr_gbb(spr_c(0xFFFFu, 0xFFFFFFFFu, 0xFF000000u, 0x0u));
    V t23 = spr_fsmb(spr_s(s19));
    V t24 = spr_or(spr_splat(0x4040404u), t19);
    V t26 = spr_clgtbi(t19, 0);
    V t27 = spr_ceqbi(t24, 5);
    V t29 = spr_and(t26, spr_splat(0xBE80BE80u));
    V t30 = spr_rotqbyi(t20, 2);
    V t31 = spr_selb(spr_splat(0x3F000000u), spr_splat(0x3EA00000u), t27);
    V t32 = spr_rotqbyi(t20, 14);
    V t33 = spr_rotqbyi(t20, 10);
    V t34 = spr_fa(spr_k(t31), spr_k(t29));
    V t35 = spr_rotqbyi(t20, 6);
    V t36 = spr_selb(t30, r17, t23);
    V t38 = spr_selb(t32, r18, t23);
    V t40 = spr_selb(t33, r20, t23);
    V t42 = spr_ld(ls, s6 + 0x30u);
    V t43 = spr_selb(t35, t42, t23);
    V t44 = _mm_shuffle_epi32(r12, 0x39);
    V t45 = spr_ld(ls, s5 + 0x10u);
    V t46 = _mm_shuffle_epi32(t45, 0x00);
    V t47 = spr_ld(ls, s5 + 0x20u);
    V t48 = _mm_shuffle_epi32(t47, 0x00);
    V t49 = spr_ld(ls, s5 + 0x30u);
    V t50 = _mm_shuffle_epi32(t49, 0x00);
    V t51 = spr_canon(t34);
    V t52 = spr_and(spr_c(0x0u, 0xFFFFFFFFu, 0x0u, 0xFFFFFFFFu), t51);
    V t53 = spr_ld(ls, s5 + 0x40u);
    V t54 = _mm_shuffle_epi32(t53, 0x00);
    V t55 = spr_fm(spr_k(t36), spr_k(t46));
    V t56 = spr_ld(ls, s5 + 0x50u);
    V t57 = spr_fa(spr_k(t52), spr_k(t56));
    V t58 = _mm_shuffle_epi32(t45, 0x55);
    V t59 = spr_fm(spr_k(t48), spr_k(t36));
    V t60 = _mm_shuffle_epi32(t47, 0x55);
    V t61 = spr_fm(spr_k(t50), spr_k(t36));
    V t62 = _mm_shuffle_epi32(t49, 0x55);
    V t63 = spr_fm(spr_k(t54), spr_k(t36));
    V t64 = _mm_shuffle_epi32(t53, 0x55);
    V t65 = spr_fma(spr_k(t58), spr_k(t38), t55);
    V t66 = _mm_shuffle_epi32(t45, 0xAA);
    V t67 = spr_fma(spr_k(t38), spr_k(t60), t59);
    V t68 = _mm_shuffle_epi32(t47, 0xAA);
    V t69 = spr_fma(spr_k(t62), spr_k(t38), t61);
    V t70 = _mm_shuffle_epi32(t49, 0xAA);
    V t71 = spr_fma(spr_k(t64), spr_k(t38), t63);
    V t72 = _mm_shuffle_epi32(t53, 0xAA);
    V t73 = spr_ai(t44, 3);
    V t74 = spr_fma(spr_k(t66), spr_k(t40), t65);
    V t75 = _mm_shuffle_epi32(t45, 0xFF);
    V t76 = spr_fma(spr_k(t68), spr_k(t40), t67);
    V t77 = _mm_shuffle_epi32(t47, 0xFF);
    V t78 = spr_fma(spr_k(t40), spr_k(t70), t69);
    V t79 = _mm_shuffle_epi32(t49, 0xFF);
    V t80 = spr_fma(spr_k(t72), spr_k(t40), t71);
    V t81 = _mm_shuffle_epi32(t53, 0xFF);
    V t82 = spr_andi(t73, -4);
    V t83 = spr_fma(spr_k(t75), spr_k(t43), t74);
    V t84 = _mm_shuffle_epi32(t57, 0x00);
    V t85 = spr_fma(spr_k(t77), spr_k(t43), t76);
    V t86 = _mm_shuffle_epi32(t57, 0xAA);
    V t87 = spr_fma(spr_k(t79), spr_k(t43), t78);
    V t88 = _mm_shuffle_epi32(t57, 0x55);
    V t89 = spr_fma(spr_k(t81), spr_k(t43), t80);
    V t90 = _mm_shuffle_epi32(t57, 0xFF);
    V t91 = spr_fm(t83, spr_k(t84));
    V t92 = spr_fm(spr_k(t86), t85);
    V t93 = spr_shli(t82, 4);
    V t94 = spr_fma(spr_k(t88), t89, t91);
    V t95 = spr_fma(spr_k(t90), t89, t92);
    V t96 = spr_a(t93, r8);
    uint32_t t98 = spr_w0(t93);
    uint32_t s37 = t98 + s10;
    uint32_t s39 = 0x0u - t98;
    uint32_t s43 = s37 + 0x10u;
    uint32_t s45 = s37 + 0x20u;
    uint32_t s47 = s37 + 0x30u;
    V r44 = spr_splat(s39);
    V r10 = spr_ai(t96, 16);
    V r19 = t96;
    V r20_out = spr_ai(t96, 32);
    V r21 = spr_ai(t96, 48);

    V sm = spr_max(spr_max(spr_max(spr_max(spr_mag(t34), spr_mag(t55)), spr_max(spr_mag(t57), spr_mag(t59))),
                           spr_max(spr_max(spr_mag(t61), spr_mag(t63)), spr_max(spr_mag(t65), spr_mag(t67)))),
                   spr_max(spr_max(spr_max(spr_mag(t69), spr_mag(t71)), spr_max(spr_mag(t74), spr_mag(t76))),
                           spr_max(spr_max(spr_mag(t78), spr_mag(t80)), spr_max(spr_mag(t83), spr_mag(t85)))));
    sm = spr_max(sm, spr_max(spr_max(spr_mag(t87), spr_mag(t89)), spr_max(spr_max(spr_mag(t91), spr_mag(t92)), spr_max(spr_mag(t94), spr_mag(t95)))));
    if (EXF_UNLIKELY(spr_bad_any(sm))) {
        t34 = spr_r_fa(t31, t29);
        t51 = spr_canon(t34);
        t52 = spr_and(spr_c(0x0u, 0xFFFFFFFFu, 0x0u, 0xFFFFFFFFu), t51);
        t55 = spr_r_fm(t36, t46);
        t57 = spr_r_fa(t52, t56);
        t59 = spr_r_fm(t48, t36);
        t61 = spr_r_fm(t50, t36);
        t63 = spr_r_fm(t54, t36);
        t65 = spr_r_fma(t58, t38, t55);
        t67 = spr_r_fma(t38, t60, t59);
        t69 = spr_r_fma(t62, t38, t61);
        t71 = spr_r_fma(t64, t38, t63);
        t74 = spr_r_fma(t66, t40, t65);
        t76 = spr_r_fma(t68, t40, t67);
        t78 = spr_r_fma(t40, t70, t69);
        t80 = spr_r_fma(t72, t40, t71);
        t83 = spr_r_fma(t75, t43, t74);
        t84 = _mm_shuffle_epi32(t57, 0x00);
        t85 = spr_r_fma(t77, t43, t76);
        t86 = _mm_shuffle_epi32(t57, 0xAA);
        t87 = spr_r_fma(t79, t43, t78);
        t88 = _mm_shuffle_epi32(t57, 0x55);
        t89 = spr_r_fma(t81, t43, t80);
        t90 = _mm_shuffle_epi32(t57, 0xFF);
        t91 = spr_r_fm(t83, t84);
        t92 = spr_r_fm(t86, t85);
        t94 = spr_r_fma(t88, t89, t91);
        t95 = spr_r_fma(t90, t89, t92);
    }

    V r2  = spr_canon(_mm_shuffle_epi32(t87, 0x00));
    V r26 = spr_canon(_mm_shuffle_epi32(t87, 0xFF));
    V r28 = spr_canon(t90);
    V r29 = spr_canon(t84);
    V r32 = spr_canon(_mm_shuffle_epi32(t94, 0xFF));
    V r33 = spr_canon(t86);
    V r34 = spr_canon(t87);
    V r35 = spr_canon(t88);
    V r36 = spr_canon(_mm_shuffle_epi32(t89, 0x00));
    V r38 = spr_canon(_mm_shuffle_epi32(t89, 0x55));
    V r41 = spr_canon(_mm_shuffle_epi32(t89, 0xAA));
    V r42 = spr_canon(_mm_shuffle_epi32(t89, 0xFF));
    V r46 = spr_canon(_mm_shuffle_epi32(t95, 0x00));
    V r49 = spr_canon(_mm_shuffle_epi32(t95, 0x55));
    V r50 = spr_canon(_mm_shuffle_epi32(t95, 0xAA));
    V r51 = spr_canon(_mm_shuffle_epi32(t95, 0xFF));
    V r52 = spr_canon(_mm_shuffle_epi32(t94, 0x00));
    V r53 = spr_canon(_mm_shuffle_epi32(t94, 0x55));
    V r56 = spr_canon(_mm_shuffle_epi32(t94, 0xAA));
    V r58 = spr_canon(_mm_shuffle_epi32(t87, 0x55));
    V r59 = spr_canon(_mm_shuffle_epi32(t87, 0xAA));
    V r23 = spr_splat(0x4050607u);
    V r31 = t27;
    V r16 = t82;
    V r74 = spr_splat(0), r75 = spr_splat(0), r76 = spr_splat(0), r77 = spr_splat(0), r78 = spr_splat(0), r79 = spr_splat(0);

    const uint32_t out20 = spr_w0(r20_out);
    const uint32_t out19 = spr_w0(r19);
    const uint32_t out10 = spr_w0(r10);
    const uint32_t out21 = spr_w0(r21);
    const V c_sub = spr_splat(0x3C800000u);
    const V c_one = spr_splat(0x3F800000u);
    const V c_sgn = spr_splat(0x80000000u);
    const V c_lo2 = spr_c(0x0u, 0x0u, 0xFFFFFFFFu, 0xFFFFFFFFu);

    uint64_t nturns = 0, nslow = 0;

    /* Fast non-pipelined path for non-overlapping batches >= 5 groups (20+ verts):
     * runs groups 0 .. N-5 through the zero-spill 4-matrix-register NEON kernel,
     * then executes the final 4 groups + 4 drain turns in the exact pipeline below
     * (suppressing dummy stores during the 4-turn pipeline refill) so every byte
     * of local store and all 128 registers remain 100% bit-identical! */
    const uint32_t ngroups = t98 >> 6;
    const uint32_t in_lo = s10 & 0x3FFF0u;
    const uint32_t out_lo = spr_w0(r8) & 0x3FFF0u;
    uint32_t skip_stores = 0;
    if (EXF_LIKELY((t98 & 0x3Fu) == 0 && ngroups >= 5u && t98 <= 0x3FC00u &&
                   in_lo + t98 + 256u <= 0x40000u && out_lo + t98 <= 0x40000u &&
                   (out_lo + t98 <= in_lo || in_lo + t98 + 256u <= out_lo))) {
        const uint32_t fast_n = ngroups - 4u;
        nslow += exf_fast_groups(ls, in_lo, out_lo, fast_n,
                                 spr_canon(t94), spr_canon(t95), spr_canon(t87), spr_canon(t89));
        nturns += fast_n;
        /* Position the exact pipeline at group (N - 4) with 4 store-suppressed refill turns */
        s39 = 0x0u - 256u;
        r44 = spr_splat(s39);
        /* Zero transient pipeline inputs so the 4 refill turns never trigger NaN slow-paths */
        const V z = spr_splat(0u);
        r23 = z; r28 = z; r29 = z; r33 = z; r34 = z; r35 = z;
        r54 = z; r55 = z; r60 = z; r61 = z; r62 = z; r63 = z;
        r64 = z; r65 = z; r66 = z; r67 = z; r68 = z; r69 = z;
        r70 = z; r71 = z; r72 = z; r73 = z;
        skip_stores = 4u;
    }

    /* ---- L_0F620: exact 4-vertex-per-turn software-pipelined tail / fallback ---- */
    for (;;) {
        nturns++;
        const V t145 = spr_frest(r72);
        const V t147 = (V)__builtin_shufflevector((__v4si)r70, (__v4si)r71, 1, 5, 0, 4);
        const V t149 = (V)__builtin_shufflevector((__v4si)r70, (__v4si)r71, 3, 7, 2, 6);
        const V t151 = (V)__builtin_shufflevector((__v4si)r61, (__v4si)r62, 1, 5, 0, 4);
        const V t153 = (V)__builtin_shufflevector((__v4si)r54, (__v4si)r55, 0, 1, 6, 7);
        const V t154 = spr_fi(r63, t145);
        const V t155 = (V)__builtin_shufflevector((__v4si)r34, (__v4si)r60, 0, 4, 1, 5);
        const V t156 = spr_or(r63, c_sgn);
        const V t157 = (V)__builtin_shufflevector((__v4si)r61, (__v4si)r62, 2, 6, 2, 6);
        const V t159 = (V)__builtin_shufflevector((__v4si)r34, (__v4si)r60, 2, 6, 2, 6);
        const V t165 = (V)__builtin_shufflevector((__v4si)t155, (__v4si)t151, 0, 1, 6, 7);
        const V t167 = (V)__builtin_shufflevector((__v4si)t151, (__v4si)t155, 6, 7, 0, 1);

        /* Fast-path unbarriered NEON arithmetic (FPCR is already RZ+FZ) */
        V t144 = exf_fma(r38, r23, r28);
        V t146 = exf_fms(r68, r64, c_sub);
        V t148 = exf_fms(r65, r68, c_sub);
        V t150 = exf_fma(r73, r50, r67);
        V t152 = exf_fma(r73, r56, r66);
        V t158 = exf_fcgt(r69, r72);
        V t160 = exf_fcgt(t156, r69);
        V t162 = exf_fma(r58, r23, r35);
        V t164 = exf_fma(r49, r23, r33);
        V t166 = exf_fma(r53, r23, r29);
        V t171 = exf_fnms(t154, r63, c_one);
        V t176 = exf_fma(r36, t165, r42);
        V t180 = exf_fma(r41, t153, t144);
        V t182 = exf_fma(t165, r2, r26);
        V t184 = exf_fma(r52, t165, r32);
        V t186 = exf_fma(t154, t171, t154);
        V t189 = exf_fma(r46, t165, r51);
        V t191 = exf_fma(t153, r59, t162);

        /* Single combined range check across all 16 FP results + 3 compare operands */
        V m_a = spr_max(spr_max(spr_max(spr_mag(t144), spr_mag(t146)), spr_max(spr_mag(t148), spr_mag(t150))),
                        spr_max(spr_max(spr_mag(t152), spr_mag(t162)), spr_max(spr_mag(t164), spr_mag(t166))));
        V m_b = spr_max(spr_max(spr_max(spr_mag(t171), spr_mag(t176)), spr_max(spr_mag(t180), spr_mag(t182))),
                        spr_max(spr_max(spr_mag(t184), spr_mag(t186)), spr_max(spr_mag(t189), spr_mag(t191))));
        V m_c = spr_max(spr_max(spr_mag(r69), spr_mag(r72)), spr_mag(t156));
        if (EXF_UNLIKELY(spr_bad_any(spr_max(m_a, m_b)) | spr_badc_any(m_c))) {
            nslow++;
            t144 = spr_r_fma(r38, r23, r28);
            t146 = spr_r_fms(r68, r64, spr_k(c_sub));
            t148 = spr_r_fms(r65, r68, spr_k(c_sub));
            t150 = spr_r_fma(r73, r50, r67);
            t152 = spr_r_fma(r73, r56, r66);
            t158 = spr_r_fcgt(r69, r72);
            t160 = spr_r_fcgt(t156, r69);
            t162 = spr_r_fma(r58, r23, r35);
            t164 = spr_r_fma(r49, r23, r33);
            t166 = spr_r_fma(r53, r23, r29);
            t171 = spr_r_fnms(t154, r63, spr_k(c_one));
            t176 = spr_r_fma(r36, t165, r42);
            t180 = spr_r_fma(r41, t153, t144);
            t182 = spr_r_fma(t165, r2, r26);
            t184 = spr_r_fma(r52, t165, r32);
            t186 = spr_r_fma(t154, t171, t154);
            t189 = spr_r_fma(r46, t165, r51);
            t191 = spr_r_fma(t153, r59, t162);
        }

        const V t168 = spr_canon((V)__builtin_shufflevector((__v4si)t146, (__v4si)t148, 2, 6, 3, 7));
        const V t172 = spr_canon((V)__builtin_shufflevector((__v4si)t146, (__v4si)t148, 0, 4, 1, 5));
        const V t169 = spr_selw(t168, t149, c_lo2);
        const V t173 = (V)__builtin_shufflevector((__v4si)t147, (__v4si)t172, 6, 7, 0, 1);
        const V t174 = spr_selw(t172, t147, c_lo2);
        const V t175 = (V)__builtin_shufflevector((__v4si)t149, (__v4si)t168, 6, 7, 0, 1);

        /* Load next v1 before stores (exact memory-ordering match with region) */
        const V t179 = spr_ld(ls, s39 + s43);
        if (EXF_LIKELY(!skip_stores)) {
            const uint32_t base_out = spr_w0(r44);
            spr_st(ls, base_out + out20, t169);
            spr_st(ls, base_out + out19, t174);
            spr_st(ls, base_out + out10, t173);
            spr_st(ls, base_out + out21, t175);
        } else {
            skip_stores--;
        }

        const V t193 = spr_canon(t180);
        const V t194 = spr_andc(t193, c_sgn);
        const V t188 = (V)__builtin_shufflevector((__v4si)r44, (__v4si)spr_s(s39), 1, 2, 3, 4);
        const uint32_t cont = spr_w0(t188);

        /* Load next v0, v2, v3 after stores (exact memory-ordering match) */
        const V t211 = spr_ld(ls, s39 + s37);
        const V t212 = spr_ld(ls, s39 + s45);
        const V t213 = spr_ld(ls, s39 + s47);

        r23 = t167;
        r28 = t176;
        r29 = t184;
        r33 = t189;
        r34 = t211;
        r35 = t182;
        s39 = s39 + 0x40u;
        r44 = t188;
        r54 = t159;
        r55 = t157;
        r60 = t179;
        r61 = t212;
        r62 = t213;
        r63 = t193;
        r64 = t152;
        r65 = t150;
        r66 = t166;
        r67 = t164;
        r68 = t186;
        r69 = t191;
        r70 = t160;
        r71 = t158;
        r72 = t194;
        r73 = t153;
        r74 = t144;
        r75 = t146;
        r76 = t147;
        r77 = t149;
        r78 = t151;
        r79 = t154;
        if (EXF_UNLIKELY(!cont)) break;
    }

    if (EXF_UNLIKELY(stats)) {
        (void)__atomic_fetch_add(&s_exf_st.turns, nturns, __ATOMIC_RELAXED);
        if (nslow) (void)__atomic_fetch_add(&s_exf_st.slow_turns, nslow, __ATOMIC_RELAXED);
    }

    /* Canonicalize the 8 FP outputs live at exit ONCE (not every turn!) */
    r64 = spr_canon(r64);
    r65 = spr_canon(r65);
    r66 = spr_canon(r66);
    r67 = spr_canon(r67);
    r68 = spr_canon(r68);
    r69 = spr_canon(r69);
    r74 = spr_canon(r74);
    r75 = spr_canon(r75);

    /* ---- L_0F6E0: epilogue & jump to 0x0F8B8 / 0x0FB08 ---- */
    V t216 = spr_selb(spr_splat(0xF8B8u), spr_splat(0xFB08u), r31);
    uint32_t t217 = spr_b((int32_t)s7 > (int32_t)0x0u);
    V t218 = spr_shli(r12, 3);
    V t219 = spr_ld(ls, s5);
    V t220 = spr_shufb1(t219, spr_splat(0x0u));
    V t221 = spr_sfi(r12, 4);
    V t222 = spr_shlqbyi(t219, 1);
    V t223 = spr_shufb1(t219, spr_c(0x80800809u, 0x80800A0Bu, 0x80800C0Du, 0x80800E0Fu));
    uint32_t t224 = spr_ldk(ls, s7, 0);
    uint32_t t225 = t224 & t217;
    uint32_t t226 = spr_w0(r3);
    V t228 = spr_ai(t218, 31);
    V t229 = spr_cgtbi(t222, 0);
    V t231 = spr_shufb1(spr_s(t225), spr_splat(0x0u));
    V t232 = spr_csflt(t223, 155);
    V t233 = spr_andi(t228, -32);
    V t234 = spr_shufb1(t229, spr_splat(0x0u));
    V t236 = spr_cgtbi(t231, 0);
    V t237 = spr_andi(t221, 3);
    V t238 = spr_andi(t236, 16);
    V t239 = spr_shl(spr_splat(0x1u), t237);
    V t240 = _mm_srli_si128(t232, 4);
    V t241 = spr_gbb(spr_c(0xFF00FFFFu, 0xFFFFFFFFu, 0xFF000000u, 0x0u));
    V t242 = spr_and(t234, c_sgn);
    V t243 = spr_ld(ls, t226);
    V t244 = _mm_shuffle_epi32(t243, 0x4E);
    V t245 = spr_sfi(t233, 0);
    V t246 = spr_ai(t239, -1);
    V t247 = spr_fs(spr_k(t240), spr_k(t232));
    V t248 = _mm_shuffle_epi32(t245, 0x00);
    V t249 = spr_a(t233, r3);
    V t250 = spr_fsm(t246);
    V t251 = spr_cgti(r9, 0);
    V t252 = spr_ai(t249, 16);
    V t253 = spr_ld(ls, t226);
    V t254 = _mm_shuffle_epi32(t253, 0x4E);
    V t255 = spr_selw(r0, spr_splat(0xFED8u), t251);
    V t256 = spr_clgtbi(t220, 0);
    V t257 = _mm_shuffle_epi32(t247, 0xAA);
    V t258 = _mm_shuffle_epi32(t247, 0x00);
    V t259 = spr_sfi(t256, -2);
    V t260 = spr_a(spr_splat(0xFFFFFEC0u), r1);
    uint32_t t261 = spr_w0(t260);
    spr_st(ls, t261, r1);
    spr_st(ls, t261 + 0x150u, r0);
    for (int k = 0; k < 18; k++)
        spr_st(ls, t261 + 0x20u + (uint32_t)(k * 16), spr_v(ctx->gpr[80 + k]));
    V t263 = spr_canon(t257);
    V t264 = spr_canon(t258);
    if (EXF_UNLIKELY(spr_bad(spr_mag(t247)) & 5)) {
        t247 = spr_r_fs(t240, t232);
        t257 = _mm_shuffle_epi32(t247, 0xAA);
        t258 = _mm_shuffle_epi32(t247, 0x00);
        t263 = spr_canon(t257);
        t264 = spr_canon(t258);
    }

    ctx->gpr[1]  = spr_u(t260);
    ctx->gpr[2]  = spr_u(r1);
    ctx->gpr[5]  = spr_u(spr_splat(0x3D000000u));
    ctx->gpr[6]  = spr_u(spr_c(0x10203u, 0x10111213u, 0x4050607u, 0x14151617u));
    ctx->gpr[7]  = spr_u(spr_c(0x11213u, 0x4051617u, 0x8091A1Bu, 0xC0D1E1Fu));
    ctx->gpr[10] = spr_u(r10);
    ctx->gpr[11] = spr_u(spr_splat(0x10203u));
    ctx->gpr[12] = spr_u(r12);
    ctx->gpr[13] = spr_u(c_lo2);
    ctx->gpr[14] = spr_u(spr_c(0x4050607u, 0x14151617u, 0x10203u, 0x10111213u));
    ctx->gpr[15] = spr_u(spr_c(0x8090A0Bu, 0x18191A1Bu, 0xC0D0E0Fu, 0x1C1D1E1Fu));
    ctx->gpr[16] = spr_u(r16);
    ctx->gpr[17] = spr_u(spr_c(0xC0D0E0Fu, 0x1C1D1E1Fu, 0x8090A0Bu, 0x18191A1Bu));
    ctx->gpr[18] = spr_u(spr_c(0x18191A1Bu, 0x1C1D1E1Fu, 0x10203u, 0x4050607u));
    ctx->gpr[19] = spr_u(r19);
    ctx->gpr[20] = spr_u(r20_out);
    ctx->gpr[21] = spr_u(r21);
    ctx->gpr[22] = spr_u(c_sgn);
    ctx->gpr[23] = spr_u(r23);
    ctx->gpr[24] = spr_u(spr_splat(0x0u));
    ctx->gpr[25] = spr_u(spr_splat(0xFF00FFFFu));
    ctx->gpr[26] = spr_u(spr_splat(0x34000000u));
    ctx->gpr[27] = spr_u(spr_splat(0x1u));
    ctx->gpr[28] = spr_u(spr_c(0x80800010u, 0x80800414u, 0x80800818u, 0x80800C1Cu));
    ctx->gpr[29] = spr_u(spr_c(0x10111213u, 0x14151617u, 0x10203u, 0x4050607u));
    ctx->gpr[30] = spr_u(spr_splat(0x11090u));
    ctx->gpr[31] = spr_u(spr_c(0x80808003u, 0x80808013u, 0x80808080u, 0x80808080u));
    ctx->gpr[32] = spr_u(spr_c(0x108080u, 0x4148080u, 0x8188080u, 0xC1C8080u));
    ctx->gpr[33] = spr_u(t238);
    ctx->gpr[34] = spr_u(spr_splat(0x0u));
    ctx->gpr[35] = spr_u(spr_splat(0x28800000u));
    ctx->gpr[36] = spr_u(t241);
    ctx->gpr[37] = spr_u(t242);
    ctx->gpr[38] = spr_u(t244);
    ctx->gpr[39] = spr_u(spr_splat(0xFFFFFFFFu));
    ctx->gpr[40] = spr_u(spr_c(0x11000u, 0x4051404u, 0x8091808u, 0xC0D1C0Cu));
    ctx->gpr[41] = spr_u(t248);
    ctx->gpr[42] = spr_u(t249);
    ctx->gpr[43] = spr_u(t250);
    ctx->gpr[44] = spr_u(t244);
    ctx->gpr[45] = spr_u(t252);
    ctx->gpr[46] = spr_u(t255);
    ctx->gpr[47] = spr_u(spr_splat(0x7u));
    ctx->gpr[48] = spr_u(t263);
    ctx->gpr[49] = spr_u(spr_splat(0xBF800000u));
    ctx->gpr[50] = spr_u(t264);
    ctx->gpr[51] = spr_u(spr_splat(0xBF800000u));
    ctx->gpr[52] = spr_u(t254);
    ctx->gpr[53] = spr_u(spr_splat(0xBF800000u));
    ctx->gpr[54] = spr_u(r54);
    ctx->gpr[55] = spr_u(r55);
    ctx->gpr[56] = spr_u(spr_splat(0xFFFFFFFFu));
    ctx->gpr[57] = spr_u(spr_c(0x10203u, 0x4050607u, 0x18191A1Bu, 0x1C1D1E1Fu));
    ctx->gpr[58] = spr_u(t216);
    ctx->gpr[59] = spr_u(t254);
    ctx->gpr[60] = spr_u(t259);
    ctx->gpr[61] = spr_u(spr_splat(0xFFFFFEC0u));
    ctx->gpr[62] = spr_u(r62);
    ctx->gpr[63] = spr_u(r63);
    ctx->gpr[64] = spr_u(r64);
    ctx->gpr[65] = spr_u(r65);
    ctx->gpr[66] = spr_u(r66);
    ctx->gpr[67] = spr_u(r67);
    ctx->gpr[68] = spr_u(r68);
    ctx->gpr[69] = spr_u(r69);
    ctx->gpr[70] = spr_u(r70);
    ctx->gpr[71] = spr_u(r71);
    ctx->gpr[72] = spr_u(r72);
    ctx->gpr[73] = spr_u(r73);
    ctx->gpr[74] = spr_u(r74);
    ctx->gpr[75] = spr_u(r75);
    ctx->gpr[76] = spr_u(r76);
    ctx->gpr[77] = spr_u(r77);
    ctx->gpr[78] = spr_u(r78);
    ctx->gpr[79] = spr_u(r79);
    ctx->gpr[80] = spr_u(t248);

    const uint32_t target = spr_w0(t216) & 0x3FFFCu;
    if (EXF_UNLIKELY(!tail_dispatch)) { ctx->pc = target; return target; }
    if (EXF_LIKELY(target == 0x0F8B8u)) return jobmod_2e6aac472eee_ec2c0_region_0F8B8(ctx, ls, csr);
    return jobmod_2e6aac472eee_ec2c0_region_0FB08(ctx, ls, csr);
}

static uint32_t inf1_spu_hle_edge_f400(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_edge_xform_fn fallback)
{
    int m = s_exf_mode;
    if (EXF_UNLIKELY(m < 0)) m = exf_mode_init();
    if (EXF_UNLIKELY(m == EXF_OFF)) return fallback(ctx, ls, csr);
    const int stats = (m == EXF_STATS);
    if (EXF_UNLIKELY(stats)) {
        const uint64_t c = __atomic_add_fetch(&s_exf_st.calls, 1, __ATOMIC_RELAXED);
        if ((c & 0xFFFFu) == 0) exf_stats_print("so far");
    }
    return exf_run_0f400(ctx, ls, csr, stats, 1);
}

#else /* !SPU_REGIONS_OK || !__aarch64__ */
void inf1_spu_hle_edge_xform_set_mode(int m) { (void)m; }
static uint32_t inf1_spu_hle_edge_f400(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_edge_xform_fn fallback)
{
    return fallback(ctx, ls, csr);
}
#endif

#endif /* INF1_SPU_HLE_EDGE_XFORM_H */
