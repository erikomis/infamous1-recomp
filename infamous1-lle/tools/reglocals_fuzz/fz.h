/* force-included into both variants of a lifted TU under test (tools/reglocals_fuzz) */
#include <stdint.h>
struct ppu_context;
#ifdef __cplusplus
extern "C" {
#endif
void fz_call(uint32_t target, struct ppu_context* ctx);
void fz_tick(void);
#ifdef __cplusplus
}
#endif
#ifdef FZ_BENCH
#define FZ_TICK() ((void)0)
#else
#define FZ_TICK() fz_tick()
#endif
