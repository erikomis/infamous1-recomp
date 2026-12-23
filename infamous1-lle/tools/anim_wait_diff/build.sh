#!/bin/sh
# build.sh [recompiled dir] [out dir]: builds and runs the differential test of
# anim_wait.c against the lifted scan loop (see main.cpp). Host only.
# PS3RECOMP_DIR: the toolkit, when it is not ../../../ps3recomp-fork.
set -e
here=$(cd "$(dirname "$0")" && pwd); P=$(cd "$here/../.." && pwd); R=$(cd "$P/.." && pwd)
src=${1:-$P/recompiled}; o=${2:-${TMPDIR:-/tmp}/anim_wait_diff}; mkdir -p "$o"
PY=${PYTHON:-python3}
"$PY" "$here/gen.py" "$src" "$o"
T=${PS3RECOMP_DIR:-$R/ps3recomp-fork}
INC="-I$src -I$T/include -I$T/runtime/ppu"
FL="-O1 -g -DPPU_NO_INLINE_LOADS -fno-strict-aliasing -fwrapv -w -ffp-contract=off"
clang++ -std=gnu++20 $FL $INC -c "$o/scan_A.cpp" -o "$o/scan_A.o" &
clang++ -std=gnu++20 $FL $INC -c "$o/scan_B.cpp" -o "$o/scan_B.o" &
clang -std=gnu17 -O2 -g -Wall -Wextra -Dinf1_anim_scan_wait=aw_real_hook -c "$P/anim_wait.c" -o "$o/anim_wait.o" &
wait
clang++ -std=gnu++20 -O1 -g -Wall -Wextra -Wno-unused-parameter -DPPU_NO_INLINE_LOADS $INC "$here/main.cpp" "$o/scan_A.o" "$o/scan_B.o" "$o/anim_wait.o" -lpthread -o "$o/anim_wait_diff"
shift 2>/dev/null || true; shift 2>/dev/null || true
"$o/anim_wait_diff" "$@"
