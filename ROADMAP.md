# Roadmap

🌐 **English** · [Português (BR)](ROADMAP.pt-BR.md)

Status of the native inFAMOUS 1 (`NPUA80480`) port to macOS/arm64 and what
comes next. `[x]` = done and verified; `[ ]` = to do. Evidence and logs are in
[NOTES.md](NOTES.md); the features brought from the inFAMOUS 2 port are in
[PORT_FEATURES.md](PORT_FEATURES.md).

## Status at a glance (2026-12-28)

- **Runs:** boot, studio logos, Bink videos, the 3D title screen, START, the opening explosion and Cole in the prologue tutorial ("Use the right stick to look up at the chopper"). Played headless with a scripted pad (`tools/play_prologue.sh`); the launcher also starts the game in a Metal window.
- **Speed:** ~44 fps in the menu and cutscenes, headless, on Apple silicon (the console aimed at 30). Gameplay fps on the Mac is not measured yet.
- **Android (experimental):** the same game on a Snapdragon tablet (Lenovo TB390FU, Adreno 825), on Vulkan with on-screen controls, from the menus into the open world. At 720p and draw distance 0.9: 12.5 fps at the first run (2026-12-18), a median of about 21-22 fps walking in the city now, with the same image (checked by video). Not 30 fps yet; the chip sits at its 105 °C ceiling. Details below and in [infamous1-lle/notes/android/README.md](infamous1-lle/notes/android/README.md).
- **Rebuild:** `infamous1-lle/tools/rebuild.py` builds the game from the player's copy in one command; from a clean folder it reproduced the tested build byte for byte and booted to the tutorial.
- **App:** the macOS bundle builds, 72 tests pass (3 optional ones skipped), and its Play button starts the game (`BootCheck: type=2, titleId=NPUA80480`). The install/rebuild screen is on again (not clicked through yet); the self-update is off.
- **Release:** none yet.
- **What is left for a "1.0 playable on Mac":** play the whole story (nobody has gone past the tutorial) and fix what that turns up, and a release of the app. (Moving lighting and SSAO to the GPU, as in inFAMOUS 2, does not apply: this game has no such SPU jobs.)
- **What is left on Android:** a constant 720p 30 fps that does not heat the tablet, with the same image.
- **Not yet:** Windows and Linux.

## History

*Kept as a record of how the port got here.*

- **2026-11-06/08, bring-up:** the LLE boot (firmware, SPURS, `Wws_Job` policy module) on the inFAMOUS 1 fork, modelled on the inFAMOUS 2 port. The boot stalled in `boot4`/`boot5`, with `sys_memory allocate(0x100000)` returning forever (26,865 tries, `ENOMEM` after 125 allocations up to `0x4FF00000`).
- **2026-11-09, the title screen:** the memory window fix (`PS3_MEM_ALLOC_SIZE`) and the HDD boot (`cellGame` `CATEGORY`) got the recomp to the 3D title screen "Press the Start Button", and past the explosion to Cole in the tutorial.
- **2026-11-10, the app and the feature comparison:** the inFAMOUS 2 launcher adapted (own title, paths, ids and settings), anisotropic 16× checked, the lighting-job candidate found, and this roadmap.
- **2026-12-17/18, Android:** the toolkit and the port compiled for `aarch64-linux-android31`, a Vulkan backend for the RSX, on-screen controls; the game ran on the tablet into the world at ~12.5 fps at the pier.
- **2026-12-21/23, Android speed:** NEON paths for the PPU/VMX, the SPU and texture decoding, decals that read their own render target as a Vulkan input attachment (GPU 27 → 7.4 ms), thread placement, less spinning, PGO: 9.5 → 21-23 fps in 10 s windows with Cole moving.
- **2026-12-22, the SPU job map:** a profile showed that this game has no lighting or SSAO job (image 209 is animation), so the inFAMOUS 2 GPU passes do not port.
- **2026-12-27, the RSX path rewritten for speed:** the draw stream stops imitating the console step by step (exact savers in the engine, per-draw memos, multi-draw indirect, constant windows), the SPU runtime (spurt v2) and the main thread's runtime calls get fast paths, two Edge vertex codecs run as host code, and ZeroFG frame generation is an option.

---

## What is missing to be 100% playable

### Repository (quick wins, 2026-11-11)

- [x] The toolkit patch in this repository: `tools/setup_toolkit.sh` and `rebuild.py` looked for `ps3recomp-fork-770660a-with-upstream-prs.patch`, which only existed in the inFAMOUS 2 tree, so a clean checkout could not build. Now in `infamous1-lle/patches/`, made from the toolkit checkout the port builds against: the inFAMOUS 2 patch plus the `PS3_MEM_ALLOC_SIZE` fix. Checked: `setup_toolkit.sh` applies it to a clean clone of `770660a`.
- [x] Screenshots of the port in `docs/screenshots/` and a gallery at the top of the README, as in the inFAMOUS 2 and Resistance repositories (headless frames from `out/start-run`).
- [x] CI for the launcher (macOS, Windows, Linux) and the Python/shell tools (`.github/workflows/`), plus Dependabot for the action pins. Every step was run locally first: the tools' self-tests, the staging, `rebuild.py --check-json`, `npm run typecheck/build`, `cargo test --locked` (72 passed).
- [x] The launcher's UI mock (`launcher/scripts/ui-mock.js`) showed inFAMOUS 2 names, paths and saves.
- [x] `rebuild.py` did not ship `runtime_overrides/cellGame.c` (the HDD boot fix) with the port sources, so a rebuild would have lost it; the staging check caught it. Also `infamous1-lle/README.md`, which the rebuild ships, was missing.

### Blockers

- [x] Boot past the memory window (the allocator ended 256 MB after its base; now `PS3_MEM_ALLOC_SIZE`, 768 MB in `run.sh`). Evidence: `out/boot/boot7.log`, zero `null-write`, 66 allocation calls in total, the whole flow to the Bink videos and "Game State Thread".
- [x] Title screen → gameplay: START (`0x0008`, not ✕) leaves the title; the explosion and the tutorial render (`out/start-run/`).
- [ ] **Play the whole story.** Nobody has gone past the tutorial. `tools/play_prologue.sh` records the first minutes; later missions need a windowed session with a controller.
- [ ] Long-session stability: memory, streaming, freezes and stalls over hours.
- [ ] The full campaign's save and load, checked in a window (the saves manager recognises `BCUS98119_INFAMOUS_*`; no original save was touched).

### Graphics

- [x] Anisotropic filtering up to 16× (`out/aniso-smoke.log`, `out/aniso16/`).
- [x] SMAA + FXAA (2026-11-15): SMAA at the internal resolution, then FXAA after scaling with lower thresholds (0.0833 / 0.0312) for the steps scaling leaves; in the launcher, the F1 menu and `recomplauncher.json`. The launcher's Quality profile is now 4K internal + SMAA + FXAA + 16× + MetalFX. `test_metal_hybrid_aa`; a still comparison only, shimmer in motion not measured.
- [x] Face culling FRONT_AND_BACK (2026-11-15): it was drawn as FRONT (back faces showed); triangles are no longer submitted in that state (`test_cull_both`).
- [x] The fragmented shadow in Erik's screenshot: not a translation error. The game's own 1024×1024 sun-shadow map, filtered over 2×2 texels as on the PS3, steps once per texel under the terrace's low sun (every shadow stage toggled live on the scene: the crop and the compare order are right, the rest change nothing). Above 720p internal, `PS3_SHADOW_FILTER` (auto) now filters over 4×4 texels: Cole's shadow on open ground has smooth edges, same scene before/after (`infamous1-lle/notes/rendering-20261115.md`). Very thin shadows (barbed wire) come out fainter.
- [x] Mesh trimming off at scaled resolutions (2026-11-15): RPCS3's "Disable Mesh Trimming" writes `bi $0` over the first instruction of an Edge geometry function (job `jobmod_2e6aac472eee_ec2c0`, LS `0x8520`), lifted code a RAM patch never reaches; the lifter's `--insn-guard ADDR=SYMBOL:ret` returns there at run time instead (`mesh_trim.c`, `PS3_MESH_TRIM`, as in the inFAMOUS 2 port). Checked: the game takes the guard, both modes render, nothing is lost; holes with trimming on were not seen in the 2x intro close-up compared, so the gain here is not shown yet.
- [~] Pop-in proper: the draw distance is found and has a knob, `PS3_DRAW_DISTANCE` / the launcher's "Draw distance" (`infamous1-lle/notes/popin/README.md`): each scene node's distance class indexes a table of eight distances at `0x78AE90`, read by the "visprog" SPU job. Measured on the rooftop: 10.3k draws a frame at 1x, 17.9k at 4x, live and reversible. Still to see in play: the street, in motion (does what pops in now appear earlier?), and impostor swaps / streaming, which it does not change.
- [x] Supersampling (2026-11-13): an internal resolution above the window's pixels is reduced into the window with a Lanczos filter (MetalPerformanceShaders, `PS3_DOWNSCALE=0` off) instead of the layer sampling it; `tools/test_metal_downscale.py` (a 1-pixel checkerboard reduced 3x comes out an even grey). Not yet compared by eye in a window.
- [~] A/B captures of the image levers on the same scene, with `tools/capture.sh`: native 720p against the Quality profile (3x internal, SMAA+FXAA, anisotropic 16x), the rooftop's chain-link fence at 720p output (`infamous1-lle/notes/aa/`): the wires go from thick and stepped to thin and continuous. Still to do: in motion (shimmer), MetalFX, sharpening.
- [ ] Check the rendering on later scenes (lighting, shadows, water, particles) in a window; the inFAMOUS 2 fixes were found that way.

### Stability

- [ ] Run `tools/profile_run.sh` in gameplay: fps per period and the hottest code, as a baseline before the GPU lighting work.
- [ ] Audio stutters while loading into the intro (2026-11-14, one muted headless run with `AUDIO_WAV`): the 40 s after START have 99 one-block gaps and 468 clicks in the mix, while the intro and the tutorial after it are clean (0-3 clicks per 10 s, no gaps); the mixer falls behind while the game loads. Also 5,109 clipped samples in loud scenes, already in the mix before the volume (the game's own level or the 8-to-2 channel downmix: to check).
- [x] No GPU memory leak (2026-11-14): the inFAMOUS 2 port froze the Mac with one (~100 MB/s of autoreleased Metal objects never freed). Here the footprint stays flat headless, boot through the intro into the tutorial (1.15-1.18 GB over 220 s; the Nov 10 build the same over 90 s); every FIFO drain and every readback now runs in its own autorelease pool anyway.
- [x] First-use shader hitches (2026-11-13): new pipelines build in parallel on a worker pool and each draw waits only for its own, none skipped (from the inFAMOUS 2 port, where the worst hitch went 338 → ~100 ms warm and 3 s → 1 s cold).
- [x] The SPU lifter's lean `shufb` and local-store access (2026-11-13, from the inFAMOUS 2 port, bit-exact by exhaustive tests). A rebuild with it reached the same scenes at the same moments as the build before it, side by side headless; the 4-6% fewer SPU cycles measured in inFAMOUS 2 was not measured here.

### Saves

- [x] Saves manager: list, back up, restore, zip and RPCS3 exchange, tested in temporary folders.
- [ ] Check it on a real session's save, in a window.

### Controls

- [x] Controller, keyboard and mouse mapped through the shared runtime, bindings tested.
- [ ] Every combination of devices in a window (DualSense, DualShock 4, Xbox, keyboard and mouse).
- [x] DualSense adaptive triggers (2026-11-13): the trigger bound to the bolt (R1) clicks and fires at the click, the other resists lightly, a buzz while firing; `test_pad_adaptive` in the toolkit patch, a switch in the launcher and in `recomplauncher.json`.
- [x] The rest of the DualSense (2026-11-13): player lights, the light bar (electric blue, red with hits), gyro aim while holding aim (L1), the first effect clearing the power-save bits another program left, a log line when Steam is running; in `test_pad_adaptive` and the launcher's Controls.
- [ ] Feel them on a DualSense, with Steam quit (Steam Input rewrites the controller's output: that was why nothing reached it in the Resistance ports either).
- [x] Heartbeat at low health (2026-11-13): Cole's hit points found (`[0x8F7580] +0x750/+0x754`, `infamous1-lle/notes/health/`), the inFAMOUS 2 port's heartbeat and the toolkit's `cellPad_host_pulse`; checked by writing his health in the tutorial (on at 30%, faster at 5%, off at 100%, the game's own picture grey and back).
- [ ] The heartbeat with a real hit and a death and respawn (does the pointer follow the new hero?), and silent in cutscenes that keep the world clock running.
- [x] The light bar following Cole's karma (blue/red) from the game's memory: f32 at `0x7D6128` (the save game's image in the progress object `0x7D6110`), ranks from the game's own table (`infamous1-lle/notes/karma/README.md`). Read in the game from Erik's save (50.0, Guardian) and the tutorial's (0, neutral); still to see on a DualSense through a karma change.
- [ ] The in-game menu (F1 / Cmd+, / L3+R3) on this game.

### Rebuild

- [x] Port `infamous1-lle/tools/rebuild.py` to this game (2026-11-11). It was the inFAMOUS 2 recipe. Now: `--code-end 0x55EB44`; the `Wws_Job` policy module cut from guest `0x69E400` (11,648 bytes, found through the program headers; the inFAMOUS 2 one was at `0x8E5B00`); the audio image relifted with its call returns (`relift_spu_returns.py`); `jobmod_542edebc6499_e80` relifted with `0x18BB0`; no data or relocatable modules; the tested EBOOT is APP_VER 01.00, SHA-256 `5e22402a…`.
- [x] A `rebuild.py` run end to end into a clean folder: every step passed (DLC skipped, there is none), `lle/`, `lle_spu/`, `recompiled/` and the whole `spu/` came out byte for byte the same as the tested build, and the new binary went from the logos through the title screen and the blast to the tutorial in a 200 s headless run, with no SPU abort.
- [ ] The install/rebuild screen in the app: turned on again (it runs `rebuild.py`), not clicked through yet.
- [ ] The toolkit step from a network clone inside `rebuild.py` (the run above used `--toolkit` on a clean clone that `setup_toolkit.sh` had patched).
- [ ] Look for the relocatable job lifts of inFAMOUS 2 in this EBOOT in other formats: the scanner found zero blobs with the expected signature (that does not rule out other formats).

---

## After it is playable (improvements)

### Speed: lighting and SSAO on the GPU (does not apply)

In inFAMOUS 2 this took the New Marais walk from 12 to 15 fps and from 21 to 28 fps. In this game there is nothing to move:

- [x] Identify in a gameplay trace the jobs that produce lighting and SSAO (2026-12-22, a profile on the Android tablet): there are none. The heavy SPU jobs are Edge geometry (image 202, 13% of samples: triangle culling and skinning), audio (the task images, 8.7%), the visibility cull "visprog" (4.8%, its result goes back to the PPU in the same frame) and animation (image 209, 3%: not lighting, as this roadmap guessed). Their code shares at most 0.7% of its opcodes with inFAMOUS 2's lighting job, so `gpu_light.c` / `gpu_ssao.c` do not port.
- The speed work went to the SPU runtime, the Edge job, the main thread and the RSX path instead (see Android below; the toolkit changes help the Mac build too).

### Android (experimental)

The device: Lenovo TB390FU, Snapdragon 8s Gen 4 (SM8735, Adreno 825), Android 16, a 120 Hz panel. Every number is 720p with draw distance 0.9 (never lower), walking a fixed route in the city, median of the run; the picture of every change is checked by recording a video and scanning it for flicker.

Done:

- [x] The port on Android (2026-12-18): Vulkan backend for the RSX, on-screen controls, the game copied with `push_data.sh` from the owner's own install, saves copied and never overwritten. ~12.5 fps at the pier.
- [x] First speed pass (2026-12-21/23): NEON paths for PPU/VMX, SPU and texture decode; decals that read their own render target as an input attachment (259 colour copies a frame to 0, GPU 27 → 7.4 ms); thread placement off the slow cores; naps instead of spinning in the main thread's job wait; Adreno turbo off and ADPF told each frame's CPU time; two visibility-cull leaves as host code (29 M calls checked, 0 differences); PGO. 9.5 → 21-23 fps in short windows.
- [x] Build flags (2026-12-27): ThinLTO, hot symbol order, `cortex-a720` tuning, PPU registers as locals, SPU float in the SPU's own round-to-zero (`SPU_FLOAT_RZ=1`).
- [x] The RSX thread stops imitating the console step by step (2026-12-27), each piece exact and checked on the device before it went on by default:
  - FIFO register stores straight to the state, constant packets in one go (36 M words checked, 0 mismatches);
  - seven engine savers (fragment-program, geometry, vertex-texture, layout and surface memos, no texture copy, leaner binds) and a cross-frame draw-state memo;
  - Vulkan per-draw memos (descriptor generations, draw memo, descriptor-set merge), the vertex buffer bound once at a common base (`VK_VB_BASE`), the vertex and fragment constants read through moving windows instead of rebinding per draw (`VK_VS_WINDOW`, `VK_FS_WINDOW`);
  - multi-draw indirect (`VK_MDI`): runs of about 6 draws become one indirect call, 0 differences in verify mode.
  - Measured together: 21.3 / 22.1 fps against 19.0 / 18.2 without them on the same route (+12-17%), clean video.
- [x] SPU runtime fast paths (spurt v2: fence, inline channels, direct DMA) and the main thread's runtime calls (`PS3_PPU_LEAN`); the main thread waits on its SPU jobs with a futex.
- [x] Two Edge vertex codecs as host code (`INFAMOUS1_NATIVE_EDGE`), exact under the SPU's round-to-zero: 1.04 M calls checked on the device, 0 differences; without `SPU_FLOAT_RZ` they fall back to the old path by themselves.
- [x] ZeroFG frame generation as an option (`PS3_FRAMEGEN=1`, off): about 28-31 fps shown from 15-20 real frames, 1.2-1.8 ms of GPU per generated frame, 65-83 ms latency; one smeared frame over a camera cut in a minute of play. Under it, `PS3_FPS_CAP` caps the real frames.
- [x] A 30 Hz frame-rate hint to the panel (`PS3_SURFACE_FPS=30`) and a 30 fps cap, so the 120 Hz panel and the GPU do not work for frames nobody sees.

To do:

- [ ] **A constant 720p 30 fps, cool.** Two chains each take more than 33 ms: the RSX thread (~78-82% busy; ~3 ms a frame waiting on fences, ~3.5 ms handing frames to the presenter) and the main thread waiting on its SPU jobs (visibility cull → Edge geometry). Both have to come down.
- [ ] The fragment-constant window holding the pixel block next to the vertex slot (fixed in 5d95e22; on the device before it, 84% of draws fell back), and the bindless texture table (`VK_TEX_TABLE`, off: in the model, mean multi-draw run 5.5 → 8.5, 12.7% fewer backend instructions per draw). Both to measure on the device.
- [ ] The heat: the chip sits at 105 °C and is throttled to 2.3-2.6 GHz; with frame generation on, fewer presents (one per 30 Hz slot).
- [ ] Long sessions and the rest of the story on the tablet.

### Ultrawide and the HUD

- [ ] Map the cameras and the final composite shader. The existing camera patch is limited to the inFAMOUS 2 EBOOT hash, so the option is hidden here.

### The app

- [ ] Install/rebuild wizard (see Rebuild).
- [ ] Self-update with its own endpoint and key; the inFAMOUS 2 ones are not active.
- [ ] A signed release `.dmg`.
- [ ] RecompLauncher: the profile (`recomplauncher.json`), the launcher's headless `--prepare` and `--play`, and `scripts/package-recomplauncher.sh` are in (2026-11-12), and the game is listed on recomplauncher.com (`infamous1-recomp`). v0.1.2 shipped that zip, v0.1.3 did not: the release workflow now builds it, and under RecompLauncher the settings, the build, saves and logs go in its `{data}` folder (2026-12-23). Still to do: a release with that zip, and a full prepare on a clean Mac through RecompLauncher (launcher README, "RecompLauncher").

### Other platforms

- [ ] Windows and Linux.

### Out of scope for now

- Secondary missions that are repetitive: game design, not a technical defect.

---

## Problems of the original game

Raised by Erik (2026-11-10), with the technical plan for each item. Image and speed problems the port attacks by nature (runtime levers); game-logic problems need surgical patches in the lift (`game_patches.cpp` / runtime overrides), each a reverse-engineering job of its own.

### High priority

| Problem | What happened in the original | Plan in the port | State |
|---|---|---|---|
| FPS drops | Dips during explosions, fights and busy areas | 1) The recomp already runs ~44 fps on the Mac (the console aimed at 30). 2) The lighting/SSAO GPU move does not apply here (no such jobs); the CPU paths were sped up instead (Android: 9.5 → 21-22 fps at 720p). 3) The shader cache avoids translation hitches | 🟡 partial (Android not at 30 yet) |
| Aliasing | Jagged edges on buildings, wires and objects | `PS3_AA=fxaa/smaa` + `PS3_UPSCALE=metalfx` + `PS3_RES_SCALE=2` (1440p), already in the launcher; static A/B on the rooftop fence done (`infamous1-lle/notes/aa/`), in motion still to see | 🟢 available, still-frame A/B validated |
| Climbing | Cole grabbed unwanted objects or missed the right point | A logic patch in the lift: map the raycast/grab (`game_patches.cpp`); may need tuning by constant | ⚪ not started (heavy) |
| Pop-in | Objects and detail appeared as the player got close | Streaming already runs from a local SSD (faster than the PS3). Draw distance: the game's distance table, scaled by `PS3_DRAW_DISTANCE` (launcher "Draw distance") | 🟡 partial (knob in, to try in play) |

### Medium priority

| Problem | What happened | Plan in the port | State |
|---|---|---|---|
| Camera | Bad framing in tight spaces and while climbing | Map the camera framing/collision functions in the lift and adjust; note that `PS3_ASPECT=21:9` is separate and also pending | ⚪ not started |
| Combat | Enemies with high accuracy attacking from far away | A logic patch: find the accuracy/range constants in the game code | ⚪ not started |
| Enemy AI | Repetitive behaviour, unnatural reactions | Same: each behaviour is a change point; high cost, subjective gain | ⚪ not started |
| Checkpoints | Stretches that forced frustrating repeats | Find the respawn/save points in the game code and loosen the spacing | ⚪ not started |
| Textures | Surfaces with low definition and sharpness | **Validated 2026-11-10**: aniso 16×; plus `PS3_RES_SCALE`, `PS3_SHARPEN` and MetalFX in the launcher; texture mods (PNG packs) also available | 🟢 validated |

### Order of attack

1. **Validate the image presets** (AA + `RES_SCALE` 1440p): capture A/B, immediate, zero risk (no game code touched).
2. **`profile_run.sh`**: fps per period and the hottest code in gameplay, a baseline before the GPU lighting.
3. ~~**GPU lighting/SSAO**~~: does not apply (no such jobs in this game, 2026-12-22); the speed work is on the CPU paths and the RSX thread (Android section).
4. **Pop-in/LOD**: hunt for the streaming constants in the EBOOT.
5. **Camera / climbing / combat / AI / checkpoints**: each a reverse-engineering project of its own, by order of annoyance.

### Technical notes

- Logic patches follow the pattern of `game_patches.cpp`: filtered by the program-header hash, never apply an inFAMOUS 2 patch to this EBOOT.
- Every image validation is a capture A/B (`tools/capture.sh`) on the same scene, with the machine idle (`tools/profile_run.sh` serialises itself).
- Every speed change keeps the picture identical: verify modes on the device first, then a recorded video scanned for flicker; the draw distance never goes below 0.9.

---

## Done and finished

### Boot and pipeline

- [x] LLE boot with the firmware (liblv2, libsysmodule, libsre) on the inFAMOUS 1 fork.
- [x] Extractor for the job modules embedded in the EBOOT (`extract_eboot_jobmods.py`), their lifting (`lift_spu_jobs.sh`, `lift_datamods.py`, `lift_relocmods.py`) and the SPU returns (`relift_spu_returns.py`).
- [x] HDD boot: `cellGame` reads `CATEGORY` from `PARAM.SFO`; `run.sh` passes `PS3_BOOT_PATH`. Isolated test `tests/test_game_boot.c`.
- [x] The memory window (`PS3_MEM_ALLOC_SIZE`).
- [x] The recursive clean-up found with the file-system trace (`func_00105550`).

### From the menu to gameplay

- [x] Studio logos, Bink videos (`splash_america.bik`, `tv_default_feed_2x2.bik`), music and streaming.
- [x] 3D title screen, START, the explosion, Cole in the tutorial.
- [x] `tools/play_prologue.sh` re-anchored on the evidence of `out/start-run` (the world starts at 145-200 s).

### Graphics and performance

- [x] Metal window at 1280×720, 32 shader pipelines compiled at boot.
- [x] Anisotropic filtering up to 16×.
- [x] ~44 fps in the menu and cutscenes, headless.
- [x] Android on Vulkan, from the menus into the world, 720p at about 21-22 fps walking (see the Android section).

### App and tools

- [x] Tauri launcher adapted (title, paths, ids, settings, English/Portuguese), 72 tests pass, bundle built.
- [x] Install detection by `PARAM.SFO` (`NPUA80480`); saves `BCUS98119` accepted, `BCUS98125` rejected.
- [x] `tools/capture.sh` falls back to the toolkit's venv or `python3`.
