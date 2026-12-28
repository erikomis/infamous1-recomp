/*
 * spu_hle_edge_codec.h -- the vertex attribute codecs of SPU job
 * jobmod_2e6aac472eee (Edge geometry) as one host function a call, and the
 * switch INFAMOUS1_NATIVE_EDGE.
 *
 * Not a translation unit of its own: tools/apply_spu_regions.py (NATIVE)
 * includes it into spu/jobmod_2e6aac472eee_ec2c0/spu_regions.c, in front of
 * the ten regions it stands in for, so it is built with the regions' own
 * flags in every build and needs nothing in any CMakeLists. The tool only
 * does that when the job module's bytes are the ones this was made from
 * (sha1) and the merged functions are in the file (a toolkit whose
 * spu_regions.py has MERGE_COND_LEAVE).
 *
 * What the codecs are. Edge's generic vertex attribute (de)compression, one
 * routine a format (F32, F16, S16N/S16, U8N/U8, X11Y11Z10N):
 *   decompression  0x9AC0 / 0x9C40 / 0x9E50 / 0x9E40 / 0xA000, called through
 *                  the format table at LS 0x10640 (`bisl $r0, $r54` at 0x93E4);
 *   compression    the stubs 0x6318 / 0x62E8 / 0x62B8 / 0x62D0 / 0x6300 that
 *                  the switch at 0x6280 jumps to; each sets r3, r4, r8-r10 and
 *                  `br`s to 0xAE00 / 0xB300 / 0xB080 / 0xB600 / 0xB880.
 * Each is hand-written, software-pipelined SPU code: a set-up, then a loop
 * of four vertices a turn whose back edge is `binz $rN, $rM` with $rM one of
 * two loop heads (picked by the stream's alignment), and ways out
 * `binz/bi $r25` to the next attribute's set-up or to the caller.
 *
 * The region compiler cannot make a region of a piece with a conditional
 * jump through a register, so these loops run as LIFTED code: every turn
 * goes through the dispatcher (spu_indirect_branch) and a region's
 * trampoline, and every instruction reads and writes the context. That is
 * the cost this removes. (inFAMOUS 2's native Edge kernels do not apply
 * here: that module has a game-specific fused format path -- u16 positions,
 * 24-bit unit vectors, "3 floats + two X11Y11Z10" output -- which this
 * module does not have; tools/edge_codec/README.md.)
 *
 * The host function is NOT hand-written arithmetic: exactness here means the
 * same instructions in the same order (the loops are pipelined, stores of
 * one turn are values of the turn before, padding lanes are stored like the
 * rest). <module>_region_<root>_merged is made by the toolkit:
 *     spu_regions.py --merge 9C40:9C98,9D20,9D40 ...   (MERGE_COND)
 * one C function with the loop pieces as blocks, registers in locals; a
 * `binz` to a piece is a goto, a jump anywhere else leaves as from a region
 * after writing every register the function changed. Instructions, their
 * order and the float model (spu_region.h) are the regions' own.
 *
 * "The same" means: all 128 registers, pc, the way out and every byte of
 * local store, against the lifted code, on any input (tools/edge_codec: the
 * harness and its numbers). No register is left to a liveness argument.
 *
 * Knob: INFAMOUS1_NATIVE_EDGE  (on the tablet: a line in <root>/env.txt)
 *     unset, 0, off     the code as before: the regions, then the lifted
 *                       loops (DEFAULT)
 *     1, on             one host function a call (no shared counter)
 *     2, check          every call by the merged function first, then, from
 *                       the same registers and local store, the old way
 *                       (regions and lifted loops, run here until the code
 *                       leaves the codec), whose result is the one kept;
 *                       registers, pc, way out and all 256 KB of local store
 *                       compared; differences counted, the first 16 printed
 *                       (INFAMOUS1_NATIVE_EDGE_ABORT=1: abort at the first)
 *     3, stats          on, with the counter line
 *   In check and stats a line about every 5 s and at exit:
 *     [native-edge] calls N, native M, fallback F, check C, MISMATCH X
 *   (fallback: calls whose local store does not hold the constants the
 *   merged function was compiled with; they run the old way.)
 *   INFAMOUS1_NATIVE_EDGE_CAPTURE=<file>  any mode: appends real inputs
 *     ("ECDC", root, 128 registers, local store) for the host test's replay:
 *     every _CAPTURE_EVERY-th call (default 401), at most _CAPTURE_MAX
 *     records (default 64). Game data: keep it out of the repository.
 *
 * One line at the first call says the mode: "[native-edge] ...". No such
 * line: the wrapper is not in the build.
 *
 * Float model: ONLY UNDER SPU_FLOAT_RZ=1. The old way runs part of each
 * codec as regions (the SPU's truncation, exact) and the loop pieces as
 * lifted code, whose spu_*_lean helpers in the Android build
 * (PORT_SPU_APPROX_FLOAT=ON) round to nearest when FPCR does (SPU_FLOAT_RZ
 * unset) and are exact under SPU_FLOAT_RZ=1's FPCR (toward zero + flush to
 * zero). The merged function is the regions' model throughout: the same bits
 * as the old way only in the second case (device: xv951 without it, 45% of
 * checks one bit off; ev961 with it, 1,039,357 checks, 0 differences). So a
 * call whose caller is not in that mode (csr) runs the old way, counted as a
 * fallback, with one line in the log. (Matching round to nearest as well
 * means a switch of FPCR around the loop pieces' float ops each turn, which
 * the host test measured at x0.4-0.5 of the old way: not done.)
 *
 * Local store and registers only: no DMA, no channel, no call out of the
 * codec, so PS3_SPURT's mfc_fence_ok (spu_context.h) stays as it was, which
 * its definition allows (only the context's registers and local store were
 * touched since the fence).
 *
 * Method (whole-function host kernels for Edge with a whole-local-store
 * check against the lifted code, capture/replay): the inFAMOUS 2 PC port
 * (github.com/ThiagoFraga761/infamous2-pc, MIT). None of its code is here.
 */
#ifndef INF1_SPU_HLE_EDGE_CODEC_H
#define INF1_SPU_HLE_EDGE_CODEC_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "spu_region.h"

/* for the tests: 0 off, 1 on, 2 check, 3 stats */
void inf1_spu_edge_codec_set_mode(int m);
/* for the tests: differences check has seen, calls the merged functions took */
uint64_t inf1_spu_edge_codec_mismatches(void);
uint64_t inf1_spu_edge_codec_native_calls(void);

#if SPU_REGIONS_OK

typedef uint32_t (*inf1_edge_codec_fn)(spu_context* ctx, uint8_t* ls, uint32_t csr);
typedef int (*inf1_edge_codec_ok_fn)(const spu_context* ctx);

enum { ECDC_OFF = 0, ECDC_ON = 1, ECDC_CHECK = 2, ECDC_STATS = 3, ECDC_MODE_MASK = 3, ECDC_CAPTURE = 4 };
static int s_ecdc_mode = -1;
static int s_ecdc_abort;
static FILE* s_ecdc_cap;
static uint32_t s_ecdc_cap_every = 401, s_ecdc_cap_max = 64;
static struct { uint64_t calls, native, fallback, checked, mismatch, captured, drain_cut; uint64_t root[10]; } s_ecdc_st;
static uint64_t s_ecdc_last_ns;
static _Thread_local uint64_t s_ecdc_tl_native;     /* mode 1 counts only here: no shared line between SPU threads */
#define ECDC_ST(f) (void)__atomic_fetch_add(&s_ecdc_st.f, 1, __ATOMIC_RELAXED)
#define ECDC_UNLIKELY(x) __builtin_expect(!!(x), 0)

/* the codec's code: a transfer to an address inside it is still the codec (the old way's lifted loop pieces) */
static inline int ecdc_inside(uint32_t pc)
{
    pc &= 0x3FFFCu;
    return (pc >= 0x62B8u && pc < 0x6328u) || (pc >= 0x9AC0u && pc < 0xA1C0u) || (pc >= 0xAE00u && pc < 0xBB80u);
}

static const uint32_t s_ecdc_roots[10] = { 0x9AC0u, 0x9C40u, 0x9E40u, 0x9E50u, 0xA000u, 0x62B8u, 0x62D0u, 0x62E8u, 0x6300u, 0x6318u };
static __attribute__((cold, noinline)) void ecdc_stats_print(const char* why)
{
#define ECDC_U(f) ((unsigned long long)__atomic_load_n(&s_ecdc_st.f, __ATOMIC_RELAXED))
    fprintf(stderr, "[native-edge] calls %llu, native %llu, fallback %llu, check %llu, MISMATCH %llu (%s)\n",
            ECDC_U(calls), ECDC_U(native), ECDC_U(fallback), ECDC_U(checked), ECDC_U(mismatch), why);
    if (why[0] == 'e') {        /* at exit: which formats the game uses */
        fprintf(stderr, "[native-edge] per root:");
        for (int i = 0; i < 10; i++) fprintf(stderr, " 0x%X=%llu", s_ecdc_roots[i], ECDC_U(root[i]));
        fprintf(stderr, "; captured %llu, check runs cut %llu\n", ECDC_U(captured), ECDC_U(drain_cut));
    }
#undef ECDC_U
}
static void ecdc_stats_atexit(void) { ecdc_stats_print("exit"); if (s_ecdc_cap) fflush(s_ecdc_cap); }
static inline uint64_t ecdc_now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}
static __attribute__((cold, noinline)) void ecdc_tick(void)
{
    const uint64_t t = ecdc_now_ns(), was = __atomic_load_n(&s_ecdc_last_ns, __ATOMIC_RELAXED);
    if (t - was >= 5000000000ull && __atomic_compare_exchange_n(&s_ecdc_last_ns, (uint64_t*)&was, t, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
        ecdc_stats_print("running");
}

static __attribute__((cold, noinline)) int ecdc_parse(const char* e)
{
    if (!e || !*e || !strcmp(e, "0") || !strcmp(e, "off")) return ECDC_OFF;
    if (!strcmp(e, "1") || !strcmp(e, "on")) return ECDC_ON;
    if (!strcmp(e, "2") || !strcmp(e, "check")) return ECDC_CHECK;
    if (!strcmp(e, "3") || !strcmp(e, "stats")) return ECDC_STATS;
    fprintf(stderr, "[native-edge] INFAMOUS1_NATIVE_EDGE=%s not understood: off\n", e);
    return ECDC_OFF;
}
static __attribute__((cold, noinline)) int ecdc_mode_init(void)
{
    int m = ecdc_parse(getenv("INFAMOUS1_NATIVE_EDGE"));
    const char* a = getenv("INFAMOUS1_NATIVE_EDGE_ABORT");
    s_ecdc_abort = a && *a && strcmp(a, "0");
    const char* c = getenv("INFAMOUS1_NATIVE_EDGE_CAPTURE");
    if (c && *c) {
        const char* x = getenv("INFAMOUS1_NATIVE_EDGE_CAPTURE_EVERY");
        if (x && *x) { const long v = strtol(x, NULL, 0); if (v > 0) s_ecdc_cap_every = (uint32_t)v; }
        x = getenv("INFAMOUS1_NATIVE_EDGE_CAPTURE_MAX");
        if (x && *x) { const long v = strtol(x, NULL, 0); if (v > 0) s_ecdc_cap_max = (uint32_t)v; }
        FILE* cap = fopen(c, "ab");
        FILE* none = NULL;
        if (!cap) fprintf(stderr, "[native-edge] cannot open capture file %s\n", c);
        else if (!__atomic_compare_exchange_n(&s_ecdc_cap, &none, cap, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) fclose(cap);
        if (cap) m |= ECDC_CAPTURE;
    }
    int was = -1;
    if (__atomic_compare_exchange_n(&s_ecdc_mode, &was, m, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        static const char* const names[] = { "off (regions + lifted loops)", "on (one host function a call)",
                                             "check (host function, then the old way, whose result is kept)", "on, with counters" };
        fprintf(stderr, "[native-edge] vertex attribute codecs of jobmod_2e6aac472eee (5 decoders, 5 encoders): %s%s%s\n",
                names[m & ECDC_MODE_MASK], (m & ECDC_CAPTURE) ? ", capturing inputs" : "",
                (m & ECDC_MODE_MASK) ? "; runs only under SPU_FLOAT_RZ=1, else the old way" : "");
        s_ecdc_last_ns = ecdc_now_ns();
        if ((m & ECDC_MODE_MASK) >= ECDC_CHECK || (m & ECDC_CAPTURE)) atexit(ecdc_stats_atexit);
    }
    return s_ecdc_mode;
}
void inf1_spu_edge_codec_set_mode(int m)
{
    if (s_ecdc_mode < 0) (void)ecdc_mode_init();
    __atomic_store_n(&s_ecdc_mode, (s_ecdc_mode & ECDC_CAPTURE) | (m & ECDC_MODE_MASK), __ATOMIC_SEQ_CST);
}
uint64_t inf1_spu_edge_codec_mismatches(void) { return __atomic_load_n(&s_ecdc_st.mismatch, __ATOMIC_RELAXED); }
uint64_t inf1_spu_edge_codec_native_calls(void) { return __atomic_load_n(&s_ecdc_st.native, __ATOMIC_RELAXED) + s_ecdc_tl_native; }

static __attribute__((cold, noinline)) void ecdc_rn_fallback(void)
{
    static int said;
    ECDC_ST(fallback);
    if (!__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED))
        fprintf(stderr, "[native-edge] SPU float in round to nearest (SPU_FLOAT_RZ unset): the codecs run the old way "
                        "(the lifted loops round to nearest there; set SPU_FLOAT_RZ=1)\n");
}

/* a record of the capture file: "ECDC", the root, 128 registers (16 bytes each, words in host order), local store */
static __attribute__((cold, noinline)) void ecdc_capture(const spu_context* ctx, const uint8_t* ls, uint32_t root)
{
    static int lock;
    while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE)) { }
    if (s_ecdc_cap && s_ecdc_st.captured < s_ecdc_cap_max) {
        const uint32_t head[2] = { 0x43444345u, root };
        fwrite(head, 4, 2, s_ecdc_cap);
        fwrite(ctx->gpr, 16, 128, s_ecdc_cap);
        fwrite(ls, 1, 0x40000, s_ecdc_cap);
        if (++s_ecdc_st.captured == s_ecdc_cap_max) { fflush(s_ecdc_cap); fprintf(stderr, "[native-edge] capture: %u records written, done\n", s_ecdc_cap_max); }
    }
    __atomic_store_n(&lock, 0, __ATOMIC_RELEASE);
}

/* The old way, to its end: the root's region, then every transfer it leaves pending while the target is still
 * inside the codec (the lifted loop pieces and their regions), as SPU_DRAIN would run them. Stops at the first
 * transfer out of the codec (to the caller's return address, or the next attribute's set-up outside it), which
 * stays pending for the real drain, or when nothing is pending (a return). The codecs make no call, no channel
 * access and no DMA. A loop that never leaves (a stream that is not well formed) is cut after 2^26 transfers. */
static __attribute__((cold, noinline)) uint32_t ecdc_old_way(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_edge_codec_fn chain)
{
    uint32_t r = chain(ctx, ls, csr);
    for (uint32_t n = 0; ctx->tramp_fn && ecdc_inside((uint32_t)ctx->pc); n++) {
        if (ECDC_UNLIKELY(n >= (1u << 26))) { ECDC_ST(drain_cut); break; }
        void (*f)(spu_context*) = ctx->tramp_fn;
        ctx->tramp_fn = NULL;
        spr_csr(csr);               /* lifted code runs in the non-region float mode (a region hook sets its own) */
        f(ctx);
        spr_csr(SPR_CSR_RZ);
        r = ctx->tramp_fn ? SPR_TRAMP : (uint32_t)ctx->pc;
    }
    return r;
}

/* check: the merged function, then the old way from the same state; the old way's result stays */
static __attribute__((cold, noinline)) uint32_t ecdc_check(spu_context* ctx, uint8_t* ls, uint32_t csr, uint32_t root,
                                                           inf1_edge_codec_fn chain, inf1_edge_codec_fn merged)
{
    static _Thread_local uint8_t* buf;      /* local store before, and after the merged function */
    static _Thread_local u128 r0[128], rm[128];
    if (!buf) buf = (uint8_t*)malloc(2 * 0x40000);
    if (!buf) return chain(ctx, ls, csr);
    memcpy(buf, ls, 0x40000);
    memcpy(r0, ctx->gpr, sizeof r0);
    const uint64_t pc0 = ctx->pc;
    void (*const tf0)(spu_context*) = ctx->tramp_fn;
    ctx->tramp_fn = NULL;
    (void)merged(ctx, ls, csr);
    const uint32_t pcm = (uint32_t)ctx->pc;
    void (*const tfm)(spu_context*) = ctx->tramp_fn;
    memcpy(rm, ctx->gpr, sizeof rm);
    memcpy(buf + 0x40000, ls, 0x40000);
    memcpy(ls, buf, 0x40000);
    memcpy(ctx->gpr, r0, sizeof r0);
    ctx->pc = pc0;
    ctx->tramp_fn = NULL;
    const uint32_t retc = ecdc_old_way(ctx, ls, csr, chain);
    (void)tf0;
    ECDC_ST(checked);
    /* the way out: a return (nothing pending), or a transfer through the dispatcher to the same address */
    int bad = pcm != (uint32_t)ctx->pc || (tfm == NULL) != (ctx->tramp_fn == NULL) ||
              (tfm && (tfm == spu_indirect_branch) != (ctx->tramp_fn == spu_indirect_branch));
    bad |= memcmp(rm, ctx->gpr, sizeof rm) != 0;
    bad |= memcmp(buf + 0x40000, ls, 0x40000) != 0;
    if (ECDC_UNLIKELY(bad)) {
        const uint64_t n = __atomic_fetch_add(&s_ecdc_st.mismatch, 1, __ATOMIC_RELAXED);
        if (n < 16) {
            fprintf(stderr, "[native-edge] MISMATCH codec 0x%05X: old way pc=0x%X %s, host pc=0x%X %s\n", root, (unsigned)ctx->pc,
                    ctx->tramp_fn ? "(transfer)" : "(return)", pcm, tfm ? "(transfer)" : "(return)");
            int shown = 0;
            for (int i = 0; i < 128 && shown < 8; i++) if (memcmp(&rm[i], &ctx->gpr[i], 16)) {
                fprintf(stderr, "    r%d: old %08X %08X %08X %08X, host %08X %08X %08X %08X\n", i, ctx->gpr[i]._u32[0], ctx->gpr[i]._u32[1],
                        ctx->gpr[i]._u32[2], ctx->gpr[i]._u32[3], rm[i]._u32[0], rm[i]._u32[1], rm[i]._u32[2], rm[i]._u32[3]);
                shown++;
            }
            shown = 0;
            for (uint32_t q = 0; q < 0x40000 && shown < 8; q += 16) if (memcmp(buf + 0x40000 + q, ls + q, 16)) {
                fprintf(stderr, "    LS 0x%05X differs\n", q);
                shown++;
            }
        }
        if (s_ecdc_abort) { ecdc_stats_print("abort"); abort(); }
    }
    return retc;
}

static inline __attribute__((always_inline)) uint32_t inf1_spu_edge_codec(spu_context* ctx, uint8_t* ls, uint32_t csr, int idx,
        inf1_edge_codec_fn chain, inf1_edge_codec_fn merged, inf1_edge_codec_ok_fn ok)
{
    int m = s_ecdc_mode;
    if (ECDC_UNLIKELY(m < 0)) m = ecdc_mode_init();
    if (__builtin_expect(m == ECDC_OFF, 1)) return chain(ctx, ls, csr);
    /* the same bits as the old way only under SPU_FLOAT_RZ=1 (csr: the caller's FPCR, toward zero + flush to zero) */
    if (ECDC_UNLIKELY((csr & SPR_CSR_FIELDS) != (SPR_CSR_RZ & SPR_CSR_FIELDS))) { ecdc_rn_fallback(); return chain(ctx, ls, csr); }
    if (m & ECDC_CAPTURE) {
        static uint32_t n;
        if (__atomic_fetch_add(&n, 1, __ATOMIC_RELAXED) % s_ecdc_cap_every == 0) ecdc_capture(ctx, ls, s_ecdc_roots[idx]);
        m &= ECDC_MODE_MASK;
        if (m == ECDC_OFF) return chain(ctx, ls, csr);
    }
    /* the constants the merged function was compiled with (the job's tables and masks) must be in local store */
    if (__builtin_expect(m == ECDC_ON, 1)) {        /* on: no shared counter (SPU threads would fight over its line) */
        if (ECDC_UNLIKELY(!ok(ctx))) return chain(ctx, ls, csr);
        s_ecdc_tl_native++;
        return merged(ctx, ls, csr);
    }
    const uint64_t calls = __atomic_add_fetch(&s_ecdc_st.calls, 1, __ATOMIC_RELAXED);
    ECDC_ST(root[idx]);
    if ((calls & 0xFFu) == 0) ecdc_tick();
    if (ECDC_UNLIKELY(!ok(ctx))) { ECDC_ST(fallback); return chain(ctx, ls, csr); }
    ECDC_ST(native);
    if (m == ECDC_CHECK) return ecdc_check(ctx, ls, csr, s_ecdc_roots[idx], chain, merged);
    return merged(ctx, ls, csr);
}

/* the NATIVE wrappers of tools/apply_spu_regions.py: (ctx, ls, csr, the region as it was) */
#define ECDC_ROOT(lo, A, IDX) \
    static uint32_t jobmod_2e6aac472eee_ec2c0_region_##A##_merged(spu_context* ctx, uint8_t* ls, uint32_t csr); \
    static int jobmod_2e6aac472eee_ec2c0_region_##A##_merged_ok(const spu_context* ctx); \
    static uint32_t inf1_spu_edge_codec_##lo(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_edge_codec_fn chain) { \
        return inf1_spu_edge_codec(ctx, ls, csr, IDX, chain, jobmod_2e6aac472eee_ec2c0_region_##A##_merged, \
                                   jobmod_2e6aac472eee_ec2c0_region_##A##_merged_ok); }
ECDC_ROOT(9ac0, 09AC0, 0)
ECDC_ROOT(9c40, 09C40, 1)
ECDC_ROOT(9e40, 09E40, 2)
ECDC_ROOT(9e50, 09E50, 3)
ECDC_ROOT(a000, 0A000, 4)
ECDC_ROOT(62b8, 062B8, 5)
ECDC_ROOT(62d0, 062D0, 6)
ECDC_ROOT(62e8, 062E8, 7)
ECDC_ROOT(6300, 06300, 8)
ECDC_ROOT(6318, 06318, 9)
#undef ECDC_ROOT

#else /* !SPU_REGIONS_OK */
void inf1_spu_edge_codec_set_mode(int m) { (void)m; }
uint64_t inf1_spu_edge_codec_mismatches(void) { return 0; }
uint64_t inf1_spu_edge_codec_native_calls(void) { return 0; }
#endif

#endif /* INF1_SPU_HLE_EDGE_CODEC_H */
