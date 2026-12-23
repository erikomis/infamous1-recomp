#!/bin/sh
# cc_ndk.sh <in.cpp> <out.o|-> <header dir> [extra flags...]   (the Android compile line, no PGO, -g0)
# ANDROID_NDK: the NDK (default: the newest under $ANDROID_HOME/ndk or Homebrew's command-line tools)
SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-/opt/homebrew/share/android-commandlinetools}}
[ -n "$ANDROID_NDK" ] || ANDROID_NDK=$(ls -d "$SDK"/ndk/* 2>/dev/null | tail -1)
NDK=$ANDROID_NDK/toolchains/llvm/prebuilt/darwin-x86_64
R=$(cd "$(dirname "$0")/../../.." && pwd); F=$R/ps3recomp-fork; L=$R/infamous1-lle
in=$1; out=$2; hd=$3; shift 3
exec $NDK/bin/clang++ --target=aarch64-none-linux-android31 --sysroot=$NDK/sysroot -DInfamous1Recomp_EXPORTS -DPS3RECOMP_RSX_VULKAN \
 -I$hd -I$F/include -I$F/runtime/ppu -I$F/runtime/spu -I$F/runtime/memory -I$F/runtime/syscalls -I$F/runtime/prx -I$F/runtime/platform -I$F/libs/video -I$L \
 -DANDROID -fdata-sections -ffunction-sections -funwind-tables -no-canonical-prefixes -Wformat -Werror=format-security -fno-stack-protector -U_FORTIFY_SOURCE \
 -moutline-atomics -march=armv8.2-a+lse+rcpc+dotprod -fno-semantic-interposition -O3 -DNDEBUG -std=gnu++20 -fPIC -fno-strict-aliasing -fwrapv -w -ffp-contract=off -g0 "$@" -o $out -c $in
