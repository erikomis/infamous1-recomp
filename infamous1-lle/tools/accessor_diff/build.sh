#!/bin/sh
# build.sh <dir of the OLD ppu_recomp.h> <dir of the NEW ppu_recomp.h> [out dir]
# Host differential test of the inline guest accessors: the old header against
# the new one built five ways (no define, PPU_COH_BIT_FIRST, +PPU_ST_GATE_FOLD,
# +PPU_DSO_LOCAL +PPU_SLOW_PRESERVE, PPU_ST_GATE_FOLD alone). Then:
#   <out dir>/acc_diff [static trials per build] [late-hit trials per build]
# The old header: a copy taken before the change, or the new one itself (with
# every define off it is the old code) to test the defines alone.
#   stress.cpp (built too): <out dir>/acc_stress <trials> old|n1|n3 [nobarrier]
#   two threads on the store / re-check handshake of spu_coherency.c.
set -e
[ $# -ge 2 ] || { sed -n 2,11p "$0"; exit 2; }
H=$(cd "$(dirname "$0")" && pwd); OLD=$1; NEW=$2; O=${3:-$H/out}; CXX=${CXX:-clang++}
mkdir -p "$O"
F="-O2 -std=gnu++20 -fno-strict-aliasing -fwrapv -w -ffp-contract=off"
$CXX $F -I"$OLD" -DACC_PREFIX=old_ -c "$H/acc_tu.cpp" -o "$O/old.o"
$CXX $F -I"$NEW" -DACC_PREFIX=n0_ -c "$H/acc_tu.cpp" -o "$O/n0.o"
$CXX $F -I"$NEW" -DACC_PREFIX=n1_ -DPPU_COH_BIT_FIRST -c "$H/acc_tu.cpp" -o "$O/n1.o"
$CXX $F -I"$NEW" -DACC_PREFIX=n2_ -DPPU_COH_BIT_FIRST -DPPU_ST_GATE_FOLD -c "$H/acc_tu.cpp" -o "$O/n2.o"
$CXX $F -I"$NEW" -DACC_PREFIX=n3_ -DPPU_COH_BIT_FIRST -DPPU_ST_GATE_FOLD -DPPU_DSO_LOCAL -DPPU_SLOW_PRESERVE=1 -c "$H/acc_tu.cpp" -o "$O/n3.o"
$CXX $F -I"$NEW" -DACC_PREFIX=n4_ -DPPU_ST_GATE_FOLD -c "$H/acc_tu.cpp" -o "$O/n4.o"
$CXX $F -c "$H/main.cpp" -o "$O/main.o"
$CXX "$O/main.o" "$O/old.o" "$O/n0.o" "$O/n1.o" "$O/n2.o" "$O/n3.o" "$O/n4.o" -o "$O/acc_diff"
$CXX -O2 -std=gnu++20 -w "$H/stress.cpp" "$O/old.o" "$O/n1.o" "$O/n3.o" -o "$O/acc_stress"
echo "$O/acc_diff"
