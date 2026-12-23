// Differential test of anim_wait.c against the code it is hooked into: the
// scan loop of func_00287B60 exactly as the lifter wrote it (gen.py cuts it
// out of recompiled/), once as lifted (scan_A) and once with the call that
// tools/apply_ppu_hooks.py adds (scan_B). build.sh builds and runs it.
//
//   anim_wait_diff [seeds=3000] [threaded runs=40]
//
// The guest side is a fixture: a scene of n objects with random parents, the
// animation job manager and its job-list counters where the EBOOT keeps them,
// and a stand-in for the objects' virtual update (ps3_indirect_call) that
// behaves like func_00280AD0 -> func_00028590: the first call submits a job
// and answers 0, later calls answer 0 until the job is finished. After every
// call it overwrites the volatile registers, as a real callee may.
//
// Some objects stay not-done for a few calls without any job (K_OTHER).
//
// Part 1, deterministic: a job finishes on its k-th poll, and that poll is
//   what moves the counters. A and B then have to make the same calls in the
//   same order with the same context each time, the same guest stores, and
//   end on the same context and memory -- the hook is invisible to the loop.
//   It also checks what the hook promises: it pauses only when no job counter
//   moved since its previous call and a job is in flight, and (run with
//   INFAMOUS1_ANIM_WAIT unset in a second process) that the knob off never
//   pauses.
// Part 2, threaded: another thread plays the SPUs and finishes jobs after
//   random real delays; the pause is a real 50 us sleep. A and B must both
//   terminate with every object done exactly once and children after their
//   parents; the numbers printed are how many polls the pauses saved.
#include "ppu_recomp.h"
#include <atomic>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/mman.h>
#include <vector>

extern "C" {
uint8_t* vm_base;
int vm_inline_ok = 0, vm_inline_nogate_ok = 0, spu_coh_armed = 0;
uint32_t ppu_vm_size = 0, ppu_hle_inject_base = 0, g_barrier_sync_watch = 0, g_null_sweep_hi = 0;
unsigned char spu_coh_bitmap[1 << 22];
PPU_THREAD_LOCAL ppu_context* g_active_ctx = 0;
void scan_A(ppu_context*);
void scan_B(ppu_context*);
void aw_real_hook(void);          // anim_wait.c's inf1_anim_scan_wait (build.sh renames it)
}

// ---- the fixture's guest addresses -------------------------------------
static const uint32_t VM_SIZE = 0x30000000u;
static const uint32_t TOC = 0x0078C0C0u, TOC_SLOT = 0x007782A8u, HOLDER = 0x009A23C0u;   // as in the EBOOT
static const uint32_t MGR = 0x20100000u, LISTS = 0x20200000u, SCENE = 0x20300000u, OBJ_PTRS = 0x20310000u;
static const uint32_t OBJS = 0x20400000u, OBJ_SZ = 0x40u, VTBL = 0x20500000u, OPD = 0x20500100u;
static const uint32_t DONE = 0x20600000u, PARENT = 0x20610000u, SP = 0x20800000u;
static const uint32_t UPDATE_FN = 0x00280AD0u;
static const int MAXN = 256;

static uint64_t g_rng;
static inline uint64_t rnd() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }
static inline uint64_t mix(uint64_t h, uint64_t v) { h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2); h *= 0xFF51AFD7ED558CCDull; return h ^ (h >> 33); }

static uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, vm_base + a, 4); return __builtin_bswap32(v); }
static void wr32(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(vm_base + a, &v, 4); }
static uint16_t rd16(uint32_t a) { uint16_t v; memcpy(&v, vm_base + a, 2); return __builtin_bswap16(v); }
static void wr16(uint32_t a, uint16_t v) { v = __builtin_bswap16(v); memcpy(vm_base + a, &v, 2); }

[[noreturn]] static void fail(const char* what, uint64_t seed) {
    printf("FAIL (seed %llu): %s\n", (unsigned long long)seed, what);
    exit(1);
}

// ---- what a run records ---------------------------------------------------
static uint64_t g_trace;          // every call (with its whole context) and every guest store, in order
static uint64_t g_calls, g_seed;
static int g_threaded;

// ---- the scene and the jobs ----------------------------------------------
enum { K_ANIMATED = 0, K_INSTANT = 1, K_OTHER = 2 };   // K_OTHER: not done for a while, for a reason that is not an animation job
static int g_n, g_kind[MAXN], g_k[MAXN];
static int g_state[MAXN], g_left[MAXN], g_returned_done[MAXN];
// threaded: the "SPU" side
static std::atomic<int> t_done[MAXN];
static std::atomic<int64_t> t_due[MAXN];
static std::atomic<int> t_stop;

// ---- what the hook is held to ---------------------------------------------
static uint64_t g_counter_writes;                     // every store that can change what the hook compares
static uint64_t g_hook_calls, g_pauses, g_writes_at_prev_hook = ~0ull;
static int g_pause_in_this_hook;

static void counters_bump(int i) {
    const uint32_t ea = rd32(MGR + 0x00) + (rd32(MGR + 0xC8) & 3u) * 16u + 0x42u + 2u * (uint32_t)(i % 7);
    wr16(ea, (uint16_t)(rd16(ea) + 1));
    if (!g_threaded) g_counter_writes++;
}

static int64_t now_ns() { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec; }

extern "C" {
void inf1_anim_scan_wait(void) {       // what scan_B calls: the real hook, watched
    g_hook_calls++;
    g_pause_in_this_hook = 0;
    const uint64_t writes = g_counter_writes;
    aw_real_hook();
    if (g_pause_in_this_hook && !g_threaded) {
        if (writes != g_writes_at_prev_hook) fail("the hook paused although a job counter moved since its previous call", g_seed);
        if (!rd32(HOLDER) || !rd32(MGR + 0xCC) || rd32(MGR + 0xBC) == rd32(MGR + 0xC0)) fail("the hook paused with no animation job in flight", g_seed);
    }
    g_writes_at_prev_hook = writes;
}
void ppu_spin_pause_on(uint32_t ea) {
    g_pauses++;
    g_pause_in_this_hook = 1;
    const uint32_t want = rd32(MGR + 0x00) + (rd32(MGR + 0xC8) & 3u) * 16u + 0x48u;
    if (ea != want) fail("the hook armed the wait on the wrong address", g_seed);
    if (g_threaded) { struct timespec d = { 0, 50000 }; nanosleep(&d, nullptr); }
}
void ppu_spin_pause(void) { ppu_spin_pause_on(0); }

// The objects' virtual update.
void ps3_indirect_call(ppu_context* c) {
    const uint32_t obj = (uint32_t)c->gpr[3];
    if (obj < OBJS || (obj - OBJS) % OBJ_SZ || (obj - OBJS) / OBJ_SZ >= (uint32_t)g_n) fail("r3 is not an object of the scene", g_seed);
    const int i = (int)((obj - OBJS) / OBJ_SZ);
    if ((uint32_t)c->ctr != UPDATE_FN || (uint32_t)c->gpr[2] != TOC || c->lr != 0x002881E4) fail("the virtual call is not the object's update", g_seed);
    if (g_returned_done[i]) fail("an object was updated again after it answered done", g_seed);
    const int32_t parent = (int32_t)rd32(PARENT + 4u * (uint32_t)i);
    if (parent >= 0 && !vm_base[DONE + (uint32_t)parent]) fail("an object was updated before its parent was done", g_seed);
    if (!g_threaded) { const uint64_t* p = (const uint64_t*)c; for (size_t w = 0; w < sizeof(*c) / 8; w++) g_trace = mix(g_trace, p[w]); }
    g_calls++;
    int ret;
    if (g_kind[i] == K_INSTANT) ret = 1;
    else if (g_kind[i] == K_OTHER) { if (g_state[i] == 0) { g_state[i] = 1; g_left[i] = g_k[i]; } ret = --g_left[i] <= 0; }
    else if (g_state[i] == 0) {                      // func_000282B8: build the job, submit, flush
        g_state[i] = 1; g_left[i] = g_k[i];
        wr32(MGR + 0xBC, rd32(MGR + 0xBC) + 1);
        if (g_threaded) t_due[i].store(now_ns() + 20000 + (int64_t)(rnd() % 380000), std::memory_order_release);
        ret = 0;
    } else if (g_threaded) {                         // func_00402478: is it finished?
        ret = t_done[i].load(std::memory_order_acquire) ? 1 : 0;
        if (ret) wr32(MGR + 0xC0, rd32(MGR + 0xC0) + 1);
    } else {
        ret = --g_left[i] <= 0;
        if (ret) {
            counters_bump(i);                        // the SPU job manager's store ...
            wr32(MGR + 0xC0, rd32(MGR + 0xC0) + 1);  // ... and func_003F4790 taking note of it
            if (!(rnd() % 9)) { wr32(MGR + 0xC8, rd32(MGR + 0xC8) + 1); g_counter_writes++; }   // the batch is complete: the next one's counters
        }
    }
    if (ret) g_returned_done[i] = 1;
    if (!g_threaded) g_trace = mix(g_trace, (uint64_t)i * 2 + (uint64_t)ret);
    // a callee may leave anything in the volatile registers
    c->gpr[0] = rnd(); for (int r = 4; r <= 12; r++) c->gpr[r] = rnd();
    c->gpr[2] = rnd(); c->ctr = rnd(); c->lr = rnd(); c->xer = (uint32_t)rnd() & 0xE000007Fu;
    c->cr = (c->cr & 0x00FFF000u) | ((uint32_t)rnd() & 0xFF000FFFu);     // cr2-cr4 are the callee's to keep
    c->gpr[3] = (uint64_t)(int64_t)ret;
}

#undef vm_read8
#undef vm_read16
#undef vm_read32
#undef vm_read64
#undef vm_write8
#undef vm_write16
#undef vm_write32
#undef vm_write64
#define EA(a) (vm_base + (uint32_t)(a))
static void note_store(uint64_t a, uint64_t v) { if (!g_threaded) g_trace = mix(mix(g_trace, a ^ 0x57), v); }
uint8_t  vm_read8 (uint64_t a) { return *EA(a); }
uint16_t vm_read16(uint64_t a) { uint16_t v; memcpy(&v, EA(a), 2); return __builtin_bswap16(v); }
uint32_t vm_read32(uint64_t a) { uint32_t v; memcpy(&v, EA(a), 4); return __builtin_bswap32(v); }
uint64_t vm_read64(uint64_t a) { uint64_t v; memcpy(&v, EA(a), 8); return __builtin_bswap64(v); }
void vm_write8 (uint64_t a, uint8_t v)  { note_store(a, v); *EA(a) = v; }
void vm_write16(uint64_t a, uint16_t v) { note_store(a, v); v = __builtin_bswap16(v); memcpy(EA(a), &v, 2); }
void vm_write32(uint64_t a, uint32_t v) { note_store(a, v); v = __builtin_bswap32(v); memcpy(EA(a), &v, 4); }
void vm_write64(uint64_t a, uint64_t v) { note_store(a, v); v = __builtin_bswap64(v); memcpy(EA(a), &v, 8); }
void vm_store_coh_late(uint32_t, uint32_t) { abort(); }
}

// ---- one scene -------------------------------------------------------------
struct Region { uint32_t ea, size; };
static const Region REGIONS[] = { { MGR, 0x100 }, { LISTS, 0x100 }, { SCENE, 0x10 }, { OBJ_PTRS, MAXN * 4 }, { OBJS, MAXN * OBJ_SZ },
                                  { VTBL, 0x200 }, { DONE, MAXN }, { PARENT, MAXN * 4 }, { SP - 0x200, 0x400 }, { HOLDER, 4 } };
static std::vector<uint8_t> snapshot() {
    std::vector<uint8_t> s;
    for (const Region& r : REGIONS) s.insert(s.end(), vm_base + r.ea, vm_base + r.ea + r.size);
    return s;
}
static void restore(const std::vector<uint8_t>& s) {
    size_t o = 0;
    for (const Region& r : REGIONS) { memcpy(vm_base + r.ea, s.data() + o, r.size); o += r.size; }
}

static void scene(uint64_t seed, bool threaded) {
    g_rng = seed * 0x9E3779B97F4A7C15ull + 0x1234567; for (int i = 0; i < 4; i++) rnd();
    g_n = (rnd() % 11 == 0) ? 0 : 1 + (int)(rnd() % (threaded ? 120 : MAXN));
    wr32(TOC - 0x7950, TOC_SLOT); wr32(TOC_SLOT - 0x7FF8, HOLDER);
    wr32(HOLDER, (!threaded && rnd() % 23 == 0) ? 0 : MGR);
    wr32(MGR + 0x00, LISTS);
    wr32(MGR + 0xCC, (!threaded && rnd() % 19 == 0) ? 0 : 1);
    wr32(MGR + 0xC0, rd32(MGR + 0xBC));              // nothing in flight when the update starts
    wr32(SCENE + 4, OBJ_PTRS); wr32(SCENE + 8, (uint32_t)g_n);
    wr32(VTBL + 8, OPD); wr32(OPD, UPDATE_FN); wr32(OPD + 4, TOC);
    wr32(SP + 0xBC, DONE); wr32(SP + 0x7C, PARENT);
    const int instant_pct = (int)(rnd() % 4) * 30;   // 0, 30, 60 or 90% of the objects have no animation job
    const int other_pct = (rnd() % 3) ? 0 : (rnd() % 2 ? 100 : 15);
    for (int i = 0; i < g_n; i++) {
        wr32(OBJ_PTRS + 4u * (uint32_t)i, OBJS + OBJ_SZ * (uint32_t)i);
        wr32(OBJS + OBJ_SZ * (uint32_t)i, VTBL);
        vm_base[DONE + (uint32_t)i] = 0;
        // Parents come before their children: func_00287B60 sorts the list that way first, and the
        // loop relies on it (a pass that finishes everything it polled ends the loop, so an object
        // still waiting for a parent placed after it would be left out).
        int32_t parent = -1;
        if (i && rnd() % 3) parent = (int32_t)(rnd() % (uint64_t)i);
        wr32(PARENT + 4u * (uint32_t)i, (uint32_t)parent);
        g_kind[i] = (int)(rnd() % 100) < instant_pct ? K_INSTANT : K_ANIMATED;
        if (!threaded && other_pct && (int)(rnd() % 100) < other_pct) g_kind[i] = K_OTHER;
        g_k[i] = 1 + (int)(rnd() % 6);
        g_state[i] = 0; g_left[i] = 0; g_returned_done[i] = 0;
        t_done[i].store(0); t_due[i].store(0);
    }
}

static void enter(ppu_context* c, uint64_t seed) {
    g_rng = seed * 0xD6E8FEB86659FD93ull + 77; for (int i = 0; i < 4; i++) rnd();
    memset(c, 0, sizeof *c);
    for (int i = 0; i < 32; i++) c->gpr[i] = rnd();
    c->cr = (uint32_t)rnd(); c->xer = (uint32_t)rnd() & 0xE000007Fu; c->lr = rnd(); c->ctr = rnd();
    c->gpr[1] = SP; c->gpr[2] = TOC; c->gpr[25] = SP + 0xBC; c->gpr[26] = (uint64_t)(int64_t)g_n; c->gpr[31] = SCENE;
    g_trace = 0; g_calls = 0;
}

static void check_all_done(const char* who) {
    for (int i = 0; i < g_n; i++) {
        if (vm_base[DONE + (uint32_t)i] != 1) { printf("%s: ", who); fail("an object is not marked done", g_seed); }
        if (!g_returned_done[i]) { printf("%s: ", who); fail("an object is marked done without having answered so", g_seed); }
    }
}

static void* spu_thread(void*) {
    while (!t_stop.load(std::memory_order_acquire)) {
        const int64_t t = now_ns();
        for (int i = 0; i < g_n; i++) {
            const int64_t due = t_due[i].load(std::memory_order_acquire);
            if (due && t >= due && !t_done[i].load(std::memory_order_relaxed)) {
                counters_bump(i);
                t_done[i].store(1, std::memory_order_release);
            }
        }
        struct timespec d = { 0, 5000 }; nanosleep(&d, nullptr);
    }
    return nullptr;
}

int main(int argc, char** argv) {
    const uint64_t seeds = argc > 1 ? strtoull(argv[1], 0, 0) : 3000, truns = argc > 2 ? strtoull(argv[2], 0, 0) : 40;
    const char* knob = getenv("INFAMOUS1_ANIM_WAIT");
    const bool on = knob && atoi(knob) > 0;
    vm_base = (uint8_t*)mmap(nullptr, VM_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (vm_base == MAP_FAILED) { perror("mmap"); return 2; }
    alarm(600);
    static ppu_context ca, cb;

    // Part 1
    uint64_t calls = 0, hooks0 = 0, with_pause = 0, with_hook = 0;
    for (uint64_t s = 1; s <= seeds; s++) {
        g_seed = s; g_threaded = 0;
        scene(s, false);
        const std::vector<uint8_t> before = snapshot();
        const uint64_t w0 = g_counter_writes;

        enter(&ca, s); scan_A(&ca);
        const uint64_t trace_a = g_trace, calls_a = g_calls;
        check_all_done("A");
        const std::vector<uint8_t> after_a = snapshot();

        restore(before); g_counter_writes = w0;
        for (int i = 0; i < g_n; i++) { g_state[i] = 0; g_left[i] = 0; g_returned_done[i] = 0; }
        const uint64_t h0 = g_hook_calls, p0 = g_pauses;
        enter(&cb, s); scan_B(&cb);
        check_all_done("B");
        if (g_calls != calls_a) fail("the hooked loop made a different number of virtual calls", s);
        if (g_trace != trace_a) fail("the hooked loop's calls, contexts or guest stores differ", s);
        if (memcmp(&ca, &cb, sizeof ca)) fail("the final context differs", s);
        if (snapshot() != after_a) fail("guest memory differs", s);
        calls += calls_a; hooks0 += g_hook_calls - h0;
        with_hook += g_hook_calls != h0; with_pause += g_pauses != p0;
    }
    if (!on && g_pauses) fail("INFAMOUS1_ANIM_WAIT is off and the hook paused", 0);
    if (on && (!g_pauses || with_pause < seeds / 4)) fail("the hook hardly ever paused: the test does not exercise it", 0);
    if (hooks0 == 0) fail("scan_B never reached the hook", 0);
    printf("part 1 (INFAMOUS1_ANIM_WAIT %s): %llu scenes, %llu virtual calls: A and B identical (calls, contexts, stores, final context, memory)\n"
           "        hook reached %llu times in %llu scenes, paused %llu times in %llu scenes\n",
           on ? "on" : "off", (unsigned long long)seeds, (unsigned long long)calls, (unsigned long long)hooks0,
           (unsigned long long)with_hook, (unsigned long long)g_pauses, (unsigned long long)with_pause);

    // Part 2
    if (on && truns) {
        uint64_t polls[2] = { 0, 0 }, pauses = 0; int64_t wall[2] = { 0, 0 };
        for (uint64_t s = 1; s <= truns; s++) {
            g_seed = 1000000 + s;
            for (int v = 0; v < 2; v++) {
                g_threaded = 1;
                scene(g_seed, true);
                t_stop.store(0);
                pthread_t th; pthread_create(&th, nullptr, spu_thread, nullptr);
                const uint64_t p0 = g_pauses;
                enter(&ca, g_seed);
                const int64_t t0 = now_ns();
                (v ? scan_B : scan_A)(&ca);
                wall[v] += now_ns() - t0;
                t_stop.store(1); pthread_join(th, nullptr);
                check_all_done(v ? "B (threaded)" : "A (threaded)");
                if (rd32(MGR + 0xBC) != rd32(MGR + 0xC0)) fail("jobs submitted and completed do not balance", g_seed);
                polls[v] += g_calls; if (v) pauses += g_pauses - p0;
            }
        }
        g_threaded = 0;
        printf("part 2: %llu threaded scenes, all objects done in both\n"
               "        as lifted: %llu virtual calls, %.1f ms waiting in the loop\n"
               "        hooked:    %llu virtual calls (%.1fx fewer), %.1f ms, %llu pauses of 50 us\n",
               (unsigned long long)truns, (unsigned long long)polls[0], (double)wall[0] / 1e6,
               (unsigned long long)polls[1], polls[1] ? (double)polls[0] / (double)polls[1] : 0.0, (double)wall[1] / 1e6, (unsigned long long)pauses);
    }
    printf("anim_wait_diff: all passed\n");
    return 0;
}
