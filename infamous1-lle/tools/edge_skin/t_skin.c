/* t_skin.c -- the skinning code of SPU job jobmod_2e6aac472eee (inFAMOUS 1's Edge geometry; entries 0xDC40, 0xDC60,
 * 0xDC78, threaded pieces 0xDFB0..0xF3A0) three ways from the same state:
 *   lifted  the lifter's blocks through the exact helpers (the reference),
 *   chain   the regions as shipped: one region a piece, registers through the context at every jump,
 *   merged  spu_regions.py --merge: one function, registers in locals.
 * After each case: all of local store, all 128 registers, pc and the way out must be the same in all three.
 * Method after the inFAMOUS 2 PC port's rpi/edge-geom-kernels/RESEARCH.md (MIT): random but realistic local store,
 * a share of the floats replaced by edge values, whole-LS compare.
 *   t_skin fuzz <jobmod .bin> <cases> <seed> <mut per 1000> [nolift]
 *   t_skin bench <jobmod .bin> [reps]
 *   t_skin gate <jobmod .bin> <cases> <seed> <mut>     (stage built with the port's wrapper: knob on against knob off)
 *   t_skin check <jobmod .bin> <cases> <seed> <mut>    (the wrapper's own check mode on every case; its count of
 *                                                      differences must be 0, and the state the regions' alone)
 *   t_skin replay <capture file> [reps]                inputs captured in the game (INFAMOUS1_EDGE_NATIVE_CAPTURE):
 *                                                      three-way compare of each, then chain against merged timed */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include "spu_context.h"

uint32_t t_chain(spu_context* ctx, uint32_t root);
uint32_t t_merged(spu_context* ctx, uint32_t root);
int t_merged_ok(spu_context* ctx, uint32_t root);
uint32_t t_rz(int on);
void inf1_spu_edge_skin_set_mode(int m);
uint64_t inf1_spu_edge_skin_mismatches(void);
uint64_t inf1_spu_edge_skin_merged_calls(void);
int t_lifted(spu_context* ctx, unsigned long* steps);
extern unsigned long t_lifted_cap;
#ifdef SPU_REGION_COVER
uint8_t spr_cov[0x10000];
unsigned long spr_slow_n;
#endif

static void die(const char* s) { fprintf(stderr, "t_skin: unexpected %s\n", s); abort(); }
uint32_t g_spu_depth_max = 64;
int g_spu_ls_dbg, g_spu_ls_watch_n, g_spu_smc_watch;
volatile int g_spu_direct = 1;
uint8_t g_spu_stack_reset_hint[1024];
int g_spu_regions = 1;
void spu_regions_init(void) {}
void spu_ls_watch_slow(const struct spu_context* c, uint32_t lsa, int is_write, const uint8_t* p, uint32_t pc, uint32_t lr) { (void)c; (void)lsa; (void)is_write; (void)p; (void)pc; (void)lr; die("spu_ls_watch_slow"); }
#ifndef T_GATE
void inf1_spu_edge_skin_set_mode(int m) { (void)m; die("gate (stage without the wrapper)"); }
uint64_t inf1_spu_edge_skin_mismatches(void) { return 0; }
uint64_t inf1_spu_edge_skin_merged_calls(void) { return 0; }
#endif
int spu_regions_image_on(const char* n) { (void)n; return 1; }
int spu_regions_hook_on(const char* n, uint32_t a) { (void)n; (void)a; return 1; }
void spu_regions_const_changed(int* on, const char* n, const spu_context* c, uint32_t a) { (void)on; (void)n; (void)c; fprintf(stderr, "t_skin: constant at 0x%05X changed\n", a); }
void spu_drain_call(spu_context* c, uint32_t r) { (void)c; (void)r; die("spu_drain_call"); }
void spu_indirect_branch(spu_context* c) { (void)c; die("spu_indirect_branch"); }
u128 spu_rdch(spu_context* c, uint32_t ch) { (void)c; (void)ch; die("spu_rdch"); u128 z; memset(&z, 0, sizeof z); return z; }
void spu_wrch(spu_context* c, uint32_t ch, u128 v) { (void)c; (void)ch; (void)v; die("spu_wrch"); }
uint32_t spu_rchcnt(spu_context* c, uint32_t ch) { (void)c; (void)ch; die("spu_rchcnt"); return 0; }
void spu_stop(spu_context* c) { (void)c; die("spu_stop"); }
void spu_halt(spu_context* c) { (void)c; die("spu_halt"); }
void spu_img_restore(spu_context* c, int32_t i) { (void)c; (void)i; die("spu_img_restore"); }

static uint64_t s_rng = 0x9E3779B97F4A7C15ull;
static uint64_t rnd(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return s_rng; }
static uint32_t rn(uint32_t n) { return (uint32_t)(rnd() % n); }
static float rf(float lo, float hi) { return lo + (hi - lo) * (float)(rnd() >> 40) / 16777216.0f; }
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static uint32_t odd_bits(void)
{
    static const uint32_t k[] = { 0u, 0x80000000u, 1u, 0x80000001u, 0x007FFFFFu, 0x00800000u, 0x7F7FFFFFu, 0xFF7FFFFFu,
                                  0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFFFFFFFu, 0x7F800001u, 0x3F800000u, 0xBF800000u,
                                  0x7E000000u, 0x5E800000u, 0xDE7FFFFFu, 0x5F000000u, 0x7F000000u, 0xFF000000u, 0x7EFFFFFFu,
                                  0x00FFFFFFu, 0x80800000u, 0x3F7FFFFFu, 0x3F800001u, 0x5F7FFFFFu, 0x20000000u, 0x1F800000u };
    const uint32_t r = rn(48);
    if (r < sizeof k / sizeof k[0]) return k[r];
    if (r < 38) return (uint32_t)rnd();
    if (r < 43)         /* small: products and sums that underflow (the host flushes to a signed zero, the SPU to +0) */
        return fbits(rf(-1.0f, 1.0f) / (float)(1ull << rn(63)) / (float)(1ull << rn(63)));
    return fbits(rf(-1.0f, 1.0f) * (float)(1ull << rn(63)) * (float)(1ull << rn(63)));
}
static uint32_t s_mut;      /* floats per 1000 from the edges */
static uint32_t s_zeros;    /* this case: half of the floats a zero of either sign (sums of products that are -0 on the host) */
static uint32_t val(float f) { if (s_zeros && rn(2)) return rn(2) ? 0x80000000u : 0u; return (s_mut && rn(1000) < s_mut) ? odd_bits() : fbits(f); }
static void w32(uint8_t* ls, uint32_t a, uint32_t v) { a &= 0x3FFFFu; ls[a] = (uint8_t)(v >> 24); ls[(a + 1) & 0x3FFFF] = (uint8_t)(v >> 16); ls[(a + 2) & 0x3FFFF] = (uint8_t)(v >> 8); ls[(a + 3) & 0x3FFFF] = (uint8_t)v; }
static void w16(uint8_t* ls, uint32_t a, uint32_t v) { a &= 0x3FFFFu; ls[a] = (uint8_t)(v >> 8); ls[(a + 1) & 0x3FFFF] = (uint8_t)v; }

static uint8_t* s_mod; static size_t s_modn;
enum { K_FUZZ = 0, K_BENCH1 = 1, K_BENCH4 = 2, K_BENCHMIX = 3 };
static unsigned long s_ncodes;

/* A call as 0x9740 makes it: r3 the matrices (48 bytes each: three rows), r4 the weights (a quadword a step), r5 the
 * bone list of the vertices with more than one bone (16 bits an entry: the matrix's offset, +4 when another bone
 * follows), r6 the bone list of the four-at-a-time pieces (four 16-bit offsets a step), r7 the control bytes (one a
 * step: which piece runs next, an index into the 8-entry table the entry builds; 8 ends), r8 / r9 / r10 the
 * positions, normals and tangents (16 bytes a vertex, four a step, in place). Whatever the streams hold the code
 * does something defined (a byte or an entry that is not one of the table's sends it to an address outside: the
 * way out "3"), so the fuzz also feeds it streams that are not well formed. */
static uint32_t make_case(spu_context* ctx, uint8_t* ls, int kind, uint32_t steps)
{
    static uint64_t fill[0x40000 / 8];
    s_zeros = kind == K_FUZZ && rn(16) == 0;
    if (kind == K_FUZZ && rn(4) == 0) memset(ls, 0, 0x40000);
    else { for (size_t i = 0; i < 0x40000 / 8; i++) fill[i] = rnd(); memcpy(ls, fill, 0x40000); }
    memcpy(ls + 0x4000, s_mod, s_modn);
    for (int i = 0; i < 128; i++) for (int k = 0; k < 4; k++)
        ctx->gpr[i]._u32[k] = (kind != K_FUZZ || rn(3)) ? fbits(rf(-50.0f, 50.0f)) : rn(2) ? (uint32_t)rnd() : odd_bits();
    const uint32_t nb = 1 + rn(kind == K_FUZZ ? 80 : 40);
    uint32_t mats = 0x12000u, wts = 0x14000u, lnk = 0x1C000u, quad = 0x1D000u, codes = 0x1E000u;
    uint32_t pos = 0x20000u, nrm = 0x28000u, tan = 0x30000u, sp = 0x3F000u;
    if (kind == K_FUZZ) {
        sp -= 16u * rn(0x80);
        if (rn(20) == 0) codes += rn(64);                   /* the control bytes at any alignment */
        if (rn(20) == 0) lnk += 2u * rn(32);
        if (rn(20) == 0) quad += 8u * rn(8);
        if (rn(40) == 0) lnk += 1;
        if (rn(40) == 0) quad += rn(8);
        if (rn(40) == 0) wts += rn(16);
        if (rn(40) == 0) pos += rn(16);
        if (rn(60) == 0) mats += rn(16);
        if (rn(60) == 0) sp += rn(16);
        if (rn(80) == 0) nrm = pos + 16u * rn(64);          /* streams over each other */
        if (rn(80) == 0) tan = nrm;
        if (rn(80) == 0) wts = pos + 16u * rn(64);
        if (rn(150) == 0) pos = sp - 0x400u + 16u * rn(0x60);/* the vertices over the frame */
        if (rn(150) == 0) codes = pos + rn(256);            /* the control bytes under the stores */
        if (rn(150) == 0) lnk = pos + 2u * rn(128);
        if (rn(200) == 0) mats = pos;
        if (rn(300) == 0) pos |= (uint32_t)rnd() << 18;     /* bits above local store */
        if (rn(300) == 0) mats |= (uint32_t)rnd() << 18;
    }
    const float mext = kind == K_FUZZ && rn(8) == 0 ? (float)(1ull << rn(40)) : 2.0f;
    for (uint32_t i = 0; i < nb * 12; i++) w32(ls, mats + 4 * i, val(rf(-mext, mext)));
    const uint32_t nv = 4 * steps + 64;
    const float pext = kind == K_FUZZ && rn(8) == 0 ? (float)(1ull << rn(60)) : 100.0f;
    for (uint32_t i = 0; i < nv * 4; i++) {
        w32(ls, pos + 4 * i, val(rf(-pext, pext)));
        w32(ls, nrm + 4 * i, val(rf(-1.0f, 1.0f)));
        w32(ls, tan + 4 * i, val(rf(-1.0f, 1.0f)));
    }
    const uint32_t nw = 6 * steps + 64;
    for (uint32_t i = 0; i < nw * 4 && i < 0x8000 / 4; i++) w32(ls, wts + 4 * i, val(rf(0.0f, 1.0f)));
    /* the bone lists */
    const uint32_t more = kind == K_BENCH4 ? 4 : 3;         /* one entry in `more` ends a vertex's bones */
    for (uint32_t i = 0; i < 0x7F0; i++) {
        uint32_t e = 48u * rn(nb) | (kind == K_BENCH1 ? 0u : (kind == K_BENCH4 ? ((i & 3) != 3 ? 4u : 0u) : (rn(more) ? 4u : 0u)));
        if (kind == K_FUZZ && rn(400) == 0) e = (uint32_t)rnd();
        w16(ls, lnk + 2 * i, e);
    }
    for (uint32_t i = 0; i < 0x7F0; i++) {
        uint32_t e = 48u * rn(nb) | (kind == K_FUZZ || kind == K_BENCHMIX ? (rn(3) ? 0u : 4u) : 0u);
        if (kind == K_FUZZ && rn(400) == 0) e = (uint32_t)rnd();
        w16(ls, quad + 2 * i, e);
    }
    /* the control bytes */
    static const uint8_t legal[] = { 0, 0, 0, 2, 2, 4, 4, 6, 6, 6, 10, 10 };
    uint32_t n = 0;
    for (; n < steps; n++) {
        uint32_t c;
        switch (kind) {
        case K_BENCH1: c = 10; break;
        case K_BENCH4: c = 6; break;
        default: c = legal[rn(sizeof legal)]; break;
        }
        if (kind == K_FUZZ && rn(300) == 0) c = rn(3) ? 2u * rn(8) : (uint32_t)rnd();
        ls[(codes + n) & 0x3FFFF] = (uint8_t)(c | (kind == K_FUZZ && rn(4) == 0 ? rn(16) << 4 : 0));     /* only the low four bits count */
    }
    ls[(codes + n) & 0x3FFFF] = kind == K_FUZZ && rn(3) == 0 ? (rn(2) ? 12 : 14) : 8;
    if (kind != K_FUZZ) for (uint32_t i = 1; i < 32; i++) ls[(codes + n + i) & 0x3FFFF] = 8;
    s_ncodes += n;
    ctx->gpr[3]._u32[0] = mats; ctx->gpr[4]._u32[0] = wts; ctx->gpr[5]._u32[0] = lnk; ctx->gpr[6]._u32[0] = quad;
    ctx->gpr[7]._u32[0] = codes; ctx->gpr[8]._u32[0] = pos; ctx->gpr[9]._u32[0] = nrm; ctx->gpr[10]._u32[0] = tan;
    ctx->gpr[1]._u32[0] = sp;
    ctx->gpr[0]._u32[0] = kind == K_FUZZ && rn(50) == 0 ? (uint32_t)rnd() : 0x97A8u;
    static const uint32_t roots[] = { 0xDC40u, 0xDC60u, 0xDC78u };
    return roots[rn(3)];
}

static spu_context* mkctx(uint8_t** ls)
{
    spu_context* c = calloc(1, sizeof *c);
    *ls = aligned_alloc(4096, 0x40000 + 4096);
    memset(*ls, 0, 0x40000 + 4096);
    c->ls = *ls; c->host_depth = 1;
    return c;
}
static void cpy(spu_context* d, const spu_context* s) { memcpy(d->gpr, s->gpr, sizeof s->gpr); memcpy(d->ls, s->ls, 0x40000); d->pc = s->pc; }
static int same(const char* an, const spu_context* a, const char* bn, const spu_context* b, int ka, int kb, int say)
{
    int bad = 0;
    if (ka != kb || (a->pc & 0xFFFFFFFFu) != (b->pc & 0xFFFFFFFFu)) { bad = 1; if (say) fprintf(stderr, "  %s leaves %d pc=0x%X, %s leaves %d pc=0x%X\n", an, ka, (unsigned)a->pc, bn, kb, (unsigned)b->pc); }
    for (int i = 0; i < 128; i++) if (memcmp(&a->gpr[i], &b->gpr[i], 16)) {
        bad = 1;
        if (say) fprintf(stderr, "  r%d: %s %08X %08X %08X %08X, %s %08X %08X %08X %08X\n", i, an, a->gpr[i]._u32[0], a->gpr[i]._u32[1], a->gpr[i]._u32[2], a->gpr[i]._u32[3],
                         bn, b->gpr[i]._u32[0], b->gpr[i]._u32[1], b->gpr[i]._u32[2], b->gpr[i]._u32[3]);
    }
    if (memcmp(a->ls, b->ls, 0x40000)) {
        bad = 1; int n = 0;
        for (uint32_t q = 0; q < 0x40000 && say; q += 16) if (memcmp(a->ls + q, b->ls + q, 16) && n++ < 6) {
            fprintf(stderr, "  LS 0x%05X: %s", q, an); for (int k = 0; k < 16; k++) fprintf(stderr, " %02X", a->ls[q + k]);
            fprintf(stderr, "\n            %s", bn); for (int k = 0; k < 16; k++) fprintf(stderr, " %02X", b->ls[q + k]); fprintf(stderr, "\n");
        }
    }
    return !bad;
}
static double now(void) { return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static volatile long s_case; static uint64_t s_seed0;
static const char* volatile s_where = "";
static void on_alarm(int s) { (void)s; fprintf(stderr, "t_skin: case %ld (seed %llu) does not end (%s)\n", s_case, (unsigned long long)s_seed0, s_where); _exit(3); }

/* one of the three: returns the way out (2 returned through r0, 3 left through a register, 1 any other transfer) */
static int run_region(spu_context* c, uint32_t root, int merged)
{
    c->tramp_fn = NULL;
    t_rz(1);
    const uint32_t r = merged ? t_merged(c, root) : t_chain(c, root);
    t_rz(0);
    (void)r;                                /* SPR_TRAMP or the pc returned to: a return to 0xFFFFFFFF reads as either */
    if (c->tramp_fn == NULL) return 2;
    return c->tramp_fn == spu_indirect_branch ? 3 : 1;
}

int main(int argc, char** argv)
{
    if (argc < 3) { fprintf(stderr, "usage: t_skin fuzz|bench|gate <jobmod .bin> ...\n"); return 2; }
    FILE* f = fopen(argv[2], "rb"); if (!f) { perror(argv[2]); return 2; }
    s_mod = malloc(0x40000); s_modn = fread(s_mod, 1, 0x3C000, f); fclose(f);
    uint8_t *l0, *la, *lb, *lc;
    spu_context *c0 = mkctx(&l0), *ca = mkctx(&la), *cb = mkctx(&lb), *cc = mkctx(&lc);
    signal(SIGALRM, on_alarm);
    if (!strcmp(argv[1], "replay")) {
        FILE* cf = fopen(argv[2], "rb"); if (!cf) { perror(argv[2]); return 2; }
        const int reps = argc > 3 ? atoi(argv[3]) : 200;
        uint32_t head[2]; long n = 0, bad = 0; double tc = 0, tm = 0;
        while (fread(head, 4, 2, cf) == 2 && head[0] == 0x4E4B5345u && fread(c0->gpr, 16, 128, cf) == 128 && fread(l0, 1, 0x40000, cf) == 0x40000) {
            const uint32_t root = head[1]; c0->pc = root; n++;
            cpy(ca, c0); cpy(cb, c0); cpy(cc, c0);
            if (!t_merged_ok(cb, root)) { printf("record %ld: constants differ, not run\n", n); continue; }
            unsigned long st = 0;
            int ka = run_region(ca, root, 0), kb = run_region(cb, root, 1), kc = t_lifted(cc, &st);
            if (!same("chain", ca, "merged", cb, ka, kb, 1) || !same("lifted", cc, "merged", cb, kc, kb, 1)) { bad++; printf("record %ld (root 0x%X): DIFFERENT\n", n, root); }
            double best[2] = { 1e30, 1e30 };
            for (int r = 0; r < reps; r++) {
                cpy(ca, c0); double t0 = now(); (void)run_region(ca, root, 0); double t1 = now(); if (t1 - t0 < best[0]) best[0] = t1 - t0;
                cpy(cb, c0); t0 = now(); (void)run_region(cb, root, 1); t1 = now(); if (t1 - t0 < best[1]) best[1] = t1 - t0;
            }
            tc += best[0]; tm += best[1];
            if (n <= 12) printf("record %ld root 0x%X: way out %d, %lu lifted blocks; chain %.0f ns, merged %.0f ns (x%.2f)\n", n, root, ka, st, best[0], best[1], best[0] / best[1]);
        }
        printf("replay: %ld records, %ld different; chain %.0f ns, merged %.0f ns a call on average (x%.2f)\n", n, bad, n ? tc / n : 0, n ? tm / n : 0, tm > 0 ? tc / tm : 0);
        return bad ? 1 : 0;
    }
    if (!strcmp(argv[1], "fuzz") || !strcmp(argv[1], "gate") || !strcmp(argv[1], "check")) {
        const int gate = argv[1][0] == 'g' ? 1 : argv[1][0] == 'c' ? 2 : 0;
        const long cases = argc > 3 ? strtol(argv[3], NULL, 0) : 1000;
        s_seed0 = argc > 4 ? strtoull(argv[4], NULL, 0) : 1; s_rng ^= s_seed0 * 0xD1342543DE82EF95ull; for (int i = 0; i < 8; i++) rnd();
        s_mut = argc > 5 ? (uint32_t)strtoul(argv[5], NULL, 0) : 0;
        const int nolift = argc > 6 && !strcmp(argv[6], "nolift");
        long bad = 0, out2 = 0, out3 = 0, notok = 0, endless = 0; unsigned long lsteps = 0;
        const long skip = getenv("T_SKIN_FROM") ? strtol(getenv("T_SKIN_FROM"), NULL, 0) : 0;
        const char* const first = getenv("T_SKIN_FIRST");
        for (s_case = 0; s_case < cases; s_case++) {
            const uint32_t steps = rn(8) ? rn(40) : rn(400);
            const uint32_t root = make_case(c0, l0, K_FUZZ, steps);
            c0->pc = root;
            if (s_case < skip) continue;            /* T_SKIN_FROM=<case>: the cases before it are made, not run */
            alarm(first ? 15 : 60);
            cpy(ca, c0); cpy(cb, c0); cpy(cc, c0);
            /* The lifted code first, block by block with a limit: fed streams that are not well formed, the code can
             * go round for ever (all three ways do: seed 11, case 465921 of the 2026-12-26 run); such a case is
             * counted and left out, there is no end state to compare. */
            t_lifted_cap = first ? 0 : 2000000; s_where = "lifted";
            int kc = t_lifted(cc, gate || nolift ? NULL : &lsteps);
            if (kc == -2) { endless++; alarm(0); continue; }
            if (gate || nolift) cpy(cc, c0);
            if (first) {                            /* T_SKIN_FIRST=lifted|merged: that way first, to see which ways a case that does not end hangs in */
                if (first[0] == 'l') { s_where = "lifted (first)"; (void)t_lifted(cc, NULL); }
                else { s_where = "merged (first)"; (void)run_region(cb, root, 1); }
                fprintf(stderr, "case %ld: %s ends\n", s_case, first);
                cpy(cb, c0); cpy(cc, c0);
            }
            int ka, kb;
            if (gate) {
                /* the port's wrapper: the root's region with the knob off, then on */
                setenv("INFAMOUS1_EDGE_NATIVE", "0", 1); inf1_spu_edge_skin_set_mode(0);
                ka = run_region(ca, root, 0);
                inf1_spu_edge_skin_set_mode(gate == 2 ? 2 : 1);
                kb = run_region(cb, root, 0);
            } else {
                if (!t_merged_ok(cb, root)) { notok++; continue; }
                s_where = "regions"; ka = run_region(ca, root, 0);
                s_where = "merged"; kb = run_region(cb, root, 1);
            }
            int ok = same("chain", ca, "merged", cb, ka, kb, 0);
            if (!nolift && !gate) { ok = ok && same("lifted", cc, "merged", cb, kc, kb, 0); }
            alarm(0);
            if (ka == 2) out2++; else out3++;
            if (!ok) {
                if (bad++ < 4) {
                    fprintf(stderr, "DIFFERENCE case %ld seed %llu root 0x%X steps %u\n", s_case, (unsigned long long)s_seed0, root, steps);
                    same("chain", ca, "merged", cb, ka, kb, 1);
                    if (!nolift && !gate) same("lifted", cc, "merged", cb, kc, kb, 1);
                }
            }
        }
        printf("%s: %ld cases (seed %llu, mut %u/1000): %ld differences; %ld returned, %ld left through a register, %ld not run (constants), %ld never end; %lu control bytes, %lu lifted blocks\n",
               gate == 2 ? "check" : gate ? "gate" : "fuzz", cases, (unsigned long long)s_seed0, s_mut, bad, out2, out3, notok, endless, s_ncodes, lsteps);
        if (gate) {
            printf("  the wrapper: %llu calls by the merged functions, check counted %llu differences\n", (unsigned long long)inf1_spu_edge_skin_merged_calls(), (unsigned long long)inf1_spu_edge_skin_mismatches());
            if (inf1_spu_edge_skin_merged_calls() == 0 || inf1_spu_edge_skin_mismatches() != 0) bad++;
        }
#ifdef SPU_REGION_COVER
        { int n = 0; printf("blocks reached:"); for (int a = 0xDC40; a < 0xF400; a += 4) if (spr_cov[a >> 2]) { printf(" %X", a); n++; } printf(" (%d); recomputed stretches %lu\n", n, spr_slow_n); }
#endif
        return bad ? 1 : 0;
    }
    if (!strcmp(argv[1], "bench")) {
        const int reps = argc > 3 ? atoi(argv[3]) : 300;
        static const char* const kn[] = { "", "one bone, four at a time (control 10)", "more bones (control 6, three more each)", "mixed controls" };
        static const uint32_t rts[] = { 0xDC40u, 0xDC60u, 0xDC78u };
        static const char* const rn_[] = { "0xDC40", "0xDC60", "0xDC78" };
        for (int kind = K_BENCH1; kind <= K_BENCHMIX; kind++) for (int ri = 0; ri < 3; ri++) for (uint32_t steps = 16; steps <= 256; steps *= 4) {
            s_rng = 0x1234567 + (uint64_t)kind * 77 + steps; for (int i = 0; i < 8; i++) rnd();
            (void)make_case(c0, l0, kind, steps);
            const uint32_t root = rts[ri];
            c0->pc = root;
            double best[3] = { 1e30, 1e30, 1e30 }; int k[2] = { 0, 0 };
            for (int r = 0; r < reps; r++) {
                double t0 = now(); cpy(ca, c0); double t1 = now(); if (t1 - t0 < best[2]) best[2] = t1 - t0;
                t0 = now(); k[0] = run_region(ca, root, 0); t1 = now(); if (t1 - t0 < best[0]) best[0] = t1 - t0;
                cpy(cb, c0);
                t0 = now(); k[1] = run_region(cb, root, 1); t1 = now(); if (t1 - t0 < best[1]) best[1] = t1 - t0;
            }
            const int ok = same("chain", ca, "merged", cb, k[0], k[1], 1);
            printf("%-42s %s %3u steps: chain %8.0f ns, merged %8.0f ns  x%.2f  (way out %d)%s\n", kn[kind], rn_[ri], steps, best[0], best[1], best[0] / best[1], k[0], ok ? "" : "  DIFFERENT");
        }
        return 0;
    }
    return 2;
}
