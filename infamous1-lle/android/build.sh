#!/bin/zsh
# The Android native build (arm64-v8a, EXPERIMENTAL): libSDL2.so plus the
# recompiled EBOOT as libmain.so. From the Resistance port's android/build.sh
# (itself from the PES 2013 port), with its guards: one build at a time, stop
# on low memory, refuse low disk. Host: macOS (memory_pressure, df -g).
#
#   android/build.sh               build build/android/port/libmain.so
#   android/build.sh --configure   configure only
#   BUILD_TARGET=ps3recomp_runtime ...   build just that target
#   BUILD_JOBS=n                   parallel compiles (default 4)
#   GUARD_DISK_GB=n                stop the build when free disk drops under n GB (default 3)
#   INFAMOUS1_SPU_APPROX_FLOAT=OFF the SPU's own float rounding (configure
#                      time; default ON here: host rounding, about +8% in the
#                      world on the TB390FU, last-bit differences only)
#   INFAMOUS1_PGO=gen | use, INFAMOUS1_PGO_PROFILE=<.profdata>
#                      profile-guided optimisation (configure time; see
#                      notes/android/README.md). Unset: a normal build.
#   INFAMOUS1_PGO_SPLIT=ON   with INFAMOUS1_PGO=use: cold blocks out of line.
#   INFAMOUS1_ARM64_MTUNE=cortex-a720, INFAMOUS1_LTO=thin [INFAMOUS1_LTO_PPU=ON],
#   INFAMOUS1_SYMBOL_ORDER=<file>, INFAMOUS1_EXTRA_CFLAGS="..."
#                      opt-in tuning (configure time; android/CMakeLists.txt).
#                      Unset: the usual flags.
#   INFAMOUS1_PPU_REG_LOCALS=ON [INFAMOUS1_PPU_REG_LOCALS_MODE=dirty|full|none]
#   [INFAMOUS1_PPU_SLOW_PRESERVE=OFF] [INFAMOUS1_PPU_DSO_LOCAL=OFF]
#                      compile the registers-as-locals copy of the lifted PPU
#                      code (configure time; ../CMakeLists.txt). Unset: recompiled/.
#   INFAMOUS1_PPU_DSO_LOCAL=ON, INFAMOUS1_PPU_SLOW_PRESERVE=ON,
#   INFAMOUS1_PPU_COH_BIT_FIRST=ON, INFAMOUS1_PPU_ST_GATE_FOLD=ON
#                      the guest-accessor switches of recompiled/ppu_recomp.h
#                      (configure time; ../CMakeLists.txt), with or without
#                      INFAMOUS1_PPU_REG_LOCALS. Unset: OFF (the first two: ON
#                      with INFAMOUS1_PPU_REG_LOCALS, as before). Each one
#                      recompiles every lifted chunk.
#
# It needs the Mac build's lift first (recompiled/, spu/, lle/, lle_spu/):
# the lifted C is the same on every platform, only the compile is new.
#
#   PS3RECOMP_DIR      the patched toolkit (default ../ps3recomp-fork)
#   ANDROID_NDK        the NDK (default: $ANDROID_NDK_HOME, else the newest
#                      $ANDROID_HOME/ndk/*); tested with r29
#   INFAMOUS1_ANDROID_SRC  SDL2 2.32 and glslang 15 source trees, SPIRV-Tools
#                      and SPIRV-Headers in glslang's External/ (default
#                      ~/Library/Application Support/infamous1-recomp/deps/android/src)
#
# Exit codes: 0 built, 1 failed, 2 refused (nothing started), 99 memory guard.
export PATH=/opt/homebrew/bin:$PATH
here=${0:A:h}
R=${here:h}                           # infamous1-lle/
TK=${PS3RECOMP_DIR:-${R:h}/ps3recomp-fork}
ABUILD=${INFAMOUS1_ANDROID_BUILD:-$R/build/android}
LOCK=$R/build/android.lock
MIN_DISK_GB=${MIN_DISK_GB:-6} MIN_MEM_PCT=${MIN_MEM_PCT:-12}
JOBS=${BUILD_JOBS:-4}
TARGET=${BUILD_TARGET:-Infamous1Recomp}
SRC=${INFAMOUS1_ANDROID_SRC:-$HOME/Library/Application Support/infamous1-recomp/deps/android/src}
PY=${PY:-$(command -v python3.12 || command -v python3)}
SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-/opt/homebrew/share/android-commandlinetools}}

refuse() { print -u2 "android build: REFUSED: $*"; exit 2; }

[ -z "$ANDROID_NDK" ] && ANDROID_NDK=${ANDROID_NDK_HOME:-$(print -l $SDK/ndk/*(N/) | tail -1)}
[ -f "$ANDROID_NDK/build/cmake/android.toolchain.cmake" ] || refuse "no NDK at '$ANDROID_NDK' (ANDROID_NDK=...)"
[ -f "$TK/CMakeLists.txt" ] || refuse "no toolkit at $TK (PS3RECOMP_DIR=...)"
[ -f "$R/recompiled/ppu_recomp.h" ] || refuse "no lift at $R/recompiled (the Mac build's README steps)"
SDL2=$(print -l "$SRC"/SDL2-2.*(N/) | tail -1)
GLSLANG=$(print -l "$SRC"/glslang-*(N/) | tail -1)
[ -n "$SDL2" ] && [ -n "$GLSLANG" ] || refuse "SDL2/glslang sources missing under $SRC"

free_gb=$(df -g "$R" | awk 'NR==2{print $4}')
[ "$free_gb" -lt $MIN_DISK_GB ] && refuse "only ${free_gb} GB free on disk (minimum $MIN_DISK_GB)"
mkdir -p "$R/build"
if ! mkdir "$LOCK" 2>/dev/null; then
    holder=$(cat "$LOCK/pid" 2>/dev/null)
    if [ -n "$holder" ] && kill -0 "$holder" 2>/dev/null; then
        refuse "another Android build holds $LOCK (pid $holder)"
    fi
    rm -rf "$LOCK"; mkdir "$LOCK" || refuse "cannot take $LOCK"
fi
echo $$ > "$LOCK/pid"
trap 'rm -rf "$LOCK"' EXIT

if [ ! -f "$ABUILD/build.ninja" ] || [ "$1" = "--configure" ]; then
    echo "android build: configuring $ABUILD"
    echo "  NDK      $ANDROID_NDK"
    echo "  toolkit  $TK"
    mkdir -p "$ABUILD"
    cmake -S "$here" -B "$ABUILD" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-31 \
        -DANDROID_STL=c++_shared \
        -DCMAKE_BUILD_TYPE=Release \
        -DPS3RECOMP_DIR="$TK" \
        -DRECOMP_DIR="$R/recompiled" -DSPU_DIR="$R/spu" -DFIRMWARE_SPU_DIR="$R/lle_spu" \
        -DINFAMOUS1_SDL2_SOURCE="$SDL2" -DINFAMOUS1_GLSLANG_SOURCE="$GLSLANG" \
        -DPython3_EXECUTABLE="$PY" \
        -DPORT_SPU_APPROX_FLOAT=${INFAMOUS1_SPU_APPROX_FLOAT:-ON} \
        -DINFAMOUS1_PGO="${INFAMOUS1_PGO:-}" -DINFAMOUS1_PGO_PROFILE="${INFAMOUS1_PGO_PROFILE:-}" \
        -DINFAMOUS1_EXTRA_CFLAGS="${INFAMOUS1_EXTRA_CFLAGS:-}" -DINFAMOUS1_ARM64_MTUNE="${INFAMOUS1_ARM64_MTUNE:-}" -DINFAMOUS1_LTO="${INFAMOUS1_LTO:-}" \
        -DINFAMOUS1_PGO_SPLIT="${INFAMOUS1_PGO_SPLIT:-OFF}" -DINFAMOUS1_LTO_PPU="${INFAMOUS1_LTO_PPU:-OFF}" -DINFAMOUS1_SYMBOL_ORDER="${INFAMOUS1_SYMBOL_ORDER:-}" \
        -DINFAMOUS1_PPU_REG_LOCALS="${INFAMOUS1_PPU_REG_LOCALS:-OFF}" -DINFAMOUS1_PPU_REG_LOCALS_MODE="${INFAMOUS1_PPU_REG_LOCALS_MODE:-dirty}" \
        -DINFAMOUS1_PPU_SLOW_PRESERVE="${INFAMOUS1_PPU_SLOW_PRESERVE:-${INFAMOUS1_PPU_REG_LOCALS:-OFF}}" -DINFAMOUS1_PPU_DSO_LOCAL="${INFAMOUS1_PPU_DSO_LOCAL:-${INFAMOUS1_PPU_REG_LOCALS:-OFF}}" \
        -DINFAMOUS1_PPU_COH_BIT_FIRST="${INFAMOUS1_PPU_COH_BIT_FIRST:-OFF}" -DINFAMOUS1_PPU_ST_GATE_FOLD="${INFAMOUS1_PPU_ST_GATE_FOLD:-OFF}" -DINFAMOUS1_PPU_MG="${INFAMOUS1_PPU_MG:-OFF}" \
        -DPORT_SPU_LS_NO_DIAG="${PORT_SPU_LS_NO_DIAG:-OFF}" -DPORT_SPU_QBYI_EXT="${PORT_SPU_QBYI_EXT:-OFF}" -DPORT_SPU_OMIT_FP="${PORT_SPU_OMIT_FP:-OFF}" \
        -DPORT_SPU_CH_INLINE="${PORT_SPU_CH_INLINE:-OFF}" \
        > "$ABUILD/configure.log" 2>&1 \
        || { tail -30 "$ABUILD/configure.log"; exit 1; }
    grep -E "SDL2:|Vulkan:|Shaders:|Lifted|HLE NID|Firmware|SPU float|PGO:|CPU tuning:|LTO:|Symbol order:|PPU reg locals:|PPU accessors:|reg-locals" "$ABUILD/configure.log"
    [ "$1" = "--configure" ] && exit 0
fi

cd "$ABUILD" || exit 2
log=$ABUILD/build-last.log
echo "android build: target $TARGET, -j$JOBS, ${free_gb} GB free, log $log"
ninja -j$JOBS -k ${BUILD_KEEP_GOING:-1} ${=TARGET} > "$log" 2>&1 &
pid=$!
low=100
while kill -0 $pid 2>/dev/null; do
    f=$(memory_pressure 2>/dev/null | awk -F': ' '/free percentage/{print int($2)}')
    [ -n "$f" ] && [ "$f" -lt "$low" ] && low=$f
    if [ -n "$f" ] && [ "$f" -lt $MIN_MEM_PCT ]; then
        print -u2 "android build: GUARD: ${f}% memory free, stopping this build"
        kill $pid; wait $pid; exit 99
    fi
    d=$(df -g "$R" | awk 'NR==2{print $4}')
    if [ "$d" -lt ${GUARD_DISK_GB:-3} ]; then
        print -u2 "android build: GUARD: ${d} GB free on disk, stopping this build"
        kill $pid; wait $pid; exit 99
    fi
    sleep 5
done
wait $pid; rc=$?
echo "android build: ninja rc=$rc, lowest free memory ${low}%"
[ $rc -eq 0 ] || { grep -E "error:|FAILED" "$log" | cut -c1-260 | head -${BUILD_ERRORS:-40}; exit 1; }
tail -1 "$log" | cut -c1-160
