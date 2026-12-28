/*
 * spu_hle_edge.h -- the triangle loop of SPU job jobmod_2e6aac472eee (Edge
 * geometry) in host code.
 *
 * Not a translation unit of its own: tools/apply_spu_regions.py (NATIVE)
 * includes it into spu/jobmod_2e6aac472eee_ec2c0/spu_regions.c, in front of
 * the region it stands in for, so it is compiled with the regions' own flags
 * (-O2 -frounding-math -ffp-contract=off, SPU_REGIONS_NEON) in every build
 * and needs nothing in any CMakeLists. The tool only does that when the job
 * module's bytes are the ones this was written from (sha1).
 *
 * The job's triangle culling is three pieces of hand-written SPU assembly
 * that jump to each other with the whole register file as their state:
 *
 *   0xF400   set-up, then a loop that takes four vertices a turn through the
 *            matrix to the screen (16 bytes a vertex at r8), then a jump to
 *   0xF8B8   the triangle loop (0xFB08 is its twin for the other winding,
 *            which the game's scenes do not use): four triangles a turn (two
 *            quadwords of four 16-bit indices each, read at r3), their
 *            twelve vertices looked up, bounds and area tested, and the
 *            triangles that stay written back at r3, packed, in place. Then
 *            an epilogue (0xFDE0) that takes r80-r97 back from the frame,
 *            writes the count and leaves through r0 or to 0xFED8.
 *
 * 0xF8B8's loop is what this file computes (3.4% of all CPU samples of the
 * profile it was chosen from; 0xF400's own loop is 1.7%). It is NOT a leaf
 * with a calling convention: it is a software pipeline over 47 registers,
 * entered with values in flight and left with values in flight. So nothing
 * is dropped and nothing is argued dead:
 *
 *   The loop's head IS the function's entry (0xF8B8 falls into 0xF8C0, the
 *   branch target). The host code runs turns of the loop for as long as the
 *   turn is not the last one (r80 != 0) and then calls the region, which
 *   reads its registers from the context as it always does, runs the last
 *   turn, the epilogue and the jump. After k host turns the context holds
 *   exactly what the region's locals hold after k turns: every register the
 *   loop carries is written back (r0, r2, r23, r24, r30, r31, r34, r36, r38,
 *   r39, r41, r44, r49, r51-r56, r58, r59, r61, r62, r80-r97; all of them
 *   are registers the region itself writes on its way out), the registers
 *   the loop only reads are not touched, and the registers the loop only
 *   writes (r47, r63-r73) are written by the region's last turn.
 *
 * What "the same" means here: all 128 registers, pc, and every byte of local
 * store are what the region leaves, on any input. No register is left to a
 * liveness argument (tools/edge_hle/README.md has the sets).
 *
 * A turn is the region's own operations in the region's own order (every
 * load before the turn's four stores, as there), with what the region cannot
 * know made cheap:
 *   - the shuffle masks r6, r7, r13-r15, r17, r18, r28, r29, r32, r40, r57
 *     are constants 0xF400 sets. They are tested on entry (any other value:
 *     the region runs, from the first turn); then a shufb by one of them is
 *     a word shuffle or one TBL, not the general form;
 *   - the twelve vertex addresses come from the two index quadwords as
 *     integers, not through quadword shifts and rotates;
 *   - r33, the count of a quadword shift, is 0 or 16 or more (else: the
 *     region runs);
 *   - a compare is one FCMGT (with -frounding-math the compiler makes four
 *     scalar compares of the regions' vector compare).
 *
 * Arithmetic: the regions' model (runtime/spu/spu_region.h). FPCR is round
 * toward zero with flush to zero while a region runs. The plain operations
 * are the SPU's unless a result reaches FLT_MAX or a compare's operand has
 * exponent 255: the region tests that per turn and computes the turn again
 * with the exact forms (spr_r_*). The host code makes the same test, before
 * the turn has stored anything, and then computes that one turn with every
 * operation the exact form ("slow" turns; the caller's leftovers in r81,
 * r82, r90-r94 make the first turn or two of a call such a turn now and
 * then). An exact form is the plain operation wherever that is in range, so
 * this is what the region's second computation gives.
 *
 * Knob: INFAMOUS1_EDGE_HLE
 *     unset, 0, off   the region's own code (DEFAULT)
 *     1, on           host code
 *     check           both on every call: the host code and then the region
 *                     for the last turn, against the region alone, with the
 *                     jump out replaced by a stop; every difference in the
 *                     registers or in local store is counted and the first
 *                     16 printed (INFAMOUS1_EDGE_HLE_ABORT=1: abort at the
 *                     first). Then the region runs for real, so the game
 *                     stays correct.
 *     stats           host code, with counters printed every 2^16 calls and
 *                     at exit: host_turns (slow: of them, by the exact
 *                     forms), last_turn_only (calls with nothing for the
 *                     host code to do), not_consts / not_shift (calls left
 *                     to the region whole)
 *   INFAMOUS1_EDGE_NATIVE (spu_hle_edge_skin.h) turns this on too when
 *                     INFAMOUS1_EDGE_HLE is not set: 1, on, all, a list with
 *                     "cull" or a number with bit 0 = on; check; stats
 *   INFAMOUS1_EDGE_HLE_FULL=<n>   check: every n-th call compares all 256 KB
 *                     of local store instead of the output window (default
 *                     64; 1 = always; 0 = never)
 *   INFAMOUS1_EDGE_HLE_DUMP=<file>   check: the first differing case's input
 *                     (registers + local store) is saved there; implies
 *                     FULL=1
 *   INFAMOUS1_EDGE_HLE_CAPTURE=<file>  any mode: appends real inputs for the
 *                     host test's replay and bench (tools/edge_hle/
 *                     fuzz_main.c): every INFAMOUS1_EDGE_HLE_CAPTURE_EVERY-th
 *                     call (default 499), at most
 *                     INFAMOUS1_EDGE_HLE_CAPTURE_MAX records (default 128;
 *                     258 KB each). The file holds game data: keep it out of
 *                     the repository.
 *
 * AArch64 only. Elsewhere the wrapper calls the region.
 */
#ifndef INF1_SPU_HLE_EDGE_H
#define INF1_SPU_HLE_EDGE_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spu_region.h"

typedef uint32_t (*inf1_edge_region_fn)(spu_context* ctx, uint8_t* ls, uint32_t csr);
/* for the tests: 0 off, 1 on, 2 check, 3 stats */
void inf1_spu_hle_edge_set_mode(int m);
/* for the tests: differences seen by check so far */
uint64_t inf1_spu_hle_edge_mismatches(void);
/* for the tests: turns of the loop the host code has run (check and stats) */
uint64_t inf1_spu_hle_edge_turns(void);
/* for the tests: one turn of the loop, see below */
int inf1_spu_hle_edge_test_turn(spu_context* ctx, uint8_t* ls);
void inf1_spu_hle_edge_set_tap(void (*tap)(spu_context* ctx, uint8_t* ls));

#if SPU_REGIONS_OK && defined(__aarch64__)

#define EDGE_LIKELY(x)   __builtin_expect(!!(x), 1)
#define EDGE_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define EDGE_I static inline __attribute__((always_inline))

/* ---- mode and counters ---- */
enum { EDGE_OFF = 0, EDGE_ON = 1, EDGE_CHECK = 2, EDGE_STATS = 3, EDGE_MODE_MASK = 3, EDGE_CAPTURE = 4 };
static int s_edge_mode = -1;
static uint32_t s_edge_full_every = 64;
static int s_edge_abort;
static const char* s_edge_dump;
static FILE* s_edge_cap;
static uint32_t s_edge_cap_every = 499, s_edge_cap_max = 128;
static struct {
    uint64_t calls, turns, slow_turns, last_only, not_consts, not_shift;
    uint64_t checked, checked_full, skipped, mismatch, captured;
} s_edge_st;
#define EDGE_ST(f) (void)__atomic_fetch_add(&s_edge_st.f, 1, __ATOMIC_RELAXED)
#define EDGE_STN(f, n) (void)__atomic_fetch_add(&s_edge_st.f, (n), __ATOMIC_RELAXED)

static __attribute__((cold, noinline)) void edge_stats_print(const char* why)
{
    fprintf(stderr, "[edge hle] %s: F8B8 calls=%llu host_turns=%llu (slow %llu) last_turn_only=%llu not_consts=%llu not_shift=%llu "
            "| checked=%llu (full LS %llu) skipped=%llu MISMATCH=%llu captured=%llu\n",
            why, (unsigned long long)s_edge_st.calls, (unsigned long long)s_edge_st.turns, (unsigned long long)s_edge_st.slow_turns,
            (unsigned long long)s_edge_st.last_only, (unsigned long long)s_edge_st.not_consts, (unsigned long long)s_edge_st.not_shift,
            (unsigned long long)s_edge_st.checked, (unsigned long long)s_edge_st.checked_full, (unsigned long long)s_edge_st.skipped,
            (unsigned long long)s_edge_st.mismatch, (unsigned long long)s_edge_st.captured);
}
static void edge_stats_atexit(void) { edge_stats_print("exit"); if (s_edge_cap) fflush(s_edge_cap); }

static __attribute__((cold, noinline)) int edge_mode_init(void)
{
    const char* e = getenv("INFAMOUS1_EDGE_HLE");
    int m = EDGE_OFF;
    if (e && *e) {
        if (!strcmp(e, "1") || !strcmp(e, "on")) m = EDGE_ON;
        else if (!strcmp(e, "check") || !strcmp(e, "2")) m = EDGE_CHECK;
        else if (!strcmp(e, "stats") || !strcmp(e, "3")) m = EDGE_STATS;
    } else {
        /* INFAMOUS1_EDGE_NATIVE (spu_hle_edge_skin.h): the switch for every host kernel of this job. It reads here
         * only when INFAMOUS1_EDGE_HLE is not set: 1/on/all, "cull" in a list, or a number with bit 0. */
        const char* n = getenv("INFAMOUS1_EDGE_NATIVE");
        if (n && *n) {
            if (!strcmp(n, "check")) m = EDGE_CHECK;
            else if (!strcmp(n, "stats")) m = EDGE_STATS;
            else if (!strcmp(n, "on") || !strcmp(n, "all")) m = EDGE_ON;
            else if (n[0] >= '0' && n[0] <= '9') m = (strtol(n, NULL, 0) & 1) ? EDGE_ON : EDGE_OFF;
            else if (strstr(n, "cull")) m = EDGE_ON;
        }
    }
    const char* f = getenv("INFAMOUS1_EDGE_HLE_FULL");
    if (f && *f) { const long v = strtol(f, NULL, 0); s_edge_full_every = v > 0 ? (uint32_t)v : 0; }
    const char* a = getenv("INFAMOUS1_EDGE_HLE_ABORT");
    s_edge_abort = a && *a && strcmp(a, "0");
    const char* d = getenv("INFAMOUS1_EDGE_HLE_DUMP");
    if (d && *d) { s_edge_dump = d; s_edge_full_every = 1; }
    const char* c = getenv("INFAMOUS1_EDGE_HLE_CAPTURE");
    if (c && *c) {
        const char* x = getenv("INFAMOUS1_EDGE_HLE_CAPTURE_EVERY");
        if (x && *x) { const long v = strtol(x, NULL, 0); if (v > 0) s_edge_cap_every = (uint32_t)v; }
        x = getenv("INFAMOUS1_EDGE_HLE_CAPTURE_MAX");
        if (x && *x) { const long v = strtol(x, NULL, 0); if (v > 0) s_edge_cap_max = (uint32_t)v; }
        FILE* cap = fopen(c, "ab");
        FILE* none = NULL;
        if (!cap) fprintf(stderr, "[edge hle] cannot open capture file %s\n", c);
        else if (!__atomic_compare_exchange_n(&s_edge_cap, &none, cap, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) fclose(cap);   /* another thread's */
        if (cap) m |= EDGE_CAPTURE;
    }
    int was = -1;
    if (__atomic_compare_exchange_n(&s_edge_mode, &was, m, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        static const char* const names[] = { "off (regions)", "on", "check (host code and regions; the regions' result is kept)",
                                             "on, with counters" };
        fprintf(stderr, "[edge hle] jobmod_2e6aac472eee 0xF8B8: %s%s\n", names[m & EDGE_MODE_MASK],
                (m & EDGE_CAPTURE) ? ", capturing inputs" : "");
        if (m >= EDGE_CHECK) atexit(edge_stats_atexit);
    }
    return s_edge_mode;
}
void inf1_spu_hle_edge_set_mode(int m)
{
    if (s_edge_mode < 0) (void)edge_mode_init();
    __atomic_store_n(&s_edge_mode, (s_edge_mode & EDGE_CAPTURE) | (m & EDGE_MODE_MASK), __ATOMIC_SEQ_CST);
}
uint64_t inf1_spu_hle_edge_mismatches(void) { return __atomic_load_n(&s_edge_st.mismatch, __ATOMIC_RELAXED); }
uint64_t inf1_spu_hle_edge_turns(void) { return __atomic_load_n(&s_edge_st.turns, __ATOMIC_RELAXED); }
EDGE_I int edge_mode(void) { const int m = s_edge_mode; return EDGE_LIKELY(m >= 0) ? m : edge_mode_init(); }

/* ---- small things ---- */
#define EDGE_U8(v)  vreinterpretq_u8_u32(v)
#define EDGE_V(b)   vreinterpretq_u32_u8(b)
/* lqx / stqx: the quadword at a & 0x3FFF0, words big-endian */
EDGE_I V edge_ld(const uint8_t* ls, uint32_t a) { return EDGE_V(vrev32q_u8(vld1q_u8(ls + (a & 0x3FFF0u)))); }
EDGE_I void edge_st(uint8_t* ls, uint32_t a, V v) { vst1q_u8(ls + (a & 0x3FFF0u), vrev32q_u8(EDGE_U8(v))); }
/* shufb by a mask of whole words: lane k of the result is lane ik of {a, b} (0-3 a's, 4-7 b's) */
#define EDGE_SW(a, b, i0, i1, i2, i3) ((V)__builtin_shufflevector((V)(a), (V)(b), i0, i1, i2, i3))
/* shufb by a mask with no byte 0xC0 or above (spu_shufb_lean's form, tests/test_spu_shufb_lean.c): the index of a
 * mask is (mask & 0x9F) ^ 3 per byte, and a mask byte 0x80-0xBF, out of TBL's range, gives 0 */
EDGE_I uint8x16_t edge_ix(V mask) { return veorq_u8(vandq_u8(EDGE_U8(mask), vdupq_n_u8(0x9F)), vdupq_n_u8(3)); }
EDGE_I V edge_tbl(V a, V b, uint8x16_t ix) { uint8x16x2_t t; t.val[0] = EDGE_U8(a); t.val[1] = EDGE_U8(b); return EDGE_V(vqtbl2q_u8(t, ix)); }
/* the single precision operations, their operands through the regions' barrier as the regions' are */
/* EDGE_SELFTEST (the host tests' build): every plain operation of a turn says whether the regions' own rule would
 * have it computed again (a result at FLT_MAX or beyond, a compare's operand with exponent 255); a turn that the
 * range test lets through with one of them said is a difference. */
#ifdef EDGE_SELFTEST
static _Thread_local int t_edge_exact_needed;
EDGE_I V edge_seen(V r) { if (spr_bad_any(spr_mag(r))) t_edge_exact_needed = 1; return r; }
EDGE_I void edge_seen_c(V a, V b) { if (spr_badc_any(spr_max(spr_mag(a), spr_mag(b)))) t_edge_exact_needed = 1; }
#else
#define edge_seen(r) (r)
#define edge_seen_c(a, b) (void)0
#endif
/* plain (slow 0), or checked and exact (the regions' spr_r_*: the plain result unless it is out of range) */
EDGE_I V edge_fa(V a, V b, const int slow)  { a = spr_k(a); b = spr_k(b); return slow ? spr_r_fa(a, b) : edge_seen(spr_fa(a, b)); }
EDGE_I V edge_fs(V a, V b, const int slow)  { a = spr_k(a); b = spr_k(b); return slow ? spr_r_fs(a, b) : edge_seen(spr_fs(a, b)); }
EDGE_I V edge_fma(V a, V b, V c, const int slow)  { a = spr_k(a); b = spr_k(b); c = spr_k(c); return slow ? spr_r_fma(a, b, c) : edge_seen(spr_fma(a, b, c)); }     /* a * b + c */
EDGE_I V edge_fnms(V a, V b, V c, const int slow) { a = spr_k(a); b = spr_k(b); c = spr_k(c); return slow ? spr_r_fnms(a, b, c) : edge_seen(spr_fnms(a, b, c)); }   /* c - a * b */
/* The plain compare is FCMGT, written out: with -frounding-math the compiler makes four scalar compares (FCMPE) of
 * a vector one. The same result for every operand (FZ's reading of a denormal operand as zero included; the two
 * differ in the status flags they raise for a NaN, which nothing reads). */
EDGE_I V edge_fcmgt(V a, V b) { V r; __asm__("fcmgt %0.4s, %1.4s, %2.4s" : "=w"(r) : "w"(a), "w"(b)); return r; }
EDGE_I V edge_fcgt(V a, V b, const int slow) { a = spr_k(a); b = spr_k(b); if (slow) return spr_r_fcgt(a, b); edge_seen_c(a, b); return edge_fcmgt(a, b); }
/* selb by a compare's result */
EDGE_I V edge_sel(V a, V b, V c) { return vbslq_u32(c, b, a); }

/* the masks 0xF400 leaves in the registers (0xF6E0-0xF8B4) */
#define EDGE_K6  spr_c(0x00010203u, 0x10111213u, 0x04050607u, 0x14151617u)
#define EDGE_K7  spr_c(0x00011213u, 0x04051617u, 0x08091A1Bu, 0x0C0D1E1Fu)
#define EDGE_K13 spr_c(0x00000000u, 0x00000000u, 0xFFFFFFFFu, 0xFFFFFFFFu)
#define EDGE_K14 spr_c(0x04050607u, 0x14151617u, 0x00010203u, 0x10111213u)
#define EDGE_K15 spr_c(0x08090A0Bu, 0x18191A1Bu, 0x0C0D0E0Fu, 0x1C1D1E1Fu)
#define EDGE_K17 spr_c(0x0C0D0E0Fu, 0x1C1D1E1Fu, 0x08090A0Bu, 0x18191A1Bu)
#define EDGE_K18 spr_c(0x18191A1Bu, 0x1C1D1E1Fu, 0x00010203u, 0x04050607u)
#define EDGE_K28 spr_c(0x80800010u, 0x80800414u, 0x80800818u, 0x80800C1Cu)
#define EDGE_K29 spr_c(0x10111213u, 0x14151617u, 0x00010203u, 0x04050607u)
#define EDGE_K32 spr_c(0x00108080u, 0x04148080u, 0x08188080u, 0x0C1C8080u)
#define EDGE_K40 spr_c(0x00011000u, 0x04051404u, 0x08091808u, 0x0C0D1C0Cu)
#define EDGE_K57 spr_c(0x00010203u, 0x04050607u, 0x18191A1Bu, 0x1C1D1E1Fu)
/* a shufb by each, as the turn uses them */
#define EDGE_S6(a, b)  EDGE_SW(a, b, 0, 4, 1, 5)
#define EDGE_S14(a, b) EDGE_SW(a, b, 1, 5, 0, 4)
#define EDGE_S15(a, b) EDGE_SW(a, b, 2, 6, 3, 7)
#define EDGE_S17(a, b) EDGE_SW(a, b, 3, 7, 2, 6)
#define EDGE_S18(a, b) EDGE_SW(a, b, 6, 7, 0, 1)
#define EDGE_S57(a, b) EDGE_SW(a, b, 0, 1, 6, 7)
#define EDGE_B13(a, b) EDGE_SW(a, b, 0, 1, 6, 7)     /* selb(a, b, r13) */

#define EDGE_R(n) spr_v(ctx->gpr[n])
#define EDGE_W(n) (ctx->gpr[n]._u32[0])

enum { EDGE_WHY_LAST = 0, EDGE_WHY_CONSTS = 1, EDGE_WHY_SHIFT = 2, EDGE_WHY_RANGE = 3, EDGE_WHY_SELFTEST = 4 };

/* ---- 0xF8B8: turns of the loop 0xF8C0-0xFAFC ----
 * Runs turns from the state in the context for as long as the turn is not the last (r80 != 0), and leaves the state
 * in the context: the region carries on from there. Returns the turns run; *why says what stopped it. The t-numbers
 * are the region's (spu_regions.c).
 * slow 0: the plain operations, until a turn has a value out of their range (EDGE_WHY_RANGE; nothing of that turn
 * is stored). slow 1: that one turn, every operation the checked one: what the region's second computation of a
 * turn gives, since a checked operation is the plain one wherever the plain one is in range. */
EDGE_I uint32_t edge_turns(spu_context* ctx, uint8_t* ls, uint32_t* why, const int slow, const uint32_t max, const int last_too)
{
    *why = EDGE_WHY_LAST;
    if (!last_too && EDGE_W(80) == 0u) return 0;
    {
        V d = veorq_u32(EDGE_R(6), EDGE_K6);
        d = vorrq_u32(d, veorq_u32(EDGE_R(7), EDGE_K7));
        d = vorrq_u32(d, veorq_u32(EDGE_R(13), EDGE_K13));
        d = vorrq_u32(d, veorq_u32(EDGE_R(14), EDGE_K14));
        d = vorrq_u32(d, veorq_u32(EDGE_R(15), EDGE_K15));
        d = vorrq_u32(d, veorq_u32(EDGE_R(17), EDGE_K17));
        d = vorrq_u32(d, veorq_u32(EDGE_R(18), EDGE_K18));
        d = vorrq_u32(d, veorq_u32(EDGE_R(28), EDGE_K28));
        d = vorrq_u32(d, veorq_u32(EDGE_R(29), EDGE_K29));
        d = vorrq_u32(d, veorq_u32(EDGE_R(32), EDGE_K32));
        d = vorrq_u32(d, veorq_u32(EDGE_R(40), EDGE_K40));
        d = vorrq_u32(d, veorq_u32(EDGE_R(57), EDGE_K57));
        if (EDGE_UNLIKELY(vmaxvq_u32(d) != 0u)) { *why = EDGE_WHY_CONSTS; return 0; }
    }
    /* shlqby t25 by r33: nothing left from 16 up, t25 itself at 0 */
    const uint32_t sh33 = EDGE_W(33) & 0x1Fu;
    if (EDGE_UNLIKELY(sh33 - 1u < 15u)) { *why = EDGE_WHY_SHIFT; return 0; }
    const V keep33 = spr_splat(sh33 ? 0u : 0xFFFFFFFFu);

    const uint8x16_t ix7 = edge_ix(EDGE_K7), ix28 = edge_ix(EDGE_K28), ix32 = edge_ix(EDGE_K32), ix40 = edge_ix(EDGE_K40);
    /* rotqby r29 by n, as a TBL index: the 16 of them */
    uint8x16_t ix29[16];
    for (uint32_t n = 0; n < 16; n++) ix29[n] = edge_ix(spr_rotqby_n(EDGE_K29, n));

    /* what the loop only reads */
    const V r5 = EDGE_R(5), r22 = EDGE_R(22), r25 = EDGE_R(25), r26 = EDGE_R(26), r35 = EDGE_R(35), r37 = EDGE_R(37);
    const V r43 = EDGE_R(43), r48 = EDGE_R(48), r50 = EDGE_R(50), r60 = EDGE_R(60);
    const uint32_t s3 = EDGE_W(3), s8 = EDGE_W(8), s42 = EDGE_W(42), s45 = EDGE_W(45);
    /* what it carries */
    V r0 = EDGE_R(0), r2 = EDGE_R(2), r23 = EDGE_R(23), r24 = EDGE_R(24), r30 = EDGE_R(30), r31 = EDGE_R(31);
    V r34 = EDGE_R(34), r36 = EDGE_R(36), r38 = EDGE_R(38), r39 = EDGE_R(39), r41 = EDGE_R(41), r44 = EDGE_R(44);
    V r49 = EDGE_R(49), r51 = EDGE_R(51), r52 = EDGE_R(52), r53 = EDGE_R(53), r54 = EDGE_R(54), r55 = EDGE_R(55);
    V r56 = EDGE_R(56), r58 = EDGE_R(58), r59 = EDGE_R(59), r61 = EDGE_R(61), r62 = EDGE_R(62);
    V r80 = EDGE_R(80), r81 = EDGE_R(81), r82 = EDGE_R(82), r83 = EDGE_R(83), r84 = EDGE_R(84), r85 = EDGE_R(85);
    V r86 = EDGE_R(86), r87 = EDGE_R(87), r88 = EDGE_R(88), r89 = EDGE_R(89), r90 = EDGE_R(90), r91 = EDGE_R(91);
    V r92 = EDGE_R(92), r93 = EDGE_R(93), r94 = EDGE_R(94), r95 = EDGE_R(95), r96 = EDGE_R(96), r97 = EDGE_R(97);

    uint32_t turns = 0;
    while ((last_too || spr_w0(r80) != 0u) && turns < max) {
#ifdef EDGE_SELFTEST
        t_edge_exact_needed = 0;
#endif
        const V t1 = edge_fnms(r90, r93, r94, slow);
        const uint32_t t2 = spr_w0(r24);
        const V t4 = spr_ceqi(r80, 0);
        const V t5 = vextq_u32(r44, r44, 2);
        const V t6 = spr_selb(r49, r53, r87);
        const V t7 = spr_selb(r81, r23, r36);
        const V t8 = edge_fcgt(r51, r30, slow);
        const V t9 = edge_tbl(r52, r44, ix29[t2 & 15u]);
        const uint32_t t10 = spr_w0(r41);
        const V t12 = edge_fma(r92, r91, t1, slow);
        const V t14 = edge_fcgt(r82, r31, slow);
        const V t15 = edge_tbl(r58, r61, ix32);
        const V t16 = edge_sel(r51, r30, t8);
        const V t17 = edge_tbl(r56, r39, ix32);
        const V t18 = edge_sel(r82, r31, t14);
        const V t19 = spr_ai(r41, 32);
        const V t20 = edge_tbl(r88, r89, ix28);
        const V t21 = edge_fcgt(r51, t6, slow);
        /* the two index quadwords: t22 (and t23, it shifted left 4 bits as one number), t27 (and t28, its halfwords
         * shifted left 4). Only words of t23 and t28 are used, each as a vertex's offset: as integers */
        const uint8_t* const p22 = ls + ((t10 + s45) & 0x3FFF0u);
        const uint8_t* const p27 = ls + ((t10 + s42) & 0x3FFF0u);
        const V t22 = EDGE_V(vrev32q_u8(vld1q_u8(p22)));
        const V t27 = EDGE_V(vrev32q_u8(vld1q_u8(p27)));
        uint64_t h22, l22, h27, l27;
        memcpy(&h22, p22, 8); memcpy(&l22, p22 + 8, 8); memcpy(&h27, p27, 8); memcpy(&l27, p27 + 8, 8);
        h22 = __builtin_bswap64(h22); l22 = __builtin_bswap64(l22);
        const uint64_t h23 = h22 << 4 | l22 >> 60, l23 = l22 << 4;
        const uint64_t h28 = (__builtin_bswap64(h27) << 4) & 0xFFF0FFF0FFF0FFF0ull, l28 = (__builtin_bswap64(l27) << 4) & 0xFFF0FFF0FFF0FFF0ull;
        const uint32_t a23 = (uint32_t)(h23 >> 32), c23 = (uint32_t)(l23 >> 32);      /* words 0 and 2 */
        const uint32_t a28 = (uint32_t)(h28 >> 32), c28 = (uint32_t)(l28 >> 32);
        const V t24 = spr_canon(t12);
        const V t25 = spr_xor(t24, r37);
        const V t26 = edge_tbl(t15, r62, ix40);
        const V t29 = vextq_u32(r34, r34, 2);
        const V t30 = spr_ceq(r94, t24);
        const V t32 = spr_and(t25, keep33);
        const V t36 = spr_orc(t30, r95);
        const V t40 = EDGE_B13(r83, r84);
        const V t43 = EDGE_B13(r54, r55);
        const V t46 = edge_fcgt(r82, t7, slow);
        const V t48 = EDGE_B13(r85, r86);
        const V t49 = edge_tbl(t17, t20, ix7);
        const V t50 = edge_sel(t6, r51, t21);
        const V t51 = edge_tbl(t36, t32, ix32);
        const V t52 = edge_sel(t7, r82, t46);
        const V t54 = spr_ceqi(t26, -1);
        const V t57 = edge_fa(t50, r5, slow);
        const V t60 = edge_fa(t52, r5, slow);
        const V t61 = edge_tbl(t54, r2, ix28);
        const V t62 = edge_fcgt(t16, r50, slow);
        const V t65 = edge_fs(r49, r53, slow);
        const V t68 = edge_fs(r51, r53, slow);
        const V t70 = edge_fs(r81, r23, slow);
        const V t71 = edge_tbl(t51, t61, ix7);
        const V t72 = spr_ai(t26, -1);
        const V t74 = edge_fs(r82, r23, slow);
        const V t77 = vcgtq_u32(t72, vdupq_n_u32(0xFFFFFFFDu));
        const V t79 = spr_canon(t65);
        const V t80 = spr_andc(t79, r22);
        const V t82 = spr_or(t77, r25);
        const V t85 = spr_canon(t68);
        const V t86 = spr_andc(t85, r22);
        const V t89 = spr_and(t82, t71);
        const V t92 = spr_canon(t70);
        const V t93 = spr_andc(t92, r22);
        const V t96 = spr_or(t89, t49);
        const V t100 = spr_canon(t74);
        const V t101 = spr_andc(t100, r22);
        const V t105 = spr_and(t96, vdupq_n_u32(0x80808080u));
        const V t107 = edge_fa(t86, t80, slow);
        const V t109 = spr_ceqi(t105, 0);
        const V t113 = spr_and(t4, r43);
        const V t117 = edge_fa(t101, t93, slow);
        const V t119 = spr_andc(t109, t113);
        const V t121 = spr_and(r97, r96);
        const V t123 = spr_andi(t119, 8);
        const V t127 = edge_fcgt(t18, r48, slow);
        const V t129 = spr_a(t123, r24);
        const V t131 = spr_cflts(t18, 172);
        const V t133 = spr_canon(t57);
        const V t134 = spr_cflts(t133, 172);
        const V t138 = spr_canon(t60);
        const V t139 = spr_cflts(t138, 172);
        /* the twelve vertices, in the region's order of loads */
        const V t97  = edge_ld(ls, a28 + s8);
        const V t98  = edge_ld(ls, c28 + s8);
        const V t99  = EDGE_S6(t97, t98);
        const V t102 = edge_ld(ls, a23 + s8);
        const V t103 = edge_ld(ls, c23 + s8);
        const V t104 = EDGE_S17(t102, t103);
        const V t106 = EDGE_S15(t97, t98);
        const V t108 = EDGE_S14(t102, t103);
        const V t110 = edge_ld(ls, (a28 >> 16) + s8);
        const V t111 = edge_ld(ls, (c28 >> 16) + s8);
        const V t112 = EDGE_S6(t110, t111);
        const V t114 = edge_ld(ls, (a23 >> 16) + s8);
        const V t115 = edge_ld(ls, (c23 >> 16) + s8);
        const V t116 = EDGE_S17(t114, t115);
        const V t118 = EDGE_S15(t110, t111);
        const V t120 = EDGE_S18(t108, t99);
        const V t122 = EDGE_S14(t114, t115);
        const V t124 = edge_ld(ls, (uint32_t)(h28 >> 16) + s8);
        const V t125 = edge_ld(ls, (uint32_t)(l28 >> 16) + s8);
        const V t126 = EDGE_S6(t124, t125);
        const V t128 = EDGE_S15(t124, t125);
        const V t135 = edge_ld(ls, (uint32_t)(h23 >> 16) + s8);
        const V t136 = edge_ld(ls, (uint32_t)(l23 >> 16) + s8);
        const V t137 = EDGE_S14(t135, t136);
        const V t130 = vextq_u32(t123, t123, 1);
        const V t132 = vextq_u32(t123, t123, 2);
        const V t143 = vextq_u32(t123, t123, 3);
        const uint32_t t140 = spr_w0(t129);
        const V t142 = spr_a(t130, t129);
        const V t144 = spr_cflts(t16, 172);
        const V t145 = EDGE_S17(t135, t136);
        const V t146 = spr_a(t132, t142);
        const V t147 = EDGE_S57(t99, t108);
        const V t148 = EDGE_B13(t112, t122);
        const V t149 = edge_tbl(t9, t5, ix29[t140 & 15u]);
        const V t150 = EDGE_B13(t126, t137);
        const uint32_t t151 = spr_w0(t142);
        const V t153 = edge_fa(t117, t107, slow);
        const V t154 = EDGE_S18(t122, t112);
        const V t155 = spr_and(t134, r60);
        const V t156 = EDGE_S18(t137, t126);
        const V t157 = spr_and(t139, r60);
        const uint32_t t158 = spr_w0(t146);
        const V t160 = spr_sf(t155, t144);
        const V t161 = edge_tbl(t149, r34, ix29[t151 & 15u]);
        const V t162 = spr_sf(t157, t131);
        const V t163 = EDGE_S18(t104, t106);
        const V t164 = spr_and(t121, r0);
        const V t165 = EDGE_S18(t116, t118);
        const V t166 = spr_and(t160, t162);
        const V t167 = EDGE_S18(t145, t128);
        const V t168 = edge_fma(t153, r26, r35, slow);
        const V t169 = edge_tbl(t161, t29, ix29[t158 & 15u]);
        const V t170 = edge_fcgt(t148, t147, slow);
        const V t171 = spr_a(t146, t143);
        const V t172 = edge_fcgt(t154, t120, slow);
        const V t173 = edge_sel(t148, t147, t170);
        const V t174 = edge_sel(t154, t120, t172);
        /* The region's two tests, as one and before anything is stored: a result at FLT_MAX or beyond, or a
         * compare's operand with exponent 255, and the region computes the turn again with the exact forms.
         * Here the turn is the region's from its start. */
        if (!slow) {
            V m = spr_max(spr_mag(t1), spr_mag(t12));
            m = spr_max(m, spr_max(spr_mag(t57), spr_mag(t60)));
            m = spr_max(m, spr_max(spr_mag(t65), spr_mag(t68)));
            m = spr_max(m, spr_max(spr_mag(t70), spr_mag(t74)));
            m = spr_max(m, spr_max(spr_mag(t107), spr_mag(t117)));
            m = spr_max(m, spr_max(spr_mag(t153), spr_mag(t168)));
            V c = spr_max(spr_mag(r51), spr_mag(r30));
            c = spr_max(c, spr_max(spr_mag(r82), spr_mag(r31)));
            c = spr_max(c, spr_max(spr_mag(t6), spr_mag(t7)));
            c = spr_max(c, spr_max(spr_mag(t16), spr_mag(r50)));
            c = spr_max(c, spr_max(spr_mag(t18), spr_mag(r48)));
            c = spr_max(c, spr_max(spr_mag(t148), spr_mag(t147)));
            c = spr_max(c, spr_max(spr_mag(t154), spr_mag(t120)));
            if (EDGE_UNLIKELY(vmaxvq_u32(m) >= SPR_LIM || vmaxvq_u32(c) >= 0xFF000000u)) { *why = EDGE_WHY_RANGE; break; }
#ifdef EDGE_SELFTEST
            if (t_edge_exact_needed) { *why = EDGE_WHY_SELFTEST; break; }
#endif
        }
        edge_st(ls, t2 + s3, t9);
        edge_st(ls, t140 + s3, t149);
        edge_st(ls, t151 + s3, t161);
        edge_st(ls, t158 + s3, t169);
        const V t178 = spr_canon(t168);
        {
            const V n34 = r59, n44 = r38, n80 = r41;
            r0 = t167;  r2 = t164;  r23 = t154; r24 = t171; r30 = t173; r31 = t174;
            r34 = n34;  r36 = t172; r38 = t27;  r39 = t138; r41 = t19;  r44 = n44;
            r49 = t147; r51 = t150; r52 = t169; r53 = t148; r54 = t106; r55 = t104;
            r56 = t133; r58 = t40;  r59 = t22;  r61 = t43;  r62 = t48;
            r80 = n80;  r81 = t120; r82 = t156; r83 = t118; r84 = t116; r85 = t128;
            r86 = t145; r87 = t170; r88 = t62;  r89 = t127; r90 = t79;  r91 = t92;
            r92 = t85;  r93 = t100; r94 = t178; r95 = t166; r96 = t165; r97 = t163;
        }
        turns++;
    }
    if (turns) {
#define EDGE_P(n, v) ctx->gpr[n] = spr_u(v)
        EDGE_P(0, r0);   EDGE_P(2, r2);   EDGE_P(23, r23); EDGE_P(24, r24); EDGE_P(30, r30); EDGE_P(31, r31);
        EDGE_P(34, r34); EDGE_P(36, r36); EDGE_P(38, r38); EDGE_P(39, r39); EDGE_P(41, r41); EDGE_P(44, r44);
        EDGE_P(49, r49); EDGE_P(51, r51); EDGE_P(52, r52); EDGE_P(53, r53); EDGE_P(54, r54); EDGE_P(55, r55);
        EDGE_P(56, r56); EDGE_P(58, r58); EDGE_P(59, r59); EDGE_P(61, r61); EDGE_P(62, r62);
        EDGE_P(80, r80); EDGE_P(81, r81); EDGE_P(82, r82); EDGE_P(83, r83); EDGE_P(84, r84); EDGE_P(85, r85);
        EDGE_P(86, r86); EDGE_P(87, r87); EDGE_P(88, r88); EDGE_P(89, r89); EDGE_P(90, r90); EDGE_P(91, r91);
        EDGE_P(92, r92); EDGE_P(93, r93); EDGE_P(94, r94); EDGE_P(95, r95); EDGE_P(96, r96); EDGE_P(97, r97);
#undef EDGE_P
    }
    return turns;
}
static __attribute__((noinline, cold)) uint32_t edge_turn_slow(spu_context* ctx, uint8_t* ls, uint32_t* why) { return edge_turns(ctx, ls, why, 1, 1, 0); }
/* every turn but the last. *slow: the turns that took the checked operations */
static __attribute__((noinline)) uint32_t edge_f8b8_run(spu_context* ctx, uint8_t* ls, uint32_t* why, uint32_t* slow)
{
    uint32_t turns = 0;
    *slow = 0;
    for (;;) {
        turns += edge_turns(ctx, ls, why, 0, 0xFFFFFFFFu, 0);
        if (EDGE_LIKELY(*why != EDGE_WHY_RANGE)) return turns;
        const uint32_t n = edge_turn_slow(ctx, ls, why);
        if (!n) return turns;
        turns += n;
        *slow += n;
    }
}

/* for the tests: exactly one turn from the context to the context, the last one (r80 == 0) too. 1: by the plain
 * operations, 2: by the exact ones, 0: not taken (the masks, r33), -1: EDGE_SELFTEST's difference */
int inf1_spu_hle_edge_test_turn(spu_context* ctx, uint8_t* ls)
{
    uint32_t why;
    if (edge_turns(ctx, ls, &why, 0, 1, 1)) return 1;
    if (why == EDGE_WHY_SELFTEST) return -1;
    if (why != EDGE_WHY_RANGE) return 0;
    return edge_turns(ctx, ls, &why, 1, 1, 1) ? 2 : 0;
}
/* for the tests: called with every input of 0xF8B8 that check sees, before it does anything */
static void (*s_edge_tap)(spu_context* ctx, uint8_t* ls);
void inf1_spu_hle_edge_set_tap(void (*tap)(spu_context* ctx, uint8_t* ls)) { s_edge_tap = tap; }

EDGE_I void edge_count(uint32_t turns, uint32_t why, uint32_t slow)
{
    EDGE_ST(calls);
    EDGE_STN(turns, turns);
    EDGE_STN(slow_turns, slow);
    if (why == EDGE_WHY_CONSTS) EDGE_ST(not_consts);
    else if (why == EDGE_WHY_SHIFT) EDGE_ST(not_shift);
    else if (!turns) EDGE_ST(last_only);
}

/* ---- capture: real inputs for the host test's replay ---- */
#define EDGE_CAP_MAGIC 0x3145474445314649ull     /* "IF1EDGE1" */
static __attribute__((cold, noinline)) void edge_capture(const spu_context* ctx, const uint8_t* ls)
{
    static uint32_t lock;
    while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE)) { }
    if (s_edge_cap && s_edge_st.captured < s_edge_cap_max) {
        const uint64_t head[2] = { EDGE_CAP_MAGIC, 0xF8B8u };
        fwrite(head, 8, 2, s_edge_cap);
        fwrite(ctx->gpr, sizeof(u128), 128, s_edge_cap);
        fwrite(ls, 1, 0x40000, s_edge_cap);
        if (++s_edge_st.captured == s_edge_cap_max) {
            fclose(s_edge_cap);
            s_edge_cap = NULL;
            fprintf(stderr, "[edge hle] capture: %u records written, done\n", s_edge_cap_max);
        } else if ((s_edge_st.captured & 15u) == 0) fflush(s_edge_cap);
    }
    __atomic_store_n(&lock, 0, __ATOMIC_RELEASE);
}

/* ---- check: the host code and the region on the same input ---- */
#define EDGE_SENT 0x3FFFCu          /* no function of the image starts there: the region's jump out stops at it */
#define EDGE_WMAX 0x2000u           /* the output window kept on the stack of a check that is not a full one */
static __attribute__((cold, noinline)) void edge_fail(const char* what, spu_context* ctx, const u128* gpr_in, const uint8_t* ls_in,
                                                      uint32_t a, uint32_t b)
{
    const uint64_t k = __atomic_fetch_add(&s_edge_st.mismatch, 1, __ATOMIC_RELAXED);
    if (k < 16)
        fprintf(stderr, "[edge hle] MISMATCH in 0xF8B8: %s (host 0x%08X, region 0x%08X) img=%d r1=0x%X r3=0x%X r8=0x%X r24=0x%X r41=0x%X r80=0x%X\n",
                what, a, b, ctx->image_id, gpr_in[1]._u32[0], gpr_in[3]._u32[0], gpr_in[8]._u32[0], gpr_in[24]._u32[0],
                gpr_in[41]._u32[0], gpr_in[80]._u32[0]);
    if (k == 0 && s_edge_dump && ls_in) {
        FILE* f = fopen(s_edge_dump, "wb");
        if (f) {
            const uint64_t head[2] = { EDGE_CAP_MAGIC, 0xF8B8u };
            fwrite(head, 8, 2, f); fwrite(gpr_in, sizeof(u128), 128, f); fwrite(ls_in, 1, 0x40000, f); fclose(f);
        }
    }
    if (s_edge_abort) { edge_stats_print("mismatch"); abort(); }
}
EDGE_I void edge_w32(uint8_t* ls, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(ls + a, &v, 4); }

/* The loop writes its packed triangles at r3 + r24 and on, at most 32 bytes a turn (the last store of a turn ends
 * 16 bytes past that); the epilogue writes the quadword at r4 and reads the frame at r1. With the saved r0 (r1 +
 * 0x150) and r46 set to EDGE_SENT the region's jump out is "default:" of its switch, which only sets pc and the
 * pending transfer: nothing of the continuation runs, and the two runs can be compared where the function ends.
 * Then everything is put back and the region runs as the game means it to. */
static __attribute__((noinline)) uint32_t edge_check(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_edge_region_fn lifted)
{
    static _Thread_local uint8_t* t_full[2];
    u128 gpr_in[128], gpr_n[128];
    if (EDGE_UNLIKELY(s_edge_tap != NULL)) s_edge_tap(ctx, ls);
    memcpy(gpr_in, ctx->gpr, sizeof gpr_in);
    if ((sprn_fpcr() & 0x1C00000u) != 0x1C00000u)       /* RMode toward zero, FZ */
        edge_fail("FPCR is not round toward zero with flush to zero", ctx, gpr_in, NULL, (uint32_t)sprn_fpcr(), 0x1C00000u);
    const uint32_t sp = gpr_in[1]._u32[0], r80 = gpr_in[80]._u32[0], r41 = gpr_in[41]._u32[0];
    const uint32_t qs = (sp + 0x150u) & 0x3FFF0u;                           /* the saved r0 */
    const uint32_t q4 = gpr_in[4]._u32[0] & 0x3FFF0u;                       /* the epilogue's store */
    const uint32_t wlo = (gpr_in[3]._u32[0] + gpr_in[24]._u32[0]) & 0x3FFF0u;
    /* turns: r80 is the entry's, then r41, then r41 + 32 a turn, and the turn that finds it 0 is the last */
    uint32_t turns_max = 0;
    if (r80 == 0u) turns_max = 1;
    else if (r41 == 0u) turns_max = 2;
    else if ((int32_t)r41 < 0 && (r41 & 31u) == 0u) turns_max = 2u + (0u - r41) / 32u;
    const uint64_t wn64 = (uint64_t)turns_max * 32u + 48u;
    const uint64_t k = __atomic_fetch_add(&s_edge_st.checked, 1, __ATOMIC_RELAXED);
    /* not checked: a loop with no end in sight, output that wraps, or the stop where the output goes */
    if (!turns_max || wlo + wn64 > 0x40000u || (qs + 16u > wlo && qs < wlo + wn64) || qs == q4) {
        EDGE_ST(skipped);
        return lifted(ctx, ls, csr);
    }
    const uint32_t wn = (uint32_t)wn64;
    const int full = (s_edge_full_every && k % s_edge_full_every == 0) || wn > EDGE_WMAX;
    if (full && !t_full[0]) { t_full[0] = malloc(0x40000); t_full[1] = malloc(0x40000); }
    uint8_t w0[EDGE_WMAX], w1[EDGE_WMAX], e0[2][16], e1[16];
    const uint32_t pc_in = (uint32_t)ctx->pc;
    void (*const tramp_in)(spu_context*) = ctx->tramp_fn;
    if (full) memcpy(t_full[0], ls, 0x40000);
    else { memcpy(w0, ls + wlo, wn); memcpy(e0[0], ls + q4, 16); memcpy(e0[1], ls + qs, 16); }

    /* the host code, then the region for the last turn and the epilogue */
    ctx->gpr[46]._u32[0] = EDGE_SENT;
    edge_w32(ls, qs, EDGE_SENT);
    uint32_t why, slow;
    const uint32_t n = edge_f8b8_run(ctx, ls, &why, &slow);
    edge_count(n, why, slow);
    if (why == EDGE_WHY_SELFTEST) edge_fail("a turn the range test let through has an operation out of range", ctx, gpr_in, full ? t_full[0] : NULL, n, n);
    const uint32_t ret_n = lifted(ctx, ls, csr);
    memcpy(gpr_n, ctx->gpr, sizeof gpr_n);
    const uint32_t pc_n = (uint32_t)ctx->pc;
    /* its result aside, the input back */
    if (full) { memcpy(t_full[1], ls, 0x40000); memcpy(ls, t_full[0], 0x40000); }
    else { memcpy(w1, ls + wlo, wn); memcpy(e1, ls + q4, 16); memcpy(ls + wlo, w0, wn); memcpy(ls + q4, e0[0], 16); memcpy(ls + qs, e0[1], 16); }
    memcpy(ctx->gpr, gpr_in, sizeof gpr_in);
    ctx->pc = pc_in;
    ctx->tramp_fn = tramp_in;

    /* the region alone */
    ctx->gpr[46]._u32[0] = EDGE_SENT;
    edge_w32(ls, qs, EDGE_SENT);
    const uint32_t ret_l = lifted(ctx, ls, csr);
    const uint8_t* const ls_in = full ? t_full[0] : NULL;
    if (ret_l != ret_n) edge_fail("return value", ctx, gpr_in, ls_in, ret_n, ret_l);
    if ((uint32_t)ctx->pc != pc_n) edge_fail("pc", ctx, gpr_in, ls_in, pc_n, (uint32_t)ctx->pc);
    if (ret_l != SPR_TRAMP || (uint32_t)ctx->pc != EDGE_SENT) edge_fail("the region did not stop where it was told to", ctx, gpr_in, ls_in, ret_l, (uint32_t)ctx->pc);
    for (int i = 0; i < 128; i++) {
        if (memcmp(&gpr_n[i], &ctx->gpr[i], 16)) {
            char what[24];
            snprintf(what, sizeof what, "r%d", i);
            edge_fail(what, ctx, gpr_in, ls_in, gpr_n[i]._u32[0], ctx->gpr[i]._u32[0]);
            break;
        }
    }
    if (full) {
        EDGE_ST(checked_full);
        if (memcmp(t_full[1], ls, 0x40000)) {
            uint32_t a = 0;
            while (t_full[1][a] == ls[a]) a++;
            edge_fail("local store, first byte that differs at", ctx, gpr_in, ls_in, a, a);
        }
        memcpy(ls, t_full[0], 0x40000);
    } else {
        if (memcmp(w1, ls + wlo, wn)) {
            uint32_t a = 0;
            while (w1[a] == ls[wlo + a]) a++;
            edge_fail("output window, first byte that differs at", ctx, gpr_in, NULL, wlo + a, wlo + a);
        }
        if (memcmp(e1, ls + q4, 16)) edge_fail("the count's quadword at", ctx, gpr_in, NULL, q4, q4);
        memcpy(ls + wlo, w0, wn); memcpy(ls + q4, e0[0], 16); memcpy(ls + qs, e0[1], 16);
    }
    /* and now for real */
    memcpy(ctx->gpr, gpr_in, sizeof gpr_in);
    ctx->pc = pc_in;
    ctx->tramp_fn = tramp_in;
    if ((k & 0xFFFFu) == 0xFFFFu) edge_stats_print("check");
    return lifted(ctx, ls, csr);
}

/* everything but plain "on": off, check, stats, and the capture in front of any of them */
static __attribute__((noinline)) uint32_t edge_other(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_edge_region_fn lifted, int mode)
{
    if (mode & EDGE_CAPTURE) {
        static uint32_t n;
        const uint32_t k = __atomic_fetch_add(&n, 1, __ATOMIC_RELAXED);
        if (k % s_edge_cap_every == 0 && s_edge_cap) edge_capture(ctx, ls);
        mode &= EDGE_MODE_MASK;
    }
    if (mode == EDGE_OFF) return lifted(ctx, ls, csr);
    if (mode == EDGE_CHECK) return edge_check(ctx, ls, csr, lifted);
    uint32_t why, slow;
    const uint32_t n = edge_f8b8_run(ctx, ls, &why, &slow);
    if (mode == EDGE_STATS) {
        edge_count(n, why, slow);
        if ((s_edge_st.calls & 0xFFFFu) == 0u) edge_stats_print("stats");
    }
    return lifted(ctx, ls, csr);
}

EDGE_I uint32_t inf1_spu_hle_edge_f8b8(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_edge_region_fn lifted)
{
    const int mode = edge_mode();
    if (EDGE_LIKELY(mode == EDGE_OFF)) return lifted(ctx, ls, csr);
    if (EDGE_LIKELY(mode == EDGE_ON)) {
        uint32_t why, slow;
        (void)edge_f8b8_run(ctx, ls, &why, &slow);
        return lifted(ctx, ls, csr);
    }
    return edge_other(ctx, ls, csr, lifted, mode);
}

#else  /* no regions on this host: the region is the only code */

static inline uint32_t inf1_spu_hle_edge_f8b8(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_edge_region_fn lifted) { return lifted(ctx, ls, csr); }
void inf1_spu_hle_edge_set_mode(int m) { (void)m; }
uint64_t inf1_spu_hle_edge_mismatches(void) { return 0; }
uint64_t inf1_spu_hle_edge_turns(void) { return 0; }
int inf1_spu_hle_edge_test_turn(spu_context* ctx, uint8_t* ls) { (void)ctx; (void)ls; return 0; }
void inf1_spu_hle_edge_set_tap(void (*tap)(spu_context* ctx, uint8_t* ls)) { (void)tap; }

#endif

#endif /* INF1_SPU_HLE_EDGE_H */
