/* fuzz_main.c -- the host code of spu_hle_edge.h against the job's regions.
 * Built by build_fuzz.sh with a copy of the port's spu_regions.c of jobmod_2e6aac472eee (NATIVE wrapper in).
 * INFAMOUS1_EDGE_HLE=check does the comparing (all 128 registers, pc and all of local store, every call) and
 * INFAMOUS1_EDGE_HLE_ABORT=1 aborts on a difference. That compares where the function ends, and most of what a turn
 * of the loop computes has by then gone through a few bits (which triangles stay). So every input is also taken
 * turn by turn (turn_tap): one turn by the host code and the same turn by the region's own code for a turn
 * (fuzz_region_turn, cut out of the region function by build_fuzz.sh), from the same state, and every register the
 * loop carries and all of local store compared after each, the last turn included.
 *   fuzz <jobmod .bin> <cases> [seed]          made-up inputs: three in four a whole call of 0xF400 (a mesh, a
 *                                              matrix; its vertex loop, then 0xF8B8 with the state that leaves),
 *                                              one in four 0xF8B8 alone with registers of any content
 *   fuzz on <jobmod .bin> <cases> [seed]       the same inputs, each run twice from the same state, by the regions
 *                                              (INFAMOUS1_EDGE_HLE off) and by the host code (1), jump out and all:
 *                                              registers, pc and local store must end the same
 *   fuzz replay <capture file> [variants]      inputs captured from the game (INFAMOUS1_EDGE_HLE_CAPTURE), each as
 *                                              it is and then <variants> times (default 8) with vertices moved
 *   fuzz bench <jobmod .bin> [meshes]          ns per call of 0xF8B8, regions against host code, on made-up meshes
 *   fuzz benchreplay <capture file> [reps]     the same on captured inputs */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include "spu_context.h"

int jobmod_2e6aac472eee_ec2c0_region_hook_0F400(spu_context* ctx);
int jobmod_2e6aac472eee_ec2c0_region_hook_0F8B8(spu_context* ctx);
void inf1_spu_hle_edge_set_mode(int m);
uint64_t inf1_spu_hle_edge_mismatches(void);
uint64_t inf1_spu_hle_edge_turns(void);
int inf1_spu_hle_edge_test_turn(spu_context* ctx, uint8_t* ls);
void inf1_spu_hle_edge_set_tap(void (*tap)(spu_context* ctx, uint8_t* ls));
uint32_t fuzz_region_turn(spu_context* ctx, uint8_t* ls);
uint32_t fuzz_direct_f8b8(spu_context* ctx);
uint32_t fuzz_rz(int on);

/* what the regions' file links against and these functions never reach */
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
                                  0x5D800000u, 0x5D7FFFFFu, 0x51000000u, 0x517FFFFFu, 0x7F000000u, 0xFF000000u, 0x7EFFFFFFu };
    const uint32_t r = rn(48);
    if (r < sizeof k / sizeof k[0]) return k[r];
    if (r < 38) return (uint32_t)rnd();                             /* any pattern */
    return fbits(rf(-1.0f, 1.0f) * (float)(1ull << rn(63)) * (float)(1ull << rn(63)));   /* any magnitude */
}
/* per case: s_lat rounds every value to a multiple of s_lat_div (exact ties, zeros of both signs: triangles of no
 * area, vertices on the bounds); one value in s_odd comes from the edges */
static int s_lat; static float s_lat_div = 1.0f; static uint32_t s_odd;
static uint32_t val(float f)
{
    if (s_odd && rn(s_odd) == 0) return odd_bits();
    if (s_lat) { f = (float)(int)(f / s_lat_div) * s_lat_div; if (f == 0.0f && rn(2)) f = -0.0f; }
    return fbits(f);
}
static void w32(uint8_t* ls, uint32_t a, uint32_t v) { a &= 0x3FFFFu; ls[a] = (uint8_t)(v >> 24); ls[(a + 1) & 0x3FFFF] = (uint8_t)(v >> 16); ls[(a + 2) & 0x3FFFF] = (uint8_t)(v >> 8); ls[(a + 3) & 0x3FFFF] = (uint8_t)v; }
static uint32_t r32(const uint8_t* ls, uint32_t a) { a &= 0x3FFFFu; return (uint32_t)ls[a] << 24 | (uint32_t)ls[(a + 1) & 0x3FFFF] << 16 | (uint32_t)ls[(a + 2) & 0x3FFFF] << 8 | ls[(a + 3) & 0x3FFFF]; }
static void w16(uint8_t* ls, uint32_t a, uint32_t v) { a &= 0x3FFFFu; ls[a] = (uint8_t)(v >> 8); ls[(a + 1) & 0x3FFFF] = (uint8_t)v; }
static void wf4(uint8_t* ls, uint32_t a, float x, float y, float z, float w)
{
    w32(ls, a, val(x)); w32(ls, a + 4, val(y)); w32(ls, a + 8, val(z)); w32(ls, a + 12, val(w));
}
static void rreg(u128* r) { for (int i = 0; i < 4; i++) r->_u32[i] = (uint32_t)rnd(); }
static void setr(u128* r, uint32_t a, uint32_t b, uint32_t c, uint32_t d) { r->_u32[0] = a; r->_u32[1] = b; r->_u32[2] = c; r->_u32[3] = d; }

/* the masks 0xF400 leaves for 0xF8B8 */
static void f8b8_consts(spu_context* ctx)
{
    setr(&ctx->gpr[6],  0x00010203u, 0x10111213u, 0x04050607u, 0x14151617u);
    setr(&ctx->gpr[7],  0x00011213u, 0x04051617u, 0x08091A1Bu, 0x0C0D1E1Fu);
    setr(&ctx->gpr[13], 0u, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu);
    setr(&ctx->gpr[14], 0x04050607u, 0x14151617u, 0x00010203u, 0x10111213u);
    setr(&ctx->gpr[15], 0x08090A0Bu, 0x18191A1Bu, 0x0C0D0E0Fu, 0x1C1D1E1Fu);
    setr(&ctx->gpr[17], 0x0C0D0E0Fu, 0x1C1D1E1Fu, 0x08090A0Bu, 0x18191A1Bu);
    setr(&ctx->gpr[18], 0x18191A1Bu, 0x1C1D1E1Fu, 0x00010203u, 0x04050607u);
    setr(&ctx->gpr[28], 0x80800010u, 0x80800414u, 0x80800818u, 0x80800C1Cu);
    setr(&ctx->gpr[29], 0x10111213u, 0x14151617u, 0x00010203u, 0x04050607u);
    setr(&ctx->gpr[32], 0x00108080u, 0x04148080u, 0x08188080u, 0x0C1C8080u);
    setr(&ctx->gpr[40], 0x00011000u, 0x04051404u, 0x08091808u, 0x0C0D1C0Cu);
    setr(&ctx->gpr[57], 0x00010203u, 0x04050607u, 0x18191A1Bu, 0x1C1D1E1Fu);
}

static long s_tri_in, s_tri_out, s_calls_f400, s_none, s_all, s_some;
/* the bench's mesh: FUZZ_BENCH="tr wind vpswap dist ext" (matrix transposed, winding byte, viewport order, distance, size) */
static int s_btr = 0, s_bwind = 0, s_bvp = 0; static float s_bdist = 8.0f, s_bext = 3.0f;

/* ---- a whole call of 0xF400: r3 the triangles (8 bytes each: three 16-bit indices and one that is not used),
 * packed in place; r4 the counts (word 0 triangles, word 1 vertices; word 2 gets the triangles that stay); r5 the
 * parameters (byte 0 the winding and which loop, byte 1 a flip, bytes 8-15 four 16-bit bounds, +0x10 a 4x4 matrix,
 * +0x50 the viewport's scale and offset); r6 another matrix or 0; r7 a flag's address or 0; r8 where the vertices
 * go on the screen (16 bytes each); r9 a continuation or 0; r10 the vertices. `bench`: a plain mesh the camera
 * looks at. Returns the triangle count. */
static uint32_t make_mesh(spu_context* ctx, uint8_t* ls, int bench)
{
    for (int i = 0; i < 128; i++) rreg(&ctx->gpr[i]);
    /* what the caller left in the registers the loops start from: anything, or numbers (the first turns of the
     * loops compute with it before the mesh's own values have come through) */
    if (bench || rn(2)) for (int i = 0; i < 128; i++) for (int k = 0; k < 4; k++) ctx->gpr[i]._u32[k] = bench || rn(3) ? fbits(rf(-50.0f, 50.0f)) : rn(2) ? 0u : rn(0x40000);
    const uint32_t kind = bench ? 99 : rn(16);
    s_odd = bench || rn(3) ? 0 : (rn(3) == 0 ? 8 + rn(60) : 700);
    s_lat = !bench && kind < 4; s_lat_div = 1.0f;
    uint32_t sp = 0x3E000u + 16u * rn(0x100);
    if (!bench && rn(40) == 0) sp += rn(16);
    uint32_t idx = 0x20000u + 16u * rn(0x100), hdr = 0x14100u, par = 0x14200u, world = 0x14400u, flag = 0x14500u;
    uint32_t vin = 0x28000u + 16u * rn(0x80), vout = 0x30000u + 16u * rn(0x80);
    if (!bench) {
        if (rn(30) == 0) idx += 4u * rn(4);                 /* loads and stores round down */
        if (rn(30) == 0) vout += rn(16);
        if (rn(30) == 0) vin += rn(16);
        if (rn(60) == 0) vout = vin;                        /* in place */
        if (rn(200) == 0) vout = idx + 16u * rn(64);        /* the vertices over the triangles */
        if (rn(200) == 0) idx = sp - 0x200u + 16u * rn(48); /* the triangles over the frame */
        if (rn(300) == 0) idx |= (uint32_t)rnd() << 18;     /* bits above local store */
        if (rn(300) == 0) vout |= (uint32_t)rnd() << 18;
    }
    uint32_t nv = bench ? 600 : 1 + rn(rn(4) ? 60 : 500);
    uint32_t nt = bench ? 1000 : rn(rn(4) ? 80 : 700);
    if (!bench && rn(40) == 0) nt = rn(6);
    /* the vertices: a cloud in front of the camera, or anywhere */
    const float ext = bench ? s_bext : rf(0.01f, 50.0f) * (rn(6) ? 1.0f : (float)(1u << rn(20)));
    const float dist = bench ? s_bdist : rf(-2.0f, 6.0f) * ext;
    if (s_lat) s_lat_div = ext / (float)(1 + rn(5));
    for (uint32_t i = 0; i < ((nv + 3u) & ~3u) + 8u; i++)
        wf4(ls, vin + 16u * i, rf(-ext, ext), rf(-ext, ext), rf(-ext, ext) - dist, rn(4) ? 1.0f : rf(-2.0f, 2.0f));
    /* the triangles; past the last one, what was there */
    for (uint32_t i = 0; i < nt; i++) {
        uint32_t a = rn(nv), b = rn(nv), c = rn(nv);
        if (bench || rn(3)) { b = (a + 1 + rn(3)) % nv; c = (a + 1 + rn(5)) % nv; }      /* neighbours: small triangles */
        if (!bench && rn(50) == 0) b = a;                                               /* no area */
        if (!bench && rn(200) == 0) a = rn(0x10000);                                    /* an index of no vertex */
        w16(ls, idx + 8u * i, a); w16(ls, idx + 8u * i + 2, b); w16(ls, idx + 8u * i + 4, c);
        w16(ls, idx + 8u * i + 6, bench || rn(4) ? 0u : rn(0x10000));
    }
    w32(ls, hdr, nt); w32(ls, hdr + 4, nv); w32(ls, hdr + 8, (uint32_t)rnd()); w32(ls, hdr + 12, (uint32_t)rnd());
    /* the parameters */
    const int sl = s_lat; s_lat = 0;
    const uint32_t wind = bench ? (uint32_t)s_bwind : (rn(8) == 0 ? rn(256) : rn(3) ? 0u : 2u + 2u * rn(2));
    ls[par] = (uint8_t)wind;
    ls[par + 1] = bench ? 0 : (uint8_t)(rn(3) ? 0 : rn(4) ? 1 : rn(256));
    ls[par + 2] = (uint8_t)rnd(); ls[par + 3] = (uint8_t)rnd();
    w32(ls, par + 4, (uint32_t)rnd());
    const uint32_t wd = bench || rn(4) ? 1280u : rn(0x10000), ht = bench || rn(4) ? 720u : rn(0x10000);
    w16(ls, par + 8, bench || rn(4) ? 0u : rn(wd + 1)); w16(ls, par + 10, bench || rn(4) ? 0u : rn(ht + 1));
    w16(ls, par + 12, wd); w16(ls, par + 14, ht);
    {
        /* a projection, rows or columns, or anything */
        float m[16] = { 0 };
        const float f = bench ? 1.5f : rf(0.3f, 4.0f), zn = 0.1f, zf = 1000.0f;
        m[0] = f; m[5] = f * (bench ? 1.7f : rf(0.5f, 2.0f)); m[10] = zf / (zn - zf); m[11] = zn * zf / (zn - zf); m[14] = -1.0f;
        const int tr = bench ? s_btr : (int)rn(2), any = !bench && kind >= 14;
        for (int i = 0; i < 16; i++) {
            float v = tr ? m[(i & 3) * 4 + (i >> 2)] : m[i];
            if (any) v = rf(-2.0f, 2.0f) * (rn(4) ? 1.0f : (float)(1u << rn(24)));
            if (!bench && rn(30) == 0) v += rf(-0.1f, 0.1f);
            w32(ls, par + 0x10u + 4u * (uint32_t)i, val(v));
        }
        float vp[4] = { (float)wd * 0.5f, (float)wd * 0.5f, (float)ht * -0.5f, (float)ht * 0.5f };
        if (bench ? s_bvp : rn(3) == 0) { vp[1] = vp[0]; vp[0] = (float)ht * 0.5f; vp[3] = vp[2]; vp[2] = (float)wd * 0.5f; }
        for (int i = 0; i < 4; i++) w32(ls, par + 0x50u + 4u * (uint32_t)i, val(!bench && rn(12) == 0 ? rf(-2000.0f, 2000.0f) : vp[i]));
    }
    for (uint32_t i = 0; i < 16; i++) {
        float v = (i % 5 == 0) ? 1.0f : 0.0f;
        if (!bench && rn(2)) v += rf(-0.3f, 0.3f);
        if (i % 4 == 3 && i < 12) v = bench ? 0.0f : rf(-ext, ext);
        w32(ls, world + 4u * i, val(v));
    }
    s_lat = sl;
    w32(ls, flag, bench || rn(2) ? 0u : (rn(2) ? 0x01000000u : (uint32_t)rnd()));
    ctx->gpr[0]._u32[0] = 0x4768u;
    if (!bench && rn(60) == 0) ctx->gpr[0]._u32[0] = (uint32_t)rnd();
    /* not into one of the three functions this file is linked with: the region's jump out is a real call here, and
     * 0xFB08 entered with whatever is in the registers may never end */
    { const uint32_t t = ctx->gpr[0]._u32[0] & 0x3FFFCu;
      if (t == 0xF400u || t == 0xF8B8u || t == 0xFB08u) { if (getenv("FUZZ_VERBOSE")) fprintf(stderr, "fuzz: return address %05X moved\n", t); ctx->gpr[0]._u32[0] ^= 0x40u; } }
    if (!bench && rn(700) == 0) for (int i = 1; i < 4; i++) ctx->gpr[1]._u32[i] = (uint32_t)rnd(); else for (int i = 1; i < 4; i++) ctx->gpr[1]._u32[i] = 0x100u * rn(0x400);
    ctx->gpr[1]._u32[0] = sp;
    ctx->gpr[3]._u32[0] = idx;
    ctx->gpr[4]._u32[0] = hdr;
    ctx->gpr[5]._u32[0] = par;
    ctx->gpr[6]._u32[0] = bench || rn(2) ? 0u : world;
    ctx->gpr[7]._u32[0] = bench || rn(2) ? 0u : flag;
    ctx->gpr[8]._u32[0] = vout;
    ctx->gpr[9]._u32[0] = bench || rn(8) ? 0u : 1u + rn(100);
    ctx->gpr[10]._u32[0] = vin;
    if (!bench && rn(40) == 0) ctx->gpr[6]._u32[0] = 0x80000000u | world;     /* "none", with an address in it */
    return nt;
}

/* ---- 0xF8B8 alone: registers of any content, the loop's own pointers and counts where they lead somewhere ---- */
static void make_f8b8(spu_context* ctx, uint8_t* ls)
{
    for (int i = 0; i < 128; i++) rreg(&ctx->gpr[i]);
    /* floats in the registers the loop computes with */
    const uint32_t odd = rn(3) == 0 ? 1 : 2 + rn(30);
    static const uint8_t fl[] = { 0, 2, 5, 23, 26, 30, 31, 35, 48, 49, 50, 51, 53, 81, 82, 90, 91, 92, 93, 94 };
    const float sc = rn(4) ? rf(0.5f, 2000.0f) : (float)(1ull << rn(60)) * (float)(1ull << rn(60));
    for (unsigned i = 0; i < sizeof fl; i++)
        for (int k = 0; k < 4; k++) ctx->gpr[fl[i]]._u32[k] = rn(odd) == 0 ? odd_bits() : fbits(rf(-sc, sc));
    if (rn(8)) f8b8_consts(ctx);
    else if (rn(2)) { f8b8_consts(ctx); static const uint8_t ks[] = { 6, 7, 13, 14, 15, 17, 18, 28, 29, 32, 40, 57 };
                      ctx->gpr[ks[rn(12)]]._u32[rn(4)] ^= 1u << rn(32); }
    const uint32_t sp = 0x3E000u + 16u * rn(0x100) + (rn(40) ? 0u : rn(16));
    for (int i = 1; i < 4; i++) ctx->gpr[1]._u32[i] = 0x100u * rn(0x400);
    ctx->gpr[1]._u32[0] = sp;
    const uint32_t turns = rn(6) ? rn(12) : rn(80);
    ctx->gpr[41]._u32[0] = 0u - 32u * turns;
    ctx->gpr[80]._u32[0] = rn(5) ? ctx->gpr[41]._u32[0] : rn(4) ? 0u : (uint32_t)rnd() | 1u;
    /* the other words of the two counts: 0xF400 leaves all four the same; a word that is 0 says "last" for its triangle */
    if (rn(3) == 0) for (int k = 1; k < 4; k++) { if (rn(2)) ctx->gpr[80]._u32[k] = rn(2) ? 0u : ctx->gpr[80]._u32[0]; ctx->gpr[41]._u32[k] = 0u - 32u * rn(4); }
    /* a compare's operand with exponent 255 that no sum or product gives away: t6 and t7 are two registers mixed bit
     * by bit by a third, and exponents 0xAA and 0x55 mixed by 0x55 make 0xFF */
    if (rn(6) == 0) for (int k = 0; k < 4; k++) {
        if (rn(2)) { ctx->gpr[49]._u32[k] = ((uint32_t)rnd() & 0x807FFFFFu) | 0xAAu << 23; ctx->gpr[53]._u32[k] = ((uint32_t)rnd() & 0x807FFFFFu) | 0x55u << 23; ctx->gpr[87]._u32[k] = ((uint32_t)rnd() & 0x807FFFFFu) | 0x55u << 23; }
        if (rn(2)) { ctx->gpr[81]._u32[k] = ((uint32_t)rnd() & 0x807FFFFFu) | 0xAAu << 23; ctx->gpr[23]._u32[k] = ((uint32_t)rnd() & 0x807FFFFFu) | 0x55u << 23; ctx->gpr[36]._u32[k] = ((uint32_t)rnd() & 0x807FFFFFu) | 0x55u << 23; }
    }
    const uint32_t idx = 0x20000u + 16u * rn(0x100) + (rn(30) ? 0u : rn(16));
    uint32_t s42 = idx + 32u * turns;
    ctx->gpr[42]._u32[0] = s42;
    ctx->gpr[45]._u32[0] = rn(20) ? s42 + 16u : s42 + 16u * rn(8);
    ctx->gpr[3]._u32[0] = rn(20) ? idx : 0x18000u + rn(0x4000);
    ctx->gpr[24]._u32[0] = rn(4) ? 8u * rn(turns * 4u + 1u) : rn(6) ? rn(0x400) : (uint32_t)rnd();
    if (rn(100) == 0) ctx->gpr[3]._u32[0] = sp - 0x100u + 16u * rn(48);      /* the output over the frame */
    ctx->gpr[4]._u32[0] = rn(50) ? 0x14100u + 4u * rn(8) : (uint32_t)rnd();
    const uint32_t vout = 0x30000u + 16u * rn(0x80) + (rn(30) ? 0u : rn(16));
    ctx->gpr[8]._u32[0] = vout;
    ctx->gpr[33]._u32[0] = rn(3) == 0 ? 0u : rn(8) ? 0x10101010u : (uint32_t)rnd();
    ctx->gpr[46]._u32[0] = rn(2) ? 0xFED8u : 0x4768u;
    w32(ls, sp + 0x150u, 0x4768u);
    const uint32_t nv = 4 + rn(200);
    for (uint32_t i = 0; i < turns * 16u + 64u; i++) w16(ls, idx + 2u * i, rn(30) ? rn(nv) : rn(0x10000));
    s_lat = rn(4) == 0; s_lat_div = rf(0.5f, 40.0f); s_odd = rn(2) ? 0 : 3 + rn(300);
    for (uint32_t i = 0; i < nv; i++) wf4(ls, vout + 16u * i, rf(-200.0f, 1500.0f), rf(-200.0f, 900.0f), rf(-1.0f, 2.0f), rf(-10.0f, 10.0f));
    s_lat = 0; s_odd = 0;
    /* triangles of no size at all and an area's scale and offset that make -0 of it: zeros of both signs in what
     * the loop carries from turn to turn */
    if (rn(8) == 0) {
        const uint32_t x = fbits(rf(-50.0f, 50.0f)), y = fbits(rf(-50.0f, 50.0f));
        for (uint32_t i = 0; i < nv; i++) { if (rn(40)) { w32(ls, vout + 16u * i, x); w32(ls, vout + 16u * i + 4, y); } if (rn(3)) w32(ls, vout + 16u * i + 8, rn(2) ? 0u : 0xFFFFFFFFu); if (rn(3)) w32(ls, vout + 16u * i + 12, rn(2) ? 0u : 0xFFFFFFFFu); }
        for (int k = 0; k < 4; k++) { ctx->gpr[26]._u32[k] = fbits(rf(-1e-6f, rn(2) ? 0.0f : 1e-6f)); ctx->gpr[35]._u32[k] = rn(3) ? rn(2) << 31 : fbits(rf(-1e-3f, 1e-3f)); }
        static const uint8_t z[] = { 90, 91, 92, 93, 94, 49, 51, 53, 81, 82, 23 };
        if (rn(2)) for (unsigned i = 0; i < sizeof z; i++) for (int k = 0; k < 4; k++) ctx->gpr[z[i]]._u32[k] = rn(3) ? rn(2) << 31 : (rn(2) ? x : y);
    }
}

/* ---- turn by turn ---- */
static spu_context* s_ch, *s_cr;
static uint8_t* s_lh, *s_lr;
static long s_t_fast, s_t_slow, s_t_last, s_t_not, s_t_diff;
static void turn_tap(spu_context* ctx, uint8_t* ls)
{
    if (!s_ch) { s_ch = calloc(1, sizeof *s_ch); s_cr = calloc(1, sizeof *s_cr); s_lh = aligned_alloc(4096, 0x40000 + 4096); s_lr = aligned_alloc(4096, 0x40000 + 4096); }
    memcpy(s_ch->gpr, ctx->gpr, sizeof ctx->gpr); memcpy(s_cr->gpr, ctx->gpr, sizeof ctx->gpr);
    memcpy(s_lh, ls, 0x40000); memcpy(s_lr, ls, 0x40000);
    s_ch->ls = s_lh; s_cr->ls = s_lr;
    for (int turn = 0; turn < 100000; turn++) {
        const int last = s_cr->gpr[80]._u32[0] == 0u;
        const int k = inf1_spu_hle_edge_test_turn(s_ch, s_lh);
        if (k == 0) {       /* masks or r33 the host code leaves to the region: it must not have touched anything */
            if (memcmp(s_ch->gpr, s_cr->gpr, sizeof ctx->gpr) || memcmp(s_lh, s_lr, 0x40000)) { s_t_diff++; fprintf(stderr, "fuzz: turn %d: not taken, but written\n", turn); abort(); }
            s_t_not++;
            return;
        }
        if (k < 0) { s_t_diff++; fprintf(stderr, "fuzz: turn %d: the range test let through a turn with an operation out of range\n", turn); abort(); }
        fuzz_region_turn(s_cr, s_lr);
        if (k == 1) s_t_fast++; else s_t_slow++;
        s_t_last += last;
        for (int i = 0; i < 128; i++) {
            if (i == 47 || (i >= 63 && i <= 73)) continue;      /* what the loop only writes: the region's last turn leaves them */
            if (memcmp(&s_ch->gpr[i], &s_cr->gpr[i], 16)) {
                s_t_diff++;
                fprintf(stderr, "fuzz: turn %d (%s%s): r%d host %08X %08X %08X %08X, region %08X %08X %08X %08X\n", turn, k == 1 ? "plain" : "exact", last ? ", last" : "", i,
                        s_ch->gpr[i]._u32[0], s_ch->gpr[i]._u32[1], s_ch->gpr[i]._u32[2], s_ch->gpr[i]._u32[3],
                        s_cr->gpr[i]._u32[0], s_cr->gpr[i]._u32[1], s_cr->gpr[i]._u32[2], s_cr->gpr[i]._u32[3]);
                abort();
            }
        }
        if (memcmp(s_lh, s_lr, 0x40000)) { s_t_diff++; fprintf(stderr, "fuzz: turn %d: local store differs\n", turn); abort(); }
        if (last) return;
        memcpy(s_ch->gpr, s_cr->gpr, sizeof ctx->gpr);
    }
}

static uint8_t s_image[0x10000];
static size_t s_isz;
static int load_image(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); return 0; }
    s_isz = fread(s_image, 1, sizeof s_image, f);
    fclose(f);
    return 1;
}
static void noise(uint8_t* ls) { for (uint32_t i = 0; i < 0x40000; i += 8) { const uint64_t v = rnd(); memcpy(ls + i, &v, 8); } memcpy(ls + 0x4000, s_image, s_isz); }

static void count_out(const uint8_t* ls, uint32_t hdr, uint32_t nt)
{
    const uint32_t out = r32(ls, hdr + 8);
    s_calls_f400++; s_tri_in += nt; s_tri_out += out <= nt ? out : 0;
    if (out == 0) s_none++; else if (out >= nt) s_all++; else s_some++;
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
    long recs = 0, runs = 0;
    while (fread(head, 8, 2, f) == 2) {
        if (head[0] != 0x3145474445314649ull) { fprintf(stderr, "replay: bad record %ld\n", recs); return 2; }
        if (fread(gpr0, sizeof(u128), 128, f) != 128 || fread(ls0, 1, 0x40000, f) != 0x40000) { fprintf(stderr, "replay: short record %ld\n", recs); break; }
        recs++;
        for (int v = 0; v <= variants; v++) {
            memcpy(ls, ls0, 0x40000);
            memcpy(ctx->gpr, gpr0, sizeof gpr0);
            ctx->tramp_fn = 0;
            if (v) {
                /* the same triangles, some of the screen's vertices somewhere else: other triangles stay */
                const uint32_t vout = gpr0[8]._u32[0];
                for (int i = 0; i < 64; i++) {
                    const uint32_t a = vout + 16u * rn(1024);
                    float x; uint32_t u = r32(ls, a + 4u * rn(2)); memcpy(&x, &u, 4);
                    w32(ls, a + 4u * rn(2), fbits(x + rf(-300.0f, 300.0f)));
                }
            }
            jobmod_2e6aac472eee_ec2c0_region_hook_0F8B8(ctx);
            runs++;
        }
    }
    fclose(f);
    fprintf(stderr, "replay: %ld records, %ld calls with the variants, %llu host turns, %llu differences\n",
            recs, runs, (unsigned long long)inf1_spu_hle_edge_turns(), (unsigned long long)inf1_spu_hle_edge_mismatches());
    return inf1_spu_hle_edge_mismatches() ? 1 : 0;
}

static double now_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec; }
/* ns per call of 0xF8B8 on the records of a capture file, called as the region 0xF400 calls it; the copy of the
 * input (the loop packs in place) is timed alone and taken off */
static int benchreplay(const char* path, long reps)
{
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); return 2; }
    enum { MAXR = 64 };
    static u128 gpr0[MAXR][128];
    uint8_t* ls0[MAXR];
    int n = 0;
    uint64_t head[2];
    while (n < MAXR && fread(head, 8, 2, f) == 2) {
        ls0[n] = malloc(0x40000);
        if (head[0] != 0x3145474445314649ull || fread(gpr0[n], sizeof(u128), 128, f) != 128 || fread(ls0[n], 1, 0x40000, f) != 0x40000) break;
        n++;
    }
    fclose(f);
    if (!n) { fprintf(stderr, "bench: no records\n"); return 2; }
    spu_context* ctx = calloc(1, sizeof *ctx);
    uint8_t* ls = aligned_alloc(4096, 0x40000 + 4096);
    ctx->ls = ls;
    ctx->host_depth = 1;
    double turns = 0;
    for (int i = 0; i < n; i++) { const uint32_t r41 = gpr0[i][41]._u32[0]; turns += 2.0 + (double)(0u - r41) / 32.0; }
    double best[3] = { 0, 0, 0 };
    uint64_t sum[2] = { 0, 0 };
    for (int rep = 0; rep < 5; rep++)
        for (int mode = 0; mode < 3; mode++) {      /* 0 regions, 1 host code, 2 the copy alone */
            if (mode < 2) inf1_spu_hle_edge_set_mode(mode);
            fuzz_rz(1);
            const double t0 = now_ns();
            for (long k = 0; k < reps; k++)
                for (int i = 0; i < n; i++) {
                    memcpy(ls, ls0[i], 0x40000);
                    memcpy(ctx->gpr, gpr0[i], sizeof gpr0[i]);
                    if (mode < 2) {
                        fuzz_direct_f8b8(ctx);
                        if (rep == 0 && k == 0) for (uint32_t a = 0; a < 0x40000; a += 4) sum[mode] = sum[mode] * 31u + r32(ls, a);
                    }
                }
            const double t = (now_ns() - t0) / ((double)reps * n);
            fuzz_rz(0);
            if (rep == 0 || t < best[mode]) best[mode] = t;
        }
    const double a = best[0] - best[2], b = best[1] - best[2];
    fprintf(stderr, "bench: %d inputs, %.1f turns of the loop a call. 0xF8B8 a call: regions %.0f ns, host %.0f ns (x%.2f); a turn: %.1f ns, %.1f ns. "
            "(the copy of local store taken off: %.0f ns.) results %s\n", n, turns / n, a, b, a / b, a * n / turns, b * n / turns, best[2],
            sum[0] == sum[1] ? "the same" : "DIFFER");
    return sum[0] != sum[1];
}

int main(int argc, char** argv)
{
    if (argc < 3) { fprintf(stderr, "usage: fuzz <jobmod.bin> <cases> [seed] | fuzz replay <capture> [variants] | fuzz bench <jobmod.bin> [meshes] | fuzz benchreplay <capture> [reps]\n"); return 2; }
    if (!strcmp(argv[1], "benchreplay")) { setenv("INFAMOUS1_EDGE_HLE", "1", 1); unsetenv("INFAMOUS1_EDGE_HLE_CAPTURE"); return benchreplay(argv[2], argc > 3 ? strtol(argv[3], NULL, 0) : 200); }
    if (!strcmp(argv[1], "bench")) {
        /* made-up meshes through 0xF400, 0xF8B8's inputs captured on the way, then those timed */
        char cap[256];
        snprintf(cap, sizeof cap, "%s.bench.%d.cap", argv[0], (int)getpid());      /* next to the program: outside the repository */
        remove(cap);
        setenv("INFAMOUS1_EDGE_HLE", "0", 1);
        setenv("INFAMOUS1_EDGE_HLE_CAPTURE", cap, 1);
        setenv("INFAMOUS1_EDGE_HLE_CAPTURE_EVERY", "1", 1);
        setenv("INFAMOUS1_EDGE_HLE_CAPTURE_MAX", argc > 3 ? argv[3] : "8", 1);     /* one call of 0xF8B8 a mesh: the file is closed after the last */
        if (!load_image(argv[2])) return 2;
        if (getenv("FUZZ_BENCH")) sscanf(getenv("FUZZ_BENCH"), "%d %d %d %f %f", &s_btr, &s_bwind, &s_bvp, &s_bdist, &s_bext);
        spu_context* ctx = calloc(1, sizeof *ctx);
        uint8_t* ls = aligned_alloc(4096, 0x40000 + 4096);
        ctx->ls = ls; ctx->host_depth = 1;
        const int meshes = argc > 3 ? atoi(argv[3]) : 8;
        for (int i = 0; i < meshes; i++) {
            noise(ls);
            const uint32_t nt = make_mesh(ctx, ls, 1);
            const uint32_t hdr = ctx->gpr[4]._u32[0];
            ctx->tramp_fn = 0;
            if (!jobmod_2e6aac472eee_ec2c0_region_hook_0F400(ctx)) { fprintf(stderr, "bench: the hook did not run\n"); return 2; }
            count_out(ls, hdr, nt);
        }
        fprintf(stderr, "bench: %ld meshes, %ld triangles in, %ld stay\n", s_calls_f400, s_tri_in, s_tri_out);
        fflush(NULL);
        const int r = benchreplay(cap, 300);
        remove(cap);
        return r;
    }
    const int on = !strcmp(argv[1], "on");
    if (on) { argv++; argc--; setenv("INFAMOUS1_EDGE_HLE", "1", 1); }
    if (argc < 3) return 2;
    setenv("INFAMOUS1_EDGE_HLE", "check", 0);
    setenv("INFAMOUS1_EDGE_HLE_FULL", "1", 0);
    setenv("INFAMOUS1_EDGE_HLE_ABORT", "1", 0);
    if (!getenv("FUZZ_CAPTURE")) unsetenv("INFAMOUS1_EDGE_HLE_CAPTURE");    /* FUZZ_CAPTURE=1: to test the capture itself */
    if (!strcmp(argv[1], "replay")) return replay(argv[2], argc > 3 ? atoi(argv[3]) : 8);
    const long cases = strtol(argv[2], NULL, 0);
    if (argc > 3) s_rng ^= strtoull(argv[3], NULL, 0) * 0xD6E8FEB86659FD93ull;
    if (!load_image(argv[1])) return 2;
    spu_context* ctx = calloc(1, sizeof *ctx);
    uint8_t* ls = aligned_alloc(4096, 0x40000 + 4096);
    ctx->ls = ls;
    ctx->host_depth = 1;
    if (!on && !getenv("FUZZ_NO_TURNS")) inf1_spu_hle_edge_set_tap(turn_tap);
    long ran = 0, alone = 0, differ = 0;
    uint8_t* ls1 = malloc(0x40000), *ls2 = malloc(0x40000);
    static u128 gpr1[128], gpr2[128];
    for (long it = 0; it < cases; it++) {
        /* local store: noise (so what is stale matters), the image where the job has it */
        if ((it & 31) == 0) noise(ls); else memcpy(ls + 0x4000, s_image, s_isz);
        ctx->tramp_fn = 0;
        const int f8b8 = rn(4) == 0;
        uint32_t nt = 0;
        if (f8b8) { make_f8b8(ctx, ls); alone++; } else nt = make_mesh(ctx, ls, 0);
        const uint32_t hdr = ctx->gpr[4]._u32[0];
        uint32_t pc2 = 0;
        if (on) {
            /* the regions first, from a copy of the state */
            memcpy(ls1, ls, 0x40000); memcpy(gpr1, ctx->gpr, sizeof gpr1);
            inf1_spu_hle_edge_set_mode(0);
            if (f8b8) jobmod_2e6aac472eee_ec2c0_region_hook_0F8B8(ctx); else jobmod_2e6aac472eee_ec2c0_region_hook_0F400(ctx);
            memcpy(ls2, ls, 0x40000); memcpy(gpr2, ctx->gpr, sizeof gpr2); pc2 = (uint32_t)ctx->pc;
            memcpy(ls, ls1, 0x40000); memcpy(ctx->gpr, gpr1, sizeof gpr1); ctx->tramp_fn = 0; ctx->pc = 0;
            inf1_spu_hle_edge_set_mode(1);
        }
        ran += f8b8 ? jobmod_2e6aac472eee_ec2c0_region_hook_0F8B8(ctx) : jobmod_2e6aac472eee_ec2c0_region_hook_0F400(ctx);
        if (on && (memcmp(ls2, ls, 0x40000) || memcmp(gpr2, ctx->gpr, sizeof gpr2) || pc2 != (uint32_t)ctx->pc)) {
            if (differ++ < 8) fprintf(stderr, "fuzz: case %ld: the host code's run and the regions' end differently\n", it);
        }
        if (!f8b8) count_out(ls, hdr, nt);
    }
    if (on) {
        fprintf(stderr, "fuzz on: %ld cases (%ld of 0xF8B8 alone); meshes: %ld triangles in, %ld stay; %ld cases end differently\n", cases, alone, s_tri_in, s_tri_out, differ);
        return differ ? 1 : 0;
    }
    fprintf(stderr, "fuzz: %ld cases (%ld of 0xF8B8 alone), %ld through the regions' hooks; meshes: %ld triangles in, %ld stay (%ld meshes none, %ld all, %ld some); "
            "%llu host turns, %llu differences where the function ends; turn by turn: %ld plain, %ld exact (%ld of them last turns), %ld inputs not taken, %ld differences\n",
            cases, alone, ran, s_tri_in, s_tri_out, s_none, s_all, s_some,
            (unsigned long long)inf1_spu_hle_edge_turns(), (unsigned long long)inf1_spu_hle_edge_mismatches(), s_t_fast, s_t_slow, s_t_last, s_t_not, s_t_diff);
    return inf1_spu_hle_edge_mismatches() || s_t_diff ? 1 : 0;
}
