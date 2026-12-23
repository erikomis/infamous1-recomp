// Differential test of tools/ppu_reg_locals.py (ported from the inFAMOUS 2 /
// Resistance harness): runs every lifted function of a TU in its original
// form (A) and its rewritten form (B) from the same random state. Every call
// out of the function (direct, tail, indirect, syscall, HLE) is a stub that
// hashes the whole context -- so a missing write-back shows -- and then
// overwrites every register -- so a missing reload shows. At the end the
// contexts (tramp_fn included), the call/store traces and guest memory must match.
//
//   fz A.dylib B.dylib names.txt seeds [only]            differential fuzz
//   fz --bench A.dylib B.dylib names.txt seeds reps      cost of A vs B (dylibs built with -DFZ_BENCH,
//                                                        inline accessors, -O3); also compares results
#include "ppu_recomp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <signal.h>
#include <dlfcn.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <string>
#include <vector>
#include <fstream>
#ifdef __APPLE__
#include <libproc.h>
#include <unistd.h>
#include <mach/mach_time.h>
#endif

// The accessors' globals live in each test dylib (fz_globals.cpp); `G` points at
// the ones of the dylib being run. The harness's own out-of-line accessors use h_vm.
struct Globals { uint8_t** vm_base; int* vm_inline_ok; uint32_t* ppu_vm_size; uint32_t* ppu_hle_inject_base; int* spu_coh_armed; };
static Globals G[2]; static uint8_t* h_vm;
static void globals_of(void* h, Globals* g) {
    g->vm_base = (uint8_t**)dlsym(h, "vm_base"); g->vm_inline_ok = (int*)dlsym(h, "vm_inline_ok"); g->ppu_vm_size = (uint32_t*)dlsym(h, "ppu_vm_size");
    g->ppu_hle_inject_base = (uint32_t*)dlsym(h, "ppu_hle_inject_base"); g->spu_coh_armed = (int*)dlsym(h, "spu_coh_armed");
    if (!g->vm_base || !g->vm_inline_ok || !g->ppu_vm_size || !g->ppu_hle_inject_base || !g->spu_coh_armed) { fprintf(stderr, "dylib lacks the accessor globals\n"); exit(2); }
}
extern "C" { PPU_THREAD_LOCAL ppu_context* g_active_ctx = 0; }
static void fz_empty(ppu_context*) {}
static uint64_t g_trace, g_rng, g_slow; static unsigned g_ticks, g_calls; static sigjmp_buf g_jb; static int g_bench;
static const unsigned TICK_MAX = 3000, CALL_MAX = 64;
static const uint32_t WIN = 0x20000000u, WIN_SZ = 0x100000u, PAD = 0x20000u;
static inline uint64_t mix(uint64_t h, uint64_t v) { h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2); h *= 0xFF51AFD7ED558CCDull; return h ^ (h >> 33); }
static inline uint64_t rnd() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }
static uint64_t rnd_gpr() {
    uint64_t r = rnd();
    // bench: guest pointers only, so the accessors' out-of-line path stays as rare as it is in the game
    if (g_bench) return WIN + ((rnd() % WIN_SZ) & ~(uint64_t)((r >> 8) & 1 ? 15 : (r >> 9) & 3));
    switch (r & 15) {
    case 0: return rnd();                                   // anything
    case 1: return (rnd() & 0xFF);                          // small
    case 2: return (uint64_t)(int64_t)(int32_t)rnd();       // sign-extended word
    case 3: return 0;
    case 4: return (uint64_t)-1 - (rnd() & 3);
    default: return WIN + ((rnd() % WIN_SZ) & ~(uint64_t)((r >> 8) & 1 ? 15 : (r >> 9) & 3)); // pointer into the window
    }
}
static double rnd_fpr() {
    uint64_t r = rnd(); double d;
    switch (r & 7) {
    case 0: { uint64_t b = rnd(); memcpy(&d, &b, 8); return d; }                 // any bits (NaNs, denormals)
    case 1: return (double)(float)((int64_t)(rnd() % 2000001) - 1000000) / 1024.0;
    case 2: return 0.0;
    case 3: { uint64_t b = 0x7FF0000000000000ull | (rnd() & 0x800FFFFFFFFFFFFFull); memcpy(&d, &b, 8); return d; }
    default: return (double)(float)((double)(int64_t)(rnd() >> 11) / 9007199254740992.0 * 2000.0 - 1000.0);
    }
}
static void scramble(ppu_context* c, bool all) {
    for (int i = 0; i < 32; i++) c->gpr[i] = rnd_gpr();
    for (int i = 0; i < 32; i++) c->fpr[i] = rnd_fpr();
    c->cr = (uint32_t)rnd(); c->xer = (uint32_t)rnd() & 0xE000007Fu; c->lr = rnd_gpr(); c->ctr = (rnd() & 3) ? (rnd() & 31) : rnd_gpr();
    if (all) {
        for (int i = 0; i < 32; i++) { c->vr[i].d[0] = rnd(); c->vr[i].d[1] = rnd(); if (!(rnd() & 3)) for (int k = 0; k < 4; k++) { float f = (float)((int)(rnd() % 4001) - 2000) / 16.0f; uint32_t u; memcpy(&u, &f, 4); c->vr[i].w[k] = __builtin_bswap32(u); } }
        c->fpscr = (uint32_t)rnd(); c->vscr = (rnd() & 1) ? 0x00010000u : 0u;
        c->reserve_addr = 0; c->reserve_value = 0; c->reserve_valid = 0; c->vrsave = (uint32_t)rnd(); c->cia = 0; c->thread_id = 1;
    }
}
static void note_ctx(uint32_t tag, ppu_context* c) {
    g_trace = mix(g_trace, tag);
    const uint64_t* p = (const uint64_t*)c; for (size_t i = 0; i < sizeof(*c) / 8; i++) g_trace = mix(g_trace, p[i]);
}
static void stub(uint32_t tag, ppu_context* c) {
    if (g_bench) {   // cheap: the callee's visible effects only (volatile registers), same on both sides
        g_trace = mix(g_trace, tag ^ c->gpr[3] ^ c->gpr[1]);
        if (++g_calls > CALL_MAX) siglongjmp(g_jb, 2);
        c->gpr[3] = rnd_gpr(); c->gpr[4] = rnd_gpr(); c->fpr[1] = (double)(float)(int)(g_rng & 1023); c->cr = (uint32_t)g_rng; c->gpr[11] = g_rng >> 7; c->ctr = g_rng & 15;
        return;
    }
    note_ctx(tag, c);
    if (++g_calls > CALL_MAX) siglongjmp(g_jb, 2);
    scramble(c, false);
    if (!(rnd() & 7)) { c->vr[rnd() & 31].d[0] = rnd(); c->fpscr = (uint32_t)rnd(); }
    if (!(rnd() & 15)) c->tramp_fn = 0;   // DRAIN_TRAMPOLINE must find it in the context
}
extern "C" {
void fz_call(uint32_t t, ppu_context* c) { stub(t, c); }
void fz_tick(void) { if (++g_ticks > TICK_MAX) siglongjmp(g_jb, 1); }
void lv2_syscall(ppu_context* c) { stub(0xA0000001u, c); }
void ps3_indirect_call(ppu_context* c) { stub(0xA0000002u, c); }
void ps3_indirect_call_to(ppu_context* c, uint32_t t) { stub(0xB0000000u ^ t, c); }
void ps3_hle_call(unsigned nid, ppu_context* c) { stub(0xC0000000u ^ nid, c); }
uint64_t ppu_timebase_now(void) { return rnd(); }
void ppu_spin_pause(void) { g_trace = mix(g_trace, 0x5150); }
void ppu_spin_pause_on(uint32_t ea) { g_trace = mix(g_trace, 0x5151 ^ ea); }
#define EA(a) (h_vm + (uint32_t)(a))
#undef vm_read8
#undef vm_read16
#undef vm_read32
#undef vm_read64
#undef vm_write8
#undef vm_write16
#undef vm_write32
#undef vm_write64
uint8_t  vm_read8 (uint64_t a) { g_slow++; return *EA(a); }
uint16_t vm_read16(uint64_t a) { g_slow++; uint16_t v; memcpy(&v, EA(a), 2); return __builtin_bswap16(v); }
uint32_t vm_read32(uint64_t a) { g_slow++; uint32_t v; memcpy(&v, EA(a), 4); return __builtin_bswap32(v); }
uint64_t vm_read64(uint64_t a) { g_slow++; uint64_t v; memcpy(&v, EA(a), 8); return __builtin_bswap64(v); }
void vm_write8 (uint64_t a, uint8_t v)  { g_slow++; g_trace = mix(mix(g_trace, a), v); *EA(a) = v; }
void vm_write16(uint64_t a, uint16_t v) { g_slow++; g_trace = mix(mix(g_trace, a), v); v = __builtin_bswap16(v); memcpy(EA(a), &v, 2); }
void vm_write32(uint64_t a, uint32_t v) { g_slow++; g_trace = mix(mix(g_trace, a), v); v = __builtin_bswap32(v); memcpy(EA(a), &v, 4); }
void vm_write64(uint64_t a, uint64_t v) { g_slow++; g_trace = mix(mix(g_trace, a), v); v = __builtin_bswap64(v); memcpy(EA(a), &v, 8); }
int ppu_stwcx32(uint64_t a, uint32_t e, uint32_t v) { g_trace = mix(mix(mix(g_trace, a), e), v); if (vm_read32(a) != e) return 0; v = __builtin_bswap32(v); memcpy(EA(a), &v, 4); return 1; }
int ppu_stdcx64(uint64_t a, uint64_t e, uint64_t v) { g_trace = mix(mix(mix(g_trace, a), e), v); if (vm_read64(a) != e) return 0; v = __builtin_bswap64(v); memcpy(EA(a), &v, 8); return 1; }
void ppu_resv_line_note(uint64_t a) { g_trace = mix(g_trace, a ^ 0x5555); }
void vm_store_coh_late(uint32_t, uint32_t) { abort(); }
}
struct Res { ppu_context c; uint64_t trace; int how; };
typedef void (*fn_t)(ppu_context*);
static void prep_ctx(ppu_context* c, uint64_t seed) {
    g_rng = seed * 0x9E3779B97F4A7C15ull + 0x1234567; for (int i = 0; i < 4; i++) rnd();
    memset(c, 0, sizeof *c); scramble(c, true);
    c->gpr[1] = WIN + WIN_SZ / 2 + ((rnd() % 0x4000) & ~15ull); c->gpr[2] = WIN + 0x8000 + (rnd() % 0x1000) * 8; c->gpr[13] = WIN + 0x40000;
}
static void run(fn_t f, int k, uint8_t* mem, uint64_t seed, Res* r) {
    static ppu_context c;
    h_vm = mem; *G[k].vm_base = mem; prep_ctx(&c, seed);
    g_trace = 0; g_ticks = 0; g_calls = 0;
    g_active_ctx = &c;
    volatile int how = sigsetjmp(g_jb, 1);
    if (!how) f(&c);
    r->how = how; r->trace = g_trace; r->c = c;
}
static void on_alarm(int) { siglongjmp(g_jb, 3); }
static void counters(uint64_t* ins, uint64_t* cyc) {
#ifdef __APPLE__
    struct rusage_info_v4 ri; proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t*)&ri); *ins = ri.ri_instructions; *cyc = ri.ri_cycles;
#else
    *ins = *cyc = 0;
#endif
}
static fn_t sym(void* h, const std::string& name) {
    std::string mn = "_Z" + std::to_string(name.size()) + name + "P11ppu_context";
    return (fn_t)dlsym(h, mn.c_str());
}
static const char* diff(const Res& ra, const Res& rb, uint8_t** mem) {
    if (ra.how != rb.how) return "exit kind";
    if (ra.trace != rb.trace) return "call/store trace";
    if (!ra.how && memcmp(&ra.c, &rb.c, sizeof(ppu_context))) return "final context";
    if (memcmp(mem[0] + WIN - PAD, mem[1] + WIN - PAD, WIN_SZ + 2 * PAD)) return "guest memory";
    return 0;
}
int main(int argc, char** argv) {
    if (argc > 1 && !strcmp(argv[1], "--bench")) { g_bench = 1; argv++; argc--; }
    if (argc < 5) { fprintf(stderr, "usage: fz [--bench] A.dylib B.dylib names.txt seeds [only | reps]\n"); return 2; }
    void* A = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL); if (!A) { fprintf(stderr, "%s\n", dlerror()); return 2; }
    void* B = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL); if (!B) { fprintf(stderr, "%s\n", dlerror()); return 2; }
    globals_of(A, &G[0]); globals_of(B, &G[1]);
    int seeds = atoi(argv[4]); const char* only = (!g_bench && argc > 5) ? argv[5] : 0; int reps = (g_bench && argc > 5) ? atoi(argv[5]) : 1;
    size_t sz = (1ull << 32) + 0x10000;
    uint8_t* mem[2];
    for (int k = 0; k < 2; k++) { mem[k] = (uint8_t*)mmap(0, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0); if (mem[k] == MAP_FAILED) { perror("mmap"); return 2; } }
    g_rng = 0xC0FFEE1234ull;
    for (uint32_t i = 0; i < WIN_SZ + 2 * PAD; i += 8) { uint64_t v = ((rnd() & 3) || g_bench) ? rnd_gpr() : rnd(); if (!(rnd() & 3) || g_bench) v = __builtin_bswap64((uint64_t)(WIN + (rnd() % WIN_SZ)) << 32 | (uint32_t)(WIN + (rnd() % WIN_SZ))); memcpy(mem[0] + WIN - PAD + i, &v, 8); }
    memcpy(mem[1] + WIN - PAD, mem[0] + WIN - PAD, WIN_SZ + 2 * PAD);
    std::ifstream in(argv[3]); std::string name; long nfn = 0, nrun = 0, nbad = 0, nto = 0, nmiss = 0;
    if (g_bench) {
        // the real accessors' fast path: the whole 4 GB mapping is "guest memory"
        // and the SPU reservation bitmap armed (as in the game once SPURS is up), no line reserved
        for (int k = 0; k < 2; k++) { *G[k].vm_inline_ok = 1; *G[k].ppu_vm_size = 0; *G[k].ppu_hle_inject_base = 0xD0000000u; *G[k].spu_coh_armed = 1; }
        uint64_t ov_i = 0, ov_c = 0;   // the harness's own cost per run (context set-up), measured on an empty function
        { static Res r0; uint64_t i0, c0, i1, c1; const int n = 20000; for (int w = 0; w < 2; w++) { counters(&i0, &c0); for (int s = 0; s < n; s++) run(fz_empty, 0, mem[0], mix(77, s), &r0); counters(&i1, &c1); } ov_i = (i1 - i0) / n; ov_c = (c1 - c0) / n; }
        fprintf(stderr, "harness overhead per run: %llu ins, %llu cycles (subtracted)\n", (unsigned long long)ov_i, (unsigned long long)ov_c);
        signal(SIGALRM, on_alarm);
        uint8_t* snap = (uint8_t*)malloc(WIN_SZ + 2 * PAD); memcpy(snap, mem[0] + WIN - PAD, WIN_SZ + 2 * PAD);
        uint64_t TI[2] = {0, 0}, TC[2] = {0, 0}; long kept = 0;
        while (in >> name) {
            fn_t f[2] = { sym(A, name), sym(B, name) };
            if (!f[0] || !f[1]) { nmiss++; continue; }
            uint64_t ins[2], cyc[2], trace[2], slow[2]; int bad = 0; static Res last[2];
            for (int kk = 0; kk < 2 && !bad; kk++) {
                const int k = kk ^ (int)((kept + nto + nbad) & 1);   // alternate which side runs first
                memcpy(mem[k] + WIN - PAD, snap, WIN_SZ + 2 * PAD);
                uint64_t i0, c0, i1, c1, tr = 0; g_slow = 0; counters(&i0, &c0);
                struct itimerval it = {{0, 0}, {0, 400000}}; setitimer(ITIMER_REAL, &it, 0);
                for (int r = 0; r < reps && !bad; r++)
                    for (int s = 0; s < seeds; s++) { run(f[k], k, mem[k], mix(std::hash<std::string>()(name), s), &last[k]); tr = mix(tr, last[k].trace ^ last[k].how); if (last[k].how == 3) { bad = 1; break; } }
                struct itimerval off = {{0, 0}, {0, 0}}; setitimer(ITIMER_REAL, &off, 0);
                counters(&i1, &c1); trace[k] = tr; slow[k] = g_slow;
                const uint64_t n = (uint64_t)reps * seeds; ins[k] = i1 - i0 > ov_i * n ? i1 - i0 - ov_i * n : 1; cyc[k] = c1 - c0 > ov_c * n ? c1 - c0 - ov_c * n : 1;
            }
            if (bad) {   // interrupted at an arbitrary point: start both sides from untouched memory again
                nto++; printf("%s TIMEOUT (dropped)\n", name.c_str());
                for (int k = 0; k < 2; k++) { munmap(mem[k], sz); mem[k] = (uint8_t*)mmap(0, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0); if (mem[k] == MAP_FAILED) { perror("mmap"); return 2; } }
                continue; }
            if (trace[0] != trace[1] || memcmp(mem[0] + WIN - PAD, mem[1] + WIN - PAD, WIN_SZ + 2 * PAD) || last[0].how != last[1].how || (!last[0].how && memcmp(&last[0].c, &last[1].c, sizeof(ppu_context)))) { nbad++; printf("MISMATCH %s (%s)\n", name.c_str(), trace[0] != trace[1] ? "trace" : last[0].how != last[1].how ? "exit kind" : "state"); continue; }
            kept++; TI[0] += ins[0]; TI[1] += ins[1]; TC[0] += cyc[0]; TC[1] += cyc[1];
            printf("%s ins %llu -> %llu (%+.1f%%)  cycles %llu -> %llu (%+.1f%%)  slow %llu\n", name.c_str(), (unsigned long long)ins[0], (unsigned long long)ins[1], ((double)ins[1] - ins[0]) * 100 / ins[0],
                   (unsigned long long)cyc[0], (unsigned long long)cyc[1], ((double)cyc[1] - cyc[0]) * 100 / cyc[0], (unsigned long long)slow[0]);
        }
        printf("TOTAL functions %ld (missing %ld, timeout %ld, MISMATCHED %ld): ins %llu -> %llu (%+.1f%%)  cycles %llu -> %llu (%+.1f%%)\n", kept, nmiss, nto, nbad,
               (unsigned long long)TI[0], (unsigned long long)TI[1], TI[0] ? ((double)TI[1] - TI[0]) * 100 / TI[0] : 0, (unsigned long long)TC[0], (unsigned long long)TC[1], TC[0] ? ((double)TC[1] - TC[0]) * 100 / TC[0] : 0);
        return nbad ? 1 : 0;
    }
    while (in >> name) {
        if (only && name != only) continue;
        fn_t fa = sym(A, name), fb = sym(B, name);
        if (!fa || !fb) { nmiss++; continue; }
        nfn++; int bad = 0;
        for (int s = 0; s < seeds && !bad; s++) {
            uint64_t seed = mix(std::hash<std::string>()(name), s);
            static Res ra, rb; run(fa, 0, mem[0], seed, &ra); run(fb, 1, mem[1], seed, &rb); nrun++;
            if (ra.how) nto++;
            const char* why = diff(ra, rb, mem);
            if (why) {
                bad = 1; nbad++;
                printf("MISMATCH %s seed %d: %s (exit %d/%d)\n", name.c_str(), s, why, ra.how, rb.how);
                if (!ra.how && !rb.how) {
                    for (int i = 0; i < 32; i++) if (ra.c.gpr[i] != rb.c.gpr[i]) printf("  r%d %016llx / %016llx\n", i, (unsigned long long)ra.c.gpr[i], (unsigned long long)rb.c.gpr[i]);
                    for (int i = 0; i < 32; i++) if (memcmp(&ra.c.fpr[i], &rb.c.fpr[i], 8)) printf("  f%d differs\n", i);
                    if (ra.c.cr != rb.c.cr) printf("  cr %08x / %08x\n", ra.c.cr, rb.c.cr);
                    if (ra.c.xer != rb.c.xer) printf("  xer %08x / %08x\n", ra.c.xer, rb.c.xer);
                    if (ra.c.lr != rb.c.lr) printf("  lr differs\n"); if (ra.c.ctr != rb.c.ctr) printf("  ctr differs\n");
                    if (ra.c.tramp_fn != rb.c.tramp_fn) printf("  tramp_fn differs\n");
                }
                memcpy(mem[1] + WIN - PAD, mem[0] + WIN - PAD, WIN_SZ + 2 * PAD);   // resync
            }
        }
    }
    printf("functions %ld (missing %ld), runs %ld, cut short by tick/call limit %ld, MISMATCHED functions %ld\n", nfn, nmiss, nrun, nto, nbad);
    return nbad ? 1 : 0;
}
