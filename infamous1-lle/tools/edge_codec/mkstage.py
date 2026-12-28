#!/usr/bin/env python3
"""mkstage.py <spu_regions.c from gen.py> <out dir> [--native] [--codec-header=FILE]
The vertex attribute codecs of jobmod_2e6aac472eee three ways, for t_codec.c:
  regions.c  the module's regions cut down to the codecs (every region in 0x62B8-0x6328, 0x9AC0-0xA1C0,
             0xAE00-0xBB80) plus their merged functions, with entry points for the test;
  lifted.c   the same code as the lifter wrote it (spu/<module>/spu_recomp.c), block by block, through the exact
             helpers of runtime/spu/spu_helpers.h, with a plain dispatcher: the reference. Also the lifted functions
             the regions hand over to (their trampolines), as shims that run the reference to the codec's end.
--native: with the port's wrappers (tools/apply_spu_regions.py NATIVE) and spu_hle_edge_codec.h (or FILE).
Nothing in the tree is written."""
import re, sys, shutil
from pathlib import Path
R = Path(__file__).resolve().parents[3]
L = R / "infamous1-lle"
name = "jobmod_2e6aac472eee_ec2c0"
src, out = Path(sys.argv[1]), Path(sys.argv[2]); out.mkdir(parents=True, exist_ok=True)
NATIVE = "--native" in sys.argv[3:]
HDR = None
for x in sys.argv[3:]:
    if x.startswith("--codec-header="): HDR = Path(x.split("=", 1)[1])
RANGES = ((0x62B8, 0x6328), (0x9AC0, 0xA1C0), (0xAE00, 0xBB80))
ROOTS = [0x9AC0, 0x9C40, 0x9E40, 0x9E50, 0xA000, 0x62B8, 0x62D0, 0x62E8, 0x6300, 0x6318]
def inside(a): return any(lo <= a < hi for lo, hi in RANGES)
regdir = out
if NATIVE:
    import importlib.util
    spec = importlib.util.spec_from_file_location("asr", str(L / "tools/apply_spu_regions.py")); asr = importlib.util.module_from_spec(spec); spec.loader.exec_module(asr)
    regdir = out / "spu" / name; regdir.mkdir(parents=True, exist_ok=True)
    shutil.copy(src, regdir / "spu_regions.c")
    for h in ("spu_hle_edge.h", "spu_hle_edge_skin.h"):
        shutil.copy(L / h, out / h)
    shutil.copy(HDR or (L / "spu_hle_edge_codec.h"), out / "spu_hle_edge_codec.h")
    n = asr.native(regdir / "spu_regions.c", name, (L / "spu/jobmods" / (name + ".bin")).read_bytes())
    print("host functions:", n)
    if n != 14: raise SystemExit("the NATIVE step did not apply (want 14: cull, 3 skinning, 10 codecs)")
    src = regdir / "spu_regions.c"
# ---- regions.c (edge_skin/mkstage.py's rules): keep the codec's regions, their wrappers and merged functions
fn = re.compile(r'^static uint32_t \w+_region_([0-9A-F]{5})(_lifted|_merged)?\(spu_context\* ctx, uint8_t\* ls, uint32_t csr\)$')
okf = re.compile(r'^static int \w+_region_([0-9A-F]{5})_merged_ok\(const spu_context\* ctx\) \{$')
hook = re.compile(r'^int \w+_region_hook_([0-9A-F]{5})\(spu_context\* ctx\) \{$')
case = re.compile(r'^\s+case 0x[0-9A-F]{5}: .*_region_([0-9A-F]{5})\(ctx, ls, csr\)')
inc = re.compile(r'^#include "\.\./\.\./(spu_hle_\w+\.h)"$')
res, skip = [], False
for line in open(src):
    s = line.rstrip('\n')
    if skip:
        if s == '}': skip = False
        continue
    m = fn.match(s) or hook.match(s) or okf.match(s)
    if m and not inside(int(m.group(1), 16)):
        skip = True
        continue
    m = case.match(s)
    if m and not inside(int(m.group(1), 16)):
        continue
    m = inc.match(s)
    if m and m.group(1) != "spu_hle_edge_codec.h":
        continue                                    # the other kernels' headers: their wrappers are cut out
    if NATIVE and re.match(r'^static uint32_t \w+_region_([0-9A-F]{5})\(spu_context\* ctx, uint8_t\* ls, uint32_t csr\)$', s) is None and \
            re.match(r'^    return inf1_spu_(hle_edge_f8b8|edge_skin_dc..)\(', s):
        continue
    res.append(line)
txt = ''.join(res)
txt = txt.replace('#include "../../spu_hle_edge_codec.h"', '#include "spu_hle_edge_codec.h"')
shim = ["#if SPU_REGIONS_OK"]
shim.append("uint32_t t_chain(spu_context* ctx, uint32_t root, uint32_t csr) { switch (root) {")
for r in ROOTS: shim.append("    case 0x%05X: return %s_region_%05X%s(ctx, ctx->ls, csr);" % (r, name, r, "_lifted" if NATIVE else ""))
shim.append("    } return 0; }")
shim.append("uint32_t t_wrapped(spu_context* ctx, uint32_t root, uint32_t csr) { switch (root) {")
for r in ROOTS: shim.append("    case 0x%05X: return %s_region_%05X(ctx, ctx->ls, csr);" % (r, name, r))
shim.append("    } return 0; }")
shim.append("uint32_t t_merged(spu_context* ctx, uint32_t root, uint32_t csr) { switch (root) {")
for r in ROOTS: shim.append("    case 0x%05X: return %s_region_%05X_merged(ctx, ctx->ls, csr);" % (r, name, r))
shim.append("    } return 0; }")
shim.append("int t_merged_ok(spu_context* ctx, uint32_t root) { switch (root) {")
for r in ROOTS: shim.append("    case 0x%05X: return %s_region_%05X_merged_ok(ctx);" % (r, name, r))
shim.append("    } return 0; }")
regs_in = sorted({int(x, 16) for x in re.findall(r'^static uint32_t \w+_region_([0-9A-F]{5})\(spu_context\* ctx, uint8_t\* ls, uint32_t csr\)$', txt, re.M) if inside(int(x, 16))})
shim.append("/* a region inside the codec, run as its hook runs it (toward zero, the caller's mode as csr); 0: none there */")
shim.append("int t_region(spu_context* ctx, uint32_t a) { const uint32_t csr = _mm_getcsr(); switch (a) {")
for r in regs_in:
    shim.append("    case 0x%05X: spr_csr(SPR_CSR_RZ); (void)%s_region_%05X%s(ctx, ctx->ls, csr); spr_csr(csr); return 1;" % (r, name, r, "_lifted" if NATIVE and r in ROOTS else ""))
shim.append("    } return 0; }")
shim.append("uint32_t t_rz(int on) { static uint32_t was; if (on) { was = _mm_getcsr(); spr_csr(SPR_CSR_RZ); } else spr_csr(was); return was; }")
shim.append("#endif")
(regdir / "regions.c").write_text(txt + "\n".join(shim) + "\n")
# ---- lifted.c
lsrc = (L / "spu" / name / "spu_recomp.c").read_text()
pre = name + "_"
funcs = {}
for m in re.finditer(r'^void ' + pre + r'spu_func_([0-9A-F]{8})\(spu_context\* ctx\) \{\n(.*?)^\}', lsrc, re.S | re.M):
    a = int(m.group(1), 16)
    if inside(a):
        funcs[a] = m.group(2)
o = ['/* generated by tools/edge_codec/mkstage.py from spu_recomp.c: the lifted blocks of the codecs, the lifter\'s own helpers */',
     '#include <stdlib.h>', '#include "spu_context.h"', '#include "spu_helpers.h"', '#undef SPU_DIRECT', '#undef SPU_RET', '#undef SPU_LSDBG_LOCALS',
     '#define SPU_LSDBG_LOCALS', '#define SPU_DIRECT(ctx, PC, FN) do { (ctx)->pc = (PC); return 1; } while (0)',
     '#define SPU_RET(ctx) do { (ctx)->pc = (ctx)->gpr[0]._u32[0]; return 2; } while (0)']
for a in sorted(funcs): o.append("static int L_%05X(spu_context* ctx);" % a)
for a in sorted(funcs):
    b = funcs[a]
    b = re.sub(r'^\s*if \(' + pre + r'region_hook_[0-9A-F]{5}\(ctx\)\) return;.*\n', '', b, flags=re.M)
    b = re.sub(r'ctx->pc = (ctx->gpr\[\d+\]\._u32\[0\]); g_spu_trampoline_fn = spu_indirect_branch; return;', r'ctx->pc = \1; return 3;', b)
    b = re.sub(pre + r'spu_func_[0-9A-F]{8}', '0', b)
    if 'g_spu_trampoline_fn' in b or re.search(r'\breturn;', b) or 'spu_drain' in b or 'host_depth' in b:
        raise SystemExit("lifted block %05X has something mkstage.py does not know" % a)
    o.append("static int L_%05X(spu_context* ctx) {\n%s}" % (a, b))
o.append("/* runs the codec as the game does with the knob off (a function with a region: the region; else its lifted block, with")
o.append(" * the lifted code's own helpers) from ctx->pc until it leaves: 2 returned through r0, 3 a jump through a")
o.append(" * register to an address outside the codec; -1 a block that is not there; -2 more than t_lifted_cap blocks */")
o.append("unsigned long t_lifted_cap;")
o.append("int t_lifted(spu_context* ctx, unsigned long* steps) {")
o.append("int t_region(spu_context* ctx, uint32_t a);")
o.append("void spu_indirect_branch(spu_context* ctx);")
o.append("    for (unsigned long n = 0;; n++) { int k; if (steps) ++*steps; if (t_lifted_cap && n > t_lifted_cap) return -2;")
o.append("        if (t_region(ctx, ctx->pc & 0x3FFFCu)) {     /* the hook: the region, then what it left pending */")
o.append("            void (*t)(spu_context*) = ctx->tramp_fn; ctx->tramp_fn = 0;")
o.append("            k = t == 0 ? 2 : t == spu_indirect_branch ? 3 : 1;")
o.append("        } else switch (ctx->pc & 0x3FFFCu) {")
for a in sorted(funcs): o.append("        case 0x%05X: k = L_%05X(ctx); break;" % (a, a))
o.append("        default: return -1; }")
o.append("        if (k == 2) return 2;")
o.append("        if (k == 3) { switch (ctx->pc & 0x3FFFCu) {")
for a in sorted(funcs): o.append("            case 0x%05X:" % a)
o.append("                break;")
o.append("            default: return 3; } } } }")
# the lifted functions the regions hand over to: run the reference to the codec's end and leave its way out pending
ext = sorted({int(x, 16) for x in re.findall(r'g_spu_trampoline_fn = ' + pre + r'spu_func_([0-9A-F]{8})', txt)})
for x in sorted({int(x, 16) for x in re.findall(pre + r'spu_func_([0-9A-F]{8})', txt)} - set(ext)):
    if not inside(x): o.append('void %sspu_func_%08X(spu_context* ctx) { (void)ctx; abort(); }' % (pre, x))   # declared, never reached

o.append("void t_lifted_tail(spu_context* ctx) {")
o.append("    const int k = t_lifted(ctx, 0);")
o.append("    if (k == 3) ctx->tramp_fn = spu_indirect_branch; else if (k == 2) ctx->tramp_fn = 0; else { ctx->tramp_fn = 0; ctx->pc = 0xDEAD0000u | (uint32_t)(k & 0xFF); } }")
for a in ext:
    if a not in funcs: raise SystemExit("regions hand over to 0x%05X, outside the codec" % a)
    o.append("void %sspu_func_%08X(spu_context* ctx) { ctx->pc = 0x%X; t_lifted_tail(ctx); }" % (pre, a, a))
(out / "lifted.c").write_text("\n".join(o) + "\n")
print("regions.c: %d lines; lifted.c: %d blocks, %d hand-over shims" % (txt.count("\n"), len(funcs), len(ext)))
