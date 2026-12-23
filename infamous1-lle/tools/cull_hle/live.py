#!/usr/bin/env python3
"""Liveness of SPU registers over the lifted C of one image (spu_recomp.c).
Whole-image, context-insensitive: a call flows into the callee, a return flows to
every return site of the functions the returning block belongs to.
usage: live.py spu_recomp.c ADDR... [--ind-uses 0,1,3-10]   ADDR = return address to report (hex)"""
import re, sys
src = open(sys.argv[1]).read()
args = [a for a in sys.argv[2:] if not a.startswith('--')]
ind_uses = set([0, 1] + list(range(3, 11)))
for a in sys.argv[2:]:
    if a.startswith('--ind-uses='):
        ind_uses = set()
        for p in a.split('=')[1].split(','):
            lo, _, hi = p.partition('-'); ind_uses |= set(range(int(lo), int(hi or lo) + 1))
ALL = frozenset(range(128)); srcs=set()
EXT = ALL if '--ext-all' in sys.argv else frozenset([0,1,3] + list(range(80,128)))
G = re.compile(r'ctx->gpr\[(\d+)\]')
parts = re.split(r'\nvoid \w+_spu_func_([0-9A-F]{8})\(spu_context\* ctx\) \{\n', src)
blocks = {}                      # addr -> list of stmts
for name, body in zip(parts[1::2], parts[2::2]):
    body = body[:body.index('\n}\n')] if '\n}\n' in body else body
    blocks[int(name, 16)] = [l.strip() for l in body.split('\n') if l.strip()]
# nodes: (block, idx). build stmt info
class S: pass
nodes = {}
unknown = []
for b, lines in blocks.items():
    for i, l in enumerate(lines):
        s = S(); s.text = l; s.defs = set(); s.uses = set(); s.succ = []; s.kind = 'plain'; s.fall = True
        nodes[(b, i)] = s
        if l.startswith('if (') and 'region_hook' in l: s.kind = 'nopx'; continue
        if l == 'SPU_LSDBG_LOCALS': s.kind = 'nopx'; continue
        if l.startswith('/*') or re.match(r'loc_[0-9A-F]+:$', l): s.kind = 'nopx'; continue
        m = re.match(r'ctx->gpr\[(\d+)\] = (.*)$', l)
        if m and 'spu_link(' not in l:
            s.defs = {int(m.group(1))}; s.uses = set(map(int, G.findall(m.group(2))))
            if 'spu_rdch' in l or 'spu_rchcnt' in l: pass
            continue
        mb = re.match(r'ctx->gpr\[(\d+)\] = spu_link\(0x[0-9A-F]+\); \{ SPU_DIRECT\(ctx, 0x([0-9A-F]+)', l)
        if mb:   # brsl to the next instruction: the pc in a register
            s.defs = {int(mb.group(1))}; s.succ = [int(mb.group(2), 16)]; s.kind = 'br'; s.fall = False; continue
        if 'spu_link(' in l:
            m2 = re.search(r'spu_link\(0x([0-9A-F]+)\)', l); s.ret = int(m2.group(1), 16)
            s.defs = {0}
            mc = re.search(r'_spu_func_([0-9A-F]{8})\(ctx\)', l)
            if mc: s.kind = 'call'; s.callee = int(mc.group(1), 16)
            else:
                s.kind = 'icall'; s.uses = set(map(int, G.findall(l.split('spu_link')[1]))) - set()
            continue
        if re.match(r'if \((.*)\) goto loc_([0-9A-F]{8});$', l): continue
        if l.startswith('if ('):
            cond = l[:l.index('{')]; s.uses = set(map(int, G.findall(cond)))
            rest = l[l.index('{'):]
            if 'SPU_DIRECT' in rest: s.succ.append(int(re.search(r'SPU_DIRECT\(ctx, 0x([0-9A-F]+)', rest).group(1), 16)); s.kind = 'cbr'
            elif 'SPU_RET' in rest: s.kind = 'cret'
            else: unknown.append(l)
            if ' goto ' in l: unknown.append(l)
            continue
        m = re.match(r'if \((.*)\) goto loc_([0-9A-F]+);', l)
        if l.startswith('{ SPU_DIRECT'):
            s.succ.append(int(re.search(r'0x([0-9A-F]+)', l).group(1), 16)); s.kind = 'br'; s.fall = False; continue
        if l.startswith('goto loc_'):
            s.kind = 'goto'; s.target = int(l[9:17], 16); s.fall = False; continue
        if l.startswith('SPU_RET') or re.match(r'ctx->int_enable = [01]; SPU_RET', l): s.kind = 'ret'; s.fall = False; continue
        if l.startswith('spu_ls_write128') or l.startswith('spu_wrch'):
            s.uses = set(map(int, G.findall(l))); continue
        if 'g_spu_trampoline_fn = spu_indirect_branch; return;' in l:
            s.kind = 'ibr'; s.fall = False; s.uses = set(map(int, G.findall(l))); continue
        if 'spu_stop(ctx)' in l or 'spu_halt' in l: s.kind = 'stop'; s.fall = False; continue
        unknown.append(l)
# 'if (...) goto loc' form
for k, s in nodes.items():
    m = re.match(r'if \((.*)\) goto loc_([0-9A-F]{8});$', s.text)
    if m: s.kind = 'cgoto'; s.uses = set(map(int, G.findall(m.group(1)))); s.target = int(m.group(2), 16); s.succ = []
unknown = [u for u in unknown if not re.match(r'if \((.*)\) goto loc_([0-9A-F]{8});$', u)]
if unknown:
    print('UNPARSED:', len(unknown)); [print('  ', u[:200]) for u in unknown[:20]]
lab = {}
for b, lines in blocks.items():
    for i, l in enumerate(lines):
        m = re.match(r'loc_([0-9A-F]+):$', l)
        if m: lab[int(m.group(1), 16)] = (b, i)
# known-target indirect branch: previous stmt 'ctx->gpr[2] = spu_ila(0xX)'
for (b, i), s in nodes.items():
    if s.kind == 'ibr':
        p = nodes.get((b, i - 1))
        pr = re.search(r'ctx->pc = ctx->gpr\[(\d+)\]', s.text).group(1)
        m = p and re.match(r'ctx->gpr\[' + pr + r'\] = spu_ila\(0x([0-9A-F]+)\);', p.text)
        s.itarget = int(m.group(1), 16) if m and int(m.group(1), 16) in blocks else None
        s.itargets = [s.itarget] if s.itarget is not None else None
        if b == 0x4D70: s.itargets = [0x5310,0x5334,0x53b4,0x5460,0x548c,0x5088,0x5040,0x5870,0x4dd8,0x5a58,0x55b0,0x593c,0x51f0,0x51a8]
        if p and re.match(r'ctx->gpr\[2\] = spu_ai\(ctx->gpr\[2\], 8\);', p.text) and (b + 8) in blocks: s.itargets = [b + 8]
# function membership: entries = call targets; blocks reachable w/o calls
entries = {s.callee for s in nodes.values() if s.kind == 'call'}
def intra_succ_blocks(b):
    out = set()
    for i in range(len(blocks[b])):
        s = nodes[(b, i)]
        out |= set(s.succ)
        if s.kind == 'ibr' and s.itargets: out |= set(s.itargets)
    return out
member = {}                      # block -> set(entries)
for e in entries:
    seen = set(); st = [e]
    while st:
        b = st.pop()
        if b in seen or b not in blocks: continue
        seen.add(b); st += list(intra_succ_blocks(b))
    for b in seen: member.setdefault(b, set()).add(e)
retsites = {}                    # entry -> list of nodes after call
for (b, i), s in nodes.items():
    if s.kind == 'call': retsites.setdefault(s.callee, []).append((b, i + 1))
live_in = {k: frozenset() for k in nodes}
def entry_live(b): return live_in.get((b, 0), ALL) if b in blocks else ALL
changed = True
it = 0
while changed:
    changed = False; it += 1
    for k in nodes:
        b, i = k; s = nodes[k]
        out = set()
        if s.kind in ('plain', 'nopx', 'cbr', 'cret', 'cgoto', 'icall') and s.fall:
            out |= live_in.get((b, i + 1), ALL if i + 1 >= len(blocks[b]) else frozenset())
        for t in s.succ: out |= entry_live(t)
        if s.kind in ('goto', 'cgoto'): out |= live_in[lab[s.target]]
        if s.kind in ('ret', 'cret'):
            ents = member.get(b)
            if not ents: out |= EXT; srcs.add(('extret', b))
            else:
                for e in ents:
                    for r in retsites[e]: out |= live_in.get(r, ALL)
        if s.kind == 'ibr':
            if s.itargets:
                for t in s.itargets: out |= entry_live(t)
            else: out |= EXT; srcs.add(('ibr', hex(b), s.text[:60]))
        if s.kind == 'stop': out |= set()
        if s.kind == 'call':
            # r0 is defined by the link, then the callee runs
            new = (set(entry_live(s.callee)) - {0})
        elif s.kind == 'icall':
            new = ((out | ind_uses) - {0}) | s.uses
        else:
            new = (out - s.defs) | s.uses
        new = frozenset(new)
        if new != live_in[k]: live_in[k] = new; changed = True
def fmt(s):
    s = sorted(s); out = []; i = 0
    while i < len(s):
        j = i
        while j + 1 < len(s) and s[j + 1] == s[j] + 1: j += 1
        out.append(str(s[i]) if i == j else f"{s[i]}-{s[j]}"); i = j + 1
    return ','.join(out)
want = [int(a, 16) for a in args]
for (b, i), s in sorted(nodes.items()):
    if s.kind in ('call', 'icall') and s.ret in want:
        print(f"after return to 0x{s.ret:05X} (call in block {b:05X}): live = {fmt(live_in.get((b, i + 1), ALL))}")
        print(f"    volatile live (2,4-79): {fmt(set(live_in.get((b, i + 1), ALL)) & (set(range(4, 80)) | {2}))}")
[print('  src', x) for x in sorted(srcs, key=str)]
print('iterations', it, 'blocks', len(blocks), 'entries', len(entries))
# --why=RET:REG : a path from the return site to a use
for a in sys.argv:
    if a.startswith('--why='):
        ra, rg = a[6:].split(':'); ra = int(ra, 16); rg = int(rg)
        start = [(b, i + 1) for (b, i), s in nodes.items() if s.kind in ('call', 'icall') and s.ret == ra][0]
        seen = {start: None}; q = [start]; found = None
        def succs(k):
            b, i = k; s = nodes[k]; out = []
            if s.fall and (b, i + 1) in nodes: out.append((b, i + 1))
            for t in s.succ: out.append((t, 0))
            if s.kind in ('goto', 'cgoto'): out.append(lab[s.target])
            if s.kind == 'ibr' and s.itargets: out += [(t, 0) for t in s.itargets]
            if s.kind == 'call': out.append((s.callee, 0))
            if s.kind in ('ret', 'cret'):
                for e in member.get(b, ()): out += retsites[e]
            return out
        while q:
            k = q.pop(0); s = nodes[k]
            uses = s.uses if s.kind != 'icall' else (s.uses | ind_uses)
            if rg in uses: found = k; break
            if rg in s.defs and s.kind != 'call': continue
            for n in succs(k):
                if n in nodes and n not in seen and rg in live_in[n] or (n in nodes and n not in seen and rg in (nodes[n].uses | (ind_uses if nodes[n].kind == 'icall' else set()))): seen[n] = k; q.append(n)
        path = []; k = found
        while k is not None: path.append(k); k = seen[k]
        for k in path[::-1][-14:]: print(f"   {k[0]:05X}+{k[1]:<3} {nodes[k].kind:6} {nodes[k].text[:150]}")
