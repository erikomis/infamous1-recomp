// Differential test: old vs new inline guest accessors (ppu_recomp.h).
// A mock runtime provides the globals and the out-of-line paths; each trial
// runs the same access through the old header's accessors and through the
// new ones from the same starting state and compares: the value returned, the
// bytes of guest memory around the access, and the ordered log of slow-path
// calls (vm_read*/vm_write* out of line, vm_store_coh_late).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <vector>
#include <sys/mman.h>
#include <unistd.h>

extern "C" {
uint8_t* vm_base; int vm_inline_ok; int vm_inline_nogate_ok;
uint32_t ppu_vm_size; uint32_t ppu_hle_inject_base;
unsigned char spu_coh_bitmap[1u << 22]; int spu_coh_armed;
uint32_t g_barrier_sync_watch; uint32_t g_null_sweep_hi;
}
struct Ev { char k; uint32_t n; uint64_t a, v; bool operator==(const Ev& o) const { return k==o.k&&n==o.n&&a==o.a&&v==o.v; } };
static std::vector<Ev> g_log;
static int coh_reserved(uint32_t ea) {   // spu_coh_is_reserved (spu_coherency.c)
    if (!__atomic_load_n(&spu_coh_armed, __ATOMIC_ACQUIRE)) return 0;
    uint32_t line = ea >> 7; return (spu_coh_bitmap[line >> 3] >> (line & 7)) & 1u; }
// VM_WRITE_COH (ppu_loader.cpp), with the lock/notify recorded instead of done
static void write_coh(uint32_t a, const void* src, uint32_t n) {
    if (coh_reserved(a)) { memcpy(vm_base + a, src, n); g_log.push_back({'N', n, a, 0}); }
    else { memcpy(vm_base + a, src, n); if (coh_reserved(a)) g_log.push_back({'n', n, a, 0}); } }
extern "C" {
uint8_t  vm_read8 (uint64_t a) { g_log.push_back({'R', 1, a, 0}); return vm_base[(uint32_t)a]; }
uint16_t vm_read16(uint64_t a) { g_log.push_back({'R', 2, a, 0}); uint16_t v; memcpy(&v, vm_base + (uint32_t)a, 2); return __builtin_bswap16(v); }
uint32_t vm_read32(uint64_t a) { g_log.push_back({'R', 4, a, 0}); uint32_t v; memcpy(&v, vm_base + (uint32_t)a, 4); return __builtin_bswap32(v); }
uint64_t vm_read64(uint64_t a) { g_log.push_back({'R', 8, a, 0}); uint64_t v; memcpy(&v, vm_base + (uint32_t)a, 8); return __builtin_bswap64(v); }
void vm_write8 (uint64_t a, uint8_t  v) { g_log.push_back({'W', 1, a, v}); write_coh((uint32_t)a, &v, 1); }
void vm_write16(uint64_t a, uint16_t v) { g_log.push_back({'W', 2, a, v}); v = __builtin_bswap16(v); write_coh((uint32_t)a, &v, 2); }
void vm_write32(uint64_t a, uint32_t v) { g_log.push_back({'W', 4, a, v}); v = __builtin_bswap32(v); write_coh((uint32_t)a, &v, 4); }
void vm_write64(uint64_t a, uint64_t v) { g_log.push_back({'W', 8, a, v}); v = __builtin_bswap64(v); write_coh((uint32_t)a, &v, 8); }
void vm_store_coh_late(uint32_t ea, uint32_t n) { g_log.push_back({'L', n, ea, 0}); }
void ppu_spin_pause(void) {} void ppu_spin_pause_on(uint32_t) {}
}
#define DECL(p) extern "C" { void p##w8(uint64_t,uint64_t,int); void p##w16(uint64_t,uint64_t,int); void p##w32(uint64_t,uint64_t,int); void p##w64(uint64_t,uint64_t,int); \
  uint64_t p##r8(uint64_t,int); uint64_t p##r16(uint64_t,int); uint64_t p##r32(uint64_t,int); uint64_t p##r64(uint64_t,int); \
  void p##st16(uint64_t,const void*); void p##ld16(void*,uint64_t); void p##w32x2(uint64_t,uint64_t,uint32_t); }
DECL(old_) DECL(n0_) DECL(n1_) DECL(n2_) DECL(n3_) DECL(n4_)
struct Acc { const char* name; int fold;
  void (*w[4])(uint64_t,uint64_t,int); uint64_t (*r[4])(uint64_t,int);
  void (*st16)(uint64_t,const void*); void (*ld16)(void*,uint64_t); void (*w32x2)(uint64_t,uint64_t,uint32_t); };
#define ACC(p, nm, f) { nm, f, { p##w8, p##w16, p##w32, p##w64 }, { p##r8, p##r16, p##r32, p##r64 }, p##st16, p##ld16, p##w32x2 }
static const Acc OLD = ACC(old_, "old", 0);
static const Acc NEW[] = { ACC(n0_, "new, no define", 0), ACC(n1_, "COH_BIT_FIRST", 0), ACC(n2_, "COH_BIT_FIRST+ST_GATE_FOLD", 1),
                           ACC(n3_, "BIT_FIRST+GATE_FOLD+DSO_LOCAL+SLOW_PRESERVE", 1), ACC(n4_, "ST_GATE_FOLD", 1) };

static uint64_t rs = 0x243F6A8885A308D3ull;
static uint64_t rnd() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static uint32_t pick_addr(uint32_t hi, uint32_t poll) {
    static const uint32_t bases[] = { 0, 0x1000, 0x10000, 0x20000, 0x00287B60, 0x10000000, 0x30000000, 0x40000000,
                                      0x40001000, 0xD0000000, 0xDFFFF000, 0xE0000000, 0xE0001000, 0xFFFFF000, 0xFFFFFFF0 };
    uint64_t r = rnd(); uint32_t a;
    switch (r % 8) {
    case 0: a = 0x10000u + (int32_t)((r >> 8) % 33) - 16; break;          // start of the inline span
    case 1: a = hi + (int32_t)((r >> 8) % 33) - 16; break;                // its end
    case 2: a = poll + (int32_t)((r >> 8) % 17) - 8; break;               // the gcm poll word
    case 3: a = (uint32_t)(r >> 8) % 256; break;                          // null page
    default: a = bases[(r >> 8) % 15] + (uint32_t)((r >> 16) % 0x900); break;
    }
    return a;
}
struct State { int inl, gate_env, armed; uint32_t size, inj, bsw, nsh; };
static void set_state(const State& s) {
    vm_inline_ok = s.inl; vm_inline_nogate_ok = s.inl && !s.gate_env;   // vm_diag_init
    ppu_vm_size = s.size; ppu_hle_inject_base = s.inj; spu_coh_armed = s.armed;
    g_barrier_sync_watch = s.bsw; g_null_sweep_hi = s.nsh; }
static void bit_set(uint32_t ea, int on) { uint32_t l = ea >> 7; if (on) spu_coh_bitmap[l >> 3] |= 1u << (l & 7); else spu_coh_bitmap[l >> 3] &= ~(1u << (l & 7)); }
static void fill(uint32_t ea, uint64_t seed) { for (int i = -32; i < 48; i++) vm_base[(int64_t)ea + i] = (uint8_t)(seed >> ((i & 7) * 8)) ^ (uint8_t)i; }
static void snap(uint32_t ea, uint8_t* out) { memcpy(out, vm_base + (int64_t)ea - 32, 80); }

// late hits: the store faults, the handler makes the reservation appear, the store retries
static long g_pg; static uint8_t* g_prot; static int g_late_bit, g_late_armed; static uint32_t g_late_ea; static long g_faults;
static void on_fault(int, siginfo_t* si, void*) {
    uint8_t* p = (uint8_t*)si->si_addr;
    if (!g_prot || p < g_prot || p >= g_prot + 2 * g_pg) _exit(99);
    if (g_late_bit) bit_set(g_late_ea, 1);
    if (g_late_armed) __atomic_store_n(&spu_coh_armed, 1, __ATOMIC_SEQ_CST);
    mprotect(g_prot, 2 * g_pg, PROT_READ | PROT_WRITE); g_prot = 0; g_faults++;
}

struct Res { std::vector<Ev> log; uint8_t mem[80]; uint64_t ret; uint8_t v16[16]; };
static long g_fail = 0;
static void report(const char* what, const Acc& n, const State& s, uint32_t ea, int op, int mm, const Res& a, const Res& b) {
    if (g_fail++ > 10) return;
    fprintf(stderr, "MISMATCH [%s] %s op=%d mm=%d ea=%08X inl=%d env=%d armed=%d size=%08X bsw=%X nsh=%X ret %llx/%llx log %zu/%zu mem %s\n",
            n.name, what, op, mm, ea, s.inl, s.gate_env, s.armed, s.size, s.bsw, s.nsh,
            (unsigned long long)a.ret, (unsigned long long)b.ret, a.log.size(), b.log.size(), memcmp(a.mem, b.mem, 80) ? "DIFF" : "same");
}
static void run(const Acc& A, int op, int mm, uint32_t ea, uint32_t ea2, uint64_t v, Res& r) {
    g_log.clear(); r.ret = 0; memset(r.v16, 0, 16);
    uint8_t src[16]; for (int i = 0; i < 16; i++) src[i] = (uint8_t)(v >> (i % 8 * 8)) + i;
    if (op < 4) A.w[op](ea, v, mm);
    else if (op < 8) r.ret = A.r[op - 4](ea, mm);
    else if (op == 8) A.st16(ea, src);
    else if (op == 9) A.ld16(r.v16, ea);
    else A.w32x2(ea, ea2, (uint32_t)v);
    r.log = g_log; snap(ea, r.mem);
}
static bool same(const Res& a, const Res& b, bool routing) {
    if (a.ret != b.ret || memcmp(a.mem, b.mem, 80) || memcmp(a.v16, b.v16, 16)) return false;
    if (routing) return a.log == b.log;
    // result-only: notifications (N, n, L) must agree as a set of (addr, size); which path delivered the store may differ
    auto notes = [](const Res& r) { std::vector<Ev> o; for (auto e : r.log) if (e.k == 'N' || e.k == 'n' || e.k == 'L') { e.k = 'x'; o.push_back(e); } return o; };
    return notes(a) == notes(b);
}

int main(int argc, char** argv) {
    long N = argc > 1 ? atol(argv[1]) : 3000000, NL = argc > 2 ? atol(argv[2]) : 60000;
    g_pg = sysconf(_SC_PAGESIZE);
    const size_t len = (1ull << 32) + 4 * g_pg;
    uint8_t* m = (uint8_t*)mmap(0, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (m == MAP_FAILED) { perror("mmap"); return 2; }
    vm_base = m + 2 * g_pg;
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = on_fault; sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0);
    static const uint32_t sizes[] = { 0, 0x8000, 0x10000, 0x10004, 0x20000, 0x10000000, 0x40000000, 0xD0000000, 0xDFFFFFFF, 0xE0000000, 0xE0000001, 0xFFFFFFFF };
    long cnt[2][3] = {{0}}; long inl_old = 0, late_old = 0, slow_old = 0, exact = 0, resonly = 0;
    for (size_t k = 0; k < sizeof NEW / sizeof NEW[0]; k++) {
        const Acc& B = NEW[k]; rs = 0x243F6A8885A308D3ull + k * 0;   // same trial stream for every build
        long ex = 0, ro = 0, fa0 = g_fail;
        // ---- static states ----
        for (long t = 0; t < N; t++) {
            uint64_t r = rnd(); State s;
            s.inl = (r & 15) != 0; s.gate_env = ((r >> 4) & 7) == 0; s.armed = ((r >> 7) & 3) != 0;
            s.size = sizes[(r >> 9) % 12]; if (((r >> 13) & 3) == 0) s.size = (uint32_t)rnd();
            s.inj = ((r >> 15) & 1) ? 0x30000000u : (uint32_t)rnd() & ~3u;
            s.bsw = s.nsh = 0;
            if (s.gate_env) { if ((r >> 16) & 1) s.bsw = (uint32_t)rnd() | 0x80; if ((r >> 17) & 1) s.nsh = 1; }   // only with the variable set
            const uint32_t hi = (s.size != 0 && s.size < 0xE0000000u) ? s.size : 0xE0000000u;
            uint32_t ea = pick_addr(hi, s.inj + 0x2008u), ea2 = pick_addr(hi, s.inj + 0x2008u);
            if (((r >> 18) & 3) == 0) ea2 = ea + 4;
            int op = (int)((r >> 20) % 11), mm = (r >> 24) & 1; uint64_t v = rnd();
            int b1 = ((r >> 25) & 3) == 0, b2 = ((r >> 27) & 3) == 0;   // reserved lines, armed or not
            uint64_t hiaddr = (uint64_t)((r >> 29) & 1) << 32;          // upper half of the 64-bit guest address is ignored
            Res ra, rb;
            bit_set(ea, b1); if (op == 10) bit_set(ea2, b1 || b2);
            set_state(s); fill(ea, v); if (op == 10) fill(ea2, ~v); run(OLD, op, mm, ea, ea2, v, ra);
            uint8_t m2a[80]; if (op == 10) snap(ea2, m2a);
            set_state(s); fill(ea, v); if (op == 10) fill(ea2, ~v); run(B, op, mm, ea, ea2, v, rb);
            uint8_t m2b[80]; if (op == 10) snap(ea2, m2b);
            bit_set(ea, 0); bit_set(ea2, 0); (void)hiaddr;
            const bool routing = !(B.fold && s.gate_env);
            bool ok = same(ra, rb, routing) && (op != 10 || !memcmp(m2a, m2b, 80));
            if (B.fold && s.gate_env && op < 8) {   // folded + variable set: never inline (vm_raw_*16 has no gate in either)
                if (rb.log.empty() || (rb.log[0].k != 'W' && rb.log[0].k != 'R')) ok = false;
                for (auto& e : rb.log) if (e.k == 'L') ok = false; }
            if (!ok) report("static", B, s, ea, op, mm, ra, rb);
            routing ? ex++ : ro++;
            if (k == 1) { bool sl = false, lt = false; for (auto& e : ra.log) { if (e.k == 'W' || e.k == 'R') sl = true; if (e.k == 'L') lt = true; }
                          sl ? slow_old++ : inl_old++; if (lt) late_old++; }
        }
        // ---- late hits: the reservation appears while the store is in flight ----
        long lf0 = g_faults, lates = 0;
        for (long t = 0; t < NL; t++) {
            uint64_t r = rnd(); State s;
            s.inl = 1; s.gate_env = 0; s.armed = (r >> 1) & 1; s.size = 0x40000000; s.inj = 0x30000000; s.bsw = s.nsh = 0;
            uint32_t ea = 0x20000u + (uint32_t)((r >> 8) % 0x3000);
            int op = (int)((r >> 24) % 5); if (op == 4) op = 8;             // w8..w64, st16
            int mm = (r >> 28) & 1, pre_bit = ((r >> 29) & 3) == 0;         // sometimes already marked (and maybe not armed)
            int lb = (r >> 31) & 1, la = (r >> 32) & 1; uint64_t v = rnd();
            Res ra, rb; uint8_t* pgp = (uint8_t*)((uintptr_t)(vm_base + ea) & ~(uintptr_t)(g_pg - 1));
            for (int pass = 0; pass < 2; pass++) {
                bit_set(ea, pre_bit); set_state(s); fill(ea, v);
                g_late_bit = lb; g_late_armed = la; g_late_ea = ea;
                g_prot = pgp; mprotect(pgp, 2 * g_pg, PROT_READ);
                run(pass ? B : OLD, op, mm, ea, 0, v, pass ? rb : ra);
                if (g_prot) { mprotect(pgp, 2 * g_pg, PROT_READ | PROT_WRITE); g_prot = 0; }
                bit_set(ea, 0);
            }
            if (!same(ra, rb, true)) report("late", B, s, ea, op, mm, ra, rb);
            for (auto& e : ra.log) if (e.k == 'L') { lates++; break; }
            ex++;
        }
        printf("%-46s exact-identical trials %ld, result-identical (folded gate, variable set) %ld, late-hit trials %ld (faults %ld, old late notifies %ld), mismatches %ld\n",
               B.name, ex, ro, NL, g_faults - lf0, lates, g_fail - fa0);
        exact += ex; resonly += ro;
    }
    printf("old-path mix over the static trials: inline %ld, out-of-line %ld, late notifications %ld\n", inl_old, slow_old, late_old);
    printf("%s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
