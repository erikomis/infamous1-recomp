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
- Napping in the main PPU thread's wait loop (`PPU_SPIN_NAP_US=50`): within
  3% of 0, which is the noise between runs.
- Demon's Souls' `lift_opt.py` (timboat/demons-souls-recomp) over the
  lifted PPU code: `__restrict` contexts, guaranteed tail calls, condition
  register in locals. It runs and draws correctly, at 12.2-12.7 against
  12.5-12.8: the PPU waits on the SPUs, so faster PPU code does not show.
  Its tail pass assumes no lifted firmware writes `g_trampoline_fn`, which
  is false here (`lle/`); `LIFT_OPT_TAIL_NODRAIN` has to be 0.

What limits it now:

- **Heat.** The chip reaches about 105 °C within 30 s and the big core drops
  from 3.2 GHz to 1.7-1.9 GHz. Anything that keeps a core spinning costs
  the cores doing the work.
- **The main PPU thread waits on the SPUs** about half its time, spinning in
  the game's own loop (`func_00420AD8` around `func_0041DEC8`, back-edge
  0x00420B1C). The lifter marks that back-edge (`--spin-wait`) so the wait
  can give up the core: `PPU_SPIN_NAP_US=N` naps N us per pass after
  `PPU_SPIN_US` (default 50) of spinning, `PPU_SPIN_WFE=1` waits in `wfe`.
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

## Still to do

1. Speed (see above): 30 fps needs about 2.4 times the current rate. Next:
   profile-guided optimisation with `-march=armv8.2-a+lse+rcpc+dotprod`
   (`INFAMOUS1_PGO=gen|use`, android/build.sh; +20% in the Heavenly Sword
   port), entries for module 202's computed-jump targets
   (`tools/relift_jobmod.py --extra`), thread placement
   (`INFAMOUS1_REST_CPUS`) and a 720p swapchain for heat.
2. Rendering fixes on Vulkan (inFAMOUS had never been drawn on it): depth
   clamp, the lighting and SSAO passes that are Metal-only today, the HUD.
3. Movies (FFmpeg for Android, as Resistance).

Builds go through the machine queue (`/Users/Shared/r1sweep/slot.lock`).
