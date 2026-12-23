#!/bin/sh
# build_fuzz.sh <out dir> [extra cc flags]: the differential fuzz of spu_hle_cull.h against the job's regions.
# A copy of spu/jobmod_50f371dc382d_e3d90/spu_regions.c gets the NATIVE wrappers from tools/apply_spu_regions.py's
# own function and is built with the regions' flags. Nothing in the tree is written: everything goes to <out dir>
# (keep it outside the repository). CULL_SRC=<file>: another spu_hle_cull.h (the mutation suite).
set -e
here=$(cd "$(dirname "$0")" && pwd)
L=$(cd "$here/../.." && pwd)                 # infamous1-lle
R=$(cd "$L/.." && pwd)
out=${1:?out dir}; shift
name=jobmod_50f371dc382d_e3d90
stage="$out/stage"
mkdir -p "$stage/spu/$name"
cp "$L/spu/$name/spu_regions.c" "$stage/spu/$name/spu_regions.c"
cp "${CULL_SRC:-$L/spu_hle_cull.h}" "$stage/spu_hle_cull.h"
${PYTHON:-/opt/homebrew/bin/python3.14} - "$L" "$stage" "$name" <<'PY'
import sys, importlib.util
from pathlib import Path
L, stage, name = sys.argv[1:4]
spec = importlib.util.spec_from_file_location("asr", L + "/tools/apply_spu_regions.py"); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
n = m.native(Path(stage) / "spu" / name / "spu_regions.c", name, Path(L + "/spu/jobmods/" + name + ".bin").read_bytes())
print("host functions:", n)
if n != 2: raise SystemExit("the NATIVE step did not apply")
PY
# for the bench: the two region functions without their hooks (the game's callers are regions, which call them direct)
cat >> "$stage/spu/$name/spu_regions.c" <<'C'
#if SPU_REGIONS_OK
uint32_t fuzz_direct_4778(spu_context* ctx) { return jobmod_50f371dc382d_e3d90_region_04778(ctx, ctx->ls, 0); }
uint32_t fuzz_direct_7ae0(spu_context* ctx) { return jobmod_50f371dc382d_e3d90_region_07AE0(ctx, ctx->ls, 0); }
uint32_t fuzz_rz(int on) { static uint32_t was; if (on) { was = _mm_getcsr(); spr_csr(SPR_CSR_RZ); } else spr_csr(was); return was; }
#endif
C
FL="-O2 -DNDEBUG -std=gnu17 -arch arm64 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -fno-strict-aliasing -fwrapv -frounding-math -ffp-contract=off -DSPU_REGIONS_NEON"
INC="-I$R/ps3recomp-fork/runtime/spu -I$R/ps3recomp-fork/include"
cc $FL $INC "$@" -c "$stage/spu/$name/spu_regions.c" -o "$out/spu_regions.o" 2> "$out/regions.warn" || { tail -20 "$out/regions.warn"; exit 1; }
cc $FL $INC "$@" -c "$here/fuzz_main.c" -o "$out/fuzz_main.o"
cc -arch arm64 "$out/spu_regions.o" "$out/fuzz_main.o" -o "$out/fuzz"
echo built "$out/fuzz"
