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
    string(APPEND CMAKE_C_FLAGS   " ${_pgo_use}")
    string(APPEND CMAKE_CXX_FLAGS " ${_pgo_use}")
    message(STATUS "PGO:             using ${INFAMOUS1_PGO_PROFILE}")
elseif(NOT INFAMOUS1_PGO STREQUAL "")
    message(FATAL_ERROR "INFAMOUS1_PGO must be empty, gen or use")
endif()

# The port itself (../CMakeLists.txt), built as libmain.so under ANDROID.
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/.." port)
