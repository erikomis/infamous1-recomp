// Concurrency stress of the store / re-check handshake (spu_coherency.c
// coh_mark_line <-> the inline store), old accessors and new ones.
// One thread plays the SPU's first reservation of a line: mark the bit, set
// armed, process-wide barrier, snapshot the word. The other stores to that
// line through the accessor under test. The rule being checked: a store the
// snapshot did not see must have produced a notification (out-of-line locked
// store, or vm_store_coh_late). `nobarrier` as argv[3] removes the barrier, to
// show the test can see the race at all.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <sys/mman.h>
#if defined(__APPLE__)
extern "C" {
#include <mach/mach.h>
#include <mach/thread_state.h>
}
static void process_barrier(void) {   // spu_process_barrier, the macOS one
    thread_act_array_t th; mach_msg_type_number_t n = 0;
    if (task_threads(mach_task_self(), &th, &n) != KERN_SUCCESS) { __atomic_thread_fence(__ATOMIC_SEQ_CST); return; }
    for (mach_msg_type_number_t i = 0; i < n; i++) { uintptr_t sp, regs[128]; size_t cnt = 128;
        (void)thread_get_register_pointer_values(th[i], &sp, &cnt, regs); mach_port_deallocate(mach_task_self(), th[i]); }
    vm_deallocate(mach_task_self(), (vm_address_t)th, n * sizeof(th[0]));
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}
#else
#include <linux/membarrier.h>
#include <sys/syscall.h>
#include <unistd.h>
static void process_barrier(void) { static int reg; if (!reg) { reg = 1; syscall(__NR_membarrier, MEMBARRIER_CMD_REGISTER_PRIVATE_EXPEDITED, 0, 0); }
    syscall(__NR_membarrier, MEMBARRIER_CMD_PRIVATE_EXPEDITED, 0, 0); __atomic_thread_fence(__ATOMIC_SEQ_CST); }
#endif
extern "C" {
uint8_t* vm_base; int vm_inline_ok = 1; int vm_inline_nogate_ok = 1;
uint32_t ppu_vm_size = 0x40000000; uint32_t ppu_hle_inject_base = 0x30000000;
unsigned char spu_coh_bitmap[1u << 22]; int spu_coh_armed;
uint32_t g_barrier_sync_watch; uint32_t g_null_sweep_hi;
}
static thread_local int t_notified, t_slow;
static int coh_reserved(uint32_t ea) { if (!__atomic_load_n(&spu_coh_armed, __ATOMIC_ACQUIRE)) return 0;
    uint32_t line = ea >> 7; return (__atomic_load_n(&spu_coh_bitmap[line >> 3], __ATOMIC_RELAXED) >> (line & 7)) & 1u; }
extern "C" {
uint8_t vm_read8(uint64_t) { return 0; } uint16_t vm_read16(uint64_t) { return 0; } uint32_t vm_read32(uint64_t) { return 0; } uint64_t vm_read64(uint64_t) { return 0; }
void vm_write8(uint64_t, uint8_t) {} void vm_write16(uint64_t, uint16_t) {} void vm_write64(uint64_t, uint64_t) {}
void vm_write32(uint64_t a, uint32_t v) { t_slow = 1; uint32_t ea = (uint32_t)a;   // VM_WRITE_COH
    if (coh_reserved(ea)) { __atomic_store_n((uint32_t*)(vm_base + ea), v, __ATOMIC_RELAXED); t_notified = 1; }
    else { __atomic_store_n((uint32_t*)(vm_base + ea), v, __ATOMIC_RELAXED); __atomic_signal_fence(__ATOMIC_SEQ_CST); if (coh_reserved(ea)) t_notified = 1; } }
void vm_store_coh_late(uint32_t, uint32_t) { t_notified = 2; }
void ppu_spin_pause(void) {} void ppu_spin_pause_on(uint32_t) {}
void old_w32(uint64_t, uint64_t, int); void n1_w32(uint64_t, uint64_t, int); void n3_w32(uint64_t, uint64_t, int);
}
int main(int argc, char** argv) {
    long N = argc > 1 ? atol(argv[1]) : 200000; const char* which = argc > 2 ? argv[2] : "old"; int nobar = argc > 3 && !strcmp(argv[3], "nobarrier");
    void (*w32)(uint64_t, uint64_t, int) = !strcmp(which, "old") ? old_w32 : !strcmp(which, "n1") ? n1_w32 : n3_w32;
    vm_base = (uint8_t*)mmap(0, 1ull << 31, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    std::atomic<long> go{-1}; std::atomic<int> done{0};
    long viol = 0, late = 0, slow = 0, seen = 0, unarmed = 0; int p_not = 0, p_slow = 0; uint32_t s_snap = 0;
    std::thread P([&] { uint64_t r = 88172645463325252ull;
        for (long i = 0; i < N; i++) { while (go.load(std::memory_order_acquire) != i) {}
            r ^= r << 13; r ^= r >> 7; r ^= r << 17; for (volatile int d = (int)(r % 300); d > 0; d--) {}
            t_notified = t_slow = 0; w32(0x20000u + (uint32_t)i * 128u, 0xDEADBEEF, (int)(i & 1));
            p_not = t_notified; p_slow = t_slow; done.fetch_add(1, std::memory_order_release); } });
    std::thread Sx([&] { uint64_t r = 0x9E3779B97F4A7C15ull;
        for (long i = 0; i < N; i++) { while (go.load(std::memory_order_acquire) != i) {}
            r ^= r << 13; r ^= r >> 7; r ^= r << 17; for (volatile int d = (int)(r % 300); d > 0; d--) {}
            const uint32_t ea = 0x20000u + (uint32_t)i * 128u, line = ea >> 7;
            __atomic_fetch_or(&spu_coh_bitmap[line >> 3], (unsigned char)(1u << (line & 7)), __ATOMIC_SEQ_CST);   // coh_mark_line
            __atomic_store_n(&spu_coh_armed, 1, __ATOMIC_SEQ_CST);
            if (!nobar) process_barrier();
            s_snap = __atomic_load_n((uint32_t*)(vm_base + ea), __ATOMIC_RELAXED);
            done.fetch_add(1, std::memory_order_release); } });
    for (long i = 0; i < N; i++) {
        if ((i & 3) == 0) { __atomic_store_n(&spu_coh_armed, 0, __ATOMIC_SEQ_CST); unarmed++; }   // test only: replay the first-ever arming too
        done.store(0); go.store(i, std::memory_order_release);
        while (done.load(std::memory_order_acquire) != 2) {}
        if (s_snap == 0 && !p_not) viol++;
        if (s_snap) seen++; if (p_not == 2) late++; if (p_slow) slow++;
    }
    go.store(N); P.join(); Sx.join();
    printf("%-3s %s: trials %ld (armed 0->1 replayed in %ld), store seen by snapshot %ld, out-of-line %ld, late notifies %ld, VIOLATIONS %ld\n",
           which, nobar ? "NO BARRIER (control)" : "with barrier", N, unarmed, seen, slow, late, viol);
    return viol && !nobar ? 1 : 0;
}
