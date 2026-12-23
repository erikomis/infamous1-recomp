# Android (EXPERIMENTAL): inFAMOUS, NPUA80480

Started 2026-12-17. The toolkit and the port compile for Android
(`aarch64-linux-android31`) and the game runs on the tablet below, from the
menus into the world. Nothing here is in a release.

## The device

Lenovo TB390FU on USB: Snapdragon SM8735 (8s Gen 4, Adreno 825), Android
16, 12 GB, 8 cores. The same chip as the tablet the Resistance port runs on.

## How it is built

Same idea as the Resistance 1, Resistance 2 and PES 2013 ports: the APK is
made on the Mac from the lifted C the Mac build already produced (the lift
is the same on every platform; only the compile is new).

Needs: the Android SDK (`build-tools`, `platforms;android-35`,
`platform-tools`), NDK r29 or newer, a JDK 17, and these sources in
`~/Library/Application Support/infamous1-recomp/deps/android/src`
(`INFAMOUS1_ANDROID_SRC=` moves it):

| Source | Version |
| --- | --- |
| SDL2 | 2.32.10 |
| glslang | 15.4.0, with SPIRV-Tools `33e0256` in `External/spirv-tools` and SPIRV-Headers `2a611a9` in `External/spirv-tools/external/spirv-headers` |

Then, from `infamous1-lle/`:

```sh
android/build.sh                 # build/android/port/libmain.so (+ libSDL2.so)
android/package_apk.sh --install # build/android/infamous1.apk, debug-signed, installed
android/push_data.sh             # the game, dev_flash, a COPY of the saves, RPCS3's patch.yml
```

`push_data.sh` needs the APK installed first (it copies through `run-as`).
`INFAMOUS1_APK_PLACEHOLDER=1 android/package_apk.sh --install` installs a
Java-only APK with the same package and key, so the copy can run while the
native build does. It never changes anything on the Mac, and it keeps saves
already on the device unless `INFAMOUS1_SAVES_FORCE=1`.

The APK carries no game data and no keys, and is signed only with the
standard Android debug key.

## On the device

Package `io.github.erikomis.infamous1recomp`, one activity
(`InfamousActivity`, SDL's `SDLActivity`) loading `libc++_shared`,
`libSDL2` and `libmain`. `infamous1_android.cpp` does what `run.sh` does on
the Mac, inside the app's internal storage (`/data/data/<package>/files`):

| Path | What |
| --- | --- |
| `vfs/dev_hdd0/game/NPUA80480` | the game folder (decrypted `USRDIR/EBOOT.elf`), `vfs/PS3_GAME` links to it |
| `dev_flash/` | the firmware files the game reads |
| `gamedata/dev_hdd0/home/00000001/savedata` | saves |
| `cache/spirv`, `cache/pipeguard`, `cache/vk_pipelines.bin` | shader caches |
| `log/game-last.log` | the run's log (also logcat, tag `inFAMOUS`) |
| `env.txt` | optional `VAR=value` lines, they win over the defaults |

Read the log with
`adb shell run-as io.github.erikomis.infamous1recomp cat files/log/game-last.log`
or `adb logcat -s inFAMOUS`.

Input is a controller (DualSense over Bluetooth or USB, or any pad SDL
knows) or the on-screen controls. The on-screen pad is Resistance 2's
`TouchPad.java` with inFAMOUS labels (✕ Pular, □ Golpe, R1 Raio, L1 Mirar). It
feeds an SDL virtual joystick, "Controle na tela", through
`infamous1_touch.cpp`, and `cellPad` picks it up like any other controller.
Aiming is a drag on the right half of the screen. L1 and L2 can each be a
toggle or a hold, and the layout editor saves positions in the `touchpad`
preferences.

## What changed in the toolkit for it

- The Vulkan backend, its helpers (`rsx_present_thread.h`,
  `rsx_tex_filter.h`, `rsx_vk_thread.h`, the SMAA source) and the SPIR-V
  translator come from the Resistance port. They are fitted to this fork's
  draw engine (`RSX_BE_INFAMOUS_ENGINE`): our `set_depth_bias(constant,
  slope)`, and none of Resistance's extra ops (depth bounds, rect
  clears/copies, readbacks). Per-draw depth clamp is not honoured yet.
- bionic: `cellFiber.c` without ucontext (inFAMOUS imports no cellFiber),
  `win32_compat.c` affinity through `sched_setaffinity`, a `ps3_execinfo.h`
  that stubs `backtrace` below API 33.
- CMake: SDL2 and glslang/SPIRV-Tools come from the same project on
  Android, the Metal/glslang-MSL and host-tool blocks are skipped there.

And in the port: a Vulkan branch in `main.cpp`, the guest space as an
`mmap(MAP_NORESERVE)` reservation, the guest on a 256 MB-stack thread, and
`libmain.so` (`SDL_main`) instead of an executable.

## Memory

Before the fix, the first runs died 40-55 s in, killed by Android's low-memory
killer while in the foreground. The process looked small (PSS 650-770 MB),
because Vulkan memory on Adreno (kgsl) is not counted in `dumpsys meminfo`.
`adb shell dumpsys gpu --gpumem` showed the game itself holding 8 GB at its
death.

The backend now counts every `vkAllocateMemory` by kind, and logs the totals
at each 128 MB step as `device memory grew: ...` lines. That showed the
images growing by about 3.5 MB per lit or read-modify-write draw. The cause:
`color_snapshot` made a fresh copy of a 1280x720 target each time and the
draw engine never released it (the Metal backend keeps one copy per target
instead). With one copy per source surface on Vulkan too, GPU memory levels
off at about 960 MB, and a 3-minute run in the world keeps it flat.

Other limits that are set:

- The swapchain is capped at 1080 lines (`PS3RECOMP_VK_SWAPCHAIN_MAX_H`)
  instead of the panel's 2190.
- `PS3RECOMP_ENG_TEX_BUDGET_MB` is an optional texture byte budget. It is off
  by default; textures stay under 50 MB.

## Speed

World frame rate on the tablet, measured with `VK_PRESENT_PROF=1` 60-100 s
into a run from the same save (the pier). Busy streets run at about half
of these numbers, so compare runs only from the same spot.

| Build | World fps |
| --- | --- |
| first runs | 4-7 |
| later runtime fixes, Bluetooth off | 7.6-8.3 |
| the relocatable SPU modules (below) run lifted | 11-12 |
| SPU float with host rounding (`PORT_SPU_APPROX_FLOAT`) | 12.2-13.6 |
| PGO (two profiles), the PPU store fast path, the native visibility-cull job, the SPU channel wake fix | 12.3-12.4 |
| decals read their own render target through input attachments (`PS3RECOMP_ENG_FBFETCH_PROJ`) | 14.5-16.8 |
| SPU threads off the prime and 2.0 GHz cores, RSX off the 2.0 GHz cores | 19-21 |
| the Android defaults of 2026-12-23 (below) | 21.4-21.8 |
| and the scene update's scan loop napping (`INFAMOUS1_ANIM_WAIT`) | 23.2 |

The last rows are 10 s windows 40-100 s into a run with Cole moving (the
same route each time), worst window 20.2-22.4; the chip is at 105 °C in
every run. CPU per frame fell from about 0.36 to 0.21 core-seconds.

What each step was:

- **Relocatable SPU modules.** The job modules the game streams to a
  different local-store address each time (images 300-312) were being cut
  at the wrong place: `lift_relocmods.py` took the region start from the
  first stub it found, but a module's link base is the address after its
  `brsl $126,+1` minus the `ila $2` value before it. Cut there, a module's
  calls to its own helpers stay inside the lift and one SPU no longer loops
  in `spu_drain_call`. The modules' code now runs lifted instead of on the
  interpreter: +45%.
- **Approximate SPU float.** The lift's float ops (`fa`, `fs`, `fm`, `fma`
  and the rest) were exact Cell arithmetic: round toward zero, emulated in
  doubles. With `PORT_SPU_APPROX_FLOAT=ON` they use the host's rounding,
  with the Cell's denormal flush and clamp kept; that is what RPCS3 does by
  default ("approximate xfloat"). Results differ in the last bit only; a
  30 s video showed no flicker (`flicker_scan.py`). +8-9%, and the
  Android build's default (`INFAMOUS1_SPU_APPROX_FLOAT=OFF` turns it off).

Tried, no gain on this tablet:

- Spinning before blocking on an SPU channel (`SPU_CH_SPIN_US=40`): same fps
  as 0, so the default is 0.
- A fresh lift with the lean local-store and shuffle code: same fps.
- Keeping SPU registers in locals across a function (`--reg-locals`): a
  tie with the lean lift (12.1-12.9 against 12.0-12.3 at the pier).
- Demon's Souls' `lift_opt.py` (timboat/demons-souls-recomp) over the
  lifted PPU code: `__restrict` contexts, guaranteed tail calls, condition
  register in locals. It runs and draws correctly, at 12.2-12.7 against
  12.5-12.8: the PPU waits on the SPUs, so faster PPU code does not show.
  Its tail pass assumes no lifted firmware writes `g_trampoline_fn`, which
  is false here (`lle/`); `LIFT_OPT_TAIL_NODRAIN` has to be 0.

- **PGO.** `INFAMOUS1_PGO=gen`, a training run, then `INFAMOUS1_PGO=use`;
  a second profile taken with every switch below on. About +10% each.
- **PPU store fast path.** `tools/ppu_lifter.py`'s header preamble and
  `vm_inline_nogate_ok` (ppu_loader.cpp), with the CMake switches
  `INFAMOUS1_PPU_DSO_LOCAL`, `_COH_BIT_FIRST`, `_ST_GATE_FOLD` and
  `_SLOW_PRESERVE`: a guest store is 16 instructions and 2 global loads
  instead of 22 and 6 (`tools/accessor_diff`).
- **Native visibility cull.** Two leaf functions of job module
  `jobmod_50f371dc382d` (0x4778, the box against the plane tree, and
  0x7AE0, the box unpack) in host code: `spu_hle_cull.h`, put in by
  `tools/apply_spu_regions.py` behind a sha1 of the module's bytes.
  `INFAMOUS1_CULL_HLE=check` runs both on every call: 29.36 M calls in game,
  0 differences (`tools/cull_hle`).
- **SPU channel wake.** The condition variable behind the blocking SPU
  channels could lose a wake (13-23 in 3000 in `test_spu_ch_wake`); it now
  counts its waiters and samples a generation before testing
  (`SPU_CH_GENWAIT`), 0 lost.
- **Decal framebuffer fetch.** The decals' fragment programs read the
  colour they draw over through projective texture coordinates. The engine
  proves the pattern (the vertex program's `tc2 = (w*s, w)`, the divide in
  the fragment program, the viewport constant, nearest filtering) and has
  Vulkan read the pixel as an input attachment: 259 colour copies a frame
  to 0, 176 render passes to 44, GPU time 27 to 7.4 ms. The image is the
  same; a 30 s video went from 133 blinks to 2 (`flicker_scan.py`).
- **Thread placement.** `INFAMOUS1_SPU_CPUS=noslow` (neither the prime nor
  the 2.0 GHz cores) and `INFAMOUS1_RSX_CPUS=fast` (any but the 2.0 GHz
  ones). With the RSX thread on "noslow" too, runs settled at 15-17 fps;
  on the prime core alone, 20.8 fps but 5.45 cores.
- **Less spinning.** `PPU_SPIN_NAP_US=50` in the main thread's job wait: the
  same or more fps for less CPU (21.4 fps at 4.48 cores against 18.6 at
  4.61). The scene update's scan loop (`func_00287B60`, which polls the
  animation job manager about 6.5 ms a frame, found with Ghidra) naps too,
  through a call the lifter puts before 0x00288154 (`--call-before`,
  `anim_wait.c`): 23.2 fps. `PPU_SPIN_WFE=1` instead does nothing here: the
  core wakes from `wfe` at once (0.1 us a pause).
- **Clocks that follow the work.** Adreno turbo off (the GPU is busy 7-9 ms
  of a frame; 0 fps lost), ADPF told each frame's CPU time instead of its
  wall time (which counted every wait as work, so the session asked for the
  highest clocks for ever), and 50 us of timer slack instead of 1: the
  steadiest runs (21.1-23.2 fps), with the prime core settling at 1.5-2.3
  GHz.

Tried, no gain: Adreno async submit (16.2 fps), `PS3_SPU_GET_FENCE_LD=1`,
`PS3_SPU_OVL_FAST=0` (a tie), and the Edge geometry job's triangle loop in
host code (`spu_hle_edge.h`, `INFAMOUS1_EDGE_HLE`, off by default: 0
differences in 458 k calls in game, but no fps gain at 1.5% of the samples).

What limits it now:

- **Heat.** The chip reaches about 105 °C within 30 s and the big core drops
  from 3.2 GHz to 1.5-2.4 GHz. None of the changes above moved that
  ceiling; they moved the clocks and the fps under it.
- **The main PPU thread waits on the SPUs** about half its time, in the
  game's own loop (`func_00420AD8` around `func_0041DEC8`, back-edge
  0x00420B1C), on a chain of jobs (visibility cull, then
  `jobmod_e8de8458194f`, then the Edge geometry job). The lifter marks that
  back-edge (`--spin-wait`) so the wait can give up the core:
  `PPU_SPIN_NAP_US=N` naps N us per pass after `PPU_SPIN_US` (default 50)
  of spinning.
- **SPU threads** run at 45-90% of a core. About a third of that is
  runtime, not game code: function lookups, the indirect-branch resolver,
  DMA copies, the overlay checks on each GET and the interpreter. The
  lookup now answers a miss from an 8 KB bitmap of registered addresses
  (the interpreter asked on every instruction it stepped), the GET hook
  checks residency before comparing bytes, and DMA copies move 64 bytes a
  step with NEON (still atomic per doubleword). Measured together these are
  a tie (12.5-12.8). Also cut since: the second pair of full fences every
  plain GET/PUT took on its way past the lock-line code, the calls behind
  the six channel writes that set up a DMA and the tag/atomic status reads
  (stored and read in place now), the seq_cst load of every lazy getenv
  switch on those paths, and a call per 128-byte line in the PUT's
  reservation scan.
- **Interpreted SPU code** is 4% of the samples, and two thirds of it is
  one loop: job module 202 (`jobmod_2e6aac472eee_ec2c0`), LS 0xE120-0xE1BC,
  reached through a computed jump (`bi $82` at the end of 0xE098) that the
  lift has no entry for (`SPU_INTERP_HIST=1`, `SPU_INTERP_WHERE=3000000`).
- The GPU is not the limit: on Vulkan `PS3_RES_SCALE` unset is 1x, a native
  720p render.

## Android defaults (2026-12-23)

Set in `infamous1_android_setup` (infamous1_android.cpp) unless `env.txt`
says otherwise: `PS3RECOMP_ENG_FBFETCH_TC=1`, `PS3RECOMP_ENG_FBFETCH_PROJ=1`,
`VK_SUB_BATCH_MAX=0`, `VK_SUB_CMDS=64`, `VK_DRAW_BATCH_MAX=16384`,
`INFAMOUS1_CULL_HLE=1`, `INFAMOUS1_SPU_CPUS=noslow`,
`INFAMOUS1_RSX_CPUS=fast`, `PPU_SPIN_NAP_US=50`,
`INFAMOUS1_ADRENO_TURBO=0`, `INFAMOUS1_ADPF_ACTUAL=cpu`,
`INFAMOUS1_TIMERSLACK_NS=50000`, `INFAMOUS1_ANIM_WAIT=1`. The draw distance
stays the user's (`PS3_DRAW_DISTANCE`, 0.9 in every run above).

## Opt-in tuning knobs (2026-12-22)

Off by default unless listed above; each is an A/B on the device.

Build (configure time, `android/build.sh --configure` first):

- `INFAMOUS1_PGO=gen`, play 5-10 min (city, fights, climbing), pull
  `files/pgo/infamous1.profraw`, `llvm-profdata merge -o i1.profdata
  infamous1.profraw` (the NDK's `llvm-profdata`), then `INFAMOUS1_PGO=use
  INFAMOUS1_PGO_PROFILE=i1.profdata` and optionally `INFAMOUS1_PGO_SPLIT=ON`
  (`-fsplit-machine-functions`). Two full rebuilds.
- Hot-function order: `INFAMOUS1_SYMBOL_ORDER=android/hot_order_p62.txt`, a
  relink only. The .text is 129 MB and 90% of the samples fall in 870 pages
  spread over all of it. A new file from a new simpleperf run:
  `simpleperf report -i perf.data --symdir <dir> --dsos <device path of
  libmain.so> --sort vaddr_in_file --csv > v.csv; llvm-nm -n --defined-only
  libmain.so > nm.txt; tools/hot_order.py v.csv nm.txt out.txt`.
- `INFAMOUS1_LTO=thin` (`INFAMOUS1_LTO_PPU=ON` for the lifted PPU chunks too),
  `INFAMOUS1_ARM64_MTUNE=cortex-a720`. Never `-mcpu=cortex-x4`: SVE2.
- AutoFDO is not available: simpleperf's cpu-clock samples carry no branch
  records (no ETM/BRBE on the retail tablet), which `llvm-profgen` and
  `create_llvm_prof` need. Instrumented PGO is the path.
- `INFAMOUS1_PPU_REG_LOCALS=ON` (`tools/ppu_reg_locals.py`, ported from the
  inFAMOUS 2 / Resistance pass): the 19 lifted PPU chunks are compiled from a
  post-processed copy in `build/reglocals/recompiled` (178 MB, written at
  configure time, `recompiled/` untouched). Guest registers a function has
  written stay in C locals until the next call, tail call, syscall or return
  (`_MODE=dirty`, the default; `full` is the original pass, `none` only the
  two defines), the out-of-line guest accessors become `preserve_most`
  (`INFAMOUS1_PPU_SLOW_PRESERVE`) and their eight runtime globals hidden
  (`INFAMOUS1_PPU_DSO_LOCAL`). This lifter already has restrict `ctx`, the
  `ppu_mm` snapshot and the in-context trampoline, so the gain is small:
  host bench of two chunks about 3-4% fewer instructions per function
  (noise 1%), NDK text of five chunks -0.6..+4.1%, `func_0041DEC8` 238 -> 186
  instructions. All 27,305 functions fuzzed against the originals, 0
  mismatches (`tools/reglocals_fuzz/fuzz_all.sh build/reglocals/recompiled`).
  A PGO profile taken without it does not match the rewritten functions.

Run time (`env.txt`), from the p62xm profile (FIFO thread 19% of its time on
the 2.0 GHz cores, SPU thread 0 audio only at 66% of a core, the prime core
52% busy):

- `INFAMOUS1_RSX_CPUS`, `INFAMOUS1_MAIN_CPUS`, `INFAMOUS1_SPU_CPUS`,
  `INFAMOUS1_AUDIO_SPU` + `INFAMOUS1_AUDIO_SPU_CPUS`, `INFAMOUS1_*_NICE`,
  `INFAMOUS1_ADPF_SPU=1`: infamous1_android.cpp, "Opt-in placement".
- `PPU_SPIN_WFE=1` or `PPU_SPIN_NAP_US=50`: the main thread's job wait
  (25% of the wall clock, on the prime core) stops spinning. The hook on the
  back-edge (recompiled/ppu_recomp_008.cpp, 0x00420B1C) had been lost in the
  2026-12-21 lift and was put back by hand; a re-lift must keep
  `--spin-wait` (tools/rebuild.py PPU_SPIN_WAIT).

## Still to do

1. Speed (see above): 30 fps needs about 1.3 times the current rate. Next:
   the main thread's job wait (event-based instead of polled), the jobs on
   its critical path, entries for module 202's computed-jump targets
   (`tools/relift_jobmod.py --extra`), and a 30 fps cap with paced presents
   once a scene holds 30, for heat.
2. Rendering fixes on Vulkan (inFAMOUS had never been drawn on it): depth
   clamp, the lighting and SSAO passes that are Metal-only today, the HUD.
3. Movies (FFmpeg for Android, as Resistance).

Builds go through the machine queue (`/Users/Shared/r1sweep/slot.lock`).
