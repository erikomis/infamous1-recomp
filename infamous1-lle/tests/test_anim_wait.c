/* anim_wait.c: when the scan loop's hook pauses, and that it only reads.
 *
 *   cc -std=gnu17 -Wall -Wextra infamous1-lle/tests/test_anim_wait.c \
 *      -o /tmp/test_anim_wait && /tmp/test_anim_wait
 *
 * Nothing of the game or the toolkit is linked: guest memory is a buffer the
 * test lays the animation job manager out in, where the EBOOT keeps it, and
 * ppu_spin_pause_on is counted. The hook against the lifted loop itself:
 * tools/anim_wait_diff/. */
#include "../anim_wait.c"
#include <assert.h>
#include <sys/mman.h>

uint8_t* vm_base;
static unsigned s_pauses;
static uint32_t s_pause_ea;
void ppu_spin_pause_on(uint32_t ea) { s_pauses++; s_pause_ea = ea; }

enum { SLOT = 0x007782A8, HOLDER = 0x009A23C0, MGR = 0x00A00000, LISTS = 0x00A10000, SPAN = 0x00B00000 };

static void wr32(uint32_t ea, uint32_t v) { v = __builtin_bswap32(v); memcpy(vm_base + ea, &v, 4); }
static void wr16(uint32_t ea, uint16_t v) { v = __builtin_bswap16(v); memcpy(vm_base + ea, &v, 2); }
static uint64_t sum(void)
{
    uint64_t h = 0;
    for (uint32_t a = 0x00700000; a < SPAN; a += 8) { uint64_t w; memcpy(&w, vm_base + a, 8); h = h * 0x100000001B3ull ^ w; }
    return h;
}

int main(void)
{
    vm_base = mmap(NULL, SPAN, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    assert(vm_base != MAP_FAILED);
    aw_seen seen = { 0, 0, 0 };

    /* no manager yet, then one that is not asynchronous, then one with nothing in flight */
    assert(aw_decide(&seen) == AW_NO_WORK);
    wr32(ANIM_TOC - ANIM_TOC_SLOT, SLOT);
    assert(aw_decide(&seen) == AW_NO_WORK);
    wr32(SLOT - ANIM_MGR_SLOT, HOLDER);
    assert(aw_decide(&seen) == AW_NO_WORK);
    wr32(HOLDER, MGR);
    wr32(MGR + ANIM_MGR_LISTS, LISTS);
    wr32(MGR + ANIM_MGR_SUBMITTED, 5);
    wr32(MGR + ANIM_MGR_COMPLETED, 3);
    assert(aw_decide(&seen) == AW_NO_WORK);          /* mgr+0xCC is 0: every poll answers done */
    wr32(MGR + ANIM_MGR_ASYNC, 1);
    wr32(MGR + ANIM_MGR_COMPLETED, 5);
    assert(aw_decide(&seen) == AW_NO_WORK && seen.ea == 0);

    /* jobs in flight: the first look only takes the picture, the second pauses */
    wr32(MGR + ANIM_MGR_COMPLETED, 3);
    const uint64_t before = sum();
    assert(aw_decide(&seen) == AW_MOVED && seen.ea == LISTS + 0x40);
    assert(aw_decide(&seen) == AW_PAUSED);
    assert(aw_decide(&seen) == AW_PAUSED);
    /* each of the seven counters, and the word ahead of them, ends the pause once */
    for (uint32_t off = 0x40; off <= 0x4E; off += 2) {
        wr16(LISTS + off, 7);
        assert(aw_decide(&seen) == AW_MOVED);
        assert(aw_decide(&seen) == AW_PAUSED);
        wr16(LISTS + off, 0);
        assert(aw_decide(&seen) == AW_MOVED);
    }
    /* a store next to them does not */
    assert(aw_decide(&seen) == AW_PAUSED);
    wr16(LISTS + 0x50, 9); wr16(LISTS + 0x3E, 9);
    assert(aw_decide(&seen) == AW_PAUSED);
    wr16(LISTS + 0x50, 0); wr16(LISTS + 0x3E, 0);
    /* the oldest incomplete batch moves on: another list's counters, mod 4 */
    for (uint32_t batch = 1; batch <= 9; batch++) {
        wr32(MGR + ANIM_MGR_BATCH_DONE, batch);
        assert(aw_decide(&seen) == AW_MOVED && seen.ea == LISTS + (batch & 3) * 16 + 0x40);
        assert(aw_decide(&seen) == AW_PAUSED);
    }
    wr32(MGR + ANIM_MGR_BATCH_DONE, 0);
    /* the last job completes: no pause, and the picture is dropped */
    wr32(MGR + ANIM_MGR_COMPLETED, 5);
    assert(aw_decide(&seen) == AW_NO_WORK && seen.ea == 0);
    wr32(MGR + ANIM_MGR_COMPLETED, 3);
    assert(aw_decide(&seen) == AW_MOVED);
    assert(sum() == before);                         /* aw_decide stored nothing in guest memory */

    /* the entry point: off unless INFAMOUS1_ANIM_WAIT says so */
    static const char* const off[] = { NULL, "", "0", "off" };
    for (unsigned k = 0; k < 4; k++) {
        if (off[k]) setenv("INFAMOUS1_ANIM_WAIT", off[k], 1); else unsetenv("INFAMOUS1_ANIM_WAIT");
        atomic_store(&s_aw_mode, -1);
        for (int i = 0; i < 4; i++) inf1_anim_scan_wait();
        assert(s_pauses == 0 && atomic_load(&s_aw_mode) == 0);
    }
    setenv("INFAMOUS1_ANIM_WAIT", "1", 1);
    atomic_store(&s_aw_mode, -1);
    s_aw_seen = (aw_seen){ 0, 0, 0 };
    inf1_anim_scan_wait();                           /* takes the picture */
    assert(s_pauses == 0);
    inf1_anim_scan_wait();                           /* nothing moved: pauses, armed on the counters' second doubleword */
    assert(s_pauses == 1 && s_pause_ea == LISTS + 0x40);   /* the row: the futex watches these 16 bytes */
    wr16(LISTS + 0x44, 1);
    inf1_anim_scan_wait();
    assert(s_pauses == 1);
    inf1_anim_scan_wait();
    assert(s_pauses == 2);
    wr16(LISTS + 0x44, 0);
    wr32(MGR + ANIM_MGR_COMPLETED, 5);               /* nothing in flight: the loop spins as lifted */
    for (int i = 0; i < 4; i++) inf1_anim_scan_wait();
    assert(s_pauses == 2);
    wr32(MGR + ANIM_MGR_COMPLETED, 3);
    assert(sum() == before);
    printf("test_anim_wait: all passed\n");
    return 0;
}
