#!/usr/bin/env python3
"""reduce.py <spu_regions.c> <out.c> ADDR...: the regions' file with only the region functions at ADDR (hex) and
their hooks, for the host tests (the whole file takes minutes to compile). The switches that jump to another region
lose the cases of the functions that are gone: such a jump takes "default:", a pending transfer, as a jump to any
address that is not a region does."""
import re, sys
src, out, keep = sys.argv[1], sys.argv[2], {int(a, 16) for a in sys.argv[3:]}
fn = re.compile(r'^static uint32_t \w+_region_([0-9A-F]{5})(_lifted)?\(spu_context\* ctx, uint8_t\* ls, uint32_t csr\)$')
hook = re.compile(r'^int \w+_region_hook_([0-9A-F]{5})\(spu_context\* ctx\) \{$')
case = re.compile(r'^\s+case 0x[0-9A-F]{5}: .*_region_([0-9A-F]{5})\(ctx, ls, csr\)')
res, skip = [], False
for line in open(src):
    s = line.rstrip('\n')
    if skip:
        if s == '}': skip = False
        continue
    m = fn.match(s) or hook.match(s)
    if m and int(m.group(1), 16) not in keep:
        skip = True
        continue
    m = case.match(s)
    if m and int(m.group(1), 16) not in keep:
        continue
    res.append(line)
open(out, 'w').write(''.join(res))
