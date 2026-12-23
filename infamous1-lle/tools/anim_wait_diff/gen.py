#!/usr/bin/env python3
"""gen.py <recompiled dir> <out dir>: cut func_00287B60's scan loop out of the
lift as two stand-alone functions, scan_A (as lifted) and scan_B (after
tools/apply_ppu_hooks.py), for main.cpp to run against each other.

The slice is the lifted text from the instruction after the call that fills
the done[] array (bl func_004A1EB0, returning to 0x0028811C) up to, not
including, loc_00288230 -- the whole loop, entered the way the game enters
it. Nothing in it is rewritten; a `return;` stands in for the code after it."""
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import apply_ppu_hooks as hooks

FIRST = '        ctx->lr = 0x0028811C; func_004A1EB0(ctx); DRAIN_TRAMPOLINE(ctx);\n'
LAST = 'loc_00288230:\n'


def main() -> int:
    src_dir, out_dir = sys.argv[1], sys.argv[2]
    for name in sorted(os.listdir(src_dir)):
        if not re.fullmatch(r'ppu_recomp_\d+\.c(pp)?', name):
            continue
        with open(os.path.join(src_dir, name)) as f:
            text = f.read()
        m = re.search(r'^void func_00287B60\(ppu_context\* (?:PPU_CTX_RESTRICT )?ctx\) \{\n', text, re.M)
        if m:
            break
    else:
        print('gen.py: func_00287B60 is in no chunk', file=sys.stderr)
        return 1
    h = hooks.HOOKS[0]
    if hooks.call_line(h) in text:   # a lift that already has the hook: test against the lift without it
        text, _, _ = hooks.edit(text, h, True, True)
    preamble = text[:re.search(r'^void func_[0-9A-F]{8}\(', text, re.M).start()]
    a = text.index(FIRST, m.end()) + len(FIRST)
    b = text.index(LAST, a)
    body = text[a:b]
    if 'func_' in body or 'return' in body:
        print('gen.py: the slice is not the loop alone', file=sys.stderr)
        return 1
    hooked, n_plain, _ = hooks.edit(body, h, False, True)
    if n_plain != 1 or hooked.count(hooks.call_line(h)) != 1:
        print('gen.py: the hook site is not in the slice exactly once', file=sys.stderr)
        return 1
    os.makedirs(out_dir, exist_ok=True)
    for tag, b_text in (('A', body), ('B', hooked)):
        with open(os.path.join(out_dir, f'scan_{tag}.cpp'), 'w') as f:
            f.write(preamble)
            f.write('extern "C" void inf1_anim_scan_wait(void);\n')
            f.write(f'extern "C" void scan_{tag}(ppu_context* PPU_CTX_RESTRICT ctx) {{\n    PPU_MM_SNAP\n')
            f.write(b_text)
            f.write(LAST + '        return;\n}\n')
    print(f'gen.py: {name}, {body.count(chr(10))} lifted lines; B = A + {hooks.call_line(h).strip()}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
