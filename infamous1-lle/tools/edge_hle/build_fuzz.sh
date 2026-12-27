#!/bin/sh
# build_fuzz.sh <out dir> [extra cc flags]: the differential fuzz of spu_hle_edge.h against the job's regions.
# A copy of spu/jobmod_2e6aac472eee_ec2c0/spu_regions.c, cut down to the culling functions (reduce.py; EDGE_WHOLE=1:
# all of it, minutes to compile), gets the NATIVE wrapper from tools/apply_spu_regions.py's own function and is built
# with the regions' flags. Nothing in the tree is written: everything goes to <out dir> (keep it outside the
# repository). EDGE_SRC=<file>: another spu_hle_edge.h (the mutation suite).
set -e
here=$(cd "$(dirname "$0")" && pwd)
L=$(cd "$here/../.." && pwd)                 # infamous1-lle
R=$(cd "$L/.." && pwd)
out=${1:?out dir}; shift
name=jobmod_2e6aac472eee_ec2c0
stage="$out/stage"
PY=${PYTHON:-/opt/homebrew/bin/python3.14}
mkdir -p "$stage/spu/$name"
if [ -n "$EDGE_WHOLE" ]; then cp "$L/spu/$name/spu_regions.c" "$stage/spu/$name/spu_regions.c"
else $PY "$here/reduce.py" "$L/spu/$name/spu_regions.c" "$stage/spu/$name/spu_regions.c" F400 F8B8 FB08; fi
cp "${EDGE_SRC:-$L/spu_hle_edge.h}" "$stage/spu_hle_edge.h"
cp "$L/spu_hle_edge_skin.h" "$stage/spu_hle_edge_skin.h"     # the tree's file may include it (tools/edge_skin)
$PY - "$L" "$stage" "$name" <<'PY'
import sys, importlib.util
from pathlib import Path
L, stage, name = sys.argv[1:4]
spec = importlib.util.spec_from_file_location("asr", L + "/tools/apply_spu_regions.py"); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
n = m.native(Path(stage) / "spu" / name / "spu_regions.c", name, Path(L + "/spu/jobmods/" + name + ".bin").read_bytes())
print("host functions:", n)
if n != 1: raise SystemExit("the NATIVE step did not apply")
# The region's own code for ONE turn of 0xF8B8's loop, for the per-turn comparison: the region function's text from
# its start to the loop's branch (its loads from the context, the turn, the second computation with the exact forms,
# the registers' new values), then every register it holds written to the context instead of the branch.
import re
f = Path(stage) / "spu" / name / "spu_regions.c"
src = f.read_text()
head = f"static uint32_t {name}_region_0F8B8_lifted(spu_context* ctx, uint8_t* ls, uint32_t csr)\n{{\n"
i = src.index(head)
m = re.compile(r"^    if \(t\d+\) goto L_0F8C0;\n", re.M).search(src, i)
body = src[i + len(head):m.start()]
if "goto" in body or "return" in body or "L_0FB00" in body: raise SystemExit("0xF8B8's turn is not the straight line it was")
decl = body[:body.index("r0 = spr_v(ctx->gpr[0]);")]
regs = [int(x) for x in re.findall(r"\br(\d+)\b", "".join(l for l in decl.splitlines() if l.startswith("    V ")))]
back = "".join(f"    ctx->gpr[{r}] = spr_u(r{r});\n" for r in regs)
src += ("\n#if SPU_REGIONS_OK\nuint32_t fuzz_region_turn(spu_context* ctx, uint8_t* ls)\n{\n    const uint32_t csr = 0;\n" + body + back +
        "  }\n    return 0;\n}\n#endif\n")
f.write_text(src)
print("the region's turn:", len(regs), "registers,", body.count("\n"), "lines")
PY
# for the bench: the function without its hook (the game's caller is a region, which calls it direct)
cat >> "$stage/spu/$name/spu_regions.c" <<'C'
#if SPU_REGIONS_OK
uint32_t fuzz_direct_f8b8(spu_context* ctx) { return jobmod_2e6aac472eee_ec2c0_region_0F8B8(ctx, ctx->ls, 0); }
uint32_t fuzz_rz(int on) { static uint32_t was; if (on) { was = _mm_getcsr(); spr_csr(SPR_CSR_RZ); } else spr_csr(was); return was; }
#endif
C
FL="-O2 -DNDEBUG -std=gnu17 -arch arm64 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -fno-strict-aliasing -fwrapv -frounding-math -ffp-contract=off -DSPU_REGIONS_NEON"
INC="-I${EDGE_RT:-$R/ps3recomp-fork/runtime/spu} -I$R/ps3recomp-fork/include"
cc $FL $INC "$@" -c "$stage/spu/$name/spu_regions.c" -o "$out/spu_regions.o" 2> "$out/regions.warn" || { tail -20 "$out/regions.warn"; exit 1; }
cc $FL $INC "$@" -c "$here/fuzz_main.c" -o "$out/fuzz_main.o"
cc -arch arm64 "$out/spu_regions.o" "$out/fuzz_main.o" -o "$out/fuzz"
echo built "$out/fuzz"
