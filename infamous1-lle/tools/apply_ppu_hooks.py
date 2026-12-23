#!/usr/bin/env python3
"""Put the port's PPU hook calls into an existing lift, in place.

A fresh lift gets them from the lifter (tools/rebuild.py passes
`ppu_lifter.py --call-before`, PPU_CALL_BEFORE). This does the same edit to
the lifted sources that are already there, so a hook does not need the few
minutes of a re-lift and the full recompile behind it: only the chunks that
hold a copy of the code change. The inserted statement is byte for byte the
one the lifter writes; the declaration goes to the top of that chunk instead
of ppu_recomp.h, which every chunk includes.

    apply_ppu_hooks.py [--dir recompiled]            apply (idempotent)
    apply_ppu_hooks.py --check                        say what is there, change nothing
    apply_ppu_hooks.py --revert                       take the calls out again

Exit status: 0 done / already as asked, 1 a site was not found as expected
(nothing at all is written in that case).

A hook is `void name(void)` with C linkage, defined by the port. It gets no
context on purpose: tools/ppu_reg_locals.py keeps guest registers in C locals
across any line that does not name `ctx`, so a hook must not depend on them.
"""
from __future__ import annotations
import argparse
import glob
import os
import re
import sys

# name, guest address the call goes ahead of, lifted function, and the two
# lifted lines it goes between (the instruction before and the one at addr).
HOOKS = [
    {
        # anim_wait.c: the scene update's scan loop, restart path
        #   0x00288150  bge  cr7, 0x00288230   (nothing pending: leave)
        #   0x00288154  mr   r29, r28           (lo = min_pending)
        'name': 'inf1_anim_scan_wait',
        'addr': 0x00288154,
        'func': 'func_00287B60',
        'prev': 'if ((!((ctx->cr >> 3) & 1))) goto loc_00288230;',
        'at': 'ctx->gpr[29] = ctx->gpr[28] | ctx->gpr[28];',
    },
]

INCLUDE_RE = re.compile(r'^#include "ppu_recomp\.h"[^\n]*\n', re.M)


def call_line(h: dict) -> str:
    return f"        {h['name']}(); /* --call-before 0x{h['addr']:08X} */\n"


def decl_line(h: dict, cpp: bool = True) -> str:
    return f'{"extern \"C\" " if cpp else ""}void {h["name"]}(void); /* tools/apply_ppu_hooks.py */\n'


def edit(text: str, h: dict, revert: bool, header_declares: bool, cpp: bool = True):
    """-> (new text, sites without the call, sites with it). The site is named
    by the label in `prev`, which carries its guest address, so it is the same
    instruction pair in every function that holds a copy of this code (the
    lifter also emits a function for an entry point in the middle of another:
    func_00287B50 repeats func_00287B60's body)."""
    call = call_line(h)
    plain = f"        {h['prev']}\n        {h['at']}\n"
    hooked = f"        {h['prev']}\n{call}        {h['at']}\n"
    n_plain, n_hooked = text.count(plain), text.count(hooked)
    if text.count(call) != n_hooked:
        raise ValueError(f"a call to {h['name']} is there but not at 0x{h['addr']:08X}")
    decl = decl_line(h, cpp)
    if revert:
        return text.replace(hooked, plain).replace(decl, ''), n_plain, n_hooked
    if not n_plain and not n_hooked:
        return text, 0, 0
    text = text.replace(plain, hooked)
    if not header_declares and decl not in text:
        m = INCLUDE_RE.search(text)
        if not m:
            raise ValueError('no #include "ppu_recomp.h" to put the declaration after')
        text = text[:m.end()] + decl + text[m.end():]
    return text, n_plain, n_hooked


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    here = os.path.dirname(os.path.abspath(__file__))
    ap.add_argument('--dir', default=os.path.join(here, '..', 'recompiled'), help='the lifted sources (default: ../recompiled)')
    ap.add_argument('--check', action='store_true', help='report only')
    ap.add_argument('--revert', action='store_true', help='remove the calls')
    args = ap.parse_args()

    header = os.path.join(args.dir, 'ppu_recomp.h')
    try:
        with open(header) as f:
            header_text = f.read()
    except OSError as e:
        print(f'apply_ppu_hooks: {e}', file=sys.stderr)
        return 1
    chunks = sorted(glob.glob(os.path.join(args.dir, 'ppu_recomp*.c*')))
    texts = {}
    for path in chunks:
        with open(path) as f:
            texts[path] = f.read()
    out = dict(texts)
    rc = 0
    for h in HOOKS:
        header_declares = re.search(r'^void ' + re.escape(h['name']) + r'\(void\);', header_text, re.M) is not None
        sites = 0
        for path in chunks:
            try:
                new, n_plain, n_hooked = edit(out[path], h, args.revert, header_declares, not path.endswith('.c'))
            except ValueError as e:
                print(f'apply_ppu_hooks: {os.path.basename(path)}: {e}', file=sys.stderr)
                rc = 1
                continue
            if not n_plain and not n_hooked:
                continue
            sites += n_plain + n_hooked
            name = os.path.basename(path)
            where = f"{h['name']} @ 0x{h['addr']:08X}, {name}"
            if args.check:
                print(f"{where}: {n_hooked} of {n_plain + n_hooked} site(s) call it")
                continue
            out[path] = new
            if args.revert:
                print(f"{where}: {'removed from ' + str(n_hooked) + ' site(s)' if n_hooked else 'was not there'}")
            else:
                print(f"{where}: {'added at ' + str(n_plain) + ' site(s)' if n_plain else 'already there'}"
                      f"{', ' + str(n_hooked) + ' already had it' if n_plain and n_hooked else ''}")
        if not sites:
            print(f"apply_ppu_hooks: no site for {h['name']} (0x{h['addr']:08X}, {h['func']}) in {args.dir}", file=sys.stderr)
            rc = 1
    if rc or args.check:
        return rc
    for path in chunks:
        if out[path] != texts[path]:
            tmp = path + '.hooks.tmp'
            with open(tmp, 'w') as f:
                f.write(out[path])
            os.replace(tmp, path)
    return 0


if __name__ == '__main__':
    sys.exit(main())
