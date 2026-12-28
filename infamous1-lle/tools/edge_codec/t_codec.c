/* t_codec.c -- the vertex attribute codecs of SPU job jobmod_2e6aac472eee (inFAMOUS 1's Edge geometry: decoders
 * 0x9AC0 0x9C40 0x9E40 0x9E50 0xA000, encoder stubs 0x62B8 0x62D0 0x62E8 0x6300 0x6318 and their loops) three ways
 * from the same state:
 *   lifted  the lifter's blocks through the exact helpers (the reference),
 *   chain   what the game runs today: the root's region, then the lifted loop pieces through the dispatcher,
 *   merged  spu_regions.py --merge with conditional jumps (MERGE_COND): one function, registers in locals.
 * After each case: all of local store, all 128 registers, pc and the way out must be the same in all three.
 *   t_codec fuzz <jobmod .bin> <cases> <seed> <mut per 1000> [nolift]
 *   t_codec bench <jobmod .bin> [reps]
 *   t_codec gate <jobmod .bin> <cases> <seed> <mut>   (stage with the port's wrapper: INFAMOUS1_NATIVE_EDGE 1 against 0)
 *   t_codec check <jobmod .bin> <cases> <seed> <mut>  (the wrapper's own check mode on every case: it must count no
 *                                                     difference, and leave the state the old way leaves)
 *   t_codec replay <capture file> [reps]              inputs captured in the game (INFAMOUS1_NATIVE_EDGE_CAPTURE)
 * Method after tools/edge_skin/t_skin.c (and the inFAMOUS 2 PC port's whole-LS compare, MIT). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include "spu_context.h"

uint32_t t_chain(spu_context* ctx, uint32_t root, uint32_t csr);
uint32_t t_wrapped(spu_context* ctx, uint32_t root, uint32_t csr);
uint32_t t_merged(spu_context* ctx, uint32_t root, uint32_t csr);   /* csr: the caller's mode, as a hook passes it */
int t_merged_ok(spu_context* ctx, uint32_t root);
uint32_t t_rz(int on);
void t_lifted_tail(spu_context* ctx);
void inf1_spu_edge_codec_set_mode(int m);
uint64_t inf1_spu_edge_codec_mismatches(void);
uint64_t inf1_spu_edge_codec_native_calls(void);
int t_lifted(spu_context* ctx, unsigned long* steps);
extern unsigned long t_lifted_cap;
#ifdef SPU_REGION_COVER
uint8_t spr_cov[0x10000];
unsigned long spr_slow_n;
#endif

static void die(const char* s) { fprintf(stderr, "t_codec: unexpected %s\n", s); abort(); }
uint32_t g_spu_depth_max = 64;
int g_spu_ls_dbg, g_spu_ls_watch_n, g_spu_smc_watch;
volatile int g_spu_direct = 1;
uint8_t g_spu_stack_reset_hint[1024];
int g_spu_regions = 1;
void spu_regions_init(void) {}
void spu_ls_watch_slow(const struct spu_context* c, uint32_t lsa, int is_write, const uint8_t* p, uint32_t pc, uint32_t lr) { (void)c; (void)lsa; (void)is_write; (void)p; (void)pc; (void)lr; die("spu_ls_watch_slow"); }
#ifndef T_GATE
void inf1_spu_edge_codec_set_mode(int m) { (void)m; die("gate (stage without the wrapper)"); }
uint64_t inf1_spu_edge_codec_mismatches(void) { return 0; }
uint64_t inf1_spu_edge_codec_native_calls(void) { return 0; }
#endif
int spu_regions_image_on(const char* n) { (void)n; return 1; }
int spu_regions_hook_on(const char* n, uint32_t a) { (void)n; (void)a; return 1; }
void spu_regions_const_changed(int* on, const char* n, const spu_context* c, uint32_t a) { (void)on; (void)n; (void)c; fprintf(stderr, "t_codec: constant at 0x%05X changed\n", a); }
void spu_drain_call(spu_context* c, uint32_t r) { (void)c; (void)r; die("spu_drain_call"); }
/* the dispatcher, as far as the codecs need it: a jump into the codec runs the reference from there */
void spu_indirect_branch(spu_context* c) { t_lifted_tail(c); }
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
                                  0x00FFFFFFu, 0x80800000u, 0x3F7FFFFFu, 0x3F800001u, 0x5F7FFFFFu, 0x20000000u, 0x1F800000u,
                                  0x4F000000u, 0xCF000000u, 0x4EFFFFFFu, 0x4F800000u, 0x477FFF00u, 0x47800000u, 0xC7000000u };
    const uint32_t r = rn(52);
    if (r < sizeof k / sizeof k[0]) return k[r];
    if (r < 42) return (uint32_t)rnd();
    if (r < 47) return fbits(rf(-1.0f, 1.0f) / (float)(1ull << rn(63)) / (float)(1ull << rn(63)));
    return fbits(rf(-1.0f, 1.0f) * (float)(1ull << rn(63)) * (float)(1ull << rn(63)));
}
static int s_spoil;
static uint32_t s_mut;      /* floats per 1000 from the edges */
static uint32_t s_zeros;    /* this case: half of the floats a zero of either sign */
static uint32_t val(float f) { if (s_zeros && rn(2)) return rn(2) ? 0x80000000u : 0u; return (s_mut && rn(1000) < s_mut) ? odd_bits() : fbits(f); }
static void w32(uint8_t* ls, uint32_t a, uint32_t v) { a &= 0x3FFFFu; ls[a] = (uint8_t)(v >> 24); ls[(a + 1) & 0x3FFFF] = (uint8_t)(v >> 16); ls[(a + 2) & 0x3FFFF] = (uint8_t)(v >> 8); ls[(a + 3) & 0x3FFFF] = (uint8_t)v; }
static void w16(uint8_t* ls, uint32_t a, uint32_t v) { a &= 0x3FFFFu; ls[a] = (uint8_t)(v >> 8); ls[(a + 1) & 0x3FFFF] = (uint8_t)v; }

static uint8_t* s_mod; static size_t s_modn;
static const uint32_t s_roots[10] = { 0x9AC0u, 0x9C40u, 0x9E40u, 0x9E50u, 0xA000u, 0x62B8u, 0x62D0u, 0x62E8u, 0x6300u, 0x6318u };
static const char* const s_rname[10] = { "dec F32", "dec F16", "dec U8", "dec S16", "dec X11Y11Z10", "enc S16", "enc U8", "enc F16", "enc X11Y11Z10", "enc F32" };
static unsigned long s_nverts;
enum { K_FUZZ = 0, K_BENCH = 1 };
#define LINK_DEC 0x93E8u        /* the return address of `bisl $r0, $r54` at 0x93E4 */
#define LINK_ENC 0x4918u        /* of `brsl $r0, 0x5E90` at 0x4914 (0x5E90 jumps to the stubs through 0x6280) */
#define MOD_END 0x112C0u

/* A random but meaningful call. Decoders (as 0x93E4 calls them): r3 the source stream (any alignment), r4 its stride
 * in bytes, r5 the destination (a quadword a vertex), r6 the components (1-4), r7 the vertex count, r8 / r9 the
 * scale and bias quadwords. Encoder stubs (as 0x6298 jumps to them): r21 the source (a quadword a vertex, the uniform
 * table), r23 the output stream, r5 its stride, r6 the components, r7 the vertex index stream (16 bits each),
 * r11 the count, r18 / r19 the scale and bias. Every other register random. The code does something defined for any
 * of it; the fuzz also gives values outside the meaningful ranges now and then. */
static uint32_t make_case(spu_context* ctx, uint8_t* ls, int kind, int ri, uint32_t nv)
{
    static uint64_t fill[0x40000 / 8];
    s_zeros = kind == K_FUZZ && rn(16) == 0;
    if (kind == K_FUZZ && rn(4) == 0) memset(ls, 0, 0x40000);
    else { for (size_t i = 0; i < 0x40000 / 8; i++) fill[i] = rnd(); memcpy(ls, fill, 0x40000); }
    memcpy(ls + 0x4000, s_mod, s_modn);
    /* T_CODEC_SPOIL=1: a bit of the module's data (its tables, 0x10600 on) flipped in a quarter of the cases. Where
     * the merged function folded that word, its _merged_ok says no and the wrapper falls back (counted "not run");
     * where it did not, both ways read the same byte. A difference would be a folded word left unchecked */
    if (s_spoil && rn(4) == 0) ls[0x10600u + rn(MOD_END - 0x10600u)] ^= (uint8_t)(1u << rn(8));
    for (int i = 0; i < 128; i++) for (int k = 0; k < 4; k++)
        ctx->gpr[i]._u32[k] = (kind != K_FUZZ || rn(3)) ? fbits(rf(-50.0f, 50.0f)) : rn(2) ? (uint32_t)rnd() : odd_bits();
    const uint32_t root = s_roots[ri];
    const int dec = ri < 5;
    const uint32_t ncomp = kind == K_FUZZ && rn(30) == 0 ? (rn(2) ? 0u : (uint32_t)rnd()) : 1 + rn(4);
    uint32_t stride = 4u * (1 + rn(16));
    if (kind == K_FUZZ) { if (rn(4) == 0) stride = 1 + rn(64); if (rn(60) == 0) stride = (uint32_t)rnd() & 0x1FFu; }
    /* (not larger: the 0xA000 loop counts with `mpy`, 16 bits, of the stride times up to 64; with a stride past 0x1FF its
     * counter runs up to 2^26 rounds over all of local store on the SPU too, and such a case only stores over the
     * module and is left out below, after minutes of the lifted reference) */
    else stride = 16;
    s_nverts += nv;
    /* the streams: a quadword a vertex on the uniform side, `stride` bytes a vertex on the packed side */
    uint32_t uni = 0x12000u + 16u * rn(0x80), pk = 0x24000u + rn(0x400), idx = 0x3A000u + 2u * rn(0x100);
    if (kind == K_FUZZ) {
        if (rn(8) == 0) pk &= ~15u;
        if (rn(30) == 0) uni += rn(16);                     /* the quadword side not aligned */
        if (rn(60) == 0) pk = uni + rn(0x200);              /* streams over each other */
        if (rn(60) == 0) idx = uni + 2u * rn(0x100);
        if (rn(200) == 0) uni |= (uint32_t)rnd() << 18;     /* bits above local store */
        if (rn(200) == 0) pk |= (uint32_t)rnd() << 18;
    }
    const float ext = kind == K_FUZZ && rn(8) == 0 ? (float)(1ull << rn(40)) : 4.0f;
    for (uint32_t i = 0; i < (nv + 16) * 4 && i < 0x10000 / 4; i++) w32(ls, uni + 4 * i, val(rf(-ext, ext)));
    for (uint32_t i = 0; i < 0x3000 / 4; i++) w32(ls, pk + 4 * i, (uint32_t)rnd());
    for (uint32_t i = 0; i < nv + 16 && i < 0x1000; i++) w16(ls, idx + 2 * i, kind == K_FUZZ && rn(200) == 0 ? (uint32_t)rnd() : rn(nv + 1));
    const uint32_t sc = val(rf(-2.0f, 2.0f)), bi = val(rf(-2.0f, 2.0f));
    if (dec) {
        ctx->gpr[3]._u32[0] = pk; ctx->gpr[4]._u32[0] = stride; ctx->gpr[5]._u32[0] = uni; ctx->gpr[6]._u32[0] = ncomp; ctx->gpr[7]._u32[0] = nv;
        for (int k = 0; k < 4; k++) { ctx->gpr[8]._u32[k] = kind == K_FUZZ && rn(3) == 0 ? val(rf(-2.0f, 2.0f)) : sc; ctx->gpr[9]._u32[k] = kind == K_FUZZ && rn(3) == 0 ? val(rf(-2.0f, 2.0f)) : bi; }
        ctx->gpr[0]._u32[0] = LINK_DEC;
    } else {
        ctx->gpr[21]._u32[0] = uni; ctx->gpr[23]._u32[0] = pk; ctx->gpr[5]._u32[0] = stride; ctx->gpr[6]._u32[0] = ncomp; ctx->gpr[7]._u32[0] = idx;
        ctx->gpr[11]._u32[0] = nv;
        for (int k = 0; k < 4; k++) { ctx->gpr[18]._u32[k] = kind == K_FUZZ && rn(3) == 0 ? val(rf(-2.0f, 2.0f)) : sc; ctx->gpr[19]._u32[k] = kind == K_FUZZ && rn(3) == 0 ? val(rf(-2.0f, 2.0f)) : bi; }
        ctx->gpr[0]._u32[0] = LINK_ENC;
    }
    if (kind == K_FUZZ && rn(40) == 0) {                     /* another return address, never one in the module */
        uint32_t r = (uint32_t)rnd();
        if ((r & 0x3FFFCu) >= 0x4000u && (r & 0x3FFFCu) < MOD_END) r ^= 0x20000u;
        ctx->gpr[0]._u32[0] = r;
    }
    ctx->gpr[1]._u32[0] = 0x3F000u - 16u * rn(0x80);
    return root;
}

static spu_context* mkctx(uint8_t** ls)
{
    spu_context* c = calloc(1, sizeof *c);
    *ls = aligned_alloc(4096, 0x40000 + 4096);
    memset(*ls, 0, 0x40000 + 4096);
    c->ls = *ls; c->host_depth = 1;
    return c;
}
static void cpy(spu_context* d, const spu_context* s) { memcpy(d->gpr, s->gpr, sizeof s->gpr); memcpy(d->ls, s->ls, 0x40000); d->pc = s->pc; d->tramp_fn = NULL; }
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
static volatile uint32_t s_root, s_nv, s_stride;
static void on_alarm(int s) { (void)s; fprintf(stderr, "t_codec: case %ld (seed %llu, root 0x%X, %u verts, stride 0x%X) does not end (%s)\n", s_case, (unsigned long long)s_seed0, s_root, s_nv, s_stride, s_where); _exit(3); }

static int way(const spu_context* c) { return c->tramp_fn == NULL ? 2 : c->tramp_fn == spu_indirect_branch ? 3 : 1; }
static int inside(uint32_t pc) { pc &= 0x3FFFCu; return (pc >= 0x62B8u && pc < 0x6328u) || (pc >= 0x9AC0u && pc < 0xA1C0u) || (pc >= 0xAE00u && pc < 0xBB80u); }
/* 0 the old way (the root's region, then the lifted loop pieces to the codec's end, as the drain runs them),
 * 1 the merged function, 2 the port's wrapper (its knob decides), then the same drain */
static int run(spu_context* c, uint32_t root, int how)
{
    c->tramp_fn = NULL;
    const uint32_t csr = t_rz(1);
    if (how == 1) (void)t_merged(c, root, csr);
    else {
        /* the wrapper off (or falling back) leaves like the root's region: a lifted piece pending, which the game's
         * dispatcher runs next; the drain here does the same to the codec's end */
        if (how == 2) (void)t_wrapped(c, root, csr); else (void)t_chain(c, root, csr);
        while (c->tramp_fn && inside((uint32_t)c->pc)) {
            void (*f)(spu_context*) = c->tramp_fn;
            c->tramp_fn = NULL;
            t_rz(0); f(c); t_rz(1);
        }
    }
    t_rz(0);
    return way(c);
}

int main(int argc, char** argv)
{
    if (argc < 3) { fprintf(stderr, "usage: t_codec fuzz|bench|gate|check|replay <jobmod .bin> ...\n"); return 2; }
    uint8_t *l0, *la, *lb, *lc;
    spu_context *c0 = mkctx(&l0), *ca = mkctx(&la), *cb = mkctx(&lb), *cc = mkctx(&lc);
    signal(SIGALRM, on_alarm);
    /* T_CODEC_FPCR=rzfz: the thread runs SPU code as the device does with SPU_FLOAT_RZ=1 (spu_channels.c: FPCR round
     * toward zero + flush to zero while an SPU runs); default: round to nearest, as the device without it. The lifted
     * code's helpers pick their forms from FPCR, and the regions get it as csr */
    {
        const char* m = getenv("T_CODEC_FPCR");
        uint64_t v; __asm__ volatile("mrs %0, fpcr" : "=r"(v));
        if (m && !strcmp(m, "rzfz")) { v |= 0x01C00000ull; __asm__ volatile("msr fpcr, %0" :: "r"(v)); }
        else if (m && strcmp(m, "rn")) { fprintf(stderr, "T_CODEC_FPCR=%s: rn or rzfz\n", m); return 2; }
        __asm__ volatile("mrs %0, fpcr" : "=r"(v));
        fprintf(stderr, "t_codec: FPCR 0x%llX (%s)%s\n", (unsigned long long)v, (v & 0x01C00000ull) == 0x01C00000ull ? "toward zero, flush to zero: SPU_FLOAT_RZ=1" : "round to nearest",
#if defined(SPU_APPROX_FLOAT)
                ", lifted float approximate (PORT_SPU_APPROX_FLOAT=ON)"
#else
                ", lifted float exact"
#endif
        );
    }
    if (!strcmp(argv[1], "replay")) {
        FILE* cf = fopen(argv[2], "rb"); if (!cf) { perror(argv[2]); return 2; }
        const int reps = argc > 3 ? atoi(argv[3]) : 200;
        uint32_t head[2]; long n = 0, bad = 0; double tc = 0, tm = 0;
        while (fread(head, 4, 2, cf) == 2 && head[0] == 0x43444345u && fread(c0->gpr, 16, 128, cf) == 128 && fread(l0, 1, 0x40000, cf) == 0x40000) {
            const uint32_t root = head[1]; c0->pc = root; n++;
            cpy(ca, c0); cpy(cb, c0); cpy(cc, c0);
            if (!t_merged_ok(cb, root)) { printf("record %ld: constants differ, not run\n", n); continue; }
            unsigned long st = 0;
            int ka = run(ca, root, 0), kb = run(cb, root, 1), kc = t_lifted(cc, &st);
            if (!same("old way", ca, "merged", cb, ka, kb, 1) || !same("lifted", cc, "merged", cb, kc, kb, 1)) { bad++; printf("record %ld (root 0x%X): DIFFERENT\n", n, root); }
            double best[2] = { 1e30, 1e30 };
            for (int r = 0; r < reps; r++) {
                cpy(ca, c0); double t0 = now(); (void)run(ca, root, 0); double t1 = now(); if (t1 - t0 < best[0]) best[0] = t1 - t0;
                cpy(cb, c0); t0 = now(); (void)run(cb, root, 1); t1 = now(); if (t1 - t0 < best[1]) best[1] = t1 - t0;
            }
            tc += best[0]; tm += best[1];
            if (n <= 16) printf("record %ld root 0x%X: way out %d, %lu lifted blocks; old way %.0f ns, merged %.0f ns (x%.2f)\n", n, root, ka, st, best[0], best[1], best[0] / best[1]);
        }
        printf("replay: %ld records, %ld different; old way %.0f ns, merged %.0f ns a call on average (x%.2f)\n", n, bad, n ? tc / n : 0, n ? tm / n : 0, tm > 0 ? tc / tm : 0);
        return bad ? 1 : 0;
    }
    FILE* f = fopen(argv[2], "rb"); if (!f) { perror(argv[2]); return 2; }
    s_mod = malloc(0x40000); s_modn = fread(s_mod, 1, 0x3C000, f); fclose(f);
    if (!strcmp(argv[1], "fuzz") || !strcmp(argv[1], "gate") || !strcmp(argv[1], "check")) {
        const int gate = argv[1][0] == 'g' ? 1 : argv[1][0] == 'c' ? 2 : 0;
        const long cases = argc > 3 ? strtol(argv[3], NULL, 0) : 1000;
        s_seed0 = argc > 4 ? strtoull(argv[4], NULL, 0) : 1; s_rng ^= s_seed0 * 0xD1342543DE82EF95ull; for (int i = 0; i < 8; i++) rnd();
        s_mut = argc > 5 ? (uint32_t)strtoul(argv[5], NULL, 0) : 0;
        s_spoil = getenv("T_CODEC_SPOIL") && atoi(getenv("T_CODEC_SPOIL"));
        const int nolift = argc > 6 && !strcmp(argv[6], "nolift");
        const int only = getenv("T_CODEC_ROOT") ? atoi(getenv("T_CODEC_ROOT")) : -1;
        const long skip = getenv("T_CODEC_FROM") ? strtol(getenv("T_CODEC_FROM"), NULL, 0) : 0;
        long bad = 0, out2 = 0, out3 = 0, notok = 0, endless = 0, overmod = 0, per[10] = { 0 }; unsigned long lsteps = 0;
        for (s_case = 0; s_case < cases; s_case++) {
            const int ri = only >= 0 ? only : (int)rn(10);
            const uint32_t nv = rn(8) ? rn(64) : rn(600);
            const uint32_t root = make_case(c0, l0, K_FUZZ, ri, nv);
            c0->pc = root; s_root = root; s_nv = nv; s_stride = ri < 5 ? c0->gpr[4]._u32[0] : c0->gpr[5]._u32[0];
            if (s_case < skip) continue;            /* T_CODEC_FROM=<case>: the cases before it are made, not run */
            alarm(60);
            cpy(ca, c0); cpy(cb, c0); cpy(cc, c0);
            /* the lifted code first, with a limit: on inputs that are not meaningful the code can go round for ever
             * (all ways do); such a case is counted and left out */
            t_lifted_cap = 2000000; s_where = "lifted";
            int kc = t_lifted(cc, gate || nolift ? NULL : &lsteps);
            if (kc == -2) { endless++; alarm(0); continue; }
            /* the merged functions fold the module's own tables (0x106A0.., 0x10CF0..) into constants, as every region
             * does: a case whose reference stores over the module image (a stream run far out of its range) is not a
             * meaningful call on any SPU, and is counted and left out */
            if (memcmp(cc->ls + 0x4000, c0->ls + 0x4000, MOD_END - 0x4000)) { overmod++; alarm(0); continue; }
            if (kc < 0) { fprintf(stderr, "case %ld: the reference reached a block that is not there (pc 0x%X)\n", s_case, (unsigned)cc->pc); bad++; continue; }
            int ka, kb;
            if (gate) {
                inf1_spu_edge_codec_set_mode(0);
                s_where = "wrapper off"; ka = run(ca, root, 2);
                inf1_spu_edge_codec_set_mode(gate == 2 ? 2 : 1);
                s_where = "wrapper on"; kb = run(cb, root, 2);
            } else {
                if (!t_merged_ok(cb, root)) { notok++; continue; }
                s_where = "old way"; ka = run(ca, root, 0);
                s_where = "merged"; kb = run(cb, root, 1);
            }
            int ok = same(gate ? "off" : "old way", ca, gate ? "on" : "merged", cb, ka, kb, 0);
            if (!nolift && !gate) ok = ok && same("lifted", cc, "merged", cb, kc, kb, 0);
            alarm(0);
            per[ri]++;
            if (kb == 2) out2++; else out3++;
            if (!ok) {
                if (bad++ < 4) {
                    fprintf(stderr, "DIFFERENCE case %ld seed %llu root 0x%X (%s) verts %u\n", s_case, (unsigned long long)s_seed0, root, s_rname[ri], nv);
                    same(gate ? "off" : "old way", ca, gate ? "on" : "merged", cb, ka, kb, 1);
                    if (!nolift && !gate) same("lifted", cc, "merged", cb, kc, kb, 1);
                }
            }
        }
        printf("%s: %ld cases (seed %llu, mut %u/1000): %ld differences; %ld returned, %ld left through a register, %ld not run (constants), %ld never end, %ld store over the module; %lu vertices asked, %lu lifted blocks\n",
               gate == 2 ? "check" : gate ? "gate" : "fuzz", cases, (unsigned long long)s_seed0, s_mut, bad, out2, out3, notok, endless, overmod, s_nverts, lsteps);
        printf("  per root:"); for (int i = 0; i < 10; i++) printf(" %s %ld,", s_rname[i], per[i]); printf("\n");
        if (gate) {
            printf("  the wrapper: %llu calls by the merged functions, check counted %llu differences\n", (unsigned long long)inf1_spu_edge_codec_native_calls(), (unsigned long long)inf1_spu_edge_codec_mismatches());
            if (inf1_spu_edge_codec_native_calls() == 0 || inf1_spu_edge_codec_mismatches() != 0) bad++;
        }
#ifdef SPU_REGION_COVER
        { int n = 0; printf("blocks reached:"); for (int a = 0x6000; a < 0xBC00; a += 4) if (spr_cov[a >> 2]) { printf(" %X", a); n++; } printf(" (%d); recomputed stretches %lu\n", n, spr_slow_n); }
#endif
        return bad ? 1 : 0;
    }
    if (!strcmp(argv[1], "bench")) {
        const int reps = argc > 3 ? atoi(argv[3]) : 200;
        for (int ri = 0; ri < 10; ri++) for (uint32_t nv = 16; nv <= 1024; nv *= 4) {
            s_rng = 0x1234567 + (uint64_t)ri * 77 + nv; for (int i = 0; i < 8; i++) rnd();
            const uint32_t root = make_case(c0, l0, K_BENCH, ri, nv);
            c0->pc = root;
            double best[3] = { 1e30, 1e30, 1e30 }; int k[3] = { 0, 0, 0 };
            for (int r = 0; r < reps; r++) {
                cpy(ca, c0); double t0 = now(); k[0] = run(ca, root, 0); double t1 = now(); if (t1 - t0 < best[0]) best[0] = t1 - t0;
                cpy(cb, c0); t0 = now(); k[1] = run(cb, root, 1); t1 = now(); if (t1 - t0 < best[1]) best[1] = t1 - t0;
                cpy(cc, c0); t0 = now(); k[2] = t_lifted(cc, NULL); t1 = now(); if (t1 - t0 < best[2]) best[2] = t1 - t0;
            }
            const int ok = same("old way", ca, "merged", cb, k[0], k[1], 1);
            printf("%-15s 0x%04X %4u verts: old way %8.0f ns, merged %8.0f ns  x%5.2f  (pure lifted, exact helpers %8.0f ns)%s\n",
                   s_rname[ri], root, nv, best[0], best[1], best[0] / best[1], best[2], ok ? "" : "  DIFFERENT");
        }
        return 0;
    }
    return 2;
}
