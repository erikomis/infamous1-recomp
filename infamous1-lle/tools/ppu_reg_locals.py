#!/usr/bin/env python3
"""PPU registers-as-locals: a source-to-source pass over ppu_lifter.py output.

The lifter emits every guest register access as a load or store of the context
(`ctx->gpr[3]`, `ctx->cr`, ...). The C compiler cannot keep those in host
registers: a guest store goes through `vm_base + ea`, which may alias the
context as far as the compiler knows, so every register is reloaded after each
guest store and written back before each guest load.

This pass rewrites one lifted function at a time so that the registers it
touches live in C locals:

    void func_X(ppu_context* ctx) {
        uint64_t rl_g3 = ctx->gpr[3]; ...           (entry: load every local)
        rl_g3 = rl_g4 + 1;                           (was ctx->gpr[3] = ...)
        ctx->gpr[3] = rl_g3; ctx->lr = N; func_Y(ctx); DRAIN_TRAMPOLINE(ctx); PPU_RL_IN();
        ctx->gpr[3] = rl_g3; return;

Rules (the whole correctness argument):

  * Invariant: every local always holds the current value of its register.
    The context copy may be stale only for registers in the DIRTY set.
  * A SYNC line is any line that can observe or change the context behind the
    pass's back: one that names `ctx` other than as a localised register or a
    pass-through field (vr, vscr, fpscr, reserve_*, ...), or that returns.
    Before it, every possibly-dirty local is written back (FLUSH); the line
    itself is left exactly as the lifter wrote it, working on the context;
    after it, every local is reloaded (PPU_RL_IN) -- the compiler drops the
    reloads nobody reads.
  * DIRTY is a forward may-analysis over the lines (labels, gotos, fall
    through): a register is dirty after any line that may write its local,
    clean after a sync. Writes are recognised syntactically: the register is
    the target of an assignment/compound assignment/increment, or its address
    is taken. Everything else is a read. A redundant flush is harmless (it
    stores the correct value), a missing one is a bug -- so the analysis only
    ever errs toward more flushes.
  * Conditional exits (`if (c) return;`, `if (c) { tramp; return; }`) flush
    inside the taken branch only.
  * Anything the pass does not recognise (a `goto` on a sync line other than
    the jump-table switch) leaves the whole function untouched.

Not localised: vr/vscr/fpscr/reserve_* (accessed in the context as before).
Runtime code that reads the context through g_active_ctx between sync points
(only crash/diagnostic dumps do) sees the values of the last sync.

Usage:
    ppu_reg_locals.py IN.cpp [-o OUT.cpp]         one file
    ppu_reg_locals.py --dir IN_DIR --out OUT_DIR  every *_recomp*.c* (never writes into IN_DIR)
    --only func_0013ACE8,...   --skip ...   --stats
    --mode dirty|full|none   --mirror   --if-stale

inFAMOUS 1 port (from the inFAMOUS 2 / Resistance tool, same file in both):
  * this game's lifter already declares `ctx` restrict, snapshots guest memory
    (ppu_mm) and keeps the trampoline in the context, so --vm-snap and the
    header/preamble patches of the original are not used here;
  * tail calls are `{ __attribute__((musttail)) return func_X(ctx); }`: a
    write-back of the dirty locals, then the line as the lifter wrote it;
  * --mode dirty (default) keeps a local only while it is newer than the
    context (see transform_function); --mode full is the original pass;
    --mode none copies the sources and only adds the header's opt-in blocks;
  * the copied header gains two blocks that do nothing unless their macro is
    defined: PPU_DSO_LOCAL and PPU_SLOW_PRESERVE (see I1_VIS / I1_COLD_NEW).
CMake: -DINFAMOUS1_PPU_REG_LOCALS=ON (infamous1-lle/CMakeLists.txt).
Checks: tools/reglocals_fuzz/ (differential fuzz of every function, bench).
"""
from __future__ import annotations
import re
import sys

REG_RE = re.compile(r'ctx->(?:(gpr|fpr)\[(\d+)\]|(cr|xer|lr|ctr)\b(?!\[))')
PASS_RE = re.compile(r'ctx->(?:vr|vscr|fpscr|reserve_addr|reserve_value|reserve_valid|vrsave|cia|thread_id|tramp_fn)\b')
CTX_RE = re.compile(r'\bctx\b')
LABEL_RE = re.compile(r'^\s*(loc_[0-9A-Fa-f]+):')
GOTO_RE = re.compile(r'\bgoto\s+(loc_[0-9A-Fa-f]+)\s*;')
# a tail call: the old trampoline form, or (this lifter) a guaranteed tail call
_TRAMP = (r'(?:\{ g_trampoline_fn = \(void\(\*\)\(void\*\)\)\w+; return; \}'
          r'|\{ __attribute__\(\(musttail\)\) return \w+\(ctx\); \})')
_CMT = r'(?:\s*/\*.*?\*/)?\s*'
TAIL_RE = re.compile(r'^(\s*)((?:/\*.*?\*/ )?return;|' + _TRAMP + r')' + _CMT + r'$')
CONDRET_RE = re.compile(r'^(\s*)if \((.*)\) (return;|' + _TRAMP + r')(' + _CMT + r')$')
SWITCH_RE = re.compile(r'^(\s*)switch \(\(uint32_t\)ctx->ctr\) \{(.*)\} return;' + _CMT + r'$')
_SW_ARM = re.compile(r'case 0x[0-9A-Fa-f]+u: (?:goto loc_[0-9A-Fa-f]+;|' + _TRAMP + r')'
                     r'|default: ps3_indirect_call\(ctx\); return;')
FUNC_RE = re.compile(r'^void (?:__attribute__\(\(weak\)\) )?(\w+)\(ppu_context\* (?:PPU_CTX_RESTRICT )?ctx\) \{\s*$')
# a write of the register: assignment (not ==), compound assignment, ++/--
_WR_AFTER = re.compile(r'\s*(?:=(?!=)|\+=|-=|\*=|/=|%=|\|=|&=|\^=|<<=|>>=|\+\+|--)')

GPR, FPR, CR, XER, LR, CTR = 0, 32, 64, 65, 66, 67
NREG = 68


def _idx(m) -> int:
    if m.group(1) == 'gpr':
        return GPR + int(m.group(2))
    if m.group(1) == 'fpr':
        return FPR + int(m.group(2))
    return {'cr': CR, 'xer': XER, 'lr': LR, 'ctr': CTR}[m.group(3)]


def _local(i: int) -> str:
    if i < 32:
        return f'rl_g{i}'
    if i < 64:
        return f'rl_f{i - 32}'
    return ('rl_cr', 'rl_xer', 'rl_lr', 'rl_ctr')[i - 64]


def _field(i: int) -> str:
    if i < 32:
        return f'ctx->gpr[{i}]'
    if i < 64:
        return f'ctx->fpr[{i - 32}]'
    return ('ctx->cr', 'ctx->xer', 'ctx->lr', 'ctx->ctr')[i - 64]


def _ctype(i: int) -> str:
    if i < 32:
        return 'uint64_t'
    if i < 64:
        return 'double'
    return ('uint32_t', 'uint32_t', 'uint64_t', 'uint64_t')[i - 64]


def _regs_in(text: str):
    """(index, is_write) for every localisable register occurrence."""
    out = []
    for m in REG_RE.finditer(text):
        if m.group(1) in ('gpr', 'fpr') and int(m.group(2)) > 31:
            raise ValueError('register index out of range')
        s, e = m.start(), m.end()
        wr = bool(_WR_AFTER.match(text, e))
        j = s - 1
        while j >= 0 and text[j] in ' (':      # `&(ctx->x)`, `-- ctx->x`
            j -= 1
        if j >= 0 and text[j] == '&' and not (j >= 1 and text[j - 1] == '&' and text[j + 1] == ' '):
            wr = True                           # address taken (`&&` + space = logical and)
        if j >= 1 and text[j - 1:j + 1] in ('++', '--'):
            wr = True
        out.append((_idx(m), wr))
    return out


def _subst(text: str) -> str:
    return REG_RE.sub(lambda m: _local(_idx(m)), text)


def _has_foreign_ctx(text: str) -> bool:
    """True if `ctx` is used other than as a localised register / pass-through field."""
    t = REG_RE.sub('', text)
    t = PASS_RE.sub('', t)
    return bool(CTX_RE.search(t))


def _strip_comments(text: str) -> str:
    return re.sub(r'/\*.*?\*/', '', text)


# ---------------------------------------------------------------------------
# Text the generated header needs for --vm-snap / PPU_TRAMP_IN_CTX. The lifter
# emits it itself; patch_header() adds it to a header lifted before.
# ---------------------------------------------------------------------------
HELPERS_MARK = 'PPU_RL_HELPERS'
HELPERS = r"""/* PPU_RL_HELPERS: guest-memory snapshot for registers-as-locals functions
 * (tools/ppu_reg_locals.py, --vm-snap).
 *
 * vm_read32_inl() and friends re-read four globals on every access (the
 * diagnostics gate, the gcm poll word's address, the mapping size, vm_base),
 * because a guest store may alias them as far as the compiler knows -- and in
 * a shared library each of those reads goes through the GOT first. All four
 * are set once while the process starts (0 -> final value) and never change
 * again, so a rewritten function takes them once into a local (ppu_mm) and
 * tests against that: the same conditions, from host registers. A snapshot
 * taken before start-up finished has lim == 0, which sends every access down
 * the out-of-line path (always correct) until the function refreshes it after
 * its next call. The store side keeps reading the three live words it must
 * (barrier watch, null sweep, SPU reservation bitmap), in the same order.
 *
 * One limit serves every access width: it is the one for 8-byte accesses, so
 * a narrower access in the last 7 bytes of the mapping takes the out-of-line
 * path where the inline one would not have. That path does the same access. */
typedef struct ppu_mm { uint8_t* vb; uint32_t lim; uint32_t poll; } ppu_mm;
PPU_ACC_INL ppu_mm ppu_mm_take(void)
{
    ppu_mm m; const uint32_t vs = ppu_vm_size; const int ok = vm_inline_ok;
    uint32_t hi = 0xE0000000u;                           /* ea < 0xE0000000 */
    if (vs != 0) { const uint32_t top = vs >= 7u ? vs - 7u : 0u; if (top < hi) hi = top; }   /* ea + 8 <= vs */
    m.vb = vm_base; m.poll = ppu_hle_inject_base + 0x2008u;
    m.lim = (ok && hi > 0x10000u) ? hi - 0x10000u : 0u;
    return m;
}
/* implies vm_inl_ok(ea, n) for n <= 8, as of the snapshot */
PPU_ACC_INL int vm_mm_ok(const ppu_mm* m, uint32_t ea)
{
    return __builtin_expect((uint32_t)(ea - 0x10000u) < m->lim, 1) && __builtin_expect(ea != m->poll, 1);
}
#if defined(PPU_NO_INLINE_LOADS)
#define vm_read8_mm(m, a)  vm_read8(a)
#define vm_read16_mm(m, a) vm_read16(a)
#define vm_read32_mm(m, a) vm_read32(a)
#define vm_read64_mm(m, a) vm_read64(a)
#else
PPU_ACC_INL uint8_t vm_read8_mm(const ppu_mm* m, uint64_t a)
{
    const uint32_t ea = (uint32_t)a;
    if (vm_mm_ok(m, ea)) return __atomic_load_n(m->vb + ea, __ATOMIC_RELAXED);
    return ppu_ld8_slow(a);
}
#define PPU_MM_RD(T, BSWAP, SLOW) \
    const uint32_t ea = (uint32_t)a; \
    if (vm_mm_ok(m, ea)) { T v; \
        if (!(ea & (sizeof(T) - 1))) v = __atomic_load_n((const T*)(m->vb + ea), __ATOMIC_RELAXED); \
        else memcpy(&v, m->vb + ea, sizeof(T)); \
        return BSWAP(v); } \
    return SLOW(a);
PPU_ACC_INL uint16_t vm_read16_mm(const ppu_mm* m, uint64_t a) { PPU_MM_RD(uint16_t, __builtin_bswap16, ppu_ld16_slow) }
PPU_ACC_INL uint32_t vm_read32_mm(const ppu_mm* m, uint64_t a) { PPU_MM_RD(uint32_t, __builtin_bswap32, ppu_ld32_slow) }
PPU_ACC_INL uint64_t vm_read64_mm(const ppu_mm* m, uint64_t a) { PPU_MM_RD(uint64_t, __builtin_bswap64, ppu_ld64_slow) }
#endif
#if defined(PPU_NO_INLINE_LOADS) || defined(PPU_NO_INLINE_STORES)
#define vm_write8_mm(m, a, v)  vm_write8(a, v)
#define vm_write16_mm(m, a, v) vm_write16(a, v)
#define vm_write32_mm(m, a, v) vm_write32(a, v)
#define vm_write64_mm(m, a, v) vm_write64(a, v)
#else
/* The reserved-line store takes the value by value, so the fast path does not
 * keep it in memory for the sake of a call that almost never happens. */
PPU_ACC_COLD void ppu_st8_coh (uint32_t ea, uint8_t  raw) { vm_store_coh_locked(ea, &raw, 1); }
PPU_ACC_COLD void ppu_st16_coh(uint32_t ea, uint16_t raw) { vm_store_coh_locked(ea, &raw, 2); }
PPU_ACC_COLD void ppu_st32_coh(uint32_t ea, uint32_t raw) { vm_store_coh_locked(ea, &raw, 4); }
PPU_ACC_COLD void ppu_st64_coh(uint32_t ea, uint64_t raw) { vm_store_coh_locked(ea, &raw, 8); }
/* Same steps, same order as vm_st_ok() + VM_ST_INL: range, barrier watch /
 * null sweep, reserved line -> locked store; else store, then re-check. */
#define PPU_MM_WR(T, RAW, COH, SLOW) \
    const uint32_t ea = (uint32_t)a; \
    if (vm_mm_ok(m, ea) && __builtin_expect(!(g_barrier_sync_watch | g_null_sweep_hi), 1)) { \
        const T raw = (T)(RAW); \
        if (__builtin_expect(vm_coh_reserved(ea), 0)) { COH(ea, raw); return; } \
        if (!(ea & (sizeof(T) - 1))) __atomic_store_n((T*)(m->vb + ea), raw, __ATOMIC_RELAXED); \
        else memcpy(m->vb + ea, &raw, sizeof(T)); \
        __atomic_signal_fence(__ATOMIC_SEQ_CST);   /* store, then re-check */ \
        if (__builtin_expect(vm_coh_reserved(ea), 0)) vm_store_coh_after(ea, sizeof(T)); \
        return; } \
    SLOW(a, v);
PPU_ACC_INL void vm_write8_mm (const ppu_mm* m, uint64_t a, uint8_t  v) { PPU_MM_WR(uint8_t,  v, ppu_st8_coh, ppu_st8_slow) }
PPU_ACC_INL void vm_write16_mm(const ppu_mm* m, uint64_t a, uint16_t v) { PPU_MM_WR(uint16_t, __builtin_bswap16(v), ppu_st16_coh, ppu_st16_slow) }
PPU_ACC_INL void vm_write32_mm(const ppu_mm* m, uint64_t a, uint32_t v) { PPU_MM_WR(uint32_t, __builtin_bswap32(v), ppu_st32_coh, ppu_st32_slow) }
PPU_ACC_INL void vm_write64_mm(const ppu_mm* m, uint64_t a, uint64_t v) { PPU_MM_WR(uint64_t, __builtin_bswap64(v), ppu_st64_coh, ppu_st64_slow) }
#endif
/* The unchecked 16-byte vector forms, off the snapshot's base. */
PPU_ACC_INL void vm_raw_ld16_mm(const ppu_mm* m, void* dst, uint64_t ea) { memcpy(dst, m->vb + (uint32_t)ea, 16); }
PPU_ACC_INL void vm_raw_st16_mm(const ppu_mm* m, uint64_t ea, const void* src) { memcpy(m->vb + (uint32_t)ea, src, 16); }

"""
HELPERS_ANCHOR = '/* Syscall handler */'
VIS_MARK = 'PPU_DSO_LOCAL'
VIS = r"""/* -DPPU_DSO_LOCAL: the runtime globals the inline guest accessors read are
 * defined in the same executable or shared library as the lifted code, so
 * they can be addressed directly instead of through the GOT (one load and
 * two instructions less per access in a -fPIC build). Do not define it when
 * the runtime lives in a different shared object. */
#ifdef PPU_DSO_LOCAL
#ifdef __cplusplus
extern "C" {
#endif
#pragma GCC visibility push(hidden)
extern uint8_t* vm_base;
extern int      vm_inline_ok;
extern uint32_t ppu_vm_size;
extern uint32_t ppu_hle_inject_base;
extern uint32_t      g_barrier_sync_watch;
extern uint32_t      g_null_sweep_hi;
extern int           s_coh_armed;
extern unsigned char s_coh_bitmap[];
#pragma GCC visibility pop
#ifdef __cplusplus
}
#endif
#endif

"""
VIS_ANCHOR = '/* 128-bit vector register for VMX/AltiVec */'
TRAMP_FIELD = '    void   (*tramp_fn)(void*);  /* cross-fragment trampoline (PPU_TRAMP_IN_CTX) */'
TRAMP_OLD = 'extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);'
TRAMP_NEW = """/* -DPPU_TRAMP_IN_CTX: the trampoline slot lives in the context (every use
 * site has `ctx` in scope) instead of thread-local storage. A dlopen-ed
 * library gets dynamic TLS on Android -- a resolver call per access -- and
 * DRAIN_TRAMPOLINE reads the slot after every lifted call. The runtime must
 * be built with the same define. */
#ifdef PPU_TRAMP_IN_CTX
#define g_trampoline_fn (ctx->tramp_fn)
#else
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
#endif"""


# ---------------------------------------------------------------------------
# inFAMOUS 1: this lifter already emits the snapshot accessors (ppu_mm) and the
# in-context trampoline, so the header only gets two opt-in blocks, both inert
# unless their macro is defined on the compile line.
# ---------------------------------------------------------------------------
I1_VIS_MARK = 'PPU_DSO_LOCAL'
I1_VIS = r"""/* -DPPU_DSO_LOCAL (tools/ppu_reg_locals.py): the runtime globals the inline
 * guest accessors read are defined in the same shared object as the lifted
 * code (libmain.so links the runtime statically), so they can be addressed
 * directly instead of through the GOT. Do not define it when the runtime
 * lives in a different shared object. */
#ifdef PPU_DSO_LOCAL
#ifdef __cplusplus
extern "C" {
#endif
#pragma GCC visibility push(hidden)
extern uint8_t* vm_base;
extern int      vm_inline_ok;
extern uint32_t ppu_vm_size;
extern uint32_t ppu_hle_inject_base;
extern unsigned char spu_coh_bitmap[];
extern int      spu_coh_armed;
extern uint32_t g_barrier_sync_watch;
extern uint32_t g_null_sweep_hi;
#pragma GCC visibility pop
#ifdef __cplusplus
}
#endif
#endif

"""
I1_VIS_ANCHOR = '#ifdef __cplusplus\nextern "C" {\n#endif\nuint8_t  vm_read8 (uint64_t addr);'
I1_COLD_OLD = '#  define PPU_ACC_COLD static __attribute__((noinline, cold, unused))'
I1_COLD_NEW = """/* -DPPU_SLOW_PRESERVE=1|2 (tools/ppu_reg_locals.py): the out-of-line guest
 * accessors keep the caller's registers (1: preserve_most, 2: preserve_all),
 * so a function that holds guest registers in host registers does not have
 * to spill them around every guest access for the sake of a path that is
 * almost never taken. Same code on that path, a different calling convention. */
#  if defined(PPU_SLOW_PRESERVE) && defined(__clang__) && defined(__aarch64__)
#    if PPU_SLOW_PRESERVE == 2
#      define PPU_ACC_COLD static __attribute__((noinline, cold, unused, preserve_all))
#    else
#      define PPU_ACC_COLD static __attribute__((noinline, cold, unused, preserve_most))
#    endif
#  else
#  define PPU_ACC_COLD static __attribute__((noinline, cold, unused))
#  endif"""
I1_LATE_OLD = 'void vm_store_coh_late(uint32_t ea, uint32_t n);'
I1_LATE_ANCHOR = 'PPU_ACC_INL int vm_inl_st_ok(uint32_t ea, uint32_t n)'
I1_LATE_NEW = """#if defined(PPU_SLOW_PRESERVE) && defined(__clang__) && defined(__aarch64__)
PPU_ACC_COLD void ppu_store_coh_late_cold(uint32_t ea, uint32_t n) { vm_store_coh_late(ea, n); }
#define vm_store_coh_late(ea, n) ppu_store_coh_late_cold((ea), (n))
#endif
"""


def patch_header_inf1(text: str) -> str:
    """The two opt-in blocks; anything the header does not have the anchor for is left out."""
    if 'PPU_SLOW_PRESERVE' not in text and I1_COLD_OLD in text and I1_LATE_OLD in text and I1_LATE_ANCHOR in text:
        text = text.replace(I1_COLD_OLD, I1_COLD_NEW, 1)
        text = text.replace(I1_LATE_ANCHOR, I1_LATE_NEW + I1_LATE_ANCHOR, 1)
    if I1_VIS_MARK not in text and I1_VIS_ANCHOR in text:
        text = text.replace(I1_VIS_ANCHOR, I1_VIS + I1_VIS_ANCHOR, 1)
    return text


def header_can_snap(text: str) -> bool:
    """The helper block builds on the inline load/store accessors; a header from a
    lifter that predates them (no vm_write32_inl) cannot take it."""
    return 'vm_write32_inl' in text and 'ppu_ld32_slow' in text and 'vm_store_coh_locked' in text


def patch_header(text: str) -> str:
    """Add the helper block and the tramp_fn context field to a generated header."""
    if VIS_MARK not in text and VIS_ANCHOR in text:
        text = text.replace(VIS_ANCHOR, VIS + VIS_ANCHOR, 1)
    if HELPERS_MARK not in text and HELPERS_ANCHOR in text and header_can_snap(text):
        text = text.replace(HELPERS_ANCHOR, HELPERS + HELPERS_ANCHOR, 1)
    if 'tramp_fn' not in text:
        text = re.sub(r'(\n    uint32_t vrsave;[^\n]*\n)(\} ppu_context;)',
                      lambda m: m.group(1) + TRAMP_FIELD + '\n' + m.group(2), text, count=1)
    return text


def patch_preamble(text: str) -> str:
    """Make a generated source's trampoline declaration switchable."""
    if 'PPU_TRAMP_IN_CTX' not in text:
        text = text.replace(TRAMP_OLD, TRAMP_NEW, 1)
    return text


VM_RE = re.compile(r'\bvm_(read|write)(8|16|32|64)\(')
VMRAW_RE = re.compile(r'\bvm_raw_(ld|st)16\(')


def _vm(text: str) -> str:
    text = VM_RE.sub(lambda m: f'vm_{m.group(1)}{m.group(2)}_mm(&rl_mm, ', text)
    return VMRAW_RE.sub(lambda m: f'vm_raw_{m.group(1)}16_mm(&rl_mm, ', text)


NORMAL, SYNC, TAIL, CONDRET, SWITCH, LABEL = range(6)


class Skip(Exception):
    pass


GOTO_LINE_RE = re.compile(r'^\s*(?:if \((.*)\) )?goto (loc_[0-9A-Fa-f]+);' + _CMT + r'$')
UNCOND_GOTO_RE = re.compile(r'^\s*goto loc_[0-9A-Fa-f]+;')


def _kill_reg(code: str):
    """The register a line assigns as its first, unconditional statement
    (`ctx->gpr[3] = ...;`), or None."""
    m = REG_RE.match(code.lstrip())
    if m and re.match(r' = (?!=)', code.lstrip()[m.end():m.end() + 3]):
        return _idx(m)
    return None


def transform_function(name: str, body: list[str], stats: dict | None = None, vm_snap: bool = False,
                       dirty_only: bool = False):
    """body: the lines between `void f(ppu_context* ctx) {` and the closing `}`.
    Returns (pre_lines, new_body, post_lines) or None to leave the function alone.

    Per register and program point the pass tracks two facts:
      V  the local holds the register's value on every path to here
      D  the local may be newer than the context (D is a subset of V)
    A read of a register that is not V is preceded by a load from the context;
    a sync point writes back D and leaves nothing V. Where paths meet (a label)
    a register is V if it is D on any incoming edge, or V on any incoming edge
    and possibly read later; the edges on which it is not V get the load.

    dirty_only (inFAMOUS 1, whose lifter already declares `ctx` restrict): a
    local is kept only while it is newer than the context (V == D between
    lines). A register the function has not written since the last sync is
    read from the context each time, as the lifter's own code does, so the
    pass never asks the compiler to hold more values than the original did --
    only the written ones, which no longer have to be stored at once and read
    back after the next guest access. Where paths meet, a register dirty on
    some edge stays in its local if it may still be read before the next sync
    (the other edges load it); otherwise the dirty edges write it back."""
    n = len(body)
    kind = [NORMAL] * n
    use = [0] * n       # locals the line reads (must be V before it)
    wr = [0] * n        # locals the line may write
    kill = [0] * n      # locals the line assigns outright before reading them
    targets: list[list[str]] = [[] for _ in range(n)]
    term = [False] * n  # control never falls through to the next line
    used = 0
    labels: dict[str, int] = {}

    def skipped(why: str):
        if stats is not None:
            stats['skipped'] = stats.get('skipped', 0) + 1
            stats.setdefault('skip_reasons', {}).setdefault(why, []).append(name)
        return None

    def scan(i: int, text: str, allow_kill: bool):
        nonlocal used
        k = _kill_reg(text) if allow_kill else None
        first = True
        for r, w in _regs_in(text):
            used |= 1 << r
            if w:
                wr[i] |= 1 << r
            if first and r == k:
                first = False
                continue        # the assignment target itself
            first = False
            use[i] |= 1 << r
        if k is not None and not (use[i] >> k & 1):
            kill[i] |= 1 << k

    try:
        for i, raw in enumerate(body):
            code = _strip_comments(raw)
            lm = LABEL_RE.match(code)
            if lm:
                if lm.group(1) in labels:
                    raise Skip('duplicate label')
                labels[lm.group(1)] = i
                if code[lm.end():].strip() not in ('', ';'):
                    raise Skip('code on a label line')
                kind[i] = LABEL
                continue
            if 'rl_' in code or 'PPU_RL_' in code:
                raise Skip('name clash')
            has_ret = re.search(r'\breturn\b', code) is not None
            has_goto = 'goto' in code
            if TAIL_RE.match(raw):
                kind[i] = TAIL
                term[i] = True
                continue
            cm = CONDRET_RE.match(raw)
            if cm and not _has_foreign_ctx(cm.group(2)) and 'goto' not in cm.group(2) \
                    and 'return' not in cm.group(2) \
                    and cm.group(2).count('(') == cm.group(2).count(')'):
                kind[i] = CONDRET
                scan(i, cm.group(2), False)
                continue
            sm = SWITCH_RE.match(raw)
            if sm:
                if _SW_ARM.sub('', sm.group(2)).strip():
                    raise Skip('unknown switch arm')
                kind[i] = SWITCH
                term[i] = True
                targets[i] = [g.group(1) for g in GOTO_RE.finditer(code)]
                continue
            if _has_foreign_ctx(code) or has_ret:
                if has_goto:
                    raise Skip('goto on a sync line')
                kind[i] = SYNC
                continue
            if has_goto:
                gm = GOTO_LINE_RE.match(raw)
                if not gm or (gm.group(1) is not None and 'goto' in gm.group(1)):
                    raise Skip('unknown goto line')
                targets[i] = [gm.group(2)]
                term[i] = gm.group(1) is None
                scan(i, gm.group(1) or '', False)
                continue
            scan(i, code, True)
        for i in range(n):
            for t in targets[i]:
                if t not in labels:
                    raise Skip('goto to unknown label')
    except (Skip, ValueError) as e:
        return skipped(str(e))
    last = n - 1
    while last >= 0 and not _strip_comments(body[last]).strip(' ;'):
        last -= 1
    if last >= 0 and not term[last] and not (kind[last] == SYNC and re.search(r'\breturn\b', _strip_comments(body[last]))):
        return skipped('control can fall off the end')
    has_vm_src = vm_snap and any(VM_RE.search(l) or VMRAW_RE.search(l) for l in body)
    if not used and not has_vm_src:
        return None

    # edges into each label: (source line, is_fallthrough)
    preds: list[list[int]] = [[] for _ in range(n)]
    for i in range(n):
        for t in targets[i]:
            preds[labels[t]].append(i)

    # ---- liveness (backward, may): locals possibly read before the next sync.
    # Only steers where loads are placed; it cannot make the output wrong.
    live_in = [0] * n
    changed = True
    while changed:
        changed = False
        for i in range(n - 1, -1, -1):
            k = kind[i]
            if k in (SYNC, TAIL):
                v = 0
            else:
                out_ = 0
                if not term[i] and i + 1 < n:
                    out_ |= live_in[i + 1]
                for t in targets[i]:
                    out_ |= live_in[labels[t]]
                v = out_ if k in (SWITCH, LABEL) else ((out_ & ~kill[i]) | use[i])
            if v != live_in[i]:
                live_in[i] = v
                changed = True

    # ---- need (backward, may): registers whose value may still be observed -- read,
    # or written back at a sync/return -- before the function assigns them outright.
    # A register dirty on an edge into a label where it is not needed is simply
    # dropped there (dirty_only): no path from the label can see the stale context copy.
    ALL = (1 << NREG) - 1
    need_in = [0] * n
    changed = dirty_only
    while changed:
        changed = False
        for i in range(n - 1, -1, -1):
            k = kind[i]
            if k in (SYNC, TAIL, SWITCH, CONDRET):
                v = ALL
            else:
                out_ = 0
                if not term[i] and i + 1 < n:
                    out_ |= need_in[i + 1]
                for t in targets[i]:
                    out_ |= need_in[labels[t]]
                v = out_ if k == LABEL else ((out_ & ~kill[i]) | use[i])
            if v != need_in[i]:
                need_in[i] = v
                changed = True

    # ---- V / D (forward). in_v/in_d: before the line; out_*: after it.
    in_v = [0] * n
    in_d = [0] * n
    out_v = [0] * n
    out_d = [0] * n
    seen = [False] * n          # line reached by the analysis so far

    def transfer(i: int):
        k = kind[i]
        v, d = in_v[i], in_d[i]
        if k in (NORMAL, CONDRET):
            d |= wr[i] | kill[i]
            v = d if dirty_only else (v | use[i] | wr[i] | kill[i])
        elif k == SYNC:
            v, d = 0, 0
        elif k == SWITCH:
            d = 0                # written back before the switch; locals stay valid
        return v, d

    changed = True
    rounds = 0
    while changed:
        changed = False
        rounds += 1
        for i in range(n):
            if kind[i] == LABEL:
                ev = ed = 0
                any_edge = False
                srcs = list(preds[i])
                if i > 0 and not term[i - 1]:
                    srcs.append(i - 1)
                for sidx in srcs:
                    if not seen[sidx]:
                        continue
                    any_edge = True
                    ev |= out_v[sidx]
                    ed |= out_d[sidx]
                if i == 0:
                    any_edge = True      # the function entry
                if not any_edge:
                    continue
                if dirty_only:
                    v = d = ed & live_in[i]
                else:
                    v = ed | (ev & live_in[i])
                    d = ed
            elif i == 0:
                v = d = 0
            else:
                if term[i - 1] or not seen[i - 1]:
                    if term[i - 1]:
                        v = d = 0          # unreachable (no label): analyse from scratch
                    else:
                        continue
                else:
                    v, d = out_v[i - 1], out_d[i - 1]
            if not seen[i] or v != in_v[i] or d != in_d[i]:
                seen[i] = True
                in_v[i] |= v
                in_d[i] |= d
                ov, od = transfer(i)
                if ov != out_v[i] or od != out_d[i] or True:
                    out_v[i], out_d[i] = ov, od
                changed = True

    regs = [r for r in range(NREG) if used >> r & 1]

    def flush(mask: int) -> str:
        return ''.join(f'{_field(r)} = {_local(r)}; ' for r in regs if mask >> r & 1)

    def load(mask: int) -> str:
        return ''.join(f'{_local(r)} = {_field(r)}; ' for r in regs if mask >> r & 1)

    def edge_fix(src: int, lab: int) -> str:
        # what the edge must do so that the label's state holds: write back what is
        # dirty here but not kept there (dirty_only), load what is kept there but not held here
        return flush(out_d[src] & ~in_d[lab] & need_in[lab]) + load(in_v[lab] & ~out_v[src])

    out = []
    nsync = 0
    has_vm = False

    def vm(t: str) -> str:
        nonlocal has_vm
        if not vm_snap:
            return t
        t2 = _vm(t)
        has_vm = has_vm or t2 != t
        return t2

    mm_refresh = ' if (__builtin_expect(!rl_mm.lim, 0)) rl_mm = ppu_mm_take();' if has_vm_src else ''
    for i, raw in enumerate(body):
        k = kind[i]
        ind = raw[:len(raw) - len(raw.lstrip())]
        if not seen[i] and k != LABEL:
            # never reached by the analysis (dead code after a return): treat as entry state
            in_v[i] = in_d[i] = 0
        if k == LABEL:
            if i == 0:
                fx = load(in_v[0])       # the function entry is an edge too: nothing valid on it
            elif not term[i - 1] and seen[i - 1]:
                fx = edge_fix(i - 1, i)
            else:
                fx = ''
            if fx:
                out.append('        ' + fx.rstrip())
            out.append(raw)
        elif k == NORMAL:
            pre = load(use[i] & ~in_v[i])
            if targets[i]:
                gm = GOTO_LINE_RE.match(raw)
                fx = edge_fix(i, labels[gm.group(2)])
                go = f'{{ {fx}goto {gm.group(2)}; }}' if fx else f'goto {gm.group(2)};'
                if gm.group(1) is None:
                    out.append(f'{ind}{pre}{go}')
                else:
                    out.append(f'{ind}{pre}if ({vm(_subst(gm.group(1)))}) {go}')
            else:
                out.append(f'{ind}{pre}{vm(_subst(raw.strip()))}')
        elif k == TAIL:
            out.append(f'{ind}{flush(in_d[i])}{raw.strip()}')
        elif k == CONDRET:
            m = CONDRET_RE.match(raw)
            pre = load(use[i] & ~in_v[i])
            f = flush(in_d[i] | wr[i])
            out.append(f'{ind}{pre}if ({vm(_subst(m.group(2)))}) {{ {f}{m.group(3)} }}{m.group(4)}')
        elif k == SWITCH:
            def fix_goto(g, _i=i):
                fx = edge_fix(_i, labels[g.group(1)])
                return f'{{ {fx}goto {g.group(1)}; }}' if fx else g.group(0)
            out.append(f'{ind}{flush(in_d[i])}{GOTO_RE.sub(fix_goto, raw.strip())}')
        else:  # SYNC
            nsync += 1
            out.append(f'{ind}{flush(in_d[i])}{raw.strip()}{mm_refresh}')
    decl = '    ' + ' '.join(f'{_ctype(r)} {_local(r)};' for r in regs)
    if has_vm_src:
        decl += ' ppu_mm rl_mm = ppu_mm_take();'
    if stats is not None:
        stats['done'] = stats.get('done', 0) + 1
        stats['sync'] = stats.get('sync', 0) + nsync
    return [], [decl] + out, []


def transform_text(lines: list[str], only=None, skip=None, stats=None, vm_snap=False, dirty_only=False) -> list[str]:
    """Rewrite every lifted function in a generated source file (list of lines, no newlines)."""
    out = []
    i, n = 0, len(lines)
    while i < n:
        m = FUNC_RE.match(lines[i])
        if not m:
            out.append(lines[i])
            i += 1
            continue
        j = i + 1
        while j < n and lines[j] != '}':
            j += 1
        if j >= n:
            out.extend(lines[i:])
            break
        name = m.group(1)
        res = None
        if (only is None or name in only) and not (skip and name in skip):
            res = transform_function(name, lines[i + 1:j], stats, vm_snap, dirty_only)
        if res is None:
            out.extend(lines[i:j + 1])
        else:
            pre, body, post = res
            out.extend(pre)
            out.append(lines[i])
            out.extend(body)
            out.append('}')
            out.extend(post)
        i = j + 1
    return out


def main() -> None:
    import argparse
    import glob
    import os
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('input', nargs='?')
    ap.add_argument('-o', '--output')
    ap.add_argument('--dir')
    ap.add_argument('--out')
    ap.add_argument('--glob', default='*_recomp*.*')
    ap.add_argument('--only')
    ap.add_argument('--skip')
    ap.add_argument('--stats', action='store_true')
    ap.add_argument('--vm-snap', action='store_true',
                    help='guest accesses test a per-function snapshot (needs the helper block in the header)')
    ap.add_argument('--mirror', action='store_true',
                    help='with --dir: also copy the files the glob does not match, so OUT_DIR can stand in for IN_DIR')
    ap.add_argument('--if-stale', action='store_true',
                    help='with --dir: do nothing when OUT_DIR was made from these inputs by this tool and mode')
    ap.add_argument('--mode', choices=('dirty', 'full', 'none'), default='dirty',
                    help='dirty (default): locals hold only registers written since the last sync; '
                         'full: every register the function touches (the inFAMOUS 2 / Resistance form); '
                         'none: sources unchanged, header blocks only')
    ap.add_argument('--no-locals', action='store_true',
                    help='only patch headers/preambles (tramp_fn switch, helper block)')
    a = ap.parse_args()

    def names(v):
        if not v:
            return None
        if os.path.exists(v):
            return set(open(v).read().split())
        return set(v.split(','))
    only, skip = names(a.only), names(a.skip)
    jobs = []
    stamp = stamp_path = None
    if a.dir:
        if not a.out or os.path.realpath(a.out) == os.path.realpath(a.dir):
            ap.error('--dir needs a different --out (the lifter output is never rewritten in place)')
        os.makedirs(a.out, exist_ok=True)
        matched = sorted(glob.glob(os.path.join(a.dir, a.glob)))
        others = sorted(f for f in glob.glob(os.path.join(a.dir, '*'))
                        if os.path.isfile(f) and f not in matched) if a.mirror else []
        import hashlib
        h = hashlib.sha256()
        with open(os.path.abspath(__file__), 'rb') as fh:
            h.update(fh.read())
        h.update(repr((a.mode, a.vm_snap, a.no_locals, a.glob, a.mirror, sorted(only or ()), sorted(skip or ()))).encode())
        for f in matched + others:
            st = os.stat(f)
            h.update(repr((os.path.basename(f), st.st_size, st.st_mtime_ns)).encode())
        stamp = h.hexdigest()
        stamp_path = os.path.join(a.out, '.reglocals.stamp')
        if a.if_stale and os.path.exists(stamp_path) and open(stamp_path).read().strip() == stamp \
                and all(os.path.exists(os.path.join(a.out, os.path.basename(f))) for f in matched + others):
            sys.stderr.write(f'[reg-locals] {a.out} is up to date\n')
            return
        if os.path.exists(stamp_path):
            os.remove(stamp_path)       # a half-written tree must not look finished
        import shutil
        for f in others:
            shutil.copyfile(f, os.path.join(a.out, os.path.basename(f)))
        for f in matched:
            jobs.append((f, os.path.join(a.out, os.path.basename(f))))
    else:
        jobs.append((a.input, a.output))
    stats: dict = {}
    snap_ok = True
    if a.vm_snap:
        hdrs = [j[0] for j in jobs if j[0].endswith('.h')]
        if not hdrs and a.input:
            hdrs = glob.glob(os.path.join(os.path.dirname(os.path.abspath(a.input)), '*_recomp.h'))
        for h in hdrs:
            with open(h, encoding='utf-8', errors='surrogateescape') as fh:
                if not header_can_snap(fh.read()):
                    snap_ok = False
                    sys.stderr.write(f'[reg-locals] {h}: no inline store accessors, --vm-snap is off for this module\n')
    for src, dst in jobs:
        with open(src, encoding='utf-8', errors='surrogateescape') as fh:
            lines = fh.read().split('\n')
        if src.endswith('.h'):
            text = patch_header_inf1('\n'.join(lines))
        else:
            res = lines if (a.no_locals or a.mode == 'none') else transform_text(lines, only, skip, stats, a.vm_snap and snap_ok, a.mode == 'dirty')
            text = patch_preamble('\n'.join(res))
        if dst:
            with open(dst, 'w', encoding='utf-8', errors='surrogateescape') as fh:
                fh.write(text)
        else:
            sys.stdout.write(text)
    if stamp_path:
        with open(stamp_path, 'w') as fh:
            fh.write(stamp + '\n')
    if a.stats:
        sys.stderr.write(f"[reg-locals] functions rewritten {stats.get('done', 0)}, "
                         f"left alone {stats.get('skipped', 0)}, sync points {stats.get('sync', 0)}\n")
        for why, fl in sorted(stats.get('skip_reasons', {}).items()):
            sys.stderr.write(f"[reg-locals]   {why}: {len(fl)} ({', '.join(fl[:6])}{'...' if len(fl) > 6 else ''})\n")


if __name__ == '__main__':
    main()
