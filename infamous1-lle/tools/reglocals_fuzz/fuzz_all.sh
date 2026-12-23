#!/bin/sh
# fuzz_all.sh <rewritten dir> [jobs=4] [seeds=12] [work dir] [original dir]
# Differential fuzz of every lifted function: the original recompiled/ against the
# output of tools/ppu_reg_locals.py. Prints one line per TU and a total; exit 1 on any mismatch.
here=$(cd "$(dirname "$0")" && pwd); L=$(cd "$here/../.." && pwd); R=$(cd "$L/.." && pwd)
g=$1; j=${2:-4}; seeds=${3:-12}; fz=${4:-${TMPDIR:-/tmp}/reglocals_fuzz.$$}; P=${5:-$L/recompiled}
[ -d "$g" ] || { echo "usage: fuzz_all.sh <rewritten dir> [jobs] [seeds] [work dir] [original dir]"; exit 2; }
mkdir -p "$fz"
clang++ -std=gnu++20 -O1 -w -I"$P" -I"$R/ps3recomp-fork/runtime/ppu" -DPPU_NO_INLINE_LOADS -Wl,-export_dynamic -o "$fz/fz" "$here/fz_main.cpp" || exit 1
one() { f=$1; b=$(basename "$f"); d=$fz/${b%.cpp}
    "$here/fz_build.sh" "$f" "$g/$b" "$d" "$g" > "$d.build.log" 2>&1 || { echo "$b: BUILD FAILED"; tail -5 "$d.build.log"; return; }
    "$fz/fz" "$d/A.dylib" "$d/B.dylib" "$d/names.txt" "$seeds" > "$d.out" 2>&1
    echo "$b: $(tail -1 "$d.out")"; grep "^MISMATCH " "$d.out" | head -5; rm -rf "$d"; }
n=0
for f in "$P"/*_recomp_[0-9]*.cpp; do
    one "$f" & n=$((n+1)); [ $((n % j)) = 0 ] && wait
done; wait
cat "$fz"/*.out | awk '/^functions/ { f += $2; r += $6; m += $NF } END { printf "TOTAL functions %d, runs %d, MISMATCHED functions %d\n", f, r, m; exit m != 0 }'
