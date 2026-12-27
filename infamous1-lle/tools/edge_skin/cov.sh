#!/bin/sh
# cov.sh <stage dir> <out dir> [runs: "cases seed mut" ...]: which lines of <stage>/regions.c the fuzz executes
# (clang source coverage; default runs = mut.py's). Writes <out dir>/cov.txt for mut.py. Niced, one job at a time.
set -e
here=$(cd "$(dirname "$0")" && pwd)
stage=$1; out=$2; shift 2
M="$here/../../spu/jobmods/jobmod_2e6aac472eee_ec2c0.bin"
sh "$here/mk.sh" "$stage" "$out" -fprofile-instr-generate -fcoverage-mapping > /dev/null 2>&1 || true   # its link fails: no profile runtime
cc -arch arm64 -fprofile-instr-generate "$out/regions.o" "$out/lifted.o" "$out/t_skin.o" -o "$out/t_skin"
[ $# -gt 0 ] || set -- "3000 1 0" "6000 2 30" "6000 3 300" "30000 4 3"
i=0; rm -f "$out"/p*.profraw
for r in "$@"; do i=$((i+1)); LLVM_PROFILE_FILE="$out/p$i.profraw" nice -n 10 "$out/t_skin" fuzz "$M" $(echo $r) 2>&1 | grep "^fuzz"; done
xcrun llvm-profdata merge "$out"/p*.profraw -o "$out/p.profdata"
xcrun llvm-cov show "$out/t_skin" -instr-profile="$out/p.profdata" "$stage/regions.c" > "$out/cov.txt" 2>/dev/null
echo "$out/cov.txt"
