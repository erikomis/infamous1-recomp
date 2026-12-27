/*
 * spu_hle_edge_skin.h -- the skinning of SPU job jobmod_2e6aac472eee (Edge
 * geometry) as one host function a call, and the switch INFAMOUS1_EDGE_NATIVE.
 *
 * Not a translation unit of its own: tools/apply_spu_regions.py (NATIVE)
 * includes it into spu/jobmod_2e6aac472eee_ec2c0/spu_regions.c, in front of
 * the three regions it stands in for, so it is built with the regions' own
 * flags in every build and needs nothing in any CMakeLists. The tool only
 * does that when the job module's bytes are the ones this was made from
 * (sha1) and the merged functions are in the file.
 *
 * What the skinning is. The job's caller (0x9740) calls one of 0xDC40,
 * 0xDC60, 0xDC78 (positions; + normals; + tangents) through a pointer. Each
 * saves r80-r127 in an 800-byte frame, loads tables and masks and then runs
 * threaded code: 26 hand-written, software-pipelined pieces between 0xDFB0
 * and 0xF3A0 that jump to each other with `bi $rN`, the address taken from
 * an 8-entry table by the next control byte of the mesh (one piece does four
 * one-bone vertices, another adds one more bone's matrix to a blend, ...),
 * with the whole register file as their state. 0xDEE0 takes the registers
 * back from the frame and returns.
 *
 * The region compiler makes a region of every entry, so each piece is a C
 * function, and every `bi` between two of them writes some 25-100 registers
 * to the context and reads them back (3.1% of the SPU threads' samples on the
 * tablet are these pieces; 0xE018, 28 instructions, alone is 1.0%).
 *
 * The host function is NOT hand-written arithmetic. An exact version of this
 * code has to do the same fm/fma in the same order with the same in-place
 * stores (the pieces are pipelined across each other and the padding vertices
 * are computed and stored like the rest), which is what the region compiler
 * emits once it sees the pieces as one function. So the three functions
 * <module>_region_0DCxx_merged are made by the toolkit:
 *     spu_regions.py --merge DC40:DFB0,E018,... --merge DC60:... --merge DC78:...
 * (each root with the pieces its own jump table names; a jump to any other
 * address, piece or not, is a way out to the regions)
 * One C function a root with the pieces as blocks of it; a `bi` to a piece is
 * a goto with the registers in locals; a `bi` to anywhere else leaves as it
 * does from a region, after writing every register the function changed. The
 * instructions, their order, the float model (spu_region.h: FPCR toward zero
 * with flush to zero, a stretch computed again with the exact forms when a
 * result is out of range) are the regions' own, and the masks the entry loads
 * are constants in every piece (a shufb by one is a word shuffle).
 *
 * "The same" means: all 128 registers, pc, the way out and every byte of
 * local store, against the regions and against the lifted code, on any input
 * (tools/edge_skin/README.md: the harness and its numbers). No register is
 * left to a liveness argument: the merged functions' live-out is everything.
 *
 * Knob: INFAMOUS1_EDGE_NATIVE  (on the tablet: a line in <root>/env.txt)
 *     unset, 0, off     the regions' own code (DEFAULT)
 *     1, on, all        every host kernel of this job: the skinning here and
 *                       the triangle loop of spu_hle_edge.h (0xF8B8)
 *     skin / cull       one of them (or a number: 1 cull, 2 skin, 3 both;
 *                       cull,skin also reads)
 *     check             both kernels in check mode. Skinning: every call by
 *                       the merged function first, then, from the same
 *                       registers and local store, by the regions, whose
 *                       result is the one kept; registers, pc, way out and
 *                       all 256 KB of local store compared; differences
 *                       counted, the first 16 printed
 *                       (INFAMOUS1_EDGE_NATIVE_ABORT=1: abort at the first)
 *     stats             on, with counters printed at exit and every 2^16
 *                       calls
 *   INFAMOUS1_EDGE_HLE, when set, still decides the triangle loop by itself.
 *   INFAMOUS1_EDGE_NATIVE_CAPTURE=<file>  any mode: appends real inputs of
 *                       the skinning (root, 128 registers, local store;
 *                       258 KB each) for the host test's replay: every
 *                       INFAMOUS1_EDGE_NATIVE_CAPTURE_EVERY-th call (default
 *                       211), at most INFAMOUS1_EDGE_NATIVE_CAPTURE_MAX
 *                       records (default 64). The file holds game data: keep
 *                       it out of the repository.
 *
 * One line at the first call says the mode: "[edge native] skinning ...".
 * No such line: the wrapper is not in the build.
 *
 * Method and the idea of whole-function host kernels for Edge geometry with
 * a whole-local-store compare: the inFAMOUS 2 PC port by soyjxck (MIT),
 * rpi/edge-geom-kernels/RESEARCH.md and work/port/edge_kernels_native.c.
 * None of its code is here: inFAMOUS 1 has another build of Edge (no routine
 * in common), and its kernels are x86.
 */
#ifndef INF1_SPU_HLE_EDGE_SKIN_H
#define INF1_SPU_HLE_EDGE_SKIN_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spu_region.h"

/* for the tests: 0 off, 1 on, 2 check, 3 stats */
void inf1_spu_edge_skin_set_mode(int m);
/* for the tests: differences seen by check so far, and calls the merged functions took */
uint64_t inf1_spu_edge_skin_mismatches(void);
uint64_t inf1_spu_edge_skin_merged_calls(void);

#if SPU_REGIONS_OK

typedef uint32_t (*inf1_edge_skin_fn)(spu_context* ctx, uint8_t* ls, uint32_t csr);
typedef int (*inf1_edge_skin_ok_fn)(const spu_context* ctx);

enum { ESKIN_OFF = 0, ESKIN_ON = 1, ESKIN_CHECK = 2, ESKIN_STATS = 3, ESKIN_MODE_MASK = 3, ESKIN_CAPTURE = 4 };
static int s_eskin_mode = -1;
static int s_eskin_abort;
static FILE* s_eskin_cap;
static uint32_t s_eskin_cap_every = 211, s_eskin_cap_max = 64;
static struct { uint64_t calls, merged, consts, checked, mismatch, captured; } s_eskin_st;
#define ESKIN_ST(f) (void)__atomic_fetch_add(&s_eskin_st.f, 1, __ATOMIC_RELAXED)
#define ESKIN_UNLIKELY(x) __builtin_expect(!!(x), 0)

static __attribute__((cold, noinline)) void eskin_stats_print(const char* why)
{
    fprintf(stderr, "[edge native] %s: skinning calls=%llu merged=%llu consts_changed=%llu | checked=%llu MISMATCH=%llu captured=%llu\n",
            why, (unsigned long long)s_eskin_st.calls, (unsigned long long)s_eskin_st.merged, (unsigned long long)s_eskin_st.consts,
            (unsigned long long)s_eskin_st.checked, (unsigned long long)s_eskin_st.mismatch, (unsigned long long)s_eskin_st.captured);
}
static void eskin_stats_atexit(void) { eskin_stats_print("exit"); if (s_eskin_cap) fflush(s_eskin_cap); }

/* INFAMOUS1_EDGE_NATIVE: the mode it asks of the kernel named `me` ("skin", "cull"). Shared wording with
 * spu_hle_edge.h, which reads the same variable for the triangle loop. */
static __attribute__((cold, noinline)) int eskin_parse(const char* e, const char* me)
{
    if (!e || !*e) return ESKIN_OFF;
    if (!strcmp(e, "0") || !strcmp(e, "off")) return ESKIN_OFF;
    if (!strcmp(e, "check")) return ESKIN_CHECK;
    if (!strcmp(e, "stats")) return ESKIN_STATS;
    if (!strcmp(e, "on") || !strcmp(e, "all")) return ESKIN_ON;
    if (e[0] >= '0' && e[0] <= '9') { const long v = strtol(e, NULL, 0); return (v & (me[0] == 'c' ? 1 : 2)) ? ESKIN_ON : ESKIN_OFF; }
    return strstr(e, me) ? ESKIN_ON : ESKIN_OFF;
}

static __attribute__((cold, noinline)) int eskin_mode_init(void)
{
    int m = eskin_parse(getenv("INFAMOUS1_EDGE_NATIVE"), "skin");
    const char* a = getenv("INFAMOUS1_EDGE_NATIVE_ABORT");
    s_eskin_abort = a && *a && strcmp(a, "0");
    const char* c = getenv("INFAMOUS1_EDGE_NATIVE_CAPTURE");
    if (c && *c) {
        const char* x = getenv("INFAMOUS1_EDGE_NATIVE_CAPTURE_EVERY");
        if (x && *x) { const long v = strtol(x, NULL, 0); if (v > 0) s_eskin_cap_every = (uint32_t)v; }
        x = getenv("INFAMOUS1_EDGE_NATIVE_CAPTURE_MAX");
        if (x && *x) { const long v = strtol(x, NULL, 0); if (v > 0) s_eskin_cap_max = (uint32_t)v; }
        FILE* cap = fopen(c, "ab");
        FILE* none = NULL;
        if (!cap) fprintf(stderr, "[edge native] cannot open capture file %s\n", c);
        else if (!__atomic_compare_exchange_n(&s_eskin_cap, &none, cap, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) fclose(cap);   /* another thread's */
        if (cap) m |= ESKIN_CAPTURE;
    }
    int was = -1;
    if (__atomic_compare_exchange_n(&s_eskin_mode, &was, m, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        static const char* const names[] = { "off (regions)", "on (one host function a call)",
                                             "check (host function and regions; the regions' result is kept)", "on, with counters" };
        fprintf(stderr, "[edge native] skinning jobmod_2e6aac472eee 0xDC40/0xDC60/0xDC78: %s%s\n", names[m & ESKIN_MODE_MASK],
                (m & ESKIN_CAPTURE) ? ", capturing inputs" : "");
        if ((m & ESKIN_MODE_MASK) >= ESKIN_CHECK || (m & ESKIN_CAPTURE)) atexit(eskin_stats_atexit);
    }
    return s_eskin_mode;
}
void inf1_spu_edge_skin_set_mode(int m)
{
    if (s_eskin_mode < 0) (void)eskin_mode_init();
    __atomic_store_n(&s_eskin_mode, (s_eskin_mode & ESKIN_CAPTURE) | (m & ESKIN_MODE_MASK), __ATOMIC_SEQ_CST);
}
uint64_t inf1_spu_edge_skin_mismatches(void) { return __atomic_load_n(&s_eskin_st.mismatch, __ATOMIC_RELAXED); }
uint64_t inf1_spu_edge_skin_merged_calls(void) { return __atomic_load_n(&s_eskin_st.merged, __ATOMIC_RELAXED); }

/* a record of the capture file: "ESKN", the root, 128 registers (16 bytes each, words in host order), local store */
static __attribute__((cold, noinline)) void eskin_capture(const spu_context* ctx, const uint8_t* ls, uint32_t root)
{
    static int lock;
    while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE)) { }
    if (s_eskin_cap && s_eskin_st.captured < s_eskin_cap_max) {
        const uint32_t head[2] = { 0x4E4B5345u, root };
        fwrite(head, 4, 2, s_eskin_cap);
        fwrite(ctx->gpr, 16, 128, s_eskin_cap);
        fwrite(ls, 1, 0x40000, s_eskin_cap);
        if (++s_eskin_st.captured == s_eskin_cap_max) { fflush(s_eskin_cap); fprintf(stderr, "[edge native] capture: %u records written, done\n", s_eskin_cap_max); }
    }
    __atomic_store_n(&lock, 0, __ATOMIC_RELEASE);
}

/* check: the merged function, then the regions from the same state; the regions' result stays. The skinning has no
 * call, no channel access and no stop, so running it twice is running arithmetic twice. (A `bi` to an address that
 * is no piece leaves to whatever is there; with a mesh's own control bytes there is none.) */
static __attribute__((cold, noinline)) uint32_t eskin_check(spu_context* ctx, uint8_t* ls, uint32_t csr, uint32_t root,
                                                            inf1_edge_skin_fn chain, inf1_edge_skin_fn merged)
{
    static _Thread_local uint8_t* buf;      /* local store before, and after the merged function */
    static _Thread_local u128 r0[128], rm[128];
    if (!buf) buf = (uint8_t*)malloc(2 * 0x40000);
    if (!buf) return chain(ctx, ls, csr);
    memcpy(buf, ls, 0x40000);
    memcpy(r0, ctx->gpr, sizeof r0);
    const uint32_t pc0 = (uint32_t)ctx->pc;
    ctx->tramp_fn = NULL;
    const uint32_t retm = merged(ctx, ls, csr);
    const uint32_t pcm = (uint32_t)ctx->pc;
    const int trm = ctx->tramp_fn != NULL;
    memcpy(rm, ctx->gpr, sizeof rm);
    memcpy(buf + 0x40000, ls, 0x40000);
    memcpy(ls, buf, 0x40000);
    memcpy(ctx->gpr, r0, sizeof r0);
    ctx->pc = pc0;
    ctx->tramp_fn = NULL;
    const uint32_t retc = chain(ctx, ls, csr);
    ESKIN_ST(checked);
    int bad = retm != retc || pcm != (uint32_t)ctx->pc || trm != (ctx->tramp_fn != NULL);
    bad |= memcmp(rm, ctx->gpr, sizeof rm) != 0;
    bad |= memcmp(buf + 0x40000, ls, 0x40000) != 0;
    if (ESKIN_UNLIKELY(bad)) {
        const uint64_t n = __atomic_fetch_add(&s_eskin_st.mismatch, 1, __ATOMIC_RELAXED);
        if (n < 16) {
            fprintf(stderr, "[edge native] MISMATCH skinning 0x%05X: regions ret=0x%X pc=0x%X, host ret=0x%X pc=0x%X\n", root, retc, (unsigned)ctx->pc, retm, pcm);
            int shown = 0;
            for (int i = 0; i < 128 && shown < 8; i++) if (memcmp(&rm[i], &ctx->gpr[i], 16)) {
                fprintf(stderr, "    r%d: regions %08X %08X %08X %08X, host %08X %08X %08X %08X\n", i, ctx->gpr[i]._u32[0], ctx->gpr[i]._u32[1],
                        ctx->gpr[i]._u32[2], ctx->gpr[i]._u32[3], rm[i]._u32[0], rm[i]._u32[1], rm[i]._u32[2], rm[i]._u32[3]);
                shown++;
            }
            shown = 0;
            for (uint32_t q = 0; q < 0x40000 && shown < 8; q += 16) if (memcmp(buf + 0x40000 + q, ls + q, 16)) {
                fprintf(stderr, "    LS 0x%05X differs\n", q);
                shown++;
            }
        }
        if (s_eskin_abort) { eskin_stats_print("abort"); abort(); }
    }
    return retc;
}

static inline __attribute__((always_inline)) uint32_t inf1_spu_edge_skin(spu_context* ctx, uint8_t* ls, uint32_t csr, uint32_t root,
        inf1_edge_skin_fn chain, inf1_edge_skin_fn merged, inf1_edge_skin_ok_fn ok)
{
    int m = s_eskin_mode;
    if (ESKIN_UNLIKELY(m < 0)) m = eskin_mode_init();
    if (__builtin_expect(m == ESKIN_OFF, 1)) return chain(ctx, ls, csr);
    if (m & ESKIN_CAPTURE) {
        static uint32_t n;
        if (__atomic_fetch_add(&n, 1, __ATOMIC_RELAXED) % s_eskin_cap_every == 0) eskin_capture(ctx, ls, root);
        m &= ESKIN_MODE_MASK;
        if (m == ESKIN_OFF) return chain(ctx, ls, csr);
    }
    const uint64_t calls = __atomic_add_fetch(&s_eskin_st.calls, 1, __ATOMIC_RELAXED);
    if (ESKIN_UNLIKELY(m >= ESKIN_CHECK && (calls & 0xFFFFu) == 0)) eskin_stats_print("so far");
    /* the constants the merged function was compiled with (the job's tables and masks) must be in local store */
    if (ESKIN_UNLIKELY(!ok(ctx))) { ESKIN_ST(consts); return chain(ctx, ls, csr); }
    ESKIN_ST(merged);
    if (ESKIN_UNLIKELY(m == ESKIN_CHECK)) return eskin_check(ctx, ls, csr, root, chain, merged);
    return merged(ctx, ls, csr);
}

/* the NATIVE wrappers of tools/apply_spu_regions.py: (ctx, ls, csr, the region as it was) */
#define ESKIN_ROOT(lo, A) \
    static uint32_t jobmod_2e6aac472eee_ec2c0_region_##A##_merged(spu_context* ctx, uint8_t* ls, uint32_t csr); \
    static int jobmod_2e6aac472eee_ec2c0_region_##A##_merged_ok(const spu_context* ctx); \
    static uint32_t inf1_spu_edge_skin_##lo(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_edge_skin_fn chain) { \
        return inf1_spu_edge_skin(ctx, ls, csr, 0x##A##u, chain, jobmod_2e6aac472eee_ec2c0_region_##A##_merged, \
                                  jobmod_2e6aac472eee_ec2c0_region_##A##_merged_ok); }
ESKIN_ROOT(dc40, 0DC40)
ESKIN_ROOT(dc60, 0DC60)
ESKIN_ROOT(dc78, 0DC78)
#undef ESKIN_ROOT

#else /* !SPU_REGIONS_OK */
void inf1_spu_edge_skin_set_mode(int m) { (void)m; }
uint64_t inf1_spu_edge_skin_mismatches(void) { return 0; }
uint64_t inf1_spu_edge_skin_merged_calls(void) { return 0; }
#endif

#endif /* INF1_SPU_HLE_EDGE_SKIN_H */
