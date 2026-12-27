#!/bin/sh
# mk.sh <stage dir> <out dir> [extra cc flags]: t_codec from a stage of mkstage.py (host, arm64 Mac). Niced.
set -e
here=$(cd "$(dirname "$0")" && pwd)
R=$(cd "$here/../../.." && pwd)
stage=$1; out=$2; shift 2; mkdir -p "$out"
INC="-I$R/ps3recomp-fork/runtime/spu -I$R/ps3recomp-fork/include -I$stage"
# the regions' flags (infamous1-lle/CMakeLists.txt)
FL="-O2 -DNDEBUG -std=gnu17 -arch arm64 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-label -fno-strict-aliasing -fwrapv -frounding-math -ffp-contract=off -DSPU_REGIONS_NEON"
REG="$stage/regions.c"; [ -f "$stage/spu/jobmod_2e6aac472eee_ec2c0/regions.c" ] && REG="$stage/spu/jobmod_2e6aac472eee_ec2c0/regions.c"
nice -n 10 cc $FL $INC "$@" -c "$REG" -o "$out/regions.o" 2> "$out/regions.warn" || { tail -20 "$out/regions.warn"; exit 1; }
# the lifted reference: the exact helpers, default flags of the lifted code on the Mac (no SPU_APPROX_FLOAT)
nice -n 10 cc -O2 -DNDEBUG -std=gnu17 -arch arm64 -fno-strict-aliasing -fwrapv -w $INC -c "$stage/lifted.c" -o "$out/lifted.o"
nice -n 10 cc $FL $INC "$@" -c "$here/t_codec.c" -o "$out/t_codec.o"
nice -n 10 cc -arch arm64 "$out/regions.o" "$out/lifted.o" "$out/t_codec.o" -o "$out/t_codec"
echo built "$out/t_codec"
