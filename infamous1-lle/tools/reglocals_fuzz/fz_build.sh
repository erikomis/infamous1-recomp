#!/bin/sh
# fz_build.sh <orig.cpp> <rewritten.cpp> <outdir> <header dir> [fuzz|bench] [extra flags for both, e.g. -DPPU_DSO_LOCAL]
# Builds both forms of one lifted TU as host dylibs with every call out replaced by fz_call().
#   fuzz  (default): -O1, out-of-line guest accessors (the harness's), a tick on every label
#   bench: -O3, the real inline accessors, no ticks
set -e
here=$(cd "$(dirname "$0")" && pwd); R=$(cd "$here/../../.." && pwd)
a=$1; b=$2; o=$3; hd=$4; mode=${5:-fuzz}; extra=$6; mkdir -p "$o"
prep() { sed -E -e 's/__attribute__\(\(musttail\)\) return ([A-Za-z0-9_]*func_[0-9A-F]{8}\(ctx\));/\1; return;/g' \
    -e 's/[A-Za-z0-9_]*func_([0-9A-F]{8})\(ctx\)/fz_call(0x\1u, ctx)/g' \
    -e 's/^(loc_[0-9A-F]{8}):/\1: FZ_TICK();/' \
    -e '/^const func_entry [A-Za-z0-9_]*function_table/,/^};/d' -e '/^const uint64_t [A-Za-z0-9_]*function_table_count/d' "$1" > "$2"; }
prep "$a" "$o/A.cpp"; prep "$b" "$o/B.cpp"
sed -nE 's/^void ([A-Za-z0-9_]+)\(ppu_context\* (PPU_CTX_RESTRICT )?ctx\) \{.*/\1/p' "$a" > "$o/names.txt"
INC="-I$hd -I$R/ps3recomp-fork/include -I$R/ps3recomp-fork/runtime/ppu"
if [ "$mode" = bench ]; then FL="-O3 -DNDEBUG -DFZ_BENCH -fno-semantic-interposition"; else FL="-O1 -DPPU_NO_INLINE_LOADS"; fi
FL="-std=gnu++20 $FL $extra -fno-strict-aliasing -fwrapv -w -ffp-contract=off -include $here/fz.h"
clang++ $FL $INC -dynamiclib -undefined dynamic_lookup -o "$o/A.dylib" "$o/A.cpp" "$here/fz_globals.cpp" &
clang++ $FL $INC -dynamiclib -undefined dynamic_lookup -o "$o/B.dylib" "$o/B.cpp" "$here/fz_globals.cpp" &
wait
[ -f "$o/A.dylib" ] && [ -f "$o/B.dylib" ]
