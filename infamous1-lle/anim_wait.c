/* anim_wait.c: the main PPU thread's second busy-wait, the scene update's
 * scan loop in func_00287B60, can give the core up like the first one does.
 *
 * What the loop is (Ghidra, EBOOT NPUA80480 01.00). func_00287B60 updates the
 * scene's objects in parent-before-child order. For each of its two lists it
 * sorts the objects so a parent's index is below its children's, then runs
 * this, at 0x00288140-0x0028822C:
 *
 *     lo = 0; hi = n;
 *     do {
 *         min_pending = INT_MAX; max_pending = -1;
 *         for (i = lo; i < hi; i++) {
 *             if (done[i]) continue;
 *             if (parent[i] < 0 || done[parent[i]]) {
 *                 if (obj[i]->vtbl[2](obj[i]) == 1) { done[i] = 1; continue; }
 *                 min_pending = min(min_pending, i);
 *             }
 *             max_pending = max(max_pending, i + 1);
 *         }
 *         lo = min_pending; hi = max_pending;      <- 0x00288154, the restart
 *     } while (lo < hi);
 *
 * vtbl[2] of an animated object (func_00280AD0 -> func_00028590) is a two
 * state machine: the first call builds the object's animation job and submits
 * it to the SPUs (func_000282B8 -> func_003F7E58, func_00402410) and returns
 * 0; every later call asks whether that job is finished (func_00402478 ->
 * func_003F48E0) and returns 0 until it is. So after the first pass the loop
 * is a poll: it calls every pending object over and over, at full clock,
 * until the SPUs have worked through the animation jobs (about 5 ms a frame
 * on the tablet, 11% of the thread in the loop's own code and 2-3% more in
 * the polls, f69m profile of 2026-12-22).
 *
 * What a poll reads. func_003F48E0(mgr, handle) compares the handle with the
 * manager's counters (mgr+0xB8..0xC8), which func_003F4790 brings up to date
 * from func_0041DE38(mgr, batch & 3): the minimum of the seven u16 the SPU job
 * manager advances at [mgr+0] + (batch & 3)*16 + 0x42..0x4E -- the same kind
 * of counters func_0041DEC8 polls for func_00420AD8. mgr is the game's one
 * animation job manager, [[[TOC - 0x7950] - 0x7FF8]]. Nothing in a poll
 * submits or kicks anything: jobs are flushed to the SPUs when they are
 * submitted (func_00402410 passes flush = 1).
 *
 * The hook. tools/apply_ppu_hooks.py (or ppu_lifter.py --call-before, see
 * tools/rebuild.py PPU_CALL_BEFORE) puts one call to inf1_anim_scan_wait()
 * on the restart path, ahead of 0x00288154, so it runs once per pass that
 * left something pending. It takes no context and writes no guest memory:
 * whatever it does, the loop computes what it computed before, only later or
 * not. It pauses (ppu_spin_pause_on, the toolkit's wait for the other loop:
 * PPU_SPIN_WFE=1 waits in WFE armed on the counters' line, PPU_SPIN_NAP_US=N
 * naps; with neither it is a yield hint) only when a pause cannot have missed
 * anything it could have seen:
 *   - the manager has jobs in flight (submitted != completed), else the
 *     pending objects wait for something else and the loop spins as before;
 *   - the sixteen bytes holding the counters are what they were at the end of
 *     the previous pass, so the pass that just ran polled every object
 *     against the present state. If they moved, the next pass runs at once.
 *
 * INFAMOUS1_ANIM_WAIT=1 turns it on; unset or 0 the call returns at once and
 * the loop is the lifted one. INFAMOUS1_ANIM_WAIT_STATS=1 prints, every 10 s,
 * how the passes split (stderr, "[anim-wait]").
 *
 * What is left to chance is time only. A pass that pauses is a pass later
 * than it would have been, by at most one WFE event-stream period (100 us)
 * or one nap; that is why the knob is off until a device run says the frame
 * rate holds. The one case that pauses for nothing: jobs in flight that no
 * object of this loop waits for, while its objects wait for something else.
 *
 * Tests: tests/test_anim_wait.c (the decision), tools/anim_wait_diff/ (the
 * lifted loop with and without the call, run against each other). */
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern uint8_t* vm_base;
void ppu_spin_pause_on(uint32_t ea);   /* ps3recomp runtime/ppu/ppu_loader.cpp */

#define ANIM_TOC            0x0078C0C0u   /* the EBOOT's one TOC (r2) */
#define ANIM_TOC_SLOT       0x7950u       /* [TOC - 0x7950] ...            */
#define ANIM_MGR_SLOT       0x7FF8u       /* ... [that - 0x7FF8] -> &mgr   */
#define ANIM_MGR_LISTS      0x00u         /* mgr: base of the job lists' counters */
#define ANIM_MGR_SUBMITTED  0xBCu
#define ANIM_MGR_COMPLETED  0xC0u
#define ANIM_MGR_BATCH_DONE 0xC8u         /* oldest batch not known complete */
#define ANIM_MGR_ASYNC      0xCCu         /* 0: func_003F48E0 answers 1 at once */
#define ANIM_LIST_STRIDE    16u
#define ANIM_LIST_COUNTERS  0x40u         /* seven u16 at +0x42..+0x4E */

static inline uint32_t aw_rd32(uint32_t ea)
{
    uint32_t v;
    memcpy(&v, vm_base + ea, 4);
    return __builtin_bswap32(v);
}

/* Where the SPU job manager advances the counters the polls of this pass
 * read; 0 when there is nothing to wait on. */
static uint32_t aw_counters_ea(void)
{
    const uint32_t slot = aw_rd32(ANIM_TOC - ANIM_TOC_SLOT);
    if (!slot) return 0;
    const uint32_t holder = aw_rd32(slot - ANIM_MGR_SLOT);
    if (!holder) return 0;
    const uint32_t mgr = aw_rd32(holder);
    if (!mgr) return 0;
    if (!aw_rd32(mgr + ANIM_MGR_ASYNC)) return 0;
    if (aw_rd32(mgr + ANIM_MGR_SUBMITTED) == aw_rd32(mgr + ANIM_MGR_COMPLETED)) return 0;
    const uint32_t lists = aw_rd32(mgr + ANIM_MGR_LISTS);
    if (!lists) return 0;
    return lists + (aw_rd32(mgr + ANIM_MGR_BATCH_DONE) & 3u) * ANIM_LIST_STRIDE + ANIM_LIST_COUNTERS;
}

enum { AW_NO_WORK = 0, AW_MOVED = 1, AW_PAUSED = 2 };

/* One decision. `seen` is the state the previous pass ended on. */
typedef struct { uint32_t ea; uint64_t lo, hi; } aw_seen;
static int aw_decide(aw_seen* seen)
{
    const uint32_t ea = aw_counters_ea();
    if (!ea) { seen->ea = 0; return AW_NO_WORK; }
    uint64_t lo, hi;
    memcpy(&lo, vm_base + ea, 8);
    memcpy(&hi, vm_base + ea + 8, 8);
    if (ea != seen->ea || lo != seen->lo || hi != seen->hi) {
        seen->ea = ea; seen->lo = lo; seen->hi = hi;
        return AW_MOVED;
    }
    return AW_PAUSED;
}

static void aw_stats(int what, uint64_t paused_ns)
{
    static _Atomic unsigned long long n[3], ns, next;
    atomic_fetch_add_explicit(&n[what], 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&ns, paused_ns, memory_order_relaxed);
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const unsigned long long now = (unsigned long long)ts.tv_sec * 1000000000ull + (unsigned long long)ts.tv_nsec;
    unsigned long long due = atomic_load_explicit(&next, memory_order_relaxed);
    if (!due) { atomic_store_explicit(&next, now + 10000000000ull, memory_order_relaxed); return; }
    if (now < due) return;
    atomic_store_explicit(&next, now + 10000000000ull, memory_order_relaxed);
    const unsigned long long a = atomic_exchange_explicit(&n[AW_NO_WORK], 0, memory_order_relaxed);
    const unsigned long long b = atomic_exchange_explicit(&n[AW_MOVED], 0, memory_order_relaxed);
    const unsigned long long c = atomic_exchange_explicit(&n[AW_PAUSED], 0, memory_order_relaxed);
    const unsigned long long t = atomic_exchange_explicit(&ns, 0, memory_order_relaxed);
    fprintf(stderr, "[anim-wait] last 10 s: %llu passes left work pending | %llu paused (%.1f ms in all, %.1f us each) | %llu ran on, counters moved | %llu ran on, no animation job in flight\n",
            a + b + c, c, (double)t / 1e6, c ? (double)t / 1e3 / (double)c : 0.0, b, a);
    fflush(stderr);
}

/* -1 not read yet, 0 off, 1 on, 3 on with stats */
static _Atomic int s_aw_mode = -1;
/* Only the main PPU thread runs the loop. The picture is not per thread: a
 * second caller could only make a pause be skipped or taken against a stale
 * one, and neither changes what the loop computes. */
static aw_seen s_aw_seen;

void inf1_anim_scan_wait(void)
{
    int mode = atomic_load_explicit(&s_aw_mode, memory_order_relaxed);
    if (__builtin_expect(mode < 0, 0)) {
        const char* e = getenv("INFAMOUS1_ANIM_WAIT");
        const char* s = getenv("INFAMOUS1_ANIM_WAIT_STATS");
        mode = (e && atoi(e) > 0) ? 1 : 0;
        if (mode && s && atoi(s) > 0) mode = 3;
        atomic_store_explicit(&s_aw_mode, mode, memory_order_relaxed);
        if (mode) fprintf(stderr, "[anim-wait] on: the scene update's scan loop (func_00287B60) pauses between passes that changed nothing\n");
    }
    if (__builtin_expect(!mode, 1)) return;
    if (!vm_base) return;

    const int what = aw_decide(&s_aw_seen);
    if (what != AW_PAUSED) {
        if (__builtin_expect(mode == 3, 0)) aw_stats(what, 0);
        return;
    }
    if (__builtin_expect(mode == 3, 0)) {
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        ppu_spin_pause_on(s_aw_seen.ea);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        aw_stats(AW_PAUSED, (uint64_t)((t1.tv_sec - t0.tv_sec) * 1000000000ll + (t1.tv_nsec - t0.tv_nsec)));
        return;
    }
    /* The row itself (+0x40: the announced count, then the seven SPU
     * counters). PPU_WAIT_FUTEX (on by default on Android) watches exactly
     * the 16 bytes at this address and is woken only when an SPU store
     * changes them. It used to get +8, the doubleword a WFE pause arms on,
     * which is only line-exact for WFE: the futex then watched the last four
     * counters and the next row's first eight bytes, so a job finished on SPU
     * 0, 1 or 2 woke nobody and the pass waited for the 1 ms timeout
     * (chain-stats "back" 0.6-1.0 ms on these waits, 44 us on the job-list
     * wait, 2027-01-01). The WFE path takes the same address (its ldxr reads
     * the doubleword at ea & ~7, the monitor covers the line). */
    ppu_spin_pause_on(s_aw_seen.ea);
}
