# The Android native build (EXPERIMENTAL): libSDL2.so and libmain.so (the
# recompiled EBOOT) for arm64-v8a. Adapted from the Resistance port's
# android/CMakeLists.txt (itself from the PES 2013 port). Configured and built
# by android/build.sh, not by hand.
#
#   -DPS3RECOMP_DIR=<toolkit>          the patched toolkit (../ps3recomp-fork)
#   -DINFAMOUS1_SDL2_SOURCE=<SDL2>     SDL 2.32 release tree
#   -DINFAMOUS1_GLSLANG_SOURCE=<glslang>  glslang 15 release tree, SPIRV-Tools
#                                      and SPIRV-Headers in its External/
cmake_minimum_required(VERSION 3.20)
project(Infamous1Android C CXX)
# Everything ends up inside shared objects.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT ANDROID OR NOT ANDROID_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "android/ is the arm64-v8a build: use the NDK toolchain with ANDROID_ABI=arm64-v8a")
endif()

foreach(v INFAMOUS1_SDL2_SOURCE INFAMOUS1_GLSLANG_SOURCE)
    if(NOT EXISTS "${${v}}/CMakeLists.txt")
        message(FATAL_ERROR "${v} does not point at a source tree (${${v}})")
    endif()
endforeach()

# SDL2 as the shared library SDLActivity loads (it calls into Java by name, so
# it is libSDL2.so, not linked into libmain.so).
set(SDL_SHARED ON  CACHE BOOL "" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST   OFF CACHE BOOL "" FORCE)
add_subdirectory("${INFAMOUS1_SDL2_SOURCE}" sdl2)

# glslang, static, for the guest programs' HLSL -> SPIR-V on the device
# (rsx_shader_spirv.cpp), with SPIRV-Tools: glslang's HLSL front end leaves
# legalization to the optimizer, and Adreno's compiler crashed on the
# decompiler's register arrays without it (Resistance and PES 2013 ports).
if(NOT IS_DIRECTORY "${INFAMOUS1_GLSLANG_SOURCE}/External/spirv-tools/external/spirv-headers/include")
    message(FATAL_ERROR "glslang needs SPIRV-Tools in External/spirv-tools and SPIRV-Headers in "
                        "External/spirv-tools/external/spirv-headers (commits in known_good.json)")
endif()
set(BUILD_SHARED_LIBS         OFF CACHE BOOL "" FORCE)
set(ENABLE_OPT                ON  CACHE BOOL "" FORCE)
set(ENABLE_HLSL               ON  CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES   OFF CACHE BOOL "" FORCE)
set(ENABLE_SPVREMAPPER        OFF CACHE BOOL "" FORCE)
set(GLSLANG_TESTS             OFF CACHE BOOL "" FORCE)
set(GLSLANG_ENABLE_INSTALL    OFF CACHE BOOL "" FORCE)
set(BUILD_EXTERNAL            ON  CACHE BOOL "" FORCE)
set(SPIRV_SKIP_EXECUTABLES    ON  CACHE BOOL "" FORCE)
set(SPIRV_SKIP_TESTS          ON  CACHE BOOL "" FORCE)
set(SPIRV_WERROR              OFF CACHE BOOL "" FORCE)
set(SKIP_SPIRV_TOOLS_INSTALL  ON  CACHE BOOL "" FORCE)
add_subdirectory("${INFAMOUS1_GLSLANG_SOURCE}" glslang EXCLUDE_FROM_ALL)
foreach(t glslang SPIRV glslang-default-resource-limits SPIRV-Tools-static SPIRV-Tools-opt)
    if(TARGET ${t})
        set_target_properties(${t} PROPERTIES POSITION_INDEPENDENT_CODE ON)
        target_compile_options(${t} PRIVATE -O2 -w)
    endif()
endforeach()

# An installed glslang has <glslang/SPIRV/...>; its source tree has SPIRV/ at
# the top. A shim directory gives the installed spelling.
set(_glslang_shim "${CMAKE_BINARY_DIR}/glslang_shim")
file(MAKE_DIRECTORY "${_glslang_shim}/glslang")
file(CREATE_LINK "${INFAMOUS1_GLSLANG_SOURCE}/SPIRV" "${_glslang_shim}/glslang/SPIRV" SYMBOLIC)
target_include_directories(SPIRV INTERFACE "$<BUILD_INTERFACE:${_glslang_shim}>")

# The Vulkan RSX backend is the Android renderer (no Metal).
set(PS3RECOMP_RSX_VULKAN ON CACHE BOOL "" FORCE)

# The toolkit and the port without the NDK's stack canaries and FORTIFY checks
# (the Resistance 2 port does the same on this tablet): the lifted PPU and SPU
# code and the runtime's memory and SPU paths run them on every call, and a
# frame is CPU-bound on this device. Outline LSE atomics for the SPU
# reservation code. Set after SDL2 and glslang so only these targets get them.
string(APPEND CMAKE_C_FLAGS   " -fno-stack-protector -U_FORTIFY_SOURCE -moutline-atomics")
string(APPEND CMAKE_CXX_FLAGS " -fno-stack-protector -U_FORTIFY_SOURCE -moutline-atomics")

# The CPU target. The NDK's default is plain ARMv8.0 (atomics as LL/SC loops or
# -moutline-atomics calls); ARMv8.2 with LSE, RCpc and dot product is every
# arm64 phone of the last years, the gtav-recomp Android port's choice too.
# -fno-semantic-interposition lets calls between the toolkit's own functions
# be direct (libmain.so is a shared library). Empty INFAMOUS1_ARM64_MARCH
# keeps the NDK default.
set(INFAMOUS1_ARM64_MARCH "armv8.2-a+lse+rcpc+dotprod" CACHE STRING "-march for the port and toolkit (empty: NDK default)")
if(INFAMOUS1_ARM64_MARCH)
    string(APPEND CMAKE_C_FLAGS   " -march=${INFAMOUS1_ARM64_MARCH} -fno-semantic-interposition")
    string(APPEND CMAKE_CXX_FLAGS " -march=${INFAMOUS1_ARM64_MARCH} -fno-semantic-interposition")
    message(STATUS "CPU target:      -march=${INFAMOUS1_ARM64_MARCH}")
endif()

# Opt-in tuning (all empty/OFF by default: the flags above are unchanged).
#   -DINFAMOUS1_ARM64_MTUNE=cortex-a720   scheduling/fusion/unrolling for one
#       core; the instruction set stays what -march says, so it runs on every
#       core. Do NOT use -mcpu=cortex-x4/-a720: it turns on SVE2, which this
#       SoC's kernel does not expose (SIGILL).
#   -DINFAMOUS1_LTO=thin   ThinLTO for the toolkit, the port and the lifted SPU
#       code (the runtime's channel/DMA/lookup helpers inline into the lifted
#       code that calls them). The lifted PPU chunks stay out of it unless
#       -DINFAMOUS1_LTO_PPU=ON (link time and memory: 147 MB of C++).
#   -DINFAMOUS1_SYMBOL_ORDER=<file>   lld --symbol-ordering-file: the hot
#       functions of a simpleperf run laid out together (the .text is 129 MB
#       and the hot 90% is spread over all of it). A relink only. The file:
#       notes/android/README.md, "Opt-in tuning knobs".
#   -DINFAMOUS1_PPU_REG_LOCALS=ON   compile a registers-as-locals copy of the
#       lifted PPU code (tools/ppu_reg_locals.py; the option and its three
#       sub-options are in ../CMakeLists.txt, so the Mac build has them too).
#   -DPORT_SPU_LS_NO_DIAG=ON -DPORT_SPU_QBYI_EXT=ON -DPORT_SPU_OMIT_FP=ON
#       the lifted SPU code without the LS debug gate, with word-aligned
#       quadword byte shifts as one EXT, and without a frame pointer (from the
#       inFAMOUS 2 session; the options are in ../CMakeLists.txt, so the Mac
#       build has them too). No relift; the SPU sources and, for the first,
#       the toolkit recompile. With NO_DIAG the SPU_LS_WATCH family of
#       diagnostics is compiled out; with OMIT_FP simpleperf needs
#       --call-graph dwarf for the SPU code.
set(INFAMOUS1_ARM64_MTUNE "" CACHE STRING "-mtune for the port and toolkit (empty: generic)")
if(INFAMOUS1_ARM64_MTUNE)
    string(APPEND CMAKE_C_FLAGS   " -mtune=${INFAMOUS1_ARM64_MTUNE}")
    string(APPEND CMAKE_CXX_FLAGS " -mtune=${INFAMOUS1_ARM64_MTUNE}")
    message(STATUS "CPU tuning:      -mtune=${INFAMOUS1_ARM64_MTUNE}")
endif()
#   -DINFAMOUS1_EXTRA_CFLAGS="..."   anything else, for the port and toolkit
#       (e.g. "-fomit-frame-pointer -fno-plt"; without frame pointers
#       simpleperf needs --call-graph dwarf).
set(INFAMOUS1_EXTRA_CFLAGS "" CACHE STRING "Extra C/C++ flags for the port and toolkit")
if(INFAMOUS1_EXTRA_CFLAGS)
    string(APPEND CMAKE_C_FLAGS   " ${INFAMOUS1_EXTRA_CFLAGS}")
    string(APPEND CMAKE_CXX_FLAGS " ${INFAMOUS1_EXTRA_CFLAGS}")
    message(STATUS "CPU tuning:      extra flags ${INFAMOUS1_EXTRA_CFLAGS}")
endif()
set(INFAMOUS1_LTO "" CACHE STRING "Link-time optimisation: empty or thin")
option(INFAMOUS1_LTO_PPU "With INFAMOUS1_LTO: the lifted PPU chunks too" OFF)
if(INFAMOUS1_LTO STREQUAL "thin")
    string(APPEND CMAKE_C_FLAGS   " -flto=thin")
    string(APPEND CMAKE_CXX_FLAGS " -flto=thin")
    # The cache keeps a relink from recompiling every module again.
    string(APPEND CMAKE_SHARED_LINKER_FLAGS " -flto=thin -Wl,--thinlto-cache-dir=${CMAKE_BINARY_DIR}/thinlto-cache -Wl,--lto-O2")
    message(STATUS "LTO:             thin (lifted PPU chunks: ${INFAMOUS1_LTO_PPU})")
elseif(NOT INFAMOUS1_LTO STREQUAL "")
    message(FATAL_ERROR "INFAMOUS1_LTO must be empty or thin")
endif()
set(INFAMOUS1_SYMBOL_ORDER "" CACHE FILEPATH "lld --symbol-ordering-file for libmain.so")
if(INFAMOUS1_SYMBOL_ORDER)
    if(NOT EXISTS "${INFAMOUS1_SYMBOL_ORDER}")
        message(FATAL_ERROR "INFAMOUS1_SYMBOL_ORDER=${INFAMOUS1_SYMBOL_ORDER} does not exist")
    endif()
    string(APPEND CMAKE_SHARED_LINKER_FLAGS " -Wl,--symbol-ordering-file=${INFAMOUS1_SYMBOL_ORDER} -Wl,--no-warn-symbol-ordering")
    message(STATUS "Symbol order:    ${INFAMOUS1_SYMBOL_ORDER}")
endif()

# Profile-guided optimisation, in two builds (see ../notes/android/README.md):
#   -DINFAMOUS1_PGO=gen   instrumented; the app writes <files>/pgo/infamous1.profraw
#                         every INFAMOUS1_PGO_DUMP_SEC (infamous1_android.cpp)
#   -DINFAMOUS1_PGO=use -DINFAMOUS1_PGO_PROFILE=<merged .profdata>
# Both rebuild everything. Empty (the default) is a normal build.
set(INFAMOUS1_PGO "" CACHE STRING "Profile-guided optimisation: empty, gen or use")
set(INFAMOUS1_PGO_PROFILE "" CACHE FILEPATH "llvm-profdata output for INFAMOUS1_PGO=use")
if(INFAMOUS1_PGO STREQUAL "gen")
    string(APPEND CMAKE_C_FLAGS   " -fprofile-generate -DINFAMOUS1_PGO_GEN=1")
    string(APPEND CMAKE_CXX_FLAGS " -fprofile-generate -DINFAMOUS1_PGO_GEN=1")
    string(APPEND CMAKE_SHARED_LINKER_FLAGS " -fprofile-generate")
    message(STATUS "PGO:             instrumented (profile generation)")
elseif(INFAMOUS1_PGO STREQUAL "use")
    if(NOT EXISTS "${INFAMOUS1_PGO_PROFILE}")
        message(FATAL_ERROR "INFAMOUS1_PGO=use needs INFAMOUS1_PGO_PROFILE=<file.profdata>")
    endif()
    set(_pgo_use "-fprofile-use=${INFAMOUS1_PGO_PROFILE} -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -Wno-profile-instr-missing")
    # -DINFAMOUS1_PGO_SPLIT=ON: the blocks the profile never saw leave their
    # (often huge, lifted) functions for a cold section. Off by default.
    option(INFAMOUS1_PGO_SPLIT "With INFAMOUS1_PGO=use: -fsplit-machine-functions" OFF)
    if(INFAMOUS1_PGO_SPLIT)
        string(APPEND _pgo_use " -fsplit-machine-functions")
    endif()
    string(APPEND CMAKE_C_FLAGS   " ${_pgo_use}")
    string(APPEND CMAKE_CXX_FLAGS " ${_pgo_use}")
    message(STATUS "PGO:             using ${INFAMOUS1_PGO_PROFILE}")
elseif(NOT INFAMOUS1_PGO STREQUAL "")
    message(FATAL_ERROR "INFAMOUS1_PGO must be empty, gen or use")
endif()

# The port itself (../CMakeLists.txt), built as libmain.so under ANDROID.
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/.." port)
