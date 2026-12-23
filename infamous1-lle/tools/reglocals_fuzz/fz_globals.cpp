/* The runtime globals the inline guest accessors read, linked into each test
 * dylib so that -DPPU_DSO_LOCAL (hidden visibility, direct addressing) can be
 * measured as it links in libmain.so. The harness reaches them with dlsym. */
#include <stdint.h>
extern "C" {
__attribute__((visibility("default"))) uint8_t* vm_base;
__attribute__((visibility("default"))) int vm_inline_ok = 0;
/* -DPPU_ST_GATE_FOLD reads this one; the harness sets vm_inline_ok only, and
 * with it 0 every access just takes the out-of-line path. */
__attribute__((visibility("default"))) int vm_inline_nogate_ok = 0;
__attribute__((visibility("default"))) uint32_t ppu_vm_size = 0, ppu_hle_inject_base = 0;
__attribute__((visibility("default"))) uint32_t g_barrier_sync_watch = 0, g_null_sweep_hi = 0;
__attribute__((visibility("default"))) int spu_coh_armed = 0;
__attribute__((visibility("default"))) unsigned char spu_coh_bitmap[1 << 22];
}
