#!/opt/homebrew/bin/python3.14
"""memstat.py <objdump -d of one function>...  instruction / memory-access mix (AArch64)."""
import re, sys, collections
for f in sys.argv[1:]:
    c = collections.Counter(); n = 0; ctx = None
    L = [l for l in open(f) if re.match(r'\s+[0-9a-f]+:\s', l)]
    for l in L[:60]:
        m = re.search(r'mov\s+(x\d+), x0\s*$', l)
        if m: ctx = m.group(1); break
    for l in L:
        p = l.split(None, 2); op = p[1]; args = p[2] if len(p) > 2 else ''
        n += 1
        ld = op.startswith('ld'); st = op.startswith('st')
        if ld or st:
            base = re.search(r'\[(\w+)', args); b = base.group(1) if base else '?'
            k = 'ctx' if b == ctx else 'stack' if b in ('sp', 'x29') else 'other'
            c[('ld_' if ld else 'st_') + k] += 2 if op in ('ldp', 'stp') else 1
        if op == 'adrp': c['adrp'] += 1
        if op == 'bl': c['bl'] += 1
        if op == 'mov': c['mov'] += 1
    print(f, 'ctx=%s insns=%d' % (ctx, n), ' '.join(f'{k}={v}' for k, v in sorted(c.items())))
