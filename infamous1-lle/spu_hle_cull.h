/*
 * spu_hle_cull.h -- two functions of SPU job jobmod_50f371dc382d (the
 * visibility job) in host code.
 *
 * Not a translation unit of its own: tools/apply_spu_regions.py (NATIVE)
 * includes it into spu/jobmod_50f371dc382d_e3d90/spu_regions.c, in front of the
 * two regions it stands in for, so it is compiled with the regions' own flags
 * (-O2 -frounding-math -ffp-contract=off, SPU_REGIONS_NEON) in every build
 * and needs nothing in any CMakeLists. The tool only does that when the job
 * module's bytes are the ones this was written from (sha1).
 *
 * The job walks a list of draw records. For the two record kinds that carry a
 * box (handlers 0x5334 and 0x53B4) it calls
 *
 *   0x7AE0 (r3 = out, r4 = record + 4)
 *       unpacks the box: one shift byte and three signed bytes (centre), one
 *       shift byte and three unsigned bytes (half extent), each scaled by
 *       2^-18; writes min at out, max at out + 0x10.
 *   0x7598 (out, box, matrix)   the box through the matrix. NOT replaced: its
 *       region is already straight-line NEON with one register written back.
 *   0x4778 (r3 = plane tree, r4 = box)
 *       the box against the plane tree: four planes in a row (out if the far
 *       corner is behind any), then nodes of 32 bytes -- a plane, the
 *       "outside" link at +0x10 and the "next" link at +0x14, both counted in
 *       nodes from the node itself -- with a stack of pending nodes in its
 *       288-byte frame. Returns 0 (not drawn) or 1 in r3.
 *
 * 0x4778 and 0x7AE0 are what this file computes. They are leaves: no DMA, no
 * channel, no call. Everything else of the job stays the lifted code.
 *
 * What "the same" means here
 *   - every byte of local store is what the region leaves: 0x4778's back
 *     chain at r1 - 288 and its pending-node stack, written in the program's
 *     order (a tree that overlaps the frame behaves as it does there); 0x7AE0's
 *     two output quadwords.
 *   - 0x4778: r3 is the result; r0, r1 and r80-r127 are untouched, as the
 *     program leaves them. r2 and r4-r79 are NOT what the program leaves in
 *     them (they keep the caller's values): they are its scratch. Nothing
 *     reads them: liveness over the whole lifted image, the record walk's
 *     jump table included (tools/cull_hle/live.py, evidence in
 *     tools/cull_hle/README.md), finds no volatile register live at the
 *     return sites 0x5384 and 0x5404.
 *   - 0x7AE0: all 128 registers are what the REGION leaves (it writes r63 and
 *     nothing else; so does this).
 *
 * Arithmetic: the regions' model (runtime/spu/spu_region.h). FPCR is round
 * toward zero with flush to zero while a region runs, and the callers of this
 * file are regions. Under it the host's fmul/fadd give the SPU's result bit
 * for bit unless a value reaches FLT_MAX or an operand has exponent 255;
 * those go through the regions' exact forms (spr_r_*):
 *   - "fast": |box| < 2^36 and |plane| < 2^60 (tested per node), so that no
 *     intermediate can leave the range (products < 2^96, sums < 2^99): the
 *     plain operations, unchecked;
 *   - "slow": every operation is the checked one. Same code, one constant.
 *
 * Knob: INFAMOUS1_CULL_HLE
 *     unset, 0, off   the regions' own code (DEFAULT)
 *     1, on           host code
 *     check           both on every call; the region's result is the one
 *                     kept, every difference in the registers or in local
 *                     store is counted and the first 16 printed
 *                     (INFAMOUS1_CULL_HLE_ABORT=1: abort at the first)
 *     stats           host code, with counters printed every 2^20 calls and
 *                     at exit
 *   INFAMOUS1_CULL_HLE_FULL=<n>   check: every n-th call compares all 256 KB
 *                     of local store instead of the stack window (default
 *                     64; 1 = always; 0 = never)
 *   INFAMOUS1_CULL_HLE_DUMP=<file>   check: the first differing case's input
 *                     (registers + local store) is saved there; implies
 *                     FULL=1
 *   INFAMOUS1_CULL_HLE_CAPTURE=<file>  any mode: appends real inputs for the
 *                     host fuzz test's replay (tools/cull_hle/fuzz_main.c):
 *                     every INFAMOUS1_CULL_HLE_CAPTURE_EVERY-th call (default
 *                     2003) of each function, at most
 *                     INFAMOUS1_CULL_HLE_CAPTURE_MAX records (default 256;
 *                     258 KB each). The file holds game data: keep it out of
 *                     the repository.
 *
 * AArch64 only. Elsewhere the wrappers call the region.
 */
#ifndef INF1_SPU_HLE_CULL_H
#define INF1_SPU_HLE_CULL_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spu_region.h"

typedef uint32_t (*inf1_region_fn)(spu_context* ctx, uint8_t* ls, uint32_t csr);
/* for the tests: 0 off, 1 on, 2 check, 3 stats */
void inf1_spu_hle_cull_set_mode(int m);
/* for the tests: differences seen by check so far */
uint64_t inf1_spu_hle_cull_mismatches(void);

#if SPU_REGIONS_OK && defined(__aarch64__)

#define CULL_LIKELY(x)   __builtin_expect(!!(x), 1)
#define CULL_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define CULL_I static inline __attribute__((always_inline))

/* ---- mode and counters ---- */
enum { CULL_OFF = 0, CULL_ON = 1, CULL_CHECK = 2, CULL_STATS = 3, CULL_MODE_MASK = 3, CULL_CAPTURE = 4 };
static int s_cull_mode = -1;
static uint32_t s_cull_full_every = 64;
static int s_cull_abort;
static const char* s_cull_dump;
static FILE* s_cull_cap;
static uint32_t s_cull_cap_every = 2003, s_cull_cap_max = 256;
static struct {
    uint64_t calls4778, native4778, bail4778, slow4778, nodes, slow_nodes, first4_slow, pushes, vis, culled;
    uint64_t calls7ae0, native7ae0, bail7ae0;
    uint64_t checked, checked_full, skipped, mismatch, captured;
} s_cull_st;
#define CULL_ST(f) (void)__atomic_fetch_add(&s_cull_st.f, 1, __ATOMIC_RELAXED)

static __attribute__((cold, noinline)) void cull_stats_print(const char* why)
{
    fprintf(stderr, "[cull hle] %s: 4778 calls=%llu native=%llu bail=%llu slow=%llu vis=%llu culled=%llu nodes=%llu slow_nodes=%llu "
            "first4_slow=%llu pushes=%llu | 7AE0 calls=%llu native=%llu bail=%llu | checked=%llu (full LS %llu) skipped=%llu MISMATCH=%llu captured=%llu\n",
            why, (unsigned long long)s_cull_st.calls4778, (unsigned long long)s_cull_st.native4778, (unsigned long long)s_cull_st.bail4778,
            (unsigned long long)s_cull_st.slow4778, (unsigned long long)s_cull_st.vis, (unsigned long long)s_cull_st.culled,
            (unsigned long long)s_cull_st.nodes, (unsigned long long)s_cull_st.slow_nodes, (unsigned long long)s_cull_st.first4_slow,
            (unsigned long long)s_cull_st.pushes,
            (unsigned long long)s_cull_st.calls7ae0, (unsigned long long)s_cull_st.native7ae0, (unsigned long long)s_cull_st.bail7ae0,
            (unsigned long long)s_cull_st.checked, (unsigned long long)s_cull_st.checked_full, (unsigned long long)s_cull_st.skipped,
            (unsigned long long)s_cull_st.mismatch, (unsigned long long)s_cull_st.captured);
}
static void cull_stats_atexit(void) { cull_stats_print("exit"); if (s_cull_cap) fflush(s_cull_cap); }

static __attribute__((cold, noinline)) int cull_mode_init(void)
{
    const char* e = getenv("INFAMOUS1_CULL_HLE");
    int m = CULL_OFF;
    if (e && *e) {
        if (!strcmp(e, "1") || !strcmp(e, "on")) m = CULL_ON;
        else if (!strcmp(e, "check") || !strcmp(e, "2")) m = CULL_CHECK;
        else if (!strcmp(e, "stats") || !strcmp(e, "3")) m = CULL_STATS;
    }
    const char* f = getenv("INFAMOUS1_CULL_HLE_FULL");
    if (f && *f) { const long v = strtol(f, NULL, 0); s_cull_full_every = v > 0 ? (uint32_t)v : 0; }
    const char* a = getenv("INFAMOUS1_CULL_HLE_ABORT");
    s_cull_abort = a && *a && strcmp(a, "0");
    const char* d = getenv("INFAMOUS1_CULL_HLE_DUMP");
    if (d && *d) { s_cull_dump = d; s_cull_full_every = 1; }
    const char* c = getenv("INFAMOUS1_CULL_HLE_CAPTURE");
    if (c && *c) {
        const char* x = getenv("INFAMOUS1_CULL_HLE_CAPTURE_EVERY");
        if (x && *x) { const long v = strtol(x, NULL, 0); if (v > 0) s_cull_cap_every = (uint32_t)v; }
        x = getenv("INFAMOUS1_CULL_HLE_CAPTURE_MAX");
        if (x && *x) { const long v = strtol(x, NULL, 0); if (v > 0) s_cull_cap_max = (uint32_t)v; }
        FILE* cap = fopen(c, "ab");
        FILE* none = NULL;
        if (!cap) fprintf(stderr, "[cull hle] cannot open capture file %s\n", c);
        else if (!__atomic_compare_exchange_n(&s_cull_cap, &none, cap, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) fclose(cap);   /* another thread's */
        if (cap) m |= CULL_CAPTURE;
    }
    int was = -1;
    if (__atomic_compare_exchange_n(&s_cull_mode, &was, m, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        static const char* const names[] = { "off (regions)", "on", "check (host code and regions; the regions' result is kept)",
                                             "on, with counters" };
        fprintf(stderr, "[cull hle] jobmod_50f371dc382d 0x4778/0x7AE0: %s%s\n", names[m & CULL_MODE_MASK],
                (m & CULL_CAPTURE) ? ", capturing inputs" : "");
        if (m >= CULL_CHECK) atexit(cull_stats_atexit);
    }
    return s_cull_mode;
}
void inf1_spu_hle_cull_set_mode(int m)
{
    if (s_cull_mode < 0) (void)cull_mode_init();
    __atomic_store_n(&s_cull_mode, (s_cull_mode & CULL_CAPTURE) | (m & CULL_MODE_MASK), __ATOMIC_SEQ_CST);
}
uint64_t inf1_spu_hle_cull_mismatches(void) { return __atomic_load_n(&s_cull_st.mismatch, __ATOMIC_RELAXED); }
CULL_I int cull_mode(void) { const int m = s_cull_mode; return CULL_LIKELY(m >= 0) ? m : cull_mode_init(); }

/* ---- small things ---- */
#define CULL_ONE  0x3F800000u
#define cull_lane(v, k) vdupq_laneq_u32((v), (k))                        /* every lane lane k */
CULL_I V cull_lane3(void) { return spr_c(0u, 0u, 0u, 0xFFFFFFFFu); }   /* fsmbi 0x000F */
/* 2 * |x|'s bits of the largest lane */
CULL_I uint32_t cull_maxmag(V v) { return vmaxvq_u32(vshlq_n_u32(v, 1)); }
/* 2 * the bits of 2^e */
#define CULL_LIM(e) ((uint32_t)(127 + (e)) << 24)
#define CULL_LIM_BOX   CULL_LIM(36)
#define CULL_LIM_PLANE CULL_LIM(60)

/* the single precision operations: plain, or checked and exact */
CULL_I V cull_fm(V a, V b, const int slow)  { return slow ? spr_r_fm(a, b) : spr_fm(a, b); }
CULL_I V cull_fa(V a, V b, const int slow)  { return slow ? spr_r_fa(a, b) : spr_fa(a, b); }
CULL_I V cull_fcgt(V a, V b, const int slow) { return slow ? spr_r_fcgt(a, b) : spr_fcgt(a, b); }

/* ---- 0x4778: the first four planes (0x47B0-0x4914) ----
 * minw/maxw are the box with 1.0 in lane 3 (r55, r54). The far corner's
 * products are the larger of plane * min and plane * max per axis (fcgt,
 * selb), summed (x + y) + z; out if plane.w is greater. Returns nonzero if
 * any of the four says out. (The program tests gb == 15 of a compare of two
 * splats: lane 0 says the same.) */
CULL_I uint32_t cull_first4(const V p[4], V minw, V maxw, const int slow)
{
    V any = spr_splat(0u);
    minw = spr_k(minw);
    maxw = spr_k(maxw);
    for (int k = 0; k < 4; k++) {
        const V pl = spr_k(p[k]);
        const V a = cull_fm(pl, minw, slow);            /* r14 */
        const V b = cull_fm(pl, maxw, slow);            /* r12 */
        const V g = cull_fcgt(a, b, slow);              /* r13 */
        const V m = spr_selw(b, a, g);                  /* r11 */
        const V s = cull_fa(cull_fa(spr_k(cull_lane(m, 0)), spr_k(cull_lane(m, 1)), slow), spr_k(cull_lane(m, 2)), slow);    /* r51 */
        any = spr_or(any, cull_fcgt(spr_k(cull_lane(pl, 3)), s, slow));     /* r43 */
    }
    return spr_w0(any);
}
CULL_I uint32_t cull_first4_fast(const V p[4], V minw, V maxw)
{
    const float32x4_t p0 = vreinterpretq_f32_u32(p[0]), p1 = vreinterpretq_f32_u32(p[1]);
    const float32x4_t p2 = vreinterpretq_f32_u32(p[2]), p3 = vreinterpretq_f32_u32(p[3]);
    /* 4x4 transpose: test all four frustum planes in parallel (one lane per plane). */
    const float32x4_t t0 = vtrn1q_f32(p0, p1), t1 = vtrn2q_f32(p0, p1);
    const float32x4_t t2 = vtrn1q_f32(p2, p3), t3 = vtrn2q_f32(p2, p3);
    const float32x4_t px = vreinterpretq_f32_u64(vtrn1q_u64(vreinterpretq_u64_f32(t0), vreinterpretq_u64_f32(t2)));
    const float32x4_t py = vreinterpretq_f32_u64(vtrn1q_u64(vreinterpretq_u64_f32(t1), vreinterpretq_u64_f32(t3)));
    const float32x4_t pz = vreinterpretq_f32_u64(vtrn2q_u64(vreinterpretq_u64_f32(t0), vreinterpretq_u64_f32(t2)));
    const float32x4_t pw = vreinterpretq_f32_u64(vtrn2q_u64(vreinterpretq_u64_f32(t1), vreinterpretq_u64_f32(t3)));
    const float32x4_t fmin = vreinterpretq_f32_u32(minw), fmax = vreinterpretq_f32_u32(maxw);
    const float32x4_t ax = vmulq_laneq_f32(px, fmin, 0), bx = vmulq_laneq_f32(px, fmax, 0);
    const float32x4_t ay = vmulq_laneq_f32(py, fmin, 1), by = vmulq_laneq_f32(py, fmax, 1);
    const float32x4_t az = vmulq_laneq_f32(pz, fmin, 2), bz = vmulq_laneq_f32(pz, fmax, 2);
    const float32x4_t mx = vbslq_f32(vcgtq_f32(ax, bx), ax, bx);
    const float32x4_t my = vbslq_f32(vcgtq_f32(ay, by), ay, by);
    const float32x4_t mz = vbslq_f32(vcgtq_f32(az, bz), az, bz);
    float32x4_t s = vaddq_f32(mx, my);
    __asm__("" : "+w"(s));
    s = vaddq_f32(s, mz);
    __asm__("" : "+w"(s));
    return vmaxvq_u32(vcgtq_f32(pw, s));
}
static __attribute__((noinline, cold)) uint32_t cull_first4_slow(const V p[4], V minw, V maxw) { return cull_first4(p, minw, maxw, 1); }

/* ---- 0x4778: one node of the loop (0x4960-0x4A08) ----
 * Low word nonzero: the box is wholly in front (smallest corner's distance
 * > 0, r28). Else high word nonzero: wholly behind (0 > largest corner's,
 * r63). Else it straddles the plane. */
static __attribute__((noinline, cold)) uint64_t cull_node_slow(V p, V minw, V maxw)
{
    p = spr_k(p);
    const V a = spr_r_fm(p, spr_k(minw));           /* r56 */
    const V b = spr_r_fm(p, spr_k(maxw));           /* r54 */
    const V g = spr_r_fcgt(a, b);                   /* r55 */
    const V lo = spr_selw(a, b, g);                 /* r52: the smaller products */
    const V hi = spr_selw(b, a, g);                 /* r51: the larger */
    const V slo = spr_r_fa(spr_r_fa(spr_k(cull_lane(lo, 0)), spr_k(cull_lane(lo, 1))), spr_k(cull_lane(lo, 2)));    /* r39 */
    const V shi = spr_r_fa(spr_r_fa(spr_k(cull_lane(hi, 0)), spr_k(cull_lane(hi, 1))), spr_k(cull_lane(hi, 2)));    /* r35 */
    const V w = spr_k(cull_lane(p, 3));             /* r36 */
    const V dlo = spr_r_fs(slo, w);                 /* r38 */
    const V dhi = spr_r_fs(shi, w);                 /* r32 */
    const V zero = spr_k(spr_splat(0u));
    const uint32_t in = spr_w0(spr_r_fcgt(spr_k(dlo), zero));
    const uint32_t out = spr_w0(spr_r_fcgt(zero, spr_k(dhi)));
    return (uint64_t)in | (uint64_t)out << 32;
}
CULL_I uint64_t cull_node_fast(V p, float32x4_t fmin, float32x4_t fmax)
{
    const float32x4_t pf = vreinterpretq_f32_u32(p);
    const float32x4_t a = vmulq_f32(pf, fmin), b = vmulq_f32(pf, fmax);
    const uint32x4_t g = spr_k(vcgtq_f32(a, b));
    const float32x4_t hi = vbslq_f32(g, a, b), lo = vbslq_f32(g, b, a);
    /* lane 0 the smaller products' sum, lane 1 the larger's: (x + y) + z, as the program adds */
    const float32x2_t x = vzip1_f32(vget_low_f32(lo), vget_low_f32(hi));
    const float32x2_t y = vzip2_f32(vget_low_f32(lo), vget_low_f32(hi));
    const float32x2_t z = vzip1_f32(vget_high_f32(lo), vget_high_f32(hi));
    float32x2_t s = vadd_f32(x, y);
    __asm__("" : "+w"(s));
    s = vadd_f32(s, z);
    __asm__("" : "+w"(s));
    float32x2_t d = vsub_f32(s, vdup_laneq_f32(pf, 3));
    __asm__("" : "+w"(d));
    const uint32x2_t r = vbsl_u32(vcreate_u32(0xFFFFFFFFull), vcgtz_f32(d), vcltz_f32(d));
    return vget_lane_u64(vreinterpret_u64_u32(r), 0);
}

/* ---- 0x4778: the loop over the tree (0x494C-0x4A88) ----
 * stk is r1 + 32 of the function's frame, the pending stack: entry k is the
 * word at stk + 4k (the stack pointer is a multiple of 16 here, so the
 * program's cwx / rotqby pick that word). The count is r13. Every load and
 * store goes to local store when the program's does. *hw: the largest count.
 * Returns r3: 1 the box is in, 0 it is out. */
CULL_I uint32_t cull_walk(uint8_t* ls, uint32_t n, V minw, V maxw, const uint32_t stk, const int slow, const int stats, uint32_t* hw)
{
    const float32x4_t fmin = vreinterpretq_f32_u32(minw), fmax = vreinterpretq_f32_u32(maxw);
    uint32_t cnt = 0;
    for (;;) {
        const V p = spr_ld(ls, n);                                  /* 0x4964 */
        uint64_t x;
        if (CULL_UNLIKELY(slow || cull_maxmag(p) >= CULL_LIM_PLANE)) {
            if (stats) CULL_ST(slow_nodes);
            x = cull_node_slow(p, minw, maxw);
        } else
            x = cull_node_fast(p, fmin, fmax);
        if (stats) CULL_ST(nodes);
        if ((uint32_t)x == 0) {
            if ((x >> 32) != 0) {                                   /* 0x4A0C: behind this plane */
                const uint32_t l = spr_ldk(ls, n + 0x10u, 0);
                n += l << 5;
                if (l) continue;
                if (!cnt) return 0;                                 /* 0x4A20 -> 0x4918 */
                cnt--;                                              /* 0x4A24 */
                const uint32_t a = stk + (cnt << 2);
                n = spr_ldw(ls, a, cnt << 2);
                continue;
            }
            const uint32_t l = spr_ldk(ls, n + 0x10u, 0);           /* 0x4A3C: straddles */
            if (l) {
                const uint32_t a = stk + (cnt << 2);
                const V old = spr_ld(ls, a);                        /* 0x4A6C */
                cnt++;
                if (cnt > *hw) *hw = cnt;
                if (stats) CULL_ST(pushes);
                spr_st(ls, a, spr_insw1(n + (l << 5), old, a));     /* 0x4A74 */
            }
        }
        const uint32_t l2 = spr_ldk(ls, n + 0x10u, 1);              /* 0x494C / 0x4A78 */
        if (!l2) return 1;                                          /* 0x4A84 */
        n += l2 << 5;
    }
}

typedef struct { V p[4]; V minw, maxw; uint32_t n4, stk; } cull_in;

CULL_I uint32_t cull_4778_body(uint8_t* ls, const cull_in* in, const int slow, const int stats, uint32_t* hw)
{
    uint32_t any;
    if (slow) {
        any = cull_first4_slow(in->p, in->minw, in->maxw);
    } else if (CULL_UNLIKELY(vmaxvq_u32(spr_max(spr_max(vshlq_n_u32(in->p[0], 1), vshlq_n_u32(in->p[1], 1)),
                                                spr_max(vshlq_n_u32(in->p[2], 1), vshlq_n_u32(in->p[3], 1)))) >= CULL_LIM_PLANE)) {
        if (stats) CULL_ST(first4_slow);
        any = cull_first4_slow(in->p, in->minw, in->maxw);
    } else
        any = cull_first4_fast(in->p, in->minw, in->maxw);
    if (any) return 0;                                              /* 0x4918 */
    return cull_walk(ls, in->n4, in->minw, in->maxw, in->stk, slow, stats, hw);
}
static __attribute__((noinline, cold)) uint32_t cull_4778_slow(uint8_t* ls, const cull_in* in, int stats, uint32_t* hw)
{
    return cull_4778_body(ls, in, 1, stats, hw);
}

/* 1 and *ret (the address returned to, as the region returns it): done. 0: nothing was touched, run the region.
 *
 * The plain operations are the SPU's when no value reaches FLT_MAX (2^128) and no operand has exponent 255. With
 * |box| < 2^36 (lanes 0-2; lane 3 is 1.0) and |plane| < 2^60 (every lane; tested where the plane is loaded):
 *     plane * box < 2^96, (x + y) + z < 2^98, - plane.w < 2^99.
 * The compares' operands are those results, plane.w and zero. */
CULL_I int cull_4778(spu_context* ctx, uint8_t* ls, uint32_t* ret, const int stats, uint32_t* hw)
{
    cull_in in;
    const uint32_t sp = ctx->gpr[1]._u32[0];
    /* the program picks the pending stack's words with cwd/cwx/rotqby on the stack pointer */
    if (CULL_UNLIKELY(sp & 0xFu)) return 0;
    const uint32_t n0 = ctx->gpr[3]._u32[0], box = ctx->gpr[4]._u32[0];
    /* 0x477C-0x478C: the first plane, its link, the box */
    const uint32_t l0 = spr_ldk(ls, n0 + 0x10u, 1);
    in.p[0] = spr_ld(ls, n0);
    const V bmax = spr_ld(ls, box + 0x10u);
    const V bmin = spr_ld(ls, box);
    /* 0x4794: the back chain of the 288-byte frame. From here on the tree is read as this store left it. */
    spr_st(ls, sp + 0xFFFFFEE0u, spr_v(ctx->gpr[1]));
    const uint32_t n1 = n0 + (l0 << 5);
    in.p[1] = spr_ld(ls, n1);
    const uint32_t n2 = n1 + (spr_ldk(ls, n1 + 0x10u, 1) << 5);
    in.p[2] = spr_ld(ls, n2);
    const uint32_t n3 = n2 + (spr_ldk(ls, n2 + 0x10u, 1) << 5);
    in.p[3] = spr_ld(ls, n3);
    in.n4 = n3 + (spr_ldk(ls, n3 + 0x10u, 1) << 5);
    in.stk = sp - 288u + 32u;
    in.minw = spr_selw(bmin, spr_splat(CULL_ONE), cull_lane3());    /* r55 */
    in.maxw = spr_selw(bmax, spr_splat(CULL_ONE), cull_lane3());    /* r54 */

    uint32_t r3;
    if (CULL_LIKELY(vmaxvq_u32(spr_max(vshlq_n_u32(in.minw, 1), vshlq_n_u32(in.maxw, 1))) < CULL_LIM_BOX))
        r3 = cull_4778_body(ls, &in, 0, stats, hw);
    else { if (stats) CULL_ST(slow4778); r3 = cull_4778_slow(ls, &in, stats, hw); }

    /* 0x4918/0x4A84, 0x491C: r3, r1 back to what it was (it is: every lane - 288 + 288), bi r0 */
    ctx->gpr[3] = spr_u(spr_splat(r3));
    ctx->pc = ctx->gpr[0]._u32[0];
    *ret = (uint32_t)ctx->pc;
    if (stats) { if (r3) CULL_ST(vis); else CULL_ST(culled); }
    return 1;
}

/* ---- 0x7AE0 ---- */
CULL_I uint32_t cull_shl(uint32_t a, uint32_t n) { n &= 0x3Fu; return n > 31u ? 0u : a << n; }
CULL_I int cull_7ae0(spu_context* ctx, uint8_t* ls, uint32_t* ret)
{
    const uint32_t sp = ctx->gpr[1]._u32[0];
    /* the program builds its vectors with cwd on the stack pointer: words 0..3 only when it is a multiple of 16 */
    if (CULL_UNLIKELY(sp & 0xCu)) return 0;
    const uint32_t out = ctx->gpr[3]._u32[0], rec = ctx->gpr[4]._u32[0];
#define CULL_B(k) ((uint32_t)ls[(rec + (k)) & 0x3FFFFu])
#define CULL_S(k) ((uint32_t)(int32_t)(int8_t)ls[(rec + (k)) & 0x3FFFFu])
    const uint32_t sc = CULL_B(0), se = CULL_B(4);
    const uint32_t cz = cull_shl(CULL_S(3), sc), ez = cull_shl(CULL_B(7), se);
    const V ci = spr_c(cull_shl(CULL_S(1), sc), cull_shl(CULL_S(2), sc), cz, cz);     /* r39, r36, r27 */
    const V ei = spr_c(cull_shl(CULL_B(5), se), cull_shl(CULL_B(6), se), ez, ez);     /* r38, r28, r24 */
#undef CULL_B
#undef CULL_S
    const V c = spr_k(spr_csflt(ci, 155)), e = spr_k(spr_csflt(ei, 155));               /* r7, r2 */
    const V hi = spr_canon(spr_r_fa(c, e));
    const V lo = spr_canon(spr_r_fs(c, e));
    spr_st(ls, out + 0x10u, hi);
    spr_st(ls, out, lo);
    ctx->gpr[63] = spr_u(spr_splat(3u));        /* il r63, 3: the one register the region writes back */
    ctx->pc = ctx->gpr[0]._u32[0];
    *ret = (uint32_t)ctx->pc;
    return 1;
}

/* ---- capture: real inputs for the host test's replay ---- */
#define CULL_CAP_MAGIC 0x314C4C5543314649ull     /* "IF1CULL1" */
static __attribute__((cold, noinline)) void cull_capture(const spu_context* ctx, const uint8_t* ls, uint32_t fn)
{
    static uint32_t lock;
    while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE)) { }
    if (s_cull_cap && s_cull_st.captured < s_cull_cap_max) {
        const uint64_t head[2] = { CULL_CAP_MAGIC, fn };
        fwrite(head, 8, 2, s_cull_cap);
        fwrite(ctx->gpr, sizeof(u128), 128, s_cull_cap);
        fwrite(ls, 1, 0x40000, s_cull_cap);
        if (++s_cull_st.captured == s_cull_cap_max) {
            fclose(s_cull_cap);
            s_cull_cap = NULL;
            fprintf(stderr, "[cull hle] capture: %u records written, done\n", s_cull_cap_max);
        } else if ((s_cull_st.captured & 15u) == 0) fflush(s_cull_cap);
    }
    __atomic_store_n(&lock, 0, __ATOMIC_RELEASE);
}

/* ---- check: the host code and the region on the same input ---- */
#define CULL_WLO 0x120u         /* below r1: 0x4778's frame, its back chain at r1 - 288 */
#define CULL_WHI 0x300u         /* above: the pending stack is at r1 - 256 + 4k; 256 entries end at r1 + 0x300 */
#define CULL_HW_MAX ((CULL_WHI + 0x100u) / 4u)
static __attribute__((cold, noinline)) void cull_fail(const char* fn, const char* what, spu_context* ctx, const u128* gpr_in,
                                                      const uint8_t* ls_in, uint32_t a, uint32_t b)
{
    const uint64_t k = __atomic_fetch_add(&s_cull_st.mismatch, 1, __ATOMIC_RELAXED);
    if (k < 16)
        fprintf(stderr, "[cull hle] MISMATCH in %s: %s (host 0x%08X, region 0x%08X) img=%d r0=0x%X r1=0x%X r3=0x%X r4=0x%X\n",
                fn, what, a, b, ctx->image_id, gpr_in[0]._u32[0], gpr_in[1]._u32[0], gpr_in[3]._u32[0], gpr_in[4]._u32[0]);
    if (k == 0 && s_cull_dump && ls_in) {
        FILE* f = fopen(s_cull_dump, "wb");
        if (f) {
            const uint64_t head[2] = { CULL_CAP_MAGIC, fn[2] == '4' ? 0x4778u : 0x7AE0u };
            fwrite(head, 8, 2, f); fwrite(gpr_in, sizeof(u128), 128, f); fwrite(ls_in, 1, 0x40000, f); fclose(f);
        }
    }
    if (s_cull_abort) { cull_stats_print("mismatch"); abort(); }
}

static __attribute__((noinline)) uint32_t cull_check(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_region_fn lifted, const int is4778)
{
    static _Thread_local uint8_t* t_full[2];
    const char* fn = is4778 ? "0x4778" : "0x7AE0";
    u128 gpr_in[128], gpr_n[128];
    memcpy(gpr_in, ctx->gpr, sizeof gpr_in);
    if ((sprn_fpcr() & 0x1C00000u) != 0x1C00000u)       /* RMode toward zero, FZ */
        cull_fail(fn, "FPCR is not round toward zero with flush to zero", ctx, gpr_in, NULL, (uint32_t)sprn_fpcr(), 0x1C00000u);
    const uint32_t sp = ctx->gpr[1]._u32[0], out = ctx->gpr[3]._u32[0];
    uint32_t wlo, wn;
    if (is4778) { wlo = sp - CULL_WLO; wn = CULL_WLO + CULL_WHI; }
    else { wlo = out & 0x3FFF0u; wn = 0x20u; }
    const uint64_t k = __atomic_fetch_add(&s_cull_st.checked, 1, __ATOMIC_RELAXED);
    const int full = (s_cull_full_every && k % s_cull_full_every == 0) ||
                     wlo > 0x40000u || wlo + wn > 0x40000u || (is4778 && sp < CULL_WLO);   /* a window that wraps: all of it */
    if (full && !t_full[0]) { t_full[0] = malloc(0x40000); t_full[1] = malloc(0x40000); }
    uint8_t w0[CULL_WLO + CULL_WHI], w1[CULL_WLO + CULL_WHI];
    const uint32_t pc_in = (uint32_t)ctx->pc;
    if (full) memcpy(t_full[0], ls, 0x40000); else memcpy(w0, ls + wlo, wn);

    uint32_t ret_n = 0, hw = 0;
    const int done = is4778 ? cull_4778(ctx, ls, &ret_n, 1, &hw) : cull_7ae0(ctx, ls, &ret_n);
    if (is4778) { CULL_ST(calls4778); if (done) CULL_ST(native4778); else CULL_ST(bail4778); }
    else { CULL_ST(calls7ae0); if (done) CULL_ST(native7ae0); else CULL_ST(bail7ae0); }
    /* a refusal must have touched nothing */
    if (!done) {
        if (memcmp(gpr_in, ctx->gpr, sizeof gpr_in) || (full ? memcmp(t_full[0], ls, 0x40000) : memcmp(w0, ls + wlo, wn)))
            cull_fail(fn, "the host code refused after writing", ctx, gpr_in, full ? t_full[0] : NULL, 0, 0);
        return lifted(ctx, ls, csr);
    }
    memcpy(gpr_n, ctx->gpr, sizeof gpr_n);
    const uint32_t pc_n = (uint32_t)ctx->pc;
    /* the host result aside, the input back */
    if (full) { memcpy(t_full[1], ls, 0x40000); memcpy(ls, t_full[0], 0x40000); }
    else {
        if (hw > CULL_HW_MAX) {
            /* pending entries past the window: they cannot be put back, and the region is about to write the same
             * words before it reads them. Counted, not compared. */
            CULL_ST(skipped);
            memcpy(ls + wlo, w0, wn);
            memcpy(ctx->gpr, gpr_in, sizeof gpr_in);
            ctx->pc = pc_in;
            return lifted(ctx, ls, csr);
        }
        memcpy(w1, ls + wlo, wn); memcpy(ls + wlo, w0, wn);
    }
    memcpy(ctx->gpr, gpr_in, sizeof gpr_in);
    ctx->pc = pc_in;

    const uint32_t ret_l = lifted(ctx, ls, csr);
    if (ret_l != ret_n) cull_fail(fn, "return address", ctx, gpr_in, full ? t_full[0] : NULL, ret_n, ret_l);
    if ((uint32_t)ctx->pc != pc_n) cull_fail(fn, "pc", ctx, gpr_in, full ? t_full[0] : NULL, pc_n, (uint32_t)ctx->pc);
    /* 0x4778: every register but its scratch (r2, r4-r79). 0x7AE0: every register. */
    for (int i = 0; i < 128; i++) {
        if (is4778 && (i == 2 || (i >= 4 && i < 80))) continue;
        if (memcmp(&gpr_n[i], &ctx->gpr[i], 16)) {
            char what[24];
            snprintf(what, sizeof what, "r%d", i);
            cull_fail(fn, what, ctx, gpr_in, full ? t_full[0] : NULL, gpr_n[i]._u32[0], ctx->gpr[i]._u32[0]);
            break;
        }
    }
    if (full) {
        CULL_ST(checked_full);
        if (memcmp(t_full[1], ls, 0x40000)) {
            uint32_t a = 0;
            while (t_full[1][a] == ls[a]) a++;
            cull_fail(fn, "local store, first byte that differs at", ctx, gpr_in, t_full[0], a, a);
        }
    } else if (memcmp(w1, ls + wlo, wn)) {
        uint32_t a = 0;
        while (w1[a] == ls[wlo + a]) a++;
        cull_fail(fn, "stack window, first byte that differs at", ctx, gpr_in, NULL, wlo + a, wlo + a);
    }
    if ((k & 0xFFFFFu) == 0xFFFFFu) cull_stats_print("check");
    return ret_l;
}

/* everything but plain "on": off, check, stats, and the capture in front of any of them */
static __attribute__((noinline)) uint32_t cull_other(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_region_fn lifted, int mode, const int is4778)
{
    if (mode & CULL_CAPTURE) {
        static uint32_t n[2];
        const uint32_t k = __atomic_fetch_add(&n[is4778], 1, __ATOMIC_RELAXED);
        if (k % s_cull_cap_every == 0 && s_cull_cap) cull_capture(ctx, ls, is4778 ? 0x4778u : 0x7AE0u);
        mode &= CULL_MODE_MASK;
    }
    uint32_t ret, hw = 0;
    if (mode == CULL_OFF) return lifted(ctx, ls, csr);
    if (mode == CULL_CHECK) return cull_check(ctx, ls, csr, lifted, is4778);
    if (mode == CULL_ON) {
        if (is4778 ? cull_4778(ctx, ls, &ret, 0, &hw) : cull_7ae0(ctx, ls, &ret)) return ret;
        return lifted(ctx, ls, csr);
    }
    if (is4778) {
        const uint64_t k = __atomic_fetch_add(&s_cull_st.calls4778, 1, __ATOMIC_RELAXED);
        if ((k & 0xFFFFFu) == 0xFFFFFu) cull_stats_print("stats");
        if (cull_4778(ctx, ls, &ret, 1, &hw)) { CULL_ST(native4778); return ret; }
        CULL_ST(bail4778);
    } else {
        CULL_ST(calls7ae0);
        if (cull_7ae0(ctx, ls, &ret)) { CULL_ST(native7ae0); return ret; }
        CULL_ST(bail7ae0);
    }
    return lifted(ctx, ls, csr);
}

CULL_I uint32_t inf1_spu_hle_cull_4778(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_region_fn lifted)
{
    const int mode = cull_mode();
    if (CULL_LIKELY(mode == CULL_OFF)) return lifted(ctx, ls, csr);
    if (CULL_LIKELY(mode == CULL_ON)) {
        uint32_t ret, hw = 0;
        if (CULL_LIKELY(cull_4778(ctx, ls, &ret, 0, &hw))) return ret;
        return lifted(ctx, ls, csr);
    }
    return cull_other(ctx, ls, csr, lifted, mode, 1);
}

CULL_I uint32_t inf1_spu_hle_cull_7ae0(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_region_fn lifted)
{
    const int mode = cull_mode();
    if (CULL_LIKELY(mode == CULL_OFF)) return lifted(ctx, ls, csr);
    if (CULL_LIKELY(mode == CULL_ON)) {
        uint32_t ret;
        if (CULL_LIKELY(cull_7ae0(ctx, ls, &ret))) return ret;
        return lifted(ctx, ls, csr);
    }
    return cull_other(ctx, ls, csr, lifted, mode, 0);
}

#else  /* no regions on this host: the region is the only code */

static inline uint32_t inf1_spu_hle_cull_4778(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_region_fn lifted) { return lifted(ctx, ls, csr); }
static inline uint32_t inf1_spu_hle_cull_7ae0(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_region_fn lifted) { return lifted(ctx, ls, csr); }
void inf1_spu_hle_cull_set_mode(int m) { (void)m; }
uint64_t inf1_spu_hle_cull_mismatches(void) { return 0; }

#endif

#endif /* INF1_SPU_HLE_CULL_H */
