/* fuzz_main.c -- the host code of spu_hle_cull.h against the job's regions.
 * Built by build_fuzz.sh with a copy of the port's spu_regions.c of jobmod_50f371dc382d (NATIVE wrappers in).
 * INFAMOUS1_CULL_HLE=check does the comparing (every register the host code answers for and all of local store,
 * every call) and INFAMOUS1_CULL_HLE_ABORT=1 aborts on a difference.
 *   fuzz <jobmod .bin> <cases> [seed]          made-up inputs
 *   fuzz replay <capture file> [variants]      inputs captured from the game (INFAMOUS1_CULL_HLE_CAPTURE), each as
 *                                              it is and then <variants> times (default 16) with the box moved
 *   fuzz bench [calls]                         ns per call, called as the regions call them, regions against host code, on a small
 *                                              made-up scene (10 planes in a row, boxes in, out and across) */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fenv.h>
#include <time.h>
#include "spu_context.h"

int jobmod_50f371dc382d_e3d90_region_hook_04778(spu_context* ctx);
int jobmod_50f371dc382d_e3d90_region_hook_07AE0(spu_context* ctx);
void inf1_spu_hle_cull_set_mode(int m);
uint32_t fuzz_direct_4778(spu_context* ctx);
uint32_t fuzz_direct_7ae0(spu_context* ctx);
uint32_t fuzz_rz(int on);
uint64_t inf1_spu_hle_cull_mismatches(void);

/* what the regions' file links against and these two functions never reach */
static void die(const char* s) { fprintf(stderr, "fuzz: unexpected %s\n", s); abort(); }
uint32_t g_spu_depth_max = 64;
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
/* a float's bits from the edges */
static uint32_t odd_bits(void)
{
    static const uint32_t k[] = { 0u, 0x80000000u, 1u, 0x80000001u, 0x007FFFFFu, 0x00800000u, 0x7F7FFFFFu, 0xFF7FFFFFu,
                                  0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFFFFFFFu, 0x7F800001u, 0x3F800000u, 0xBF800000u,
                                  0x7E000000u, 0x5E800000u, 0xDE7FFFFFu, 0x5F000000u, 0x4B800000u, 0x47800000u, 0x51800000u,
                                  0x5D800000u, 0x5D7FFFFFu, 0x51000000u, 0x517FFFFFu };
    const uint32_t r = rn(44);
    if (r < sizeof k / sizeof k[0]) return k[r];
    if (r < 34) return (uint32_t)rnd();                             /* any pattern */
    return fbits(rf(-1.0f, 1.0f) * (float)(1ull << rn(63)) * (float)(1ull << rn(63)));   /* any magnitude */
}
/* per case: s_lat rounds every value to a small integer (exact ties, zeros of both signs); s_scale multiplies it
 * (magnitudes where the plain operations leave their range) */
static int s_lat; static float s_scale = 1.0f, s_lat_div = 1.0f;
static uint32_t val(float f, uint32_t odd)
{
    if (odd && rn(odd) == 0) return odd_bits();
    if (s_lat) { f = (float)(int)(f / s_lat_div) * s_lat_div; if (f == 0.0f && rn(2)) f = -0.0f; }
    return fbits(f * s_scale);
}
static void w32(uint8_t* ls, uint32_t a, uint32_t v) { a &= 0x3FFFFu; ls[a] = (uint8_t)(v >> 24); ls[(a + 1) & 0x3FFFF] = (uint8_t)(v >> 16); ls[(a + 2) & 0x3FFFF] = (uint8_t)(v >> 8); ls[(a + 3) & 0x3FFFF] = (uint8_t)v; }
static uint32_t r32(const uint8_t* ls, uint32_t a) { a &= 0x3FFFFu; return (uint32_t)ls[a] << 24 | (uint32_t)ls[(a + 1) & 0x3FFFF] << 16 | (uint32_t)ls[(a + 2) & 0x3FFFF] << 8 | ls[(a + 3) & 0x3FFFF]; }
static void wf4(uint8_t* ls, uint32_t a, float x, float y, float z, float w, uint32_t odd)
{
    w32(ls, a, val(x, odd)); w32(ls, a + 4, val(y, odd)); w32(ls, a + 8, val(z, odd)); w32(ls, a + 12, val(w, odd));
}
static void rreg(u128* r) { for (int i = 0; i < 4; i++) r->_u32[i] = (uint32_t)rnd(); }

static long s_forked, s_endless, s_long;
static uint64_t digest(const spu_context* ctx)
{
    uint64_t h = 0xCBF29CE484222325ull;
    for (int i = 0; i < 128; i++) {
        if (i == 2 || (i >= 4 && i < 80)) continue;         /* 0x4778's scratch */
        for (int k = 0; k < 4; k++) h = (h ^ ctx->gpr[i]._u32[k]) * 0x100000001B3ull;
    }
    for (uint32_t i = 0; i < 0x40000; i += 8) { uint64_t v; memcpy(&v, ctx->ls + i, 8); h = (h ^ v) * 0x100000001B3ull; }
    return h ^ (uint64_t)ctx->pc;
}
/* one call of 0x4778 alone in a child: mode 1 the host code, 0 the regions. 1 and *d: it ended within the limit. */
static int run_alone(spu_context* ctx, int mode, unsigned limit, uint64_t* d)
{
    int fd[2];
    if (pipe(fd)) abort();
    fflush(stderr);
    const pid_t pid = fork();
    if (pid == 0) {
        close(fd[0]);
        inf1_spu_hle_cull_set_mode(mode);
        alarm(limit);
        jobmod_50f371dc382d_e3d90_region_hook_04778(ctx);
        const uint64_t h = digest(ctx);
        if (write(fd[1], &h, 8) != 8) _exit(3);
        _exit(0);
    }
    close(fd[1]);
    int st = 0;
    const int got = read(fd[0], d, 8) == 8;
    close(fd[0]);
    waitpid(pid, &st, 0);
    if (WIFSIGNALED(st) && WTERMSIG(st) == SIGALRM) return 0;
    if (!got || !WIFEXITED(st) || WEXITSTATUS(st) != 0) { fprintf(stderr, "fuzz: a child (mode %d) failed (status 0x%x)\n", mode, st); abort(); }
    return 1;
}
/* one call of 0x4778 that may not end (the tree is the frame, the stack pointer is one the program's stack words
 * do not line up with) or may take very long (a wide tree: the walk can visit a node once per path to it): in a
 * child with a time limit. A difference aborts the child. If the two together do not end in time, each runs alone:
 * both end and agree (registers, all of local store), or neither ends. */
static void run_risky(spu_context* ctx, long it)
{
    fflush(stderr);
    const pid_t pid = fork();
    if (pid == 0) { alarm(2); jobmod_50f371dc382d_e3d90_region_hook_04778(ctx); _exit(0); }
    int st = 0;
    waitpid(pid, &st, 0);
    s_forked++;
    if (WIFSIGNALED(st) && WTERMSIG(st) == SIGALRM) {
        uint64_t dn = 0, dl = 0;
        if (run_alone(ctx, 1, 4, &dn)) {
            if (!run_alone(ctx, 0, 120, &dl)) { fprintf(stderr, "fuzz: case %ld: the host code's walk ends, the regions' does not in 120 s\n", it); abort(); }
            if (dn != dl) { fprintf(stderr, "fuzz: case %ld: long walk, the host code and the regions differ\n", it); abort(); }
            s_long++;
        } else {
            if (run_alone(ctx, 0, 4, &dl)) { fprintf(stderr, "fuzz: case %ld: the host code's walk does not end, the regions' does\n", it); abort(); }
            s_endless++;
        }
    } else if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) { fprintf(stderr, "fuzz: case %ld failed in its child (status 0x%x)\n", it, st); abort(); }
}

static int replay(const char* path, int variants)
{
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); return 2; }
    spu_context* ctx = calloc(1, sizeof *ctx);
    uint8_t* ls = aligned_alloc(4096, 0x40000 + 4096);
    uint8_t* ls0 = malloc(0x40000);
    u128 gpr0[128];
    ctx->ls = ls;
    ctx->host_depth = 1;
    uint64_t head[2];
    long recs = 0, n4778 = 0, n7ae0 = 0, runs = 0;
    while (fread(head, 8, 2, f) == 2) {
        if (head[0] != 0x314C4C5543314649ull) { fprintf(stderr, "replay: bad record %ld\n", recs); return 2; }
        if (fread(gpr0, sizeof(u128), 128, f) != 128 || fread(ls0, 1, 0x40000, f) != 0x40000) { fprintf(stderr, "replay: short record %ld\n", recs); break; }
        recs++;
        const int is4778 = head[1] == 0x4778;
        if (is4778) n4778++; else n7ae0++;
        for (int v = 0; v <= variants; v++) {
            memcpy(ls, ls0, 0x40000);
            memcpy(ctx->gpr, gpr0, sizeof gpr0);
            if (v && is4778) {
                /* the same tree, the box somewhere else near it: moved by up to a few of its sizes, scaled */
                const uint32_t box = gpr0[4]._u32[0];
                float mn[3], mx[3];
                for (int i = 0; i < 3; i++) { uint32_t a = r32(ls, box + 4u * i), b = r32(ls, box + 16u + 4u * i); memcpy(&mn[i], &a, 4); memcpy(&mx[i], &b, 4); }
                const float sc = rn(3) ? 1.0f : rf(0.1f, 8.0f);
                for (int i = 0; i < 3; i++) {
                    const float e = (mx[i] - mn[i]) * 0.5f * sc, c = (mx[i] + mn[i]) * 0.5f + rf(-1.0f, 1.0f) * (float)(1u << rn(8)) * (e + 1.0f);
                    w32(ls, box + 4u * i, fbits(c - e)); w32(ls, box + 16u + 4u * i, fbits(c + e));
                }
            } else if (v) {
                const uint32_t rec = gpr0[4]._u32[0];
                for (int i = 0; i < 8; i++) if (rn(3) == 0) ls[(rec + i) & 0x3FFFF] = (uint8_t)rnd();
                if (rn(2)) { ls[rec & 0x3FFFF] = (uint8_t)rn(24); ls[(rec + 4) & 0x3FFFF] = (uint8_t)rn(24); }
            }
            if (is4778) jobmod_50f371dc382d_e3d90_region_hook_04778(ctx); else jobmod_50f371dc382d_e3d90_region_hook_07AE0(ctx);
            runs++;
        }
    }
    fclose(f);
    fprintf(stderr, "replay: %ld records (%ld of 0x4778, %ld of 0x7AE0), %ld calls with the variants, %llu differences\n",
            recs, n4778, n7ae0, runs, (unsigned long long)inf1_spu_hle_cull_mismatches());
    return inf1_spu_hle_cull_mismatches() ? 1 : 0;
}

static double now_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec; }
static int bench(long calls)
{
    enum { NB = 256 };
    spu_context* ctx = calloc(1, sizeof *ctx);
    uint8_t* ls = aligned_alloc(4096, 0x40000 + 4096);
    memset(ls, 0, 0x40000);
    ctx->ls = ls;
    ctx->host_depth = 1;
    const uint32_t tree = 0x20000u, sp = 0x3F000u, boxes = 0x10000u, recs = 0x18000u;
    for (uint32_t i = 0; i < 10; i++) {
        float nx = rf(-1, 1), ny = rf(-1, 1), nz = rf(-1, 1);
        const float l = __builtin_sqrtf(nx * nx + ny * ny + nz * nz) + 1e-3f;
        wf4(ls, tree + 32u * i, nx / l, ny / l, nz / l, -1000.0f, 0);
        w32(ls, tree + 32u * i + 0x10, 0u);
        w32(ls, tree + 32u * i + 0x14, i < 9 ? 1u : 0u);
    }
    for (uint32_t i = 0; i < NB; i++) {
        const float cx = rf(-1300, 1300), cy = rf(-1300, 1300), cz = rf(-1300, 1300), e = rf(1, 60);
        wf4(ls, boxes + 32u * i, cx - e, cy - e, cz - e, 0, 0);
        wf4(ls, boxes + 32u * i + 16, cx + e, cy + e, cz + e, 0, 0);
        for (int k = 0; k < 8; k++) ls[recs + 8u * i + k] = (uint8_t)rnd();
        ls[recs + 8u * i] = (uint8_t)rn(12); ls[recs + 8u * i + 4] = (uint8_t)rn(12);
    }
    for (int i = 0; i < 128; i++) rreg(&ctx->gpr[i]);
    ctx->gpr[1]._u32[0] = sp; ctx->gpr[0]._u32[0] = 0x5384u;
    double t[2][2]; long vis[2] = { 0, 0 };
    for (int rep = 0; rep < 3; rep++)
        for (int mode = 0; mode < 2; mode++) {
            inf1_spu_hle_cull_set_mode(mode);
            fuzz_rz(1);
            double t0 = now_ns();
            for (long k = 0; k < calls; k++) {
                ctx->gpr[3]._u32[0] = tree; ctx->gpr[4]._u32[0] = boxes + 32u * (uint32_t)(k & (NB - 1));
                fuzz_direct_4778(ctx);
                if (rep == 0) vis[mode] += ctx->gpr[3]._u32[0];
            }
            double t1 = now_ns();
            for (long k = 0; k < calls; k++) {
                ctx->gpr[3]._u32[0] = sp + 128u; ctx->gpr[4]._u32[0] = recs + 8u * (uint32_t)(k & (NB - 1));
                fuzz_direct_7ae0(ctx);
            }
            double t2 = now_ns();
            fuzz_rz(0);
            if (rep == 0 || (t1 - t0) / (double)calls < t[mode][0]) t[mode][0] = (t1 - t0) / (double)calls;
            if (rep == 0 || (t2 - t1) / (double)calls < t[mode][1]) t[mode][1] = (t2 - t1) / (double)calls;
        }
    fprintf(stderr, "bench: %ld calls each, best of 3, called as the regions call them. 0x4778: regions %.1f ns, host %.1f ns (x%.2f; visible %ld / %ld). "
            "0x7AE0: regions %.1f ns, host %.1f ns (x%.2f)\n", calls, t[0][0], t[1][0], t[0][0] / t[1][0], vis[0], vis[1],
            t[0][1], t[1][1], t[0][1] / t[1][1]);
    return vis[0] != vis[1];
}

int main(int argc, char** argv)
{
    if (argc < 2 || (argc < 3 && strcmp(argv[1], "bench"))) { fprintf(stderr, "usage: fuzz <jobmod.bin> <cases> [seed] | fuzz replay <capture> [variants]\n"); return 2; }
    if (!strcmp(argv[1], "bench")) { setenv("INFAMOUS1_CULL_HLE", "1", 1); return bench(argc > 2 ? strtol(argv[2], NULL, 0) : 4000000); }
    setenv("INFAMOUS1_CULL_HLE", "check", 0);
    setenv("INFAMOUS1_CULL_HLE_FULL", "1", 0);
    setenv("INFAMOUS1_CULL_HLE_ABORT", "1", 0);
    if (!getenv("FUZZ_CAPTURE")) unsetenv("INFAMOUS1_CULL_HLE_CAPTURE");    /* FUZZ_CAPTURE=1: to test the capture itself */
    if (!strcmp(argv[1], "replay")) return replay(argv[2], argc > 3 ? atoi(argv[3]) : 16);
    const long cases = strtol(argv[2], NULL, 0);
    if (argc > 3) s_rng ^= strtoull(argv[3], NULL, 0) * 0xD6E8FEB86659FD93ull;
    static uint8_t image[0x8000];
    FILE* f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 2; }
    const size_t isz = fread(image, 1, sizeof image, f);
    fclose(f);
    spu_context* ctx = calloc(1, sizeof *ctx);
    uint8_t* ls = aligned_alloc(4096, 0x40000 + 4096);
    ctx->ls = ls;
    ctx->host_depth = 1;
    long ran = 0;
    for (long it = 0; it < cases; it++) {
        int risky = 0;      /* the frame may lie over the tree: stack writes become links, and a walk need not end */
        /* local store: noise (so stale stack matters), the image where the job has it */
        if ((it & 63) == 0) { for (uint32_t i = 0; i < 0x40000; i += 8) { const uint64_t v = rnd(); memcpy(ls + i, &v, 8); } }
        memcpy(ls + 0x4000, image, isz);
        for (int i = 0; i < 128; i++) rreg(&ctx->gpr[i]);
        const uint32_t odd = rn(4) == 0 ? 0 : (rn(3) == 0 ? 6 + rn(40) : 400);     /* how often an edge value */
        const uint32_t kind = rn(12);
        s_lat = kind < 3; s_lat_div = 1.0f;
        float box_scale = 1.0f, plane_scale = 1.0f;
        if (kind == 3) box_scale = (float)(1ull << rn(63)) * (float)(1ull << rn(40));
        if (kind == 4) plane_scale = (float)(1ull << rn(63)) * (float)(1ull << rn(63));
        if (kind == 5) { box_scale = (float)(1ull << rn(50)); plane_scale = (float)(1ull << rn(63)); }
        /* coherent magnitudes around the host code's two bounds (box 2^36, plane 2^60): products that leave the range
         * with both signs, where the plain operations give infinities and the SPU does not */
        if (kind == 10) { box_scale = (float)(1ull << (20 + rn(40))) * (float)(1ull << (20 + rn(40))); plane_scale = (float)(1ull << (20 + rn(38))); }
        if (kind == 11) { box_scale = (float)(1ull << rn(24)); plane_scale = (float)(1ull << (30 + rn(30))) * (float)(1ull << (20 + rn(30))); }
        /* planes through the origin, far from the box: |w| small while normal * box leaves the range */
        const int wfree = kind == 11 && rn(2);
        if (wfree) plane_scale = (float)(1ull << (40 + rn(22))) * (float)(1ull << (40 + rn(20)));
        /* ties: plane.w is exactly the sum the program computes for one of the two corners (products that are not
         * exact, so a fused or reordered sum lands one unit away) */
        const int ties = kind >= 6 && kind <= 9 && rn(2);
        uint32_t sp = 0x30000u + 16u * rn(0xE00);
        if (rn(200) == 0) { sp += 1u + rn(15); risky = 1; } /* a stack pointer the host code refuses (or, 0x7AE0, takes: 1-3) */
        if (rn(500) == 0) { sp = 16u * rn(0x4000); risky = 1; }    /* anywhere */
        if (rn(700) == 0) for (int i = 1; i < 4; i++) ctx->gpr[1]._u32[i] = (uint32_t)rnd(); else for (int i = 1; i < 4; i++) ctx->gpr[1]._u32[i] = 0x100u * rn(0x400);
        ctx->gpr[1]._u32[0] = sp;
        ctx->gpr[0]._u32[0] = 0x4000u + 4u * rn(0xB00);
        if (rn(60) == 0) ctx->gpr[0]._u32[0] = (uint32_t)rnd();
        if (rn(4) == 0) {
            /* ---- 0x7AE0 ---- */
            uint32_t rec = 0x8000u + rn(0x20000), out = (rn(4) ? sp + 16u * rn(20) : 0x8000u + rn(0x20000));
            if (rn(50) == 0) rec = out + rn(40) - 4;        /* the record under the output */
            if (rn(300) == 0) rec = 0x3FFF8u + rn(8);       /* across the end of local store */
            if (rn(300) == 0) out = 0x3FFF0u + rn(16);
            if (rn(300) == 0) { rec |= (uint32_t)rnd() << 18; out |= (uint32_t)rnd() << 18; }
            for (int i = 0; i < 8; i++) ls[(rec + i) & 0x3FFFF] = (uint8_t)rnd();
            if (rn(3)) ls[rec & 0x3FFFF] = (uint8_t)rn(24);
            if (rn(3)) ls[(rec + 4) & 0x3FFFF] = (uint8_t)rn(24);
            ctx->gpr[3]._u32[0] = out;
            ctx->gpr[4]._u32[0] = rec;
            ran += jobmod_50f371dc382d_e3d90_region_hook_07AE0(ctx);
            continue;
        }
        /* ---- 0x4778 ---- */
        uint32_t box = sp + 128u;                           /* where the record walk has it */
        if (rn(8) == 0) box = 0x9000u + 16u * rn(0x400);
        if (rn(150) == 0) box = sp - 288u - 32u + 16u * rn(24);     /* the box under the frame: read before the frame is written */
        if (rn(300) == 0) box += rn(16);                    /* unaligned pointers: the loads round down */
        if (rn(400) == 0) box |= (uint32_t)rnd() << 18;     /* bits above local store */
        uint32_t tree = 0x20000u + 16u * rn(0x400);
        if (rn(300) == 0) { tree = sp - 400u + 16u * rn(20); risky = 1; }  /* the tree under the frame and its pending stack */
        if (rn(600) == 0) { tree += 4u * rn(4); risky = 1; }  /* the loads round down: plane words read as links */
        if (rn(400) == 0) tree |= (uint32_t)rnd() << 18;
        const float ext = rf(0.5f, 400.0f);
        const float cx = rf(-3000.0f, 3000.0f), cy = rf(-3000.0f, 3000.0f), cz = rf(-3000.0f, 3000.0f);
        const float lat_ext = s_lat ? ext / (float)(1 + rn(6)) : 1.0f;   /* the lattice: a few steps across the box */
        if (s_lat) s_lat_div = lat_ext;
        s_scale = box_scale;
        /* the box in world space, as 0x7598 leaves it; sometimes inside out, lane 3 anything */
        {
            const float ex = rf(0, ext), ey = rf(0, ext), ez = rf(0, ext);
            const float flip = rn(40) ? 1.0f : -1.0f;
            wf4(ls, box, cx - flip * ex, cy - ey, cz - ez, rf(-ext, ext), odd);
            wf4(ls, box + 16, cx + flip * ex, cy + ey, cz + ez, rf(-ext, ext), odd);
        }
        /* the tree: n nodes, links forward only (the program has no other end) */
        const uint32_t n = rn(40) ? 4 + rn(60) : 200 + rn(700);
        const uint32_t deep = rn(4);                         /* how much of the tree is nearly "in" */
        const uint32_t wide = n > 100 || rn(6) == 0;         /* many straddlers with an outside link: a tall pending stack */
        if (wide) risky = 1;                                 /* and a walk that can be very long */
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t a = tree + 32u * i;
            float nx = rf(-1, 1), ny = rf(-1, 1), nz = rf(-1, 1);
            /* a plane near the box's centre: n . c - w small against the extent, so all three outcomes happen */
            const float dist = nx * cx + ny * cy + nz * cz;
            float off = rf(-2.5f, 2.5f) * ext;
            if (i < 4 || deep) off = -rf(0.5f, 6.0f) * ext * (rn(deep ? 12 : 6) ? 1.0f : -0.3f);
            if (deep >= 2 && i >= 4 && rn(2)) off = rf(-1.2f, 1.2f) * ext;      /* straddlers: the pending stack */
            if (wide && i >= 4) off = rf(-0.3f, 0.3f) * ext * (rn(12) ? 1.0f : 8.0f);
            if (s_lat) {     /* axis planes through lattice points */
                nx = (float)((int)rn(3) - 1); ny = (float)((int)rn(3) - 1); nz = (float)((int)rn(3) - 1);
                s_lat = 0; s_scale = plane_scale;
                wf4(ls, a, nx, ny, nz, lat_ext * (float)(int)((nx * cx + ny * cy + nz * cz + off) / lat_ext), odd);
                s_lat = 1;
            } else {
                s_scale = plane_scale;
                wf4(ls, a, nx, ny, nz, wfree ? rf(-1.0f, 1.0f) : dist + off, odd);
                if (ties && rn(3)) {
                    volatile float px[3], lo = 0, hi = 0, pa, pb;
                    const int which = (int)rn(2);
                    fesetround(FE_TOWARDZERO);
                    for (int k = 0; k < 3; k++) {
                        uint32_t u = r32(ls, a + 4u * k), b0 = r32(ls, box + 4u * k), b1 = r32(ls, box + 16u + 4u * k);
                        float fp, f0, f1; memcpy(&fp, &u, 4); memcpy(&f0, &b0, 4); memcpy(&f1, &b1, 4);
                        px[k] = fp; pa = px[k] * f0; pb = px[k] * f1;
                        const float l = pa > pb ? pb : pa, h = pa > pb ? pa : pb;
                        if (k == 0) { lo = l; hi = h; } else { lo = lo + l; hi = hi + h; }
                    }
                    fesetround(FE_TONEAREST);
                    w32(ls, a + 12, fbits(which ? hi : lo));
                }
            }
            const uint32_t left = n - 1 - i;
            w32(ls, a + 0x10, (left && rn(wide ? 12 : 3)) ? 1u + rn(left) : 0u);
            w32(ls, a + 0x14, (left && rn(wide ? 60 : 8)) ? 1u + rn(left > 3 ? 3 : left) : 0u);
            w32(ls, a + 0x18, (uint32_t)rnd()); w32(ls, a + 0x1C, (uint32_t)rnd());
        }
        ctx->gpr[3]._u32[0] = tree; ctx->gpr[4]._u32[0] = box;
        if (risky) { run_risky(ctx, it); continue; }
        ran += jobmod_50f371dc382d_e3d90_region_hook_04778(ctx);
    }
    s_lat = 0; s_scale = 1.0f;
    fprintf(stderr, "fuzz: %ld cases, %ld through the regions' hooks here, %ld in a child (%ld of them walks without end, %ld long walks compared alone), %llu differences\n",
            cases, ran, s_forked, s_endless, s_long, (unsigned long long)inf1_spu_hle_cull_mismatches());
    return inf1_spu_hle_cull_mismatches() ? 1 : 0;
}
