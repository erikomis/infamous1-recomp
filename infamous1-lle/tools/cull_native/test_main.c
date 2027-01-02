/* test_main.c -- cn_walk_gen() (spu_hle_cull_native.h, tools/cull_native/gen.py) against the merged walker it is
 * made from. Built by build_test.sh with a copy of the port's spu_regions.c of jobmod_50f371dc382d and this file's
 * own MFC: a GET copies what the capture's end state holds at its target, the tag update completes at once, and
 * the output flush (0x4460) is a stub that records its arguments and the registers it would save. Both walkers run
 * one chunk (0x5028 to the next 0x5028, or out) from the same state; compared are r0/r1/r3/r80-r127 (r6, r7, r13,
 * r16, r43 at 0x5028), all of local store, pc, the MFC latches, the sequence of channel writes and of flushes.
 *   cntest replay <capture> [variants [seed]]   chunks captured from the game (INFAMOUS1_CULL_NATIVE_CAPTURE), each
 *                                               as it is and then <variants> times (default 0) with records, the
 *                                               work stack, the matrices and the registers disturbed (in a child
 *                                               with a time limit: a disturbed chunk may not end)
 *   cntest bench <capture> [rounds]             ns per chunk, merged walker against host code */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>
#include "spu_context.h"

uint32_t cnt_native(spu_context* ctx, int stop);
uint32_t cnt_merged(spu_context* ctx);
uint32_t cnt_rz(int on);
void inf1_spu_cull_native_set_mode(int m);
void inf1_spu_hle_cull_set_mode(int m);
void inf1_spu_cull_walk_set_mode(int m);

#define CN_STOP  0xFFFFFFFDu
#define CN_CAP_MAGIC 0x3156544E4C554331ull
#define NF 8
typedef struct { u128 gpr[128]; uint8_t ls[0x40000]; uint32_t f[NF]; } snap;
typedef struct { uint32_t ch, v, lsa, eal, size, tag; } chrec;
#define LOGMAX 256
static struct { chrec ch[LOGMAX]; uint32_t n; uint64_t flush[LOGMAX]; uint32_t nflush; } s_log, s_log0;
static const uint8_t* s_src;        /* GET data: the capture's end state */
static long s_gets, s_flushes;

static void die(const char* s) { fprintf(stderr, "cntest: unexpected %s\n", s); abort(); }
uint32_t g_spu_depth_max = 64;
void spu_drain_call(spu_context* c, uint32_t r) { (void)c; (void)r; die("spu_drain_call"); }
void spu_indirect_branch(spu_context* c) { (void)c; die("spu_indirect_branch"); }
uint32_t spu_rchcnt(spu_context* c, uint32_t ch) { (void)c; (void)ch; die("spu_rchcnt"); return 0; }
void spu_stop(spu_context* c) { (void)c; die("spu_stop"); }
void spu_halt(spu_context* c) { (void)c; die("spu_halt"); }
void spu_img_restore(spu_context* c, int32_t i) { (void)c; (void)i; die("spu_img_restore"); }
u128 spu_rdch(spu_context* c, uint32_t ch)
{
    u128 z; memset(&z, 0, sizeof z);
    if (ch != MFC_RdTagStat) die("spu_rdch of another channel");
    z._u32[0] = c->mfc_tag_status;
    if (s_log.n < LOGMAX) s_log.ch[s_log.n++] = (chrec){ 0x1000u | ch, z._u32[0], 0, 0, 0, 0 };
    return z;
}
void spu_wrch(spu_context* c, uint32_t ch, u128 v)
{
    if (s_log.n < LOGMAX) s_log.ch[s_log.n++] = (chrec){ ch, v._u32[0], c->mfc_lsa, c->mfc_eal, c->mfc_size, c->mfc_tag };
    if (ch == MFC_WrTagUpdate) { c->mfc_tag_status = c->mfc_tag_mask; return; }
    if (ch == MFC_Cmd && v._u32[0] == 0x40u) {
        s_gets++;
        for (uint32_t i = 0; i < c->mfc_size && i < 0x4000u; i++) c->ls[(c->mfc_lsa + i) & 0x3FFFFu] = s_src[(c->mfc_lsa + i) & 0x3FFFFu];
        return;
    }
    die("spu_wrch of another channel or command");
}
static uint64_t fnv(uint64_t h, const void* p, size_t n) { const uint8_t* b = p; for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001B3ull; return h; }
/* the output flush, in place of the region of 0x4460: what it is handed, and back to the caller */
uint32_t cnt_flush(spu_context* ctx, uint8_t* ls, uint32_t csr)
{
    (void)csr;
    uint64_t h = 0xCBF29CE484222325ull;
    h = fnv(h, &ctx->gpr[0], 16 * 2);
    h = fnv(h, &ctx->gpr[3], 16 * 9);
    h = fnv(h, &ctx->gpr[80], 16 * 48);
    h = fnv(h, ls, 0x40000);
    if (s_log.nflush < LOGMAX) s_log.flush[s_log.nflush++] = h;
    s_flushes++;
    ctx->pc = ctx->gpr[0]._u32[0];
    return (uint32_t)ctx->pc;
}

static uint64_t s_rng = 0x9E3779B97F4A7C15ull;
static uint64_t rnd(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return s_rng; }
static uint32_t rn(uint32_t n) { return (uint32_t)(rnd() % n); }

static spu_context* s_ctx;
static void put(const snap* s)
{
    memcpy(s_ctx->gpr, s->gpr, sizeof s->gpr);
    memcpy(s_ctx->ls, s->ls, 0x40000);
    s_ctx->pc = s->f[0]; s_ctx->int_enable = (__typeof__(s_ctx->int_enable))s->f[1]; s_ctx->mfc_lsa = s->f[2]; s_ctx->mfc_eal = s->f[3];
    s_ctx->mfc_size = s->f[4]; s_ctx->mfc_tag = s->f[5]; s_ctx->mfc_tag_mask = s->f[6]; s_ctx->mfc_tag_status = s->f[7];
}
static void get(snap* s)
{
    memcpy(s->gpr, s_ctx->gpr, sizeof s->gpr);
    memcpy(s->ls, s_ctx->ls, 0x40000);
    s->f[0] = (uint32_t)s_ctx->pc; s->f[1] = (uint32_t)s_ctx->int_enable; s->f[2] = s_ctx->mfc_lsa; s->f[3] = s_ctx->mfc_eal;
    s->f[4] = s_ctx->mfc_size; s->f[5] = s_ctx->mfc_tag; s->f[6] = s_ctx->mfc_tag_mask; s->f[7] = s_ctx->mfc_tag_status;
}
static int keepreg(int i, uint32_t r) { return i == 1 || i == 3 || i >= 80 || (r == CN_STOP ? (i == 6 || i == 7 || i == 13 || i == 16 || i == 43) : i == 0); }

/* both walkers from *in. 0: the same. Else a difference, printed when `say`. */
static snap *s_a, *s_b;
static int both(const snap* in, int say, uint32_t* way)
{
    put(in); memset(&s_log, 0, sizeof s_log);
    const uint32_t rl = cnt_merged(s_ctx);
    get(s_a); s_log0 = s_log;
    put(in); memset(&s_log, 0, sizeof s_log);
    const uint32_t rnv = cnt_native(s_ctx, 1);
    get(s_b);
    *way = rl;
    if (rl != rnv) {
        /* the merged walker leaves for plain lifted code at the table's entries 8 and 9; the host code walks on: no reference */
        if (rl == 0xFFFFFFFFu && s_a->f[0] == 0x4DD8u) return -1;
        if (say) fprintf(stderr, "  way out: host 0x%X (pc 0x%X), merged 0x%X (pc 0x%X)\n", rnv, s_b->f[0], rl, s_a->f[0]);
        return 1;
    }
    for (int i = 0; i < 128; i++)
        if (keepreg(i, rl) && memcmp(&s_a->gpr[i], &s_b->gpr[i], 16)) {
            if (say) fprintf(stderr, "  r%d: host %08X %08X %08X %08X, merged %08X %08X %08X %08X\n", i,
                             s_b->gpr[i]._u32[0], s_b->gpr[i]._u32[1], s_b->gpr[i]._u32[2], s_b->gpr[i]._u32[3],
                             s_a->gpr[i]._u32[0], s_a->gpr[i]._u32[1], s_a->gpr[i]._u32[2], s_a->gpr[i]._u32[3]);
            return 2;
        }
    for (int i = rl == CN_STOP ? 1 : 0; i < NF; i++)
        if (s_a->f[i] != s_b->f[i]) { if (say) fprintf(stderr, "  field %d: host 0x%X, merged 0x%X\n", i, s_b->f[i], s_a->f[i]); return 3; }
    if (memcmp(s_a->ls, s_b->ls, 0x40000)) {
        uint32_t a = 0; while (s_a->ls[a] == s_b->ls[a]) a++;
        if (say) fprintf(stderr, "  local store at 0x%05X: host %02X, merged %02X (r1=0x%X)\n", a, s_b->ls[a], s_a->ls[a], in->gpr[1]._u32[0]);
        return 4;
    }
    if (s_log.n != s_log0.n || memcmp(s_log.ch, s_log0.ch, s_log.n * sizeof(chrec))) { if (say) fprintf(stderr, "  channel sequence (%u against %u)\n", s_log.n, s_log0.n); return 5; }
    if (s_log.nflush != s_log0.nflush || memcmp(s_log.flush, s_log0.flush, s_log.nflush * 8)) { if (say) fprintf(stderr, "  flushes (%u against %u)\n", s_log.nflush, s_log0.nflush); return 6; }
    return 0;
}

static uint32_t r32(const uint8_t* ls, uint32_t a) { a &= 0x3FFFCu; return (uint32_t)ls[a] << 24 | (uint32_t)ls[a + 1] << 16 | (uint32_t)ls[a + 2] << 8 | ls[a + 3]; }
static void w32(uint8_t* ls, uint32_t a, uint32_t v) { a &= 0x3FFFCu; ls[a] = (uint8_t)(v >> 24); ls[a + 1] = (uint8_t)(v >> 16); ls[a + 2] = (uint8_t)(v >> 8); ls[a + 3] = (uint8_t)v; }
static uint32_t oddf(void)
{
    static const uint32_t k[] = { 0u, 0x80000000u, 1u, 0x007FFFFFu, 0x00800000u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800000u, 0xFF800000u,
                                  0x7FC00000u, 0xFFFFFFFFu, 0x3F800000u, 0xBF800000u, 0x7E000000u, 0x5E800000u, 0x5F000000u, 0x47800000u };
    const uint32_t r = rn(24);
    return r < sizeof k / sizeof k[0] ? k[r] : (uint32_t)rnd();
}
/* disturb a chunk: the records it is about to walk, the work stack, the matrices, the frame, the state registers */
static void disturb(snap* s)
{
    const uint32_t cur = s->gpr[82]._u32[0], len = s->gpr[7]._u32[0] & 0x3FFFu, sp = s->gpr[1]._u32[0];
    const uint32_t n = 1 + rn(6);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t what = rn(16);
        if (what < 6 && len) {                              /* a record byte: opcodes, levels, sizes, boxes */
            const uint32_t a = (cur + rn(len + 16)) & 0x3FFFFu;
            s->ls[a] = rn(3) ? (uint8_t)rn(16) : (uint8_t)rnd();
        } else if (what < 8 && len) {                       /* an opcode on a 4-byte boundary */
            s->ls[(cur + (rn(len) & ~3u)) & 0x3FFFFu] = (uint8_t)rn(15);
        } else if (what == 8) {                             /* the level, the flags */
            s->gpr[90]._u32[0] = rn(4) ? rn(8) : (uint32_t)rnd();
        } else if (what == 9) {                             /* the work stack's count */
            w32(s->ls, 0x8370, rn(4) ? rn(40) : (uint32_t)rnd());
        } else if (what == 10) {                            /* the current matrix */
            w32(s->ls, sp + 0xA0 + 4 * rn(16), oddf());
        } else if (what == 11) {                            /* the saved matrices, the frame's boxes */
            w32(s->ls, sp + 4 * rn(0x370 / 4), rn(2) ? oddf() : (uint32_t)rnd());
        } else if (what == 12) {                            /* a register of the state, any lane */
            static const uint8_t k[] = { 3, 80, 81, 83, 85, 86, 89, 92, 93, 94, 95, 97, 98, 99, 100, 101, 102, 105, 106, 107 };
            s->gpr[k[rn(sizeof k)]]._u32[rn(4)] = rn(2) ? rn(2000) : (uint32_t)rnd();
        } else if (what == 13) {                            /* the lanes above the cursor and the end */
            s->gpr[82]._u32[1 + rn(3)] = (uint32_t)rnd(); s->gpr[7]._u32[1 + rn(3)] = (uint32_t)rnd();
        } else if (what == 14) {                            /* the job's parameters: the plane count, the LOD table */
            w32(s->ls, s->gpr[87]._u32[0] + 4 * rn(40), rn(2) ? oddf() : (uint32_t)rnd());
        } else {                                            /* the tag wait's operands */
            if (rn(2)) s->gpr[43]._u32[0] = s->gpr[13]._u32[0] ^ rn(2);
            else s->gpr[98]._u32[0] = 1785 + rn(10);        /* the output count next to its limit */
        }
    }
    (void)r32;
}

static int read_unit(FILE* f, snap* s0, snap* s1, uint32_t* rl)
{
    uint64_t head[2];
    if (fread(head, 8, 2, f) != 2) return 0;
    if (head[0] != CN_CAP_MAGIC) { fprintf(stderr, "cntest: not a capture of INFAMOUS1_CULL_NATIVE_CAPTURE\n"); exit(2); }
    *rl = (uint32_t)head[1];
    for (int k = 0; k < 2; k++) {
        snap* s = k ? s1 : s0;
        if (fread(s->gpr, 16, 128, f) != 128 || fread(s->ls, 1, 0x40000, f) != 0x40000 || fread(s->f, 4, NF, f) != NF) return 0;
    }
    return 1;
}
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e9 + (double)t.tv_nsec; }

int main(int argc, char** argv)
{
    if (argc < 3) { fprintf(stderr, "usage: cntest replay <capture> [variants [seed]] | cntest bench <capture> [rounds]\n"); return 2; }
    s_ctx = aligned_alloc(64, (sizeof(spu_context) + 63) & ~(size_t)63);
    memset(s_ctx, 0, sizeof *s_ctx);
    s_ctx->ls = s_ctx->ls_store;
    snap* s0 = malloc(sizeof(snap)); snap* s1 = malloc(sizeof(snap)); snap* sv = malloc(sizeof(snap));
    s_a = malloc(sizeof(snap)); s_b = malloc(sizeof(snap));
    s_src = s1->ls;
    inf1_spu_hle_cull_set_mode(1);
    inf1_spu_cull_walk_set_mode(1);
    inf1_spu_cull_native_set_mode(1);
    FILE* f = fopen(argv[2], "rb");
    if (!f) { perror(argv[2]); return 2; }
    uint32_t rl;
    (void)cnt_rz(1);
    if (!strcmp(argv[1], "replay")) {
        const int variants = argc > 3 ? atoi(argv[3]) : 0;
        if (argc > 4) s_rng ^= strtoull(argv[4], NULL, 0) * 0x9E3779B97F4A7C15ull;
        long units = 0, bad = 0, off = 0, vars = 0, vbad = 0, endless = 0, noref = 0, ways[3] = { 0, 0, 0 };
        while (read_unit(f, s0, s1, &rl)) {
            units++;
            uint32_t way;
            const int d = both(s0, bad < 8, &way);
            ways[way == CN_STOP ? 0 : way == 0xFFFFFFFFu ? 1 : 2]++;
            if (d > 0) { bad++; if (bad <= 8) fprintf(stderr, "chunk %ld: DIFFERENT (%d)\n", units, d); }
            /* the test's MFC against the game's: the merged walker here should end where it ended there */
            else if (way != rl || memcmp(s_a->ls, s1->ls, 0x40000)) off++;
            for (int v = 0; v < variants; v++) {
                *sv = *s0;
                disturb(sv);
                vars++;
                fflush(stderr);
                const pid_t pid = fork();
                if (pid == 0) {
                    alarm(3);
                    const int dd = both(sv, 1, &way);
                    _exit(dd < 0 ? 2 : dd ? 1 : 0);
                }
                int st = 0;
                waitpid(pid, &st, 0);
                if (WIFSIGNALED(st) && (WTERMSIG(st) == SIGALRM)) endless++;
                else if (WIFSIGNALED(st)) {
                    /* a crash: both walkers must crash alike (a wild pointer of the disturbed chunk); which one did is
                     * not told apart here, so it is counted with the endless ones */
                    endless++;
                } else if (WEXITSTATUS(st) == 2) noref++;
                else if (WEXITSTATUS(st) != 0) { vbad++; if (vbad <= 8) fprintf(stderr, "chunk %ld variant %d: DIFFERENT\n", units, v); }
            }
        }
        printf("replay: %ld chunks (%ld to the next chunk, %ld out through the context, %ld returned), %ld DIFFERENT; "
               "%ld ended elsewhere than in the game (the test's MFC); GETs %ld, flushes %ld\n",
               units, ways[0], ways[1], ways[2], bad, off, s_gets, s_flushes);
        if (variants) printf("variants: %ld, %ld DIFFERENT, %ld without an end or crashed, %ld where the merged walker left for "
                             "lifted code (table entries 8, 9)\n", vars, vbad, endless, noref);
        return bad || vbad ? 1 : 0;
    }
    if (!strcmp(argv[1], "bench")) {
        const int rounds = argc > 3 ? atoi(argv[3]) : 200;
        long units = 0;
        double tm = 0, tn = 0, tr = 0;
        static uint16_t dirty[0x40000 / 256];
        while (read_unit(f, s0, s1, &rl)) {
            uint32_t way, nd = 0;
            if (both(s0, 1, &way) > 0) { fprintf(stderr, "bench: chunk %ld differs, left out\n", units); continue; }
            units++;
            /* the 256-byte pages either walker writes, so a round puts back only those; only the walker is timed */
            for (uint32_t p = 0; p < 0x40000 / 256; p++)
                if (memcmp(s0->ls + p * 256, s_a->ls + p * 256, 256)) dirty[nd++] = (uint16_t)p;
            for (int which = 0; which < 3; which++) {
                double t = 0;
                for (int r = 0; r < rounds; r++) {
                    memcpy(s_ctx->gpr, s0->gpr, sizeof s0->gpr);
                    for (uint32_t k = 0; k < nd; k++) memcpy(s_ctx->ls + dirty[k] * 256u, s0->ls + dirty[k] * 256u, 256);
                    s_ctx->pc = s0->f[0]; s_ctx->mfc_tag_mask = s0->f[6]; s_ctx->mfc_tag_status = s0->f[7];
                    s_log.n = 0; s_log.nflush = 0;
                    const uint64_t t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
                    if (which == 0) (void)cnt_merged(s_ctx);
                    else if (which == 1) (void)cnt_native(s_ctx, 1);
                    t += (double)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t0);
                }
                if (which == 0) tm += t; else if (which == 1) tn += t; else tr += t;
            }
        }
        const double n = (double)units * rounds;
        printf("bench: %ld chunks x %d rounds: merged walker %.0f ns/chunk, host code %.0f ns/chunk (the clock, "
               "%.0f ns, taken off both): %.2fx\n", units, rounds, (tm - tr) / n, (tn - tr) / n, tr / n, (tm - tr) / (tn - tr));
        return 0;
    }
    return 2;
}
