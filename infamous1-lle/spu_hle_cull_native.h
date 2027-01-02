/*
 * spu_hle_cull_native.h -- the visibility job's (jobmod_50f371dc382d) record
 * walker as host code: cn_walk_gen(), and the knob, the check and the capture
 * around it.
 *
 * Included by spu_hle_cull_walk.h, so it is part of the module's
 * spu_regions.c (tools/apply_spu_regions.py NATIVE, guarded by the module's
 * sha1) and built with the regions' flags. cn_walk_gen() itself is made by
 * tools/cull_native/gen.py from the module's own merged walker
 * (<module>_region_05028_merged) and put into spu_regions.c by the same tool
 * (NATIVE "gen"), which defines INF1_CULL_NATIVE_GEN in front of the include.
 * Without it (an older tool, a toolkit without --merge) the knob does nothing.
 *
 * What the merged walker costs, and what this takes away
 *   The walker is threaded code: one chunk of records per DMA, a byte opcode
 *   per record, 14 handlers, and a work stack of sub-trees that each need
 *   their own chunk. The merged function keeps the program's 108 registers
 *   in locals, but every chunk leaves through the context (0x5008: `bid`,
 *   region_05010 for the tag wait, back in at 0x5028: 100 registers stored
 *   and 108 loaded), every call of a leaf (0x7AE0, 0x7598, 0x4778, 0x4030)
 *   reloads the 75 volatile registers the leaf's region hands back, and
 *   every record computes what its handler leaves in volatile registers
 *   nothing reads.
 *   cn_walk_gen() is the same function with only the registers that are the
 *   program's state between records -- r1, r3, r80-r127, which the ABI keeps
 *   and the callees save to their frames -- and local store: gen.py drops
 *   every statement that only feeds a dead volatile register, makes the
 *   record dispatch a switch and the tag wait straight code, so the walker
 *   stays in one host frame for the whole job, and replaces the hottest
 *   blocks with hand-written ones over the same state
 *   (tools/cull_native/hand_blocks.c). The MFC commands, the tag update and
 *   the interrupt tests are the regions' own statements in the regions'
 *   order.
 *
 * What "the same" means
 *   - local store: every byte, at every point the merged walker can be
 *     observed (each entry at 0x5028, each call of a function that is not
 *     part of it, its return).
 *   - registers: r0, r1, r3, r80-r127 there, and r6, r7, r13, r16, r43 at
 *     0x5028 (the tag wait's operands). r2 and r4-r79 are NOT the merged
 *     walker's: they are scratch that nothing reads (liveness over the
 *     merged function; tools/cull_native/README.md).
 *   - the MFC: the same commands with the same operands in the same order.
 *
 * Knob: INFAMOUS1_CULL_NATIVE
 *     0, off          the walker as before (INFAMOUS1_CULL_WALK decides: the
 *                     merged function or the regions)
 *     unset, 1, on    cn_walk_gen()  (DEFAULT: +5% fps in the in-run A/B on
 *                     the tablet, 0 differences in check over 6.29M chunks)
 *     check           both, one chunk (0x5028 to the next 0x5028, or to the
 *                     way out) at a time: the host code first, then local
 *                     store and the registers are put back and the walker as
 *                     before runs; its result is the one kept. Every
 *                     difference in local store, the registers above, the
 *                     MFC operands or the way out is counted and the first 16
 *                     printed (INFAMOUS1_CULL_NATIVE_ABORT=1: abort at the
 *                     first). A chunk whose host code reaches the output
 *                     flush (0x4460: PUTs, which must not run twice) is not
 *                     compared, and counted as skipped.
 *     stats           cn_walk_gen(), with counters printed at exit
 *     ab              cn_walk_gen() in the on half of the in-run A/B
 *                     (PS3RECOMP_AB_PERIOD=<s> PS3RECOMP_AB_KNOB=CULL_NATIVE),
 *                     the walker as before in the off half
 *   INFAMOUS1_CULL_NATIVE_CAPTURE=<file>  check: appends real chunks (state
 *                     at 0x5028 and at the chunk's end, 525 KB each) for the
 *                     host test (tools/cull_native/test_main.c): every
 *                     INFAMOUS1_CULL_NATIVE_CAPTURE_EVERY-th (default 499),
 *                     at most INFAMOUS1_CULL_NATIVE_CAPTURE_MAX (default
 *                     200). Game data: keep the file out of the repository.
 *   INFAMOUS1_CULL_NATIVE_DUMP=<file>     check: the first 4 chunks that
 *                     differ, in the same format.
 */
#ifndef INF1_SPU_HLE_CULL_NATIVE_H
#define INF1_SPU_HLE_CULL_NATIVE_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "spu_region.h"

/* for the tests: 0 off, 1 on, 2 check, 3 stats */
void inf1_spu_cull_native_set_mode(int m);
uint64_t inf1_spu_cull_native_mismatches(void);
uint64_t inf1_spu_cull_native_checked(void);

#if SPU_REGIONS_OK && defined(INF1_CULL_NATIVE_GEN)

typedef uint32_t (*cn_fn)(spu_context* ctx, uint8_t* ls, uint32_t csr);

/* cn_walk_gen's cn_stop, and what it returns for them */
#define CN_STOP_CHUNK 1             /* come back at the next 0x5028 ... */
#define CN_STOP  0xFFFFFFFDu        /* ... the chunk is done, the state at 0x5028 is in the context */
#define CN_STOP_FLUSH 2             /* come back in front of the output flush ... */
#define CN_FLUSH 0xFFFFFFFCu        /* ... nothing is promised of the state: the caller puts the chunk's input back */
#define CN_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define CN_I static inline __attribute__((always_inline))

enum { CN_OFF = 0, CN_ON = 1, CN_CHECK = 2, CN_STATS = 3, CN_AB = 4 };
/* INFAMOUS1_CULL_NATIVE=ab: on in the "on" half of the in-run A/B (PS3RECOMP_AB_PERIOD=<s>, with
 * PS3RECOMP_AB_KNOB=CULL_NATIVE so nothing else flips), the walker as before in the other; the phase is
 * rsx_ab_phase_at's, by the monotonic clock. Without a period: on. */
static double s_cn_ab_period;
static __attribute__((noinline)) int cn_ab_on(void)
{
    if (s_cn_ab_period <= 0.0) return 1;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ((long long)(((double)ts.tv_sec + (double)ts.tv_nsec * 1e-9) / s_cn_ab_period) & 1) == 0;
}
static int s_cn_mode = -1;
static int s_cn_abort;
static FILE* s_cn_cap;
static const char* s_cn_dump;
static uint32_t s_cn_cap_every = 499, s_cn_cap_max = 200;
static struct { uint64_t entries, units, checked, skipped, mismatch, odd, captured, dumped, left; } s_cn_st;
#define CN_ST(f) (void)__atomic_fetch_add(&s_cn_st.f, 1, __ATOMIC_RELAXED)
/* the walker as before is running under check: its next entry at 0x5028 comes back with CN_STOP */
static _Thread_local int t_cn_ref;

static uint32_t cn_walk_gen(spu_context* ctx, uint8_t* ls, uint32_t csr, const int cn_stop);

static __attribute__((cold, noinline)) void cn_stats_print(const char* why)
{
    fprintf(stderr, "[cull native] %s: entries=%llu chunks=%llu checked=%llu skipped(flush)=%llu MISMATCH=%llu odd_target=%llu "
            "left=%llu captured=%llu\n", why,
            (unsigned long long)s_cn_st.entries, (unsigned long long)s_cn_st.units, (unsigned long long)s_cn_st.checked,
            (unsigned long long)s_cn_st.skipped, (unsigned long long)s_cn_st.mismatch, (unsigned long long)s_cn_st.odd,
            (unsigned long long)s_cn_st.left, (unsigned long long)s_cn_st.captured);
}
static void cn_stats_atexit(void) { cn_stats_print("exit"); if (s_cn_cap) fflush(s_cn_cap); }

static __attribute__((cold, noinline)) int cn_mode_init(void)
{
    const char* e = getenv("INFAMOUS1_CULL_NATIVE");
    int m = CN_ON;
    if (e && *e) {
        if (!strcmp(e, "0") || !strcmp(e, "off")) m = CN_OFF;
        else if (!strcmp(e, "1") || !strcmp(e, "on")) m = CN_ON;
        else if (!strcmp(e, "check") || !strcmp(e, "2")) m = CN_CHECK;
        else if (!strcmp(e, "stats") || !strcmp(e, "3")) m = CN_STATS;
        else if (!strcmp(e, "ab")) {
            m = CN_AB;
            const char* p = getenv("PS3RECOMP_AB_PERIOD");
            s_cn_ab_period = p && *p ? atof(p) : 0.0;
        }
    }
    const char* a = getenv("INFAMOUS1_CULL_NATIVE_ABORT");
    s_cn_abort = a && *a && strcmp(a, "0");
    const char* d = getenv("INFAMOUS1_CULL_NATIVE_DUMP");
    if (d && *d) s_cn_dump = d;
    const char* c = getenv("INFAMOUS1_CULL_NATIVE_CAPTURE");
    if (c && *c && m == CN_CHECK) {
        const char* x = getenv("INFAMOUS1_CULL_NATIVE_CAPTURE_EVERY");
        if (x && *x) { const long v = strtol(x, NULL, 0); if (v > 0) s_cn_cap_every = (uint32_t)v; }
        x = getenv("INFAMOUS1_CULL_NATIVE_CAPTURE_MAX");
        if (x && *x) { const long v = strtol(x, NULL, 0); if (v > 0) s_cn_cap_max = (uint32_t)v; }
        FILE* cap = fopen(c, "ab");
        FILE* none = NULL;
        if (!cap) fprintf(stderr, "[cull native] cannot open capture file %s\n", c);
        else if (!__atomic_compare_exchange_n(&s_cn_cap, &none, cap, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) fclose(cap);
    }
    int was = -1;
    if (__atomic_compare_exchange_n(&s_cn_mode, &was, m, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        static const char* const names[] = { "off", "on (host code)", "check (host code, then the walker as before; its result is kept)",
                                             "on, with counters", "in-run A/B (host code in the on half)" };
        fprintf(stderr, "[cull native] jobmod_50f371dc382d record walker 0x05028: %s%s\n", names[m], s_cn_cap ? ", capturing chunks" : "");
        if (m >= CN_CHECK) atexit(cn_stats_atexit);
    }
    return s_cn_mode;
}
void inf1_spu_cull_native_set_mode(int m)
{
    if (s_cn_mode < 0) (void)cn_mode_init();
    __atomic_store_n(&s_cn_mode, m & 7, __ATOMIC_SEQ_CST);
}
uint64_t inf1_spu_cull_native_mismatches(void) { return __atomic_load_n(&s_cn_st.mismatch, __ATOMIC_RELAXED); }
uint64_t inf1_spu_cull_native_checked(void) { return __atomic_load_n(&s_cn_st.checked, __ATOMIC_RELAXED); }

/* a jump table entry that is none of the program's handlers: out through the context, as the merged walker goes.
 * The volatile registers are not the merged walker's then; the table is program text, so this is a broken image. */
static __attribute__((cold, noinline)) void cn_odd_target(uint32_t t)
{
    if (__atomic_fetch_add(&s_cn_st.odd, 1, __ATOMIC_RELAXED) < 4)
        fprintf(stderr, "[cull native] the record jump table names 0x%05X, no handler of the walker: out through the context\n", t);
}

/* ---- the registers that are state, to the context ---- */
#define CN_KEEP_LIST(X) X(1) X(3) X(80) X(81) X(82) X(83) X(84) X(85) X(86) X(87) X(88) X(89) X(90) X(91) X(92) X(93) X(94) \
    X(95) X(96) X(97) X(98) X(99) X(100) X(101) X(102) X(103) X(104) X(105) X(106) X(107) X(108)
#define CN_WAIT_LIST(X) X(6) X(7) X(13) X(16) X(43)
#define CN_SPILL1(k) ctx->gpr[k] = spr_u(r##k);
#define CN_SPILL_KEEP() do { CN_KEEP_LIST(CN_SPILL1) } while (0)
#define CN_SPILL_WAIT() do { CN_WAIT_LIST(CN_SPILL1) } while (0)

/* ---- scalar forms of the program's load idioms ----
 * word 0 of rotqby(lqx(la), ra): the four bytes at (ra & 15) of the quadword la is in, wrapping inside it. */
CN_I uint32_t cn_be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
CN_I uint32_t cn_rw(const uint8_t* ls, uint32_t la, uint32_t ra)
{
    const uint8_t* q = ls + (la & 0x3FFF0u);
    const uint32_t k = ra & 15u;
    if (__builtin_expect(k <= 12u, 1)) return cn_be32(q + k);
    return (uint32_t)q[k] << 24 | (uint32_t)q[(k + 1) & 15] << 16 | (uint32_t)q[(k + 2) & 15] << 8 | q[(k + 3) & 15];
}

/* ---- check and capture ---- */
#define CN_CAP_MAGIC 0x3156544E4C554331ull     /* "1CULNTV1" */
#define CN_NF 8
typedef struct { u128 gpr[128]; uint8_t ls[0x40000]; uint32_t f[CN_NF]; } cn_snap;
static const char* const cn_fname[CN_NF] = { "pc", "int_enable", "mfc_lsa", "mfc_eal", "mfc_size", "mfc_tag", "mfc_tag_mask", "mfc_tag_status" };
static void cn_fields(uint32_t* f, const spu_context* ctx)
{
    f[0] = (uint32_t)ctx->pc; f[1] = (uint32_t)ctx->int_enable; f[2] = ctx->mfc_lsa; f[3] = ctx->mfc_eal;
    f[4] = ctx->mfc_size; f[5] = ctx->mfc_tag; f[6] = ctx->mfc_tag_mask; f[7] = ctx->mfc_tag_status;
}
static void cn_save(cn_snap* s, const spu_context* ctx, const uint8_t* ls)
{
    memcpy(s->gpr, ctx->gpr, sizeof s->gpr);
    memcpy(s->ls, ls, 0x40000);
    cn_fields(s->f, ctx);
}
static void cn_restore(const cn_snap* s, spu_context* ctx, uint8_t* ls)
{
    memcpy(ctx->gpr, s->gpr, sizeof s->gpr);
    memcpy(ls, s->ls, 0x40000);
    ctx->pc = s->f[0]; ctx->int_enable = (__typeof__(ctx->int_enable))s->f[1]; ctx->mfc_lsa = s->f[2]; ctx->mfc_eal = s->f[3];
    ctx->mfc_size = s->f[4]; ctx->mfc_tag = s->f[5]; ctx->mfc_tag_mask = s->f[6]; ctx->mfc_tag_status = s->f[7];
}
/* a chunk for the host test: the state it started from, then the state the walker as before left */
static __attribute__((cold, noinline)) void cn_write_unit(FILE* f, const cn_snap* s0, const spu_context* ctx, const uint8_t* ls, uint32_t rl)
{
    const uint64_t head[2] = { CN_CAP_MAGIC, rl };
    uint32_t f1[CN_NF];
    cn_fields(f1, ctx);
    fwrite(head, 8, 2, f);
    fwrite(s0->gpr, sizeof(u128), 128, f); fwrite(s0->ls, 1, 0x40000, f); fwrite(s0->f, 4, CN_NF, f);
    fwrite(ctx->gpr, sizeof(u128), 128, f); fwrite(ls, 1, 0x40000, f); fwrite(f1, 4, CN_NF, f);
}
static __attribute__((cold, noinline)) void cn_fail(const char* what, uint32_t a, uint32_t b, int* failed)
{
    *failed = 1;
    const uint64_t k = __atomic_fetch_add(&s_cn_st.mismatch, 1, __ATOMIC_RELAXED);
    if (k < 16) fprintf(stderr, "[cull native] MISMATCH: %s (host 0x%08X, walker 0x%08X)\n", what, a, b);
    if (s_cn_abort) { cn_stats_print("mismatch"); abort(); }
}
static __attribute__((cold, noinline)) void cn_capture(const cn_snap* s0, const spu_context* ctx, const uint8_t* ls, uint32_t rl, int failed)
{
    static uint32_t lock;
    while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE)) { }
    if (failed && s_cn_dump && s_cn_st.dumped < 4) {
        FILE* f = fopen(s_cn_dump, s_cn_st.dumped ? "ab" : "wb");
        if (f) { cn_write_unit(f, s0, ctx, ls, rl); fclose(f); s_cn_st.dumped++; }
    }
    if (!failed && s_cn_cap) {
        cn_write_unit(s_cn_cap, s0, ctx, ls, rl);
        if (++s_cn_st.captured >= s_cn_cap_max) {
            fclose(s_cn_cap);
            s_cn_cap = NULL;
            fprintf(stderr, "[cull native] capture: %u chunks written, done\n", s_cn_cap_max);
        } else if ((s_cn_st.captured & 15u) == 0) fflush(s_cn_cap);
    }
    __atomic_store_n(&lock, 0, __ATOMIC_RELEASE);
}

/* One chunk, both ways. Returns CN_STOP with the next chunk's state at 0x5028 in the context, or what the walker as
 * before returned on its way out. */
static __attribute__((noinline)) uint32_t cn_check_unit(spu_context* ctx, uint8_t* ls, uint32_t csr, cn_fn ref)
{
    static _Thread_local cn_snap* t_s[2];
    if (!t_s[0]) { t_s[0] = malloc(sizeof(cn_snap)); t_s[1] = malloc(sizeof(cn_snap)); if (!t_s[0] || !t_s[1]) abort(); }
    cn_snap* const s0 = t_s[0];
    cn_snap* const sn = t_s[1];
    cn_save(s0, ctx, ls);
    void (* const tramp0)(spu_context*) = g_spu_trampoline_fn;
    const uint32_t rn = cn_walk_gen(ctx, ls, csr, CN_STOP_CHUNK | CN_STOP_FLUSH);
    const int flush = rn == CN_FLUSH;
    if (!flush) cn_save(sn, ctx, ls);
    cn_restore(s0, ctx, ls);
    g_spu_trampoline_fn = tramp0;
    t_cn_ref = 1;
    const uint32_t rl = ref(ctx, ls, csr);
    t_cn_ref = 0;
    spr_csr(SPR_CSR_RZ);
    if (flush) { CN_ST(skipped); return rl; }
    const uint64_t n = __atomic_fetch_add(&s_cn_st.checked, 1, __ATOMIC_RELAXED);
    int failed = 0;
    if (rn != rl) cn_fail("the way out (0xFFFFFFFD: the next chunk; 0xFFFFFFFF: through the context; else the return address)", rn, rl, &failed);
    for (int i = 0; i < 128 && !failed; i++) {
        const int keep = i == 1 || i == 3 || i >= 80 || (rl == CN_STOP ? (i == 6 || i == 7 || i == 13 || i == 16 || i == 43) : i == 0);
        if (keep && memcmp(&sn->gpr[i], &ctx->gpr[i], 16)) {
            char what[96];
            snprintf(what, sizeof what, "r%d (word 0 shown; host %08X %08X %08X %08X)", i, sn->gpr[i]._u32[0], sn->gpr[i]._u32[1],
                     sn->gpr[i]._u32[2], sn->gpr[i]._u32[3]);
            cn_fail(what, sn->gpr[i]._u32[0], ctx->gpr[i]._u32[0], &failed);
        }
    }
    uint32_t f1[CN_NF];
    cn_fields(f1, ctx);
    for (int i = rl == CN_STOP ? 1 : 0; i < CN_NF && !failed; i++)
        if (sn->f[i] != f1[i]) cn_fail(cn_fname[i], sn->f[i], f1[i], &failed);
    if (!failed && memcmp(sn->ls, ls, 0x40000)) {
        uint32_t a = 0;
        while (sn->ls[a] == ls[a]) a++;
        cn_fail("local store, first byte that differs at", a, a, &failed);
    }
    if (CN_UNLIKELY(failed ? s_cn_dump != NULL : (s_cn_cap != NULL && n % s_cn_cap_every == 0))) cn_capture(s0, ctx, ls, rl, failed);
    if ((n & 0x3FFFFu) == 0x3FFFFu) cn_stats_print("check");
    return rl;
}

/* The entry at 0x5028 (spu_hle_cull_walk.h). 1 and *ret: done. 0: the knob is off, the walker as before.
 * `chain`: the regions, `merged`: the merged function, `ok`: its constants are in local store, `walk`: the merged
 * function is what would run (INFAMOUS1_CULL_WALK). */
CN_I int inf1_cull_native(spu_context* ctx, uint8_t* ls, uint32_t csr, cn_fn chain, cn_fn merged, int (*ok)(const spu_context*),
                          const int walk, uint32_t* ret)
{
    int m = s_cn_mode;
    if (CN_UNLIKELY(m < 0)) m = cn_mode_init();
    if (__builtin_expect(m == CN_OFF, 1)) return 0;
    if (CN_UNLIKELY(t_cn_ref)) { *ret = CN_STOP; return 1; }
    /* cn_walk_gen is the merged function's code: it needs the constants that one was compiled with */
    if (CN_UNLIKELY(!ok(ctx))) { *ret = chain(ctx, ls, csr); return 1; }
    if (__builtin_expect(m == CN_ON, 1)) { *ret = cn_walk_gen(ctx, ls, csr, 0); return 1; }
    if (m == CN_AB) {
        if (!cn_ab_on()) return 0;
        *ret = cn_walk_gen(ctx, ls, csr, 0); return 1;
    }
    CN_ST(entries);
    for (;;) {
        uint32_t r;
        if (m == CN_CHECK) r = cn_check_unit(ctx, ls, csr, walk ? merged : chain);
        else r = cn_walk_gen(ctx, ls, csr, CN_STOP_CHUNK);
        if (r != CN_STOP) { CN_ST(left); *ret = r; return 1; }
        CN_ST(units);
        if (CN_UNLIKELY(!ok(ctx))) { *ret = chain(ctx, ls, csr); return 1; }
    }
}

#else  /* no generated walker in this build */

void inf1_spu_cull_native_set_mode(int m) { (void)m; }
uint64_t inf1_spu_cull_native_mismatches(void) { return 0; }
uint64_t inf1_spu_cull_native_checked(void) { return 0; }

#endif

#endif /* INF1_SPU_HLE_CULL_NATIVE_H */
