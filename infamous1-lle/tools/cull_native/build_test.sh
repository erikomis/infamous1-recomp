#!/bin/sh
# build_test.sh <out dir> [--no-hand] [extra cc flags]: the host test of the native record walker
# (spu_hle_cull_native.h, cn_walk_gen) against the merged walker it is made from.
# A copy of spu/jobmod_50f371dc382d_e3d90/spu_regions.c gets the NATIVE wrappers and the generated function from
# tools/apply_spu_regions.py's own functions and is built with the regions' flags, with the test's own MFC
# (SPR_WRCH_CALL, SPR_TAG_STATUS_CALL). Nothing in the tree is written: everything goes to <out dir> (keep it outside
# the repository). WALK_SRC / NATIVE_SRC=<file>: another spu_hle_cull_walk.h / spu_hle_cull_native.h.
set -e
here=$(cd "$(dirname "$0")" && pwd)
L=$(cd "$here/../.." && pwd)                 # infamous1-lle
R=$(cd "$L/.." && pwd)
out=${1:?out dir}; shift
hand=1; [ "$1" = "--no-hand" ] && { hand=0; shift; }
name=jobmod_50f371dc382d_e3d90
stage="$out/stage"
mkdir -p "$stage/spu/$name"
cp "$L/spu/$name/spu_regions.c" "$stage/spu/$name/spu_regions.c"
cp "$L/spu_hle_cull.h" "$stage/spu_hle_cull.h"
cp "${WALK_SRC:-$L/spu_hle_cull_walk.h}" "$stage/spu_hle_cull_walk.h"
cp "${NATIVE_SRC:-$L/spu_hle_cull_native.h}" "$stage/spu_hle_cull_native.h"
${PYTHON:-python3} - "$L" "$stage" "$name" "$hand" <<'PY'
import sys, importlib.util
from pathlib import Path
L, stage, name, hand = sys.argv[1:5]
def load(n, p):
    spec = importlib.util.spec_from_file_location(n, p); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m); return m
regc = Path(stage) / "spu" / name / "spu_regions.c"
asr = load("asr", L + "/tools/apply_spu_regions.py")
n = asr.native(regc, name, Path(L + "/spu/jobmods/" + name + ".bin").read_bytes())
print("host functions:", n)
if n < 4: raise SystemExit("the NATIVE step did not apply")
gen = load("gen", L + "/tools/cull_native/gen.py")
note = gen.apply(regc, hand == "1")
if not note: raise SystemExit("the generated walker did not apply")
print("cn_walk_gen:", note)
# the output flush is the test's stub in both walkers (test_main.c cnt_flush)
src = regc.read_text()
call = name + "_region_04460(ctx, ls, csr) != "
if src.count(call) < 4: raise SystemExit("the calls of 0x4460 are not as expected")
src = src.replace(call, "cnt_flush(ctx, ls, csr) != ")
src = src.replace('#include "spu_region.h"\n', '#include "spu_region.h"\nuint32_t cnt_flush(spu_context* ctx, uint8_t* ls, uint32_t csr);\n', 1)
regc.write_text(src)
PY
cat >> "$stage/spu/$name/spu_regions.c" <<'C'
#if SPU_REGIONS_OK
/* for the test: the entry at 0x5028 as the regions reach it, and the float state they run under */
uint32_t cnt_entry_5028(spu_context* ctx) { return jobmod_50f371dc382d_e3d90_region_05028(ctx, ctx->ls, 0x1F80u); }
uint32_t cnt_native(spu_context* ctx, int stop) { return cn_walk_gen(ctx, ctx->ls, 0x1F80u, stop); }
uint32_t cnt_merged(spu_context* ctx) { t_cn_ref = 1; const uint32_t r = jobmod_50f371dc382d_e3d90_region_05028_merged(ctx, ctx->ls, 0x1F80u); t_cn_ref = 0; return r; }
uint32_t cnt_rz(int on) { static uint32_t was; if (on) { was = _mm_getcsr(); spr_csr(SPR_CSR_RZ); } else spr_csr(was); return was; }
#endif
C
FL="-O2 -DNDEBUG -std=gnu17 -arch arm64 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-unused-label -Wno-unused-variable -Wno-unused-but-set-variable -fno-strict-aliasing -fwrapv -frounding-math -ffp-contract=off -DSPU_REGIONS_NEON -DSPR_WRCH_CALL -DSPR_TAG_STATUS_CALL"
INC="-I$R/ps3recomp-fork/runtime/spu -I$R/ps3recomp-fork/include"
cc $FL $INC "$@" -c "$stage/spu/$name/spu_regions.c" -o "$out/spu_regions.o" 2> "$out/regions.warn" || { grep -m 20 -A3 "error" "$out/regions.warn"; exit 1; }
cc $FL $INC "$@" -c "$here/test_main.c" -o "$out/test_main.o"
cc -arch arm64 "$out/spu_regions.o" "$out/test_main.o" -o "$out/cntest"
echo built "$out/cntest"
