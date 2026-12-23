// One accessor translation unit: the header under test, wrapped under a prefix.
// Built once against the OLD header (prefix old_) and once per define set
// against the NEW one.
#include "ppu_recomp.h"
#define CAT_(a, b) a##b
#define CAT(a, b) CAT_(a, b)
#define P(n) CAT(ACC_PREFIX, n)
extern "C" {
#define WR(N, T) void P(w##N)(uint64_t a, uint64_t v, int mm) { \
    if (mm) { const ppu_mm m = ppu_mm_take(); vm_write##N##_mm(&m, a, (T)v); } \
    else vm_write##N##_inl(a, (T)v); }
WR(8, uint8_t) WR(16, uint16_t) WR(32, uint32_t) WR(64, uint64_t)
#define RD(N) uint64_t P(r##N)(uint64_t a, int mm) { \
    if (mm) { const ppu_mm m = ppu_mm_take(); return vm_read##N##_mm(&m, a); } \
    return vm_read##N##_inl(a); }
RD(8) RD(16) RD(32) RD(64)
void P(st16)(uint64_t ea, const void* src) { vm_raw_st16_vb(vm_base, ea, src); }
void P(ld16)(void* dst, uint64_t ea) { vm_raw_ld16_vb(vm_base, dst, ea); }
// the chunk-level helper too (function-entry snapshot, several stores)
void P(w32x2)(uint64_t a, uint64_t b, uint32_t v) { const ppu_mm m = ppu_mm_take();
    vm_write32_mm(&m, a, v); vm_write32_mm(&m, b, ~v); }
}
