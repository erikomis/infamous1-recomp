#!/bin/sh
# mk.sh <stage dir> <out dir> [extra cc flags]: t_codec from a stage of mkstage.py (host, arm64 Mac). Niced.
set -e
here=$(cd "$(dirname "$0")" && pwd)
R=$(cd "$here/../../.." && pwd)
stage=$1; out=$2; shift 2; mkdir -p "$out"
INC="-I$R/ps3recomp-fork/runtime/spu -I$R/ps3recomp-fork/include -I$stage"
# T_APPROX=1: the Android build's float model (android/build.sh: PORT_SPU_APPROX_FLOAT=ON, CMakeLists.txt gives it
# to the lifted files): spu_*_lean in host rounding when FPCR rounds to nearest; T_APPROX=0 (default): exact helpers.
# Run the result with T_CODEC_FPCR=rn (SPU_FLOAT_RZ unset) or rzfz (SPU_FLOAT_RZ=1)
AX=""; [ "${T_APPROX:-0}" = 1 ] && AX="-DSPU_APPROX_FLOAT"
# the regions' flags (infamous1-lle/CMakeLists.txt)
FL="-O2 -DNDEBUG -std=gnu17 -arch arm64 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-label -fno-strict-aliasing -fwrapv -frounding-math -ffp-contract=off -DSPU_REGIONS_NEON"
REG="$stage/regions.c"; [ -f "$stage/spu/jobmod_2e6aac472eee_ec2c0/regions.c" ] && REG="$stage/spu/jobmod_2e6aac472eee_ec2c0/regions.c"
nice -n 10 cc $FL $AX $INC "$@" -c "$REG" -o "$out/regions.o" 2> "$out/regions.warn" || { tail -20 "$out/regions.warn"; exit 1; }
# the lifted reference: the lifter's own helpers, with the lifted code's flags (-O2; SPU_APPROX_FLOAT with T_APPROX=1)
nice -n 10 cc -O2 -DNDEBUG -std=gnu17 -arch arm64 -fno-strict-aliasing -fwrapv -w $AX $INC -c "$stage/lifted.c" -o "$out/lifted.o"
nice -n 10 cc $FL $AX $INC "$@" -c "$here/t_codec.c" -o "$out/t_codec.o"
nice -n 10 cc -arch arm64 "$out/regions.o" "$out/lifted.o" "$out/t_codec.o" -o "$out/t_codec"
echo built "$out/t_codec"
