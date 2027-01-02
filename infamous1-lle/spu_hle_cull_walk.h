/*
 * spu_hle_cull_walk.h -- the visibility job's (jobmod_50f371dc382d) threaded
 * record walker (0x05028 / 0x06CF8 and the 14 jump-table handlers at 0x4D9C)
 * compiled as one host function per entry (spu_regions.py --merge).
 *
 * Included into spu/jobmod_50f371dc382d_e3d90/spu_regions.c by
 * tools/apply_spu_regions.py (NATIVE "more"). Without this, every record step
 * at 0x4D98 (`bi $r2`) spills 19-60 128-bit registers to ctx->gpr, switches
 * across 95 regions, and reloads them in the next handler (ranks #16 0x55B0,
 * #21 0x5334, #31 0x5460, #34 0x5028, #39 0x5870, #41 0x593C). With --merge,
 * all 13 jump-table targets become local gotos inside one C function, keeping
 * the record-walk state in host registers while still calling spu_hle_cull.h
 * for 0x4778 and 0x7AE0.
 *
 * Knob:
 *   INFAMOUS1_CULL_WALK   unset: follows INFAMOUS1_CULL_HLE (on when CULL_HLE
 *                         is 1/on/stats, off otherwise; check when CULL_WALK=check)
 *                         0 / off: off (original per-handler regions)
 *                         1 / on:  on (merged record walker)
 *                         stats:   on, with call counters printed at exit
 *
 *   INFAMOUS1_CULL_NATIVE 0 / off: nothing changes here. unset / 1 / check / stats: the
 *                         entry at 0x5028 is spu_hle_cull_native.h's host code
 *                         (cn_walk_gen, made from the merged function by
 *                         tools/cull_native/gen.py); what is described above
 *                         is then its fallback and check's reference.
 *
 * Note: Unlike skinning, the record walker issues MFC DMA channels on chunk
 * refill, so "check" mode is intentionally restricted to non-channel unit tests
 * via inf1_spu_cull_walk_set_mode().
 */
#ifndef INF1_SPU_HLE_CULL_WALK_H
#define INF1_SPU_HLE_CULL_WALK_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spu_region.h"

void inf1_spu_cull_walk_set_mode(int m);
uint64_t inf1_spu_cull_walk_merged_calls(void);

#if SPU_REGIONS_OK

typedef uint32_t (*inf1_cull_walk_fn)(spu_context* ctx, uint8_t* ls, uint32_t csr);
typedef int (*inf1_cull_walk_ok_fn)(const spu_context* ctx);

enum { CWALK_OFF = 0, CWALK_ON = 1, CWALK_STATS = 3 };
static int s_cwalk_mode = -1;
static struct { uint64_t calls, merged, consts; } s_cwalk_st;
#define CWALK_ST(f) (void)__atomic_fetch_add(&s_cwalk_st.f, 1, __ATOMIC_RELAXED)
#define CWALK_UNLIKELY(x) __builtin_expect(!!(x), 0)

static __attribute__((cold, noinline)) void cwalk_stats_print(const char* why)
{
    fprintf(stderr, "[cull walk] %s: 0x05028/0x06CF8 calls=%llu merged=%llu consts_changed=%llu\n",
            why, (unsigned long long)s_cwalk_st.calls, (unsigned long long)s_cwalk_st.merged,
            (unsigned long long)s_cwalk_st.consts);
}
static void cwalk_stats_atexit(void) { cwalk_stats_print("exit"); }

static __attribute__((cold, noinline)) int cwalk_mode_init(void)
{
    int m = CWALK_OFF;
    const char* e = getenv("INFAMOUS1_CULL_WALK");
    if (e && *e) {
        if (!strcmp(e, "1") || !strcmp(e, "on")) m = CWALK_ON;
        else if (!strcmp(e, "stats") || !strcmp(e, "3")) m = CWALK_STATS;
        else m = CWALK_OFF;
    } else {
        const char* h = getenv("INFAMOUS1_CULL_HLE");
        if (h && *h) {
            if (!strcmp(h, "1") || !strcmp(h, "on")) m = CWALK_ON;
            else if (!strcmp(h, "stats") || !strcmp(h, "3")) m = CWALK_STATS;
        }
    }
    int was = -1;
    if (__atomic_compare_exchange_n(&s_cwalk_mode, &was, m, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        fprintf(stderr, "[cull walk] jobmod_50f371dc382d 0x05028/0x06CF8: %s\n",
                m == CWALK_OFF ? "off (regions)" : (m == CWALK_STATS ? "on, with counters" : "on (merged record walker)"));
        if (m == CWALK_STATS) atexit(cwalk_stats_atexit);
    }
    return s_cwalk_mode;
}
void inf1_spu_cull_walk_set_mode(int m)
{
    if (s_cwalk_mode < 0) (void)cwalk_mode_init();
    __atomic_store_n(&s_cwalk_mode, m, __ATOMIC_SEQ_CST);
}
uint64_t inf1_spu_cull_walk_merged_calls(void) { return __atomic_load_n(&s_cwalk_st.merged, __ATOMIC_RELAXED); }

/* INFAMOUS1_CULL_NATIVE: the walker as host code, in front of all of the above (0x5028 only) */
#include "spu_hle_cull_native.h"

static inline __attribute__((always_inline)) uint32_t inf1_spu_cull_walk(
        spu_context* ctx, uint8_t* ls, uint32_t csr,
        inf1_cull_walk_fn chain, inf1_cull_walk_fn merged, inf1_cull_walk_ok_fn ok, const uint32_t root)
{
    int m = s_cwalk_mode;
    if (CWALK_UNLIKELY(m < 0)) m = cwalk_mode_init();
#ifdef INF1_CULL_NATIVE_GEN
    if (root == 0x5028u) {
        uint32_t r;
        if (inf1_cull_native(ctx, ls, csr, chain, merged, ok, m != CWALK_OFF, &r)) return r;
    }
#else
    (void)root;
#endif
    if (CWALK_UNLIKELY(m == CWALK_OFF)) return chain(ctx, ls, csr);
    if (CWALK_UNLIKELY(m == CWALK_STATS)) {
        const uint64_t c = __atomic_add_fetch(&s_cwalk_st.calls, 1, __ATOMIC_RELAXED);
        if ((c & 0xFFFFu) == 0) cwalk_stats_print("so far");
    }
    if (CWALK_UNLIKELY(!ok(ctx))) { CWALK_ST(consts); return chain(ctx, ls, csr); }
    if (CWALK_UNLIKELY(m == CWALK_STATS)) CWALK_ST(merged);
    return merged(ctx, ls, csr);
}

#define CWALK_ROOT(lo, A) \
    static uint32_t jobmod_50f371dc382d_e3d90_region_##A##_merged(spu_context* ctx, uint8_t* ls, uint32_t csr); \
    static int jobmod_50f371dc382d_e3d90_region_##A##_merged_ok(const spu_context* ctx); \
    static uint32_t inf1_spu_cull_walk_##lo(spu_context* ctx, uint8_t* ls, uint32_t csr, inf1_cull_walk_fn chain) { \
        return inf1_spu_cull_walk(ctx, ls, csr, chain, jobmod_50f371dc382d_e3d90_region_##A##_merged, \
                                  jobmod_50f371dc382d_e3d90_region_##A##_merged_ok, 0x##A##u); }
CWALK_ROOT(5028, 05028)
CWALK_ROOT(6cf8, 06CF8)
#undef CWALK_ROOT

#else /* !SPU_REGIONS_OK */
void inf1_spu_cull_walk_set_mode(int m) { (void)m; }
uint64_t inf1_spu_cull_walk_merged_calls(void) { return 0; }
#endif

#endif /* INF1_SPU_HLE_CULL_WALK_H */
