cmake_minimum_required(VERSION 3.20)
project(Infamous1Recomp
    VERSION 0.1.0
    LANGUAGES C CXX
    DESCRIPTION "inFAMOUS (NPUA80480) static recompilation, firmware LLE (ps3recomp)"
)

# ---------------------------------------------------------------------------
# Standards
# ---------------------------------------------------------------------------
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Prefer Ninja if available
if(NOT CMAKE_GENERATOR MATCHES "Ninja" AND NOT DEFINED ENV{CMAKE_GENERATOR})
    message(STATUS "Tip: use -G Ninja for faster builds")
endif()

# ---------------------------------------------------------------------------
# The two directories this project is built from
# ---------------------------------------------------------------------------
# PS3RECOMP_DIR is the toolkit checkout: include/, runtime/, libs/, tools/.
# RECOMP_DIR is where the lifter's output for THIS game lives. They are
# separate on purpose -- a port keeps its generated code in its own tree and
# points at whatever toolkit checkout it is building against:
#
#   cmake -B build -G Ninja \
#         -DPS3RECOMP_DIR=/path/to/ps3recomp \
#         -DRECOMP_DIR=/path/to/my_game/recompiled
#
if(NOT DEFINED PS3RECOMP_DIR)
    # Default: this project is still sitting inside ps3recomp/templates/project/
    get_filename_component(PS3RECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../" ABSOLUTE)
endif()
get_filename_component(PS3RECOMP_DIR "${PS3RECOMP_DIR}" ABSOLUTE)

set(RECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/recompiled" CACHE PATH
    "Directory holding the lifter's output: ppu_recomp.h and the lifted sources")
get_filename_component(RECOMP_DIR "${RECOMP_DIR}" ABSOLUTE)

# -DINFAMOUS1_PPU_REG_LOCALS=ON (default OFF: nothing below runs and the build is
# what it was): compile a post-processed COPY of the lifted PPU code instead of
# RECOMP_DIR itself. tools/ppu_reg_locals.py writes the copy at configure time
# (20 s, 178 MB, skipped while up to date) into INFAMOUS1_PPU_REG_LOCALS_DIR;
# recompiled/ is never touched. Every one of the 19 lifted chunks recompiles.
#   INFAMOUS1_PPU_REG_LOCALS_MODE  dirty (default) | full | none -- the tool's --mode:
#       guest registers a function has written live in C locals until the next
#       call/return (dirty), all registers it touches (full, the inFAMOUS 2 /
#       Resistance pass), or the sources unchanged (none: only the two defines).
# Evidence and the fuzz that goes with it: tools/reglocals_fuzz/, notes/android/README.md.
#
# The guest-accessor switches of recompiled/ppu_recomp.h (the lifter writes the
# header with all four blocks in it; each is inert without its macro). They do
# not need INFAMOUS1_PPU_REG_LOCALS. Each one recompiles every lifted chunk.
#   INFAMOUS1_PPU_SLOW_PRESERVE    -DPPU_SLOW_PRESERVE=1, the out-of-line guest
#       accessors keep the caller's registers (preserve_most). Default: ON with
#       INFAMOUS1_PPU_REG_LOCALS, else OFF.
#   INFAMOUS1_PPU_DSO_LOCAL        -DPPU_DSO_LOCAL, the accessors' runtime globals
#       are addressed directly, not through the GOT (they are linked into the
#       same libmain.so / executable; they stop being exported from it). lld
#       does NOT relax these GOT loads under -Bsymbolic here (clang separates
#       the adrp from its ldr, which disables the relaxation), so without this
#       every lifted function pays a GOT load per global it reads. Default: ON
#       with INFAMOUS1_PPU_REG_LOCALS, else OFF.
#   INFAMOUS1_PPU_COH_BIT_FIRST    -DPPU_COH_BIT_FIRST (default OFF): the inline
#       store's SPU-reservation check reads the line's bitmap bit first and the
#       armed flag only when it is set: one load per check instead of two.
#   INFAMOUS1_PPU_ST_GATE_FOLD     -DPPU_ST_GATE_FOLD (default OFF): the inline
#       store no longer loads g_barrier_sync_watch / g_null_sweep_hi; the
#       runtime folds "SPU_ATOM_EA or PS3_NULL_SWEEP is set" into the flag the
#       accessors already snapshot (vm_inline_nogate_ok, ppu_loader.cpp).
#   INFAMOUS1_PPU_MG               -DPPU_MG (default OFF): the snapshot accessors
#       test one byte per 64 KB guest block (the guard table of
#       runtime/ppu/ppu_mg.cpp) instead of the range and poll-word compares,
#       and the inline store tests the reservation bitmap a byte at a time.
#       A block the table leaves out runs the accessor as it is without this.
# With an INFAMOUS1_PGO=use build the profile has to be collected again from a
# build with the same switches: they change the lifted functions' control flow.
option(INFAMOUS1_PPU_REG_LOCALS "Compile the registers-as-locals copy of the lifted PPU code" OFF)
option(INFAMOUS1_PPU_SLOW_PRESERVE "preserve_most guest-access slow paths" ${INFAMOUS1_PPU_REG_LOCALS})
option(INFAMOUS1_PPU_DSO_LOCAL "Hidden-visibility accessor globals" ${INFAMOUS1_PPU_REG_LOCALS})
option(INFAMOUS1_PPU_COH_BIT_FIRST "Inline store: reservation bitmap bit before the armed flag" OFF)
option(INFAMOUS1_PPU_ST_GATE_FOLD "Inline store: store gates folded into vm_inline_nogate_ok" OFF)
option(INFAMOUS1_PPU_MG "Inline guest access: per-64KB guard table (ppu_mg.cpp)" OFF)
message(STATUS "PPU accessors:   preserve ${INFAMOUS1_PPU_SLOW_PRESERVE}, dso-local ${INFAMOUS1_PPU_DSO_LOCAL}, coh-bit-first ${INFAMOUS1_PPU_COH_BIT_FIRST}, st-gate-fold ${INFAMOUS1_PPU_ST_GATE_FOLD}, mg ${INFAMOUS1_PPU_MG}")
if(INFAMOUS1_PPU_REG_LOCALS)
    set(INFAMOUS1_PPU_REG_LOCALS_MODE "dirty" CACHE STRING "ppu_reg_locals.py --mode: dirty, full or none")
    set(INFAMOUS1_PPU_REG_LOCALS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/build/reglocals" CACHE PATH
        "Where the post-processed copy of RECOMP_DIR is written")
    if(NOT Python3_EXECUTABLE)
        find_package(Python3 COMPONENTS Interpreter REQUIRED)
    endif()
    set(_rl_out "${INFAMOUS1_PPU_REG_LOCALS_DIR}/recompiled")
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/ppu_reg_locals.py"
                --dir "${RECOMP_DIR}" --out "${_rl_out}" --mode "${INFAMOUS1_PPU_REG_LOCALS_MODE}"
                --mirror --if-stale --stats
        RESULT_VARIABLE _rl_rc ERROR_VARIABLE _rl_log)
    if(NOT _rl_rc EQUAL 0 OR NOT EXISTS "${_rl_out}/ppu_recomp.h")
        message(FATAL_ERROR "tools/ppu_reg_locals.py failed (${_rl_rc}):\n${_rl_log}")
    endif()
    string(STRIP "${_rl_log}" _rl_log)
    message(STATUS "PPU reg locals:  ${INFAMOUS1_PPU_REG_LOCALS_MODE}, from ${RECOMP_DIR} (preserve ${INFAMOUS1_PPU_SLOW_PRESERVE}, dso-local ${INFAMOUS1_PPU_DSO_LOCAL})")
    message(STATUS "${_rl_log}")
    set(RECOMP_DIR "${_rl_out}")
endif()

message(STATUS "ps3recomp SDK:   ${PS3RECOMP_DIR}")
message(STATUS "Lifted output:   ${RECOMP_DIR}")

if(NOT EXISTS "${RECOMP_DIR}/ppu_recomp.h")
    message(FATAL_ERROR
        "No ppu_recomp.h in ${RECOMP_DIR}.\n"
        "That header and the lifted sources beside it are what "
        "tools/ppu_lifter.py writes. Run the lifter, drop its output there, "
        "or point -DRECOMP_DIR= at wherever it already is.")
endif()

# The lifted translation units. A game's lift is hundreds of generated files,
# so they are globbed rather than listed; re-run CMake after a fresh lift.
file(GLOB RECOMP_SOURCES CONFIGURE_DEPENDS
    "${RECOMP_DIR}/*.c"
    "${RECOMP_DIR}/*.cpp"
)
if(NOT RECOMP_SOURCES)
    message(FATAL_ERROR
        "${RECOMP_DIR} has a ppu_recomp.h but no .c or .cpp beside it. The "
        "lifted functions and the function table live in those; without them "
        "there is nothing to run.")
endif()
list(LENGTH RECOMP_SOURCES RECOMP_SOURCE_COUNT)
message(STATUS "Lifted sources:  ${RECOMP_SOURCE_COUNT} file(s)")

# ---------------------------------------------------------------------------
# ps3recomp runtime library
# ---------------------------------------------------------------------------
# Built from source as a subdirectory rather than imported as a prebuilt
# archive. A static library carries none of its own link requirements, so an
# imported one arrives without SDL2, pthreads, the Metal frameworks or the
# Winsock/XInput imports -- the link then fails on every platform for a
# different reason. add_subdirectory hands all of that over with the target.
add_subdirectory("${PS3RECOMP_DIR}" "${CMAKE_BINARY_DIR}/ps3recomp_sdk"
                 EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------------------
# The HLE NID table
# ---------------------------------------------------------------------------
# Maps each firmware import NID onto the handler in the runtime that answers
# it. A port may keep a hand-curated one beside its lift; otherwise generate
# the canonical every-module table, which is what the toolkit's own boot
# harness uses.
if(EXISTS "${RECOMP_DIR}/ppu_hle_nids.cpp")
    set(HLE_NID_TABLE "${RECOMP_DIR}/ppu_hle_nids.cpp")
    message(STATUS "HLE NID table:   ${HLE_NID_TABLE}")
else()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(HLE_NID_TABLE "${CMAKE_CURRENT_BINARY_DIR}/ppu_hle_nids.cpp")
    # The table is scanned from the library sources: a new export needs a
    # regenerated table, or its import falls through to the unresolved stub.
    file(GLOB HLE_LIB_SOURCES CONFIGURE_DEPENDS "${PS3RECOMP_DIR}/libs/*/*.c")
    add_custom_command(
        OUTPUT "${HLE_NID_TABLE}"
        COMMAND "${Python3_EXECUTABLE}"
                "${PS3RECOMP_DIR}/tools/gen_hle_nids.py"
                --out "${HLE_NID_TABLE}" --all
        DEPENDS "${PS3RECOMP_DIR}/tools/gen_hle_nids.py"
                "${PS3RECOMP_DIR}/tools/nid_database.py"
                ${HLE_LIB_SOURCES}
        COMMENT "Generating the HLE NID -> handler table")
    message(STATUS "HLE NID table:   generated (every module)")
endif()

# ---------------------------------------------------------------------------
# The game executable
# ---------------------------------------------------------------------------
# The PPU boot scaffold is compiled here rather than taken from the runtime
# library: every one of these files #includes the lifter's per-game
# ppu_recomp.h, so they can only be built against a particular lift.
set(PS3RECOMP_SCAFFOLD
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_loader.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_hle.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_fs.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_sysprx.cpp"
)
# The guard table of -DPPU_MG lifted chunks (INFAMOUS1_PPU_MG). Standalone and
# inert when no chunk is built with the define, so it is linked whenever the
# toolkit has it; a toolkit without it cannot link a PPU_MG build.
if(EXISTS "${PS3RECOMP_DIR}/runtime/ppu/ppu_mg.cpp")
    list(APPEND PS3RECOMP_SCAFFOLD "${PS3RECOMP_DIR}/runtime/ppu/ppu_mg.cpp")
elseif(INFAMOUS1_PPU_MG)
    message(FATAL_ERROR "INFAMOUS1_PPU_MG needs ${PS3RECOMP_DIR}/runtime/ppu/ppu_mg.cpp")
endif()

# ---------------------------------------------------------------------------
# Lifted SPU images (optional)
# ---------------------------------------------------------------------------
# A title that runs SPU work gets its images lifted into <SPU_DIR>/<image>/ by
# tools/spu_lifter.py, with a registration TU generated by
# tools/build_spu_workloads.py. cellSpurs dispatches them by content
# fingerprint, so the generated table is keyed to the images THIS build ships:
# a table generated from another release registers signatures that can never
# match, which is worse than shipping none. Both the table and the job-module
# registry self-register from constructors and are therefore optional -- a tree
# that has not lifted its SPU images yet configures and links without them.
set(SPU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/spu" CACHE PATH
    "Directory holding the lifted SPU images (<SPU_DIR>/<image>/spu_recomp.c)")
option(PORT_ENABLE_SPU "Compile and register the title's lifted SPU images" ON)

set(SPU_SOURCES "")
if(PORT_ENABLE_SPU)
    file(GLOB SPU_LIFTED CONFIGURE_DEPENDS "${SPU_DIR}/*/spu_recomp.c")
    if(SPU_LIFTED)
        list(LENGTH SPU_LIFTED SPU_IMAGE_COUNT)
        message(STATUS "Lifted SPU:      ${SPU_IMAGE_COUNT} image(s)")
        # The musttail indirect-branch fast path. Excluded from the runtime
        # library on purpose (see the SDK root CMakeLists): it must be built
        # here, by clang, or the tail call degrades to a plain call and a guest
        # loop that branches indirectly walks the thread stack off its guard
        # page a few thousand iterations in.
        list(APPEND SPU_SOURCES ${SPU_LIFTED}
             "${PS3RECOMP_DIR}/runtime/spu/spu_dispatch_mt.c")
        # Generated beside the lift; each is present only once its generator
        # has been run, so each is included only if it is actually here.
        # spu_jobs.c: the raw SPURS job binaries (tools/lift_spu_jobs.sh).
        foreach(gen IN ITEMS spu_workloads.c spu_jobs.c jobmods_register.c datamods_register.c relocmods_register.c taskset_policy_bytes.c)
            if(EXISTS "${SPU_DIR}/${gen}")
                list(APPEND SPU_SOURCES "${SPU_DIR}/${gen}")
            else()
                message(STATUS "  (no ${gen} -- not registered)")
            endif()
        endforeach()
    else()
        message(STATUS "Lifted SPU:      none found in ${SPU_DIR}")
    endif()
endif()

# Lifted SPU side of firmware modules (tools/lift_firmware_spu.py): libsre's SPURS
# kernel and the code bodies it streams into local store, so they run lifted
# instead of on the SPU interpreter when the firmware's own libsre is used.
set(FIRMWARE_SPU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lle_spu" CACHE PATH
    "Directory of lifted firmware SPU code (<dir>/<image>/spu_recomp.c + *_spu_register.c)")
if(PORT_ENABLE_SPU AND FIRMWARE_SPU_DIR)
    file(GLOB FIRMWARE_SPU CONFIGURE_DEPENDS
         "${FIRMWARE_SPU_DIR}/*/spu_recomp.c" "${FIRMWARE_SPU_DIR}/*_spu_register.c")
    list(LENGTH FIRMWARE_SPU FIRMWARE_SPU_COUNT)
    message(STATUS "Firmware SPU:    ${FIRMWARE_SPU_COUNT} file(s) from ${FIRMWARE_SPU_DIR}")
    list(APPEND SPU_SOURCES ${FIRMWARE_SPU})
    if(NOT "${PS3RECOMP_DIR}/runtime/spu/spu_dispatch_mt.c" IN_LIST SPU_SOURCES)
        list(APPEND SPU_SOURCES "${PS3RECOMP_DIR}/runtime/spu/spu_dispatch_mt.c")
    endif()
endif()

# ---------------------------------------------------------------------------
# Lifted firmware modules (the user's own, never redistributed)
# ---------------------------------------------------------------------------
# liblv2, libsysmodule and libsre from tools/lift_firmware_module.py, one
# directory each under lle/: the lifted code and <stem>_module.cpp, which embeds
# the relocated image and registers it with the runtime's PRX loader. With
# liblv2 in the build the process starts through its module_start, as on the
# console.
file(GLOB LLE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/lle/*/*.cpp")
if(NOT LLE_SOURCES)
    message(FATAL_ERROR
        "No lifted firmware in lle/. Decrypt your own liblv2, libsysmodule and "
        "libsre and lift them (README.md, step 5) before configuring.")
endif()
list(LENGTH LLE_SOURCES LLE_SOURCE_COUNT)
message(STATUS "Firmware LLE:    ${LLE_SOURCE_COUNT} file(s)")

# heartbeat.c's check build: PS3_HEARTBEAT_POKE writes Cole's hit points at
# given times, to watch the heartbeat (and the game's own low-health picture)
# come and go in a scripted run. Never on in a build that is played.
option(PORT_HEARTBEAT_POKE "heartbeat.c: compile the PS3_HEARTBEAT_POKE test knob" OFF)
if(PORT_HEARTBEAT_POKE)
    set_source_files_properties(heartbeat.c PROPERTIES COMPILE_DEFINITIONS HEARTBEAT_POKE)
endif()

set(INFAMOUS1_PORT_SOURCES
    main.cpp
    runtime_overrides/cellGame.c
    stubs.cpp
    gpu_light.c
    gpu_ssao.c
    edge_watch.c
    game_clock.c
    anim_wait.c
    heartbeat.c
    karma_light.c
    draw_distance.c
    mesh_trim.c
    game_patches.cpp
    ssao_gpu.c
    ${LLE_SOURCES}
    ${PS3RECOMP_SCAFFOLD}
    ${HLE_NID_TABLE}
    ${RECOMP_SOURCES}
    ${SPU_SOURCES}
)
if(ANDROID)
    # Android (experimental, android/): the game is a shared library that
    # SDLActivity loads after libSDL2.so and enters through SDL_main.
    # infamous1_android.cpp sets up the folders, the environment and the log
    # run.sh provides on the Mac (the Resistance port's layout);
    # infamous1_touch.cpp is the on-screen controller (android/.../TouchPad.java).
    add_library(${PROJECT_NAME} SHARED ${INFAMOUS1_PORT_SOURCES} infamous1_android.cpp infamous1_touch.cpp)
    set_target_properties(${PROJECT_NAME} PROPERTIES OUTPUT_NAME main)
    target_link_libraries(${PROJECT_NAME} PRIVATE SDL2::SDL2 log android)
    # Android 15+ devices may use 16 KB pages: every LOAD segment must be aligned to it.
    # -Bsymbolic (not only -functions): nothing interposes this library's data.
    # It was meant to let lld turn each GOT load (adrp + ldr) into an address
    # computation (adrp + add), but lld only does that when every such pair in
    # the link is two adjacent instructions, and clang -O3 schedules them apart:
    # the linked libmain.so still loads vm_base & co. through the GOT (seen in
    # func_00287B60). INFAMOUS1_PPU_DSO_LOCAL is what removes those loads from
    # the lifted code.
    target_link_options(${PROJECT_NAME} PRIVATE "-Wl,-z,max-page-size=16384" "-Wl,--gc-sections" "-Wl,-Bsymbolic")
    # The NDK puts -g on every compile; on the lifted chunks that multiplies the
    # compiler's memory and the object size for symbols nobody reads.
    set_property(SOURCE ${RECOMP_SOURCES} APPEND PROPERTY COMPILE_OPTIONS "-g0")
else()
    add_executable(${PROJECT_NAME} ${INFAMOUS1_PORT_SOURCES})
endif()

# The lifted SPU sources use bare #include "spu_context.h". Scope that include
# directory (and their flags) to those TUs alone: adding it to the whole target
# changes the compile command of every lifted PPU TU, and those are large enough
# that the needless rebuild is measured in tens of minutes.
#   SPU_USE_DISPATCH_MT -- route SPU_IB_DISPATCH through the musttail path.
#   -O2                 -- the target-wide -O1 exists for the huge PPU TUs; the
#                          SPU sources are small and decode-hot, so they get
#                          full optimization. The last -O on the line wins.
if(SPU_SOURCES)
    set_source_files_properties(${SPU_SOURCES} PROPERTIES
        INCLUDE_DIRECTORIES "${PS3RECOMP_DIR}/runtime/spu"
        COMPILE_DEFINITIONS SPU_USE_DISPATCH_MT)
    if(NOT MSVC OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        set_source_files_properties(${SPU_SOURCES} PROPERTIES COMPILE_OPTIONS "-O2")
    endif()
    # PORT_SPU_APPROX_FLOAT: the lifted SPU code's float arithmetic in the host's
    # rounding (round to nearest) instead of the SPU's truncation -- a last-bit
    # difference, as RPCS3's default "approximate xfloat" (spu_helpers.h,
    # SPU_APPROX_FLOAT). ARM64 only; off by default.
    option(PORT_SPU_APPROX_FLOAT "Lifted SPU float ops in host rounding (faster, last-bit differences)" OFF)
    if(PORT_SPU_APPROX_FLOAT AND SPU_LIFTED)
        set_property(SOURCE ${SPU_LIFTED} APPEND PROPERTY COMPILE_DEFINITIONS SPU_APPROX_FLOAT)
        message(STATUS "SPU float:       approximate (host rounding)")
    endif()
    # Three compile knobs from the inFAMOUS 2 session (spu_park/02, 03; Heavenly
    # Sword and Resistance 2 before it). All OFF by default; none changes what
    # the SPU code computes. No relift: they only change how spu_context.h and
    # spu_helpers.h expand in the already lifted sources.
    # PORT_SPU_LS_NO_DIAG: the lifted SPU code (and the runtime's own LS accessors)
    # without the LS debug gate -- a test and a branch to a cold call at every
    # local-store access of the non-region lifted functions
    # (runtime/spu/spu_context.h, SPU_LS_NO_DIAG). SPU_LS_WATCH, SPU_LS_LOWREAD,
    # SPU_SMC_WATCH and SPU_WWS_PROBES do nothing in such a build (it says so
    # at start-up when one is set). Meant for the Android image.
    option(PORT_SPU_LS_NO_DIAG "Lifted SPU code without the LS debug gate (SPU_LS_WATCH & co. compiled out)" OFF)
    if(PORT_SPU_LS_NO_DIAG)
        set_property(SOURCE ${SPU_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS SPU_LS_NO_DIAG)
        target_compile_definitions(ps3recomp_runtime PRIVATE SPU_LS_NO_DIAG)
        message(STATUS "SPU LS access:   no debug gate (SPU_LS_NO_DIAG)")
    endif()
    # PORT_SPU_QBYI_EXT: word-aligned spu_rotqbyi/spu_shlqbyi as one EXT, and
    # "rotqbyi rt, ra, 0" (the register move) as nothing (spu_helpers.h,
    # SPU_QBYI_EXT; bit-identical, runtime/spu/tests/test_spu_qbyi_ext.c).
    # ARM64 NEON only; elsewhere the define does nothing.
    option(PORT_SPU_QBYI_EXT "Lifted SPU code: word-aligned quadword byte shifts/rotates as EXT" OFF)
    if(PORT_SPU_QBYI_EXT)
        set_property(SOURCE ${SPU_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS SPU_QBYI_EXT)
        message(STATUS "SPU qbyi:        EXT for word-aligned counts (SPU_QBYI_EXT)")
    endif()
    # PORT_SPU_CH_INLINE (spurt v2 from the inFAMOUS 2 session, its patch 02):
    # the lifted code latches the MFC parameter channels (LSA, EAH, EAL, Size,
    # TagID, WrTagMask) and reads the tag/atomic status in place instead of
    # calling spu_wrch/spu_rdch, and with PS3_SPURT & 32 (SPURT_DIRECT) enters the MFC_Cmd /
    # WrTagUpdate paths directly (runtime/spu/spu_helpers.h, SPU_CH_INLINE).
    # Only compiled in: each site still asks PS3_SPURT & 2 (SPURT_INLINE) and
    # calls the function when it is off, so PS3_SPURT unset behaves as before.
    # Only the lifted spu_recomp.c files: other sources declare those
    # functions themselves. No relift. OFF by default.
    option(PORT_SPU_CH_INLINE "Lifted SPU code: MFC parameter channel latches inline (PS3_SPURT & 2)" OFF)
    if(PORT_SPU_CH_INLINE AND SPU_SOURCES)
        set(_chinl_srcs ${SPU_SOURCES})
        list(FILTER _chinl_srcs INCLUDE REGEX "/spu_recomp\\.c$")
        set_property(SOURCE ${_chinl_srcs} APPEND PROPERTY COMPILE_DEFINITIONS SPU_CH_INLINE)
        message(STATUS "SPU channels:    MFC parameter latches inline (SPU_CH_INLINE)")
    endif()
    # PORT_SPU_OMIT_FP: the lifted SPU sources without a frame pointer (x29 is
    # one more register in functions that keep many SPU registers live; a
    # frame-pointer profile, simpleperf --call-graph fp, then loses their
    # callers). Not MSVC.
    option(PORT_SPU_OMIT_FP "Lifted SPU code: -fomit-frame-pointer" OFF)
    if(PORT_SPU_OMIT_FP AND (NOT MSVC OR CMAKE_CXX_COMPILER_ID MATCHES "Clang"))
        set_property(SOURCE ${SPU_SOURCES} APPEND PROPERTY COMPILE_OPTIONS "-fomit-frame-pointer")
        message(STATUS "SPU frames:      no frame pointer")
    endif()
endif()

# SPU regions (tools/apply_spu_regions.py): the lifted functions compiled a
# second time with registers in C locals, hooked in at the start of each
# lifted function. Present only once the tool has run; then the hooks are in
# spu_recomp.c and these must be linked. With PORT_SPU_REGIONS off, or on a
# host the regions have no form for, every hook returns 0 and the lifted code
# runs. -frounding-math: nothing may move across the change to round toward
# zero; -ffp-contract=off: the SPU has no fused forms the compiler may invent.
if(PORT_ENABLE_SPU)
    file(GLOB SPU_REGION_SOURCES CONFIGURE_DEPENDS "${SPU_DIR}/*/spu_regions.c")
    if(SPU_REGION_SOURCES)
        option(PORT_SPU_REGIONS "Run the SPU regions (AArch64 NEON)" ON)
        list(LENGTH SPU_REGION_SOURCES SPU_REGION_COUNT)
        target_sources(${PROJECT_NAME} PRIVATE ${SPU_REGION_SOURCES})
        set_source_files_properties(${SPU_REGION_SOURCES} PROPERTIES
            INCLUDE_DIRECTORIES "${PS3RECOMP_DIR}/runtime/spu"
            COMPILE_OPTIONS "-O2;-frounding-math;-ffp-contract=off")
        if(PORT_SPU_REGIONS AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$|^armv8")
            set_property(SOURCE ${SPU_REGION_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS SPU_REGIONS_NEON)
            message(STATUS "SPU regions:     ${SPU_REGION_COUNT} image(s), NEON")
        else()
            message(STATUS "SPU regions:     ${SPU_REGION_COUNT} image(s), off (hooks return 0)")
        endif()
    endif()
endif()

# app.rc carries the icon, the version block and the manifest, and needs a
# resource compiler. Listing it as a source on a host that has none is not a
# link error, it is a "no rule to make" for a file nothing can consume.
if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/app.rc")
    target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/app.rc")
endif()

# ---------------------------------------------------------------------------
# macOS: an app bundle, so the system treats the game as a game
# ---------------------------------------------------------------------------
# Game Mode (macOS 14+: CPU/GPU priority, half the Bluetooth latency for
# controllers and AirPods) turns on for a fullscreen, frontmost app that
# gamepolicyd labels a game, and it labels one from the bundle's Info.plist
# (LSSupportsGameMode, or LSApplicationCategoryType = games). A bare executable
# never qualifies, not even with an Info.plist embedded in __TEXT,__info_plist:
# measured on macOS 27, only the bundle was "Found game". So the build writes
#
#   build/Infamous1Recomp.app/Contents/MacOS/Infamous1Recomp
#   build/Infamous1Recomp -> Infamous1Recomp.app/Contents/MacOS/Infamous1Recomp
#
# The symlink keeps every script that runs build/Infamous1Recomp working, and
# a run through it still has the bundle's identity (also measured). It is
# started directly, never through `open`, so the environment, stdout/stderr
# and the parent process stay what run.sh and the launcher expect.
# macos_host.m: App Nap off and USER_INTERACTIVE QoS for the port's threads.
if(APPLE)
    enable_language(OBJC)
    target_sources(${PROJECT_NAME} PRIVATE macos_host.m)
    set_source_files_properties(macos_host.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(${PROJECT_NAME} PRIVATE "-framework Foundation")

    # The bundle icon (Finder, Game Mode's menu) is the Dock placeholder that
    # run.sh also hands the window; sips ships with macOS.
    set(GAME_ICNS "${CMAKE_CURRENT_BINARY_DIR}/Infamous1Recomp.icns")
    add_custom_command(OUTPUT "${GAME_ICNS}"
        COMMAND sips -s format icns "${CMAKE_CURRENT_SOURCE_DIR}/window_icon.png"
                --out "${GAME_ICNS}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/window_icon.png"
        COMMENT "Making the bundle icon")
    target_sources(${PROJECT_NAME} PRIVATE "${GAME_ICNS}")
    set_source_files_properties("${GAME_ICNS}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

    set_target_properties(${PROJECT_NAME} PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in"
        MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.erikomis.infamous1recomp.game"
        MACOSX_BUNDLE_BUNDLE_NAME "Infamous1Recomp"
        MACOSX_BUNDLE_EXECUTABLE_NAME "${PROJECT_NAME}"
        MACOSX_BUNDLE_ICON_FILE "Infamous1Recomp.icns"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}")
    # A build directory from before the bundle holds the old executable at
    # this path; the link replaces it.
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -f "${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}"
        COMMAND ${CMAKE_COMMAND} -E create_symlink
                "${PROJECT_NAME}.app/Contents/MacOS/${PROJECT_NAME}"
                "${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}"
        VERBATIM)
endif()

set_source_files_properties(runtime_overrides/cellGame.c PROPERTIES
    INCLUDE_DIRECTORIES "${PS3RECOMP_DIR}/libs/system")

target_include_directories(${PROJECT_NAME} PRIVATE
    "${RECOMP_DIR}"                            # the generated ppu_recomp.h
    "${PS3RECOMP_DIR}/include"
    "${PS3RECOMP_DIR}/runtime/ppu"
    "${PS3RECOMP_DIR}/runtime/spu"
    "${PS3RECOMP_DIR}/runtime/memory"
    "${PS3RECOMP_DIR}/runtime/syscalls"
    "${PS3RECOMP_DIR}/runtime/prx"             # prx_loader.h, for lifted PRX modules
    "${PS3RECOMP_DIR}/runtime/platform"        # win32_compat.h and friends
    "${PS3RECOMP_DIR}/libs/video"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ps3recomp_runtime
)

# The runtime is C++, and on Apple also Objective-C. Letting CMake infer the
# link language from the generated C would leave the C++ standard library out.
set_target_properties(${PROJECT_NAME} PROPERTIES LINKER_LANGUAGE CXX)

# Windows system import libraries. dbghelp symbolizes crash-handler addresses
# against the PDB, user32 and gdi32 are what the backend's window and its GDI
# present are made of, and winmm is timeBeginPeriod. None of the four names
# anything a POSIX linker can find; the D3D12 backend's own imports come in
# through the #pragma comment(lib) in libs/video/rsx_d3d12_backend.c.
if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE
        dbghelp
        user32
        gdi32
        winmm
    )
endif()

# ---------------------------------------------------------------------------
# Compiler-specific flags
# ---------------------------------------------------------------------------
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(${PROJECT_NAME} PRIVATE
        -Wall -Wextra -Wno-unused-parameter
        -fno-strict-aliasing
        # The lift spells PPC arithmetic as signed C arithmetic, which must wrap;
        # without this, clang exploits overflow UB (e.g. folds "x*x < 0" to false).
        -fwrapv
    )
elseif(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE
        /W3 /wd4100 /wd4244 /wd4267
        /Zc:__cplusplus         # report correct __cplusplus value
        # ppu_recomp.h defines PPU_FENCE, the lowering of the guest's
        # sync/lwsync/eieio/isync, and in C that is <stdatomic.h>. The lifter
        # writes C++ by default, but --single-file writes ppu_recomp.c, and a
        # port that took it would not compile without this. The runtime's own
        # build already carries the same flag for the same reason.
        /experimental:c11atomics
    )
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        _CRT_SECURE_NO_WARNINGS
    )
endif()

# The lifted translation units are machine-generated and can run to hundreds of
# thousands of lines each, so they get their own flags:
#
#   - warnings off. They are about generated code and nobody will act on them,
#     and at this volume they bury the diagnostics that matter.
#   - no floating-point contraction. arm64 fuses a multiply and an add by
#     default; a PPC fmadd is spelt as one where the lifter means one.
#   - /bigobj on MSVC. A single lifted file routinely passes the 65,536-section
#     limit of the default object format.
if(MSVC)
    set_source_files_properties(${RECOMP_SOURCES} PROPERTIES
        COMPILE_OPTIONS "/w;/bigobj")
else()
    set_source_files_properties(${RECOMP_SOURCES} ${LLE_SOURCES} PROPERTIES
        COMPILE_OPTIONS "-w;-ffp-contract=off")
    # android/CMakeLists.txt, INFAMOUS1_LTO=thin: the lifted PPU chunks are
    # ordinary objects unless INFAMOUS1_LTO_PPU is on (the last -f[no-]lto wins).
    if(INFAMOUS1_LTO AND NOT INFAMOUS1_LTO_PPU)
        set_property(SOURCE ${RECOMP_SOURCES} ${LLE_SOURCES} APPEND PROPERTY COMPILE_OPTIONS "-fno-lto")
    endif()
    # The guest-accessor switches (see INFAMOUS1_PPU_REG_LOCALS above): the
    # macros mean something to ppu_recomp.h only, so they go on the lifted game
    # chunks alone.
    if(INFAMOUS1_PPU_SLOW_PRESERVE)
        set_property(SOURCE ${RECOMP_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS "PPU_SLOW_PRESERVE=1")
    endif()
    if(INFAMOUS1_PPU_DSO_LOCAL)
        set_property(SOURCE ${RECOMP_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS "PPU_DSO_LOCAL")
    endif()
    if(INFAMOUS1_PPU_COH_BIT_FIRST)
        set_property(SOURCE ${RECOMP_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS "PPU_COH_BIT_FIRST")
    endif()
    if(INFAMOUS1_PPU_ST_GATE_FOLD)
        set_property(SOURCE ${RECOMP_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS "PPU_ST_GATE_FOLD")
    endif()
    if(INFAMOUS1_PPU_MG)
        set_property(SOURCE ${RECOMP_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS "PPU_MG")
    endif()
endif()

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION bin BUNDLE DESTINATION .)
