#!/usr/bin/env python3
"""lift_relocmods.py EBOOT.elf [--out spu] [--first-image-id 300]

The SPU job code inFAMOUS runs in Empire City. The EBOOT carries ~30 position-
independent blobs (4 x ila, then `44012850 32000080 44012850 32xxxx80`) that the
SPURS kernel streams to a different local-store address on every run -- 0x4C00,
0x6400, 0x1A400, 0x1DC00, ... -- and enters there. A fixed-address lift can never
match them, so all of them ran on the SPU interpreter: ~11-14 fps in the open
world and audio rendered at a third of real time.

Each blob is wrapped as an SPU ELF at LS 0, lifted with the toolkit's SPU lifter
in --relocatable mode (every address derived from the code's own position adds
spu_context.code_base), and <out>/relocmods_register.c registers it with
spu_overlay_register_region_reloc at its guest address: the GET that loads it
makes the lift resident wherever it landed, and dispatch resolves pc - lsa.

inFAMOUS (1) lays its blobs out differently (--layout inf1, the default when
the inFAMOUS 2 signature is absent): position-independent modules whose main
code comes first and whose three entry stubs (96, 56 and 72 bytes:
`24FFC0D0 24FF80FE 24FF0081 24004080 1CF00081`, each reading its own address
with `brsl $126, .+4`) sit after it, 0x1C0 to 0x4018 bytes in. The region is
the whole module, from link address 0 (found from the stub's `ila $2`) to the
next module. A recursive SPU job (jobmod_6cbbde2f1bfc, LS 0xA638) calls the stubs
through function pointers wherever the blob landed (0x18CC0, 0x23310, 0x34D78,
...), so every call ran on the interpreter: ~45% of each SPU thread on the
Android tablet, with the main PPU thread spinning until the jobs finished.
The stubs are registered as entries at their offset in the module.
"""
import argparse, os, re, struct, subprocess, sys

here = os.path.dirname(os.path.abspath(__file__))
toolkit = os.environ.get('PS3RECOMP', os.path.join(here, '..', '..', 'ps3recomp-fork'))
sys.path.insert(0, os.path.join(toolkit, 'tools'))
import lift_jobmods as lj          # noqa: E402  (manual_link_targets, switch_table_targets)
from wrap_spu_elf import wrap      # noqa: E402

SIG = bytes.fromhex('440128503200008044012850')
INC_RE = re.compile(r'#include "(?:\.\./)+runtime/spu/')


def find_blobs(d):
    """(file offset, span) of every blob: header at a 16-byte boundary, four
    ila/ilhu-class words, then the shared prologue. The span runs to the next
    blob (padding included: a GET of the shorter real length is still inside
    it), or to the first 256 zero bytes for the last one."""
    starts, i = [], d.find(SIG)
    while i != -1:
        s = i - 16
        if s >= 0 and s % 16 == 0 and all((struct.unpack_from('>I', d, s + 4 * k)[0] >> 24) in (0x42, 0x43)
                                          for k in range(4)):
            starts.append(s)
        i = d.find(SIG, i + 4)
    out = []
    for n, s in enumerate(starts):
        if n + 1 < len(starts):
            span = starts[n + 1] - s
        else:
            z = d.find(b'\x00' * 256, s)
            span = ((z if z > 0 else len(d)) - s + 15) & ~15
        out.append((s, min(span, 0x3C000)))
    return out


INF1_STUB = bytes.fromhex('24FFC0D024FF80FE24FF0081240040801CF00081')
INF1_STUB2 = bytes.fromhex('24FFC0FE24FF4081240040801CF40081')
INF1_PIC = bytes.fromhex('330000FE')   # brsl $126, 0: the stub reads its own address


def find_blobs_inf1(d):
    """(region file offset, span, entry offsets) of every inFAMOUS 1 blob: the
    three stubs at +0, +0x60, +0x98 from the first, each with the PIC idiom.
    The region starts at the first stub rounded down to 16 bytes and runs to
    the next region, or to the first 64 zero bytes after the last one."""
    starts, i = [], d.find(INF1_STUB)
    while i != -1:
        if (d[i + 0x60:i + 0x60 + len(INF1_STUB2)] == INF1_STUB2 and
                d[i + 0x98:i + 0x98 + len(INF1_STUB)] == INF1_STUB and
                INF1_PIC in d[i:i + 0x60] and INF1_PIC in d[i + 0x98:i + 0xE0]):
            starts.append(i)
        i = d.find(INF1_STUB, i + 4)
    # The stubs are the module's tail (init, main call, fini), not its start:
    # each one sets `ila $2, L` just before `brsl $126, .+4`, L being the link
    # address of the instruction after the brsl. Link address 0 -- the start of
    # the module, its main code -- is that instruction minus L, up to 0x4000
    # bytes before the first stub. A region cut at the stubs left the main
    # code out, and the stub's call into it (link 0x160 and the like) resolved
    # to nothing: the SPU looped in the dispatcher forever.
    def link0(st):
        seg = d[st:st + 0x40]
        j = seg.find(INF1_PIC)
        for k in range(j - 4, -1, -4):
            w = struct.unpack('>I', seg[k:k + 4])[0]
            if (w >> 25) == 0x21 and (w & 0x7F) == 2:          # ila $2, L
                return st + j + 4 - ((w >> 7) & 0x3FFFF)
        return st & ~15
    bases = [link0(st) for st in starts]
    out = []
    for n, st in enumerate(starts):
        s = bases[n]
        if s & 15 or s > st or st - s > 0x3C000:
            s = st & ~15
        if n + 1 < len(starts):
            end = min(bases[n + 1], starts[n + 1]) & ~15
        else:
            z = d.find(b'\x00' * 64, st)
            end = ((z if z > 0 else len(d)) + 15) & ~15
        off = st - s
        out.append((s, min(end - s, 0x3C000), (off, off + 0x60, off + 0x98)))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('eboot')
    ap.add_argument('--out', default=os.path.join(here, '..', 'spu'))
    ap.add_argument('--first-image-id', type=int, default=300)
    ap.add_argument('--va-offset', type=lambda x: int(x, 0), default=0x10000,
                    help='guest address = file offset + this (the first PT_LOAD)')
    ap.add_argument('--extra', default='',
                    help='comma-separated EA+offset pairs "0xEA:0xOFF" to add as entries '
                         '(interpreter entries seen inside a resident blob)')
    ap.add_argument('--layout', choices=('auto', 'inf1', 'inf2'), default='auto')
    a = ap.parse_args()

    d = open(a.eboot, 'rb').read()
    entries = {}
    blobs = find_blobs(d) if a.layout in ('auto', 'inf2') else []
    if not blobs and a.layout in ('auto', 'inf1'):
        blobs = []
        for s, span, ents in find_blobs_inf1(d):
            blobs.append((s, span))
            entries[s] = ents
    if not blobs:
        sys.exit('no relocatable job blobs found')
    extra = {}
    for tok in filter(None, (t.strip() for t in a.extra.split(','))):
        ea, off = (int(x, 0) for x in tok.split(':'))
        extra.setdefault(ea, set()).add(off)

    regs = []
    for n, (s, span) in enumerate(blobs):
        ea = s + a.va_offset
        raw = d[s:s + span]
        name = f'relocmod_{ea:08x}'
        prefix = name + '_'
        outsub = os.path.join(a.out, name)
        os.makedirs(outsub, exist_ok=True)
        tmp = os.path.join(a.out, f'_tmp_{name}.elf')
        with open(tmp, 'wb') as f:
            f.write(wrap(raw, base=0, entry=0))
        extras = {'0x0'}
        extras |= {hex(x) for x in lj.manual_link_targets(raw, base=0)}
        extras |= {hex(x) for x in lj.switch_table_targets(raw, base=0)}
        extras |= {hex(x) for x in extra.get(ea, ())}
        extras |= {hex(x) for x in entries.get(s, ())}
        cmd = [sys.executable, os.path.join(toolkit, 'tools', 'spu_lifter.py'), '--auto-functions', tmp,
               '--base', '0', '--relocatable', '--symbol-prefix', prefix, '-o', outsub,
               '--source-name', 'spu_recomp.c', '--header-name', 'spu_recomp.h',
               '--code-end', hex(span), '--extra-funcs', ','.join(sorted(extras, key=lambda x: int(x, 16)))]
        r = subprocess.run(cmd, capture_output=True, text=True)
        os.remove(tmp)
        if r.returncode != 0:
            sys.exit(f'{name}: lift failed\n{r.stderr[-3000:]}')
        for fn in ('spu_recomp.c', 'spu_recomp.h'):
            p = os.path.join(outsub, fn)
            t = open(p).read()
            open(p, 'w').write(INC_RE.sub('#include "', t))
        funcs = next((l.strip() for l in r.stdout.splitlines() if l.strip().endswith('function(s) lifted')), '?')
        img = a.first_image_id + n
        print(f'  {name}: file+0x{s:X} span 0x{span:X} -> image {img}, {funcs}')
        regs.append((name, prefix, ea, span, img, entries.get(s, ())))

    reg = os.path.join(a.out, 'relocmods_register.c')
    L = ['/* relocmods_register.c -- GENERATED by tools/lift_relocmods.py.',
         ' * Position-independent SPU job code streamed from the EBOOT to a different',
         ' * local-store address on every run. Lifted at LS 0 in --relocatable mode and',
         ' * registered as relocatable code regions at their guest addresses: the GET',
         ' * that loads one makes its lift resident wherever it landed. */',
         '#include <stdint.h>', '',
         'extern void spu_begin_image(int image_id);',
         'extern void spu_overlay_register_region_reloc(uint32_t content_ea, uint32_t span, int image_id);',
         'extern void spu_overlay_register_pic_entry(uint32_t content_ea, uint32_t span, int image_id, uint32_t off);']
    L += [f'extern void {p}spu_recomp_register(void);' for _, p, _, _, _, _ in regs]
    L += ['', '__attribute__((constructor)) static void infamous1_relocmods_register(void)', '{',
          '    /* PS3_RELOCMODS=0 leaves them to the interpreter (A/B comparisons). */',
          '    { extern char* getenv(const char*); const char* e = getenv("PS3_RELOCMODS");',
          '      if (e && e[0] == \'0\') return; }']
    for name, p, ea, span, img, ents in regs:
        L.append(f'    spu_begin_image({img}); {p}spu_recomp_register();')
        L.append(f'    spu_overlay_register_region_reloc(0x{ea:08X}u, 0x{span:X}u, {img});   /* {name} */')
        for off in ents:   # called through function pointers wherever the blob landed
            L.append(f'    spu_overlay_register_pic_entry(0x{ea:08X}u, 0x{span:X}u, {img}, 0x{off:X}u);')
    L += ['    spu_begin_image(0);', '}', '']
    open(reg, 'w').write('\n'.join(L))
    print(f'wrote {reg} ({len(regs)} modules)')


if __name__ == '__main__':
    main()
