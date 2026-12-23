# SPU HLE: the box-against-plane-tree test of the visibility job

Job `jobmod_50f371dc382d` (image `e3d90`, 16992 bytes at LS 0x4000) is
inFAMOUS 1's visibility job. Two of its functions have host code in
`infamous1-lle/spu_hle_cull.h`, **off by default** (`INFAMOUS1_CULL_HLE`).

| SPU function | what it does | host code |
|---|---|---|
| `0x4778` | a box against the plane tree: four planes in a row, then 32-byte nodes with a pending-node stack in its 288-byte frame; r3 = in or out | `inf1_spu_hle_cull_4778` |
| `0x7AE0` | unpacks a quantized box (8 bytes) to min/max floats | `inf1_spu_hle_cull_7ae0` |

Not replaced: `0x7598` (box through a matrix). Its region is already
straight-line NEON that writes one register back; host code would be the same
instructions. The record walk (`0x4A90`, the 15-entry jump table at `0x4D9C`,
handlers `0x5334` / `0x53B4` that call the three) and the job's DMA stay
lifted.

## How it is hooked

Regions call each other directly as C functions, so `spu_replace_function()`
would never be reached. The hook is inside the region file:
`tools/apply_spu_regions.py` (table `NATIVE`) renames the region body to
`<region>_lifted`, emits a function with the region's own name that calls the
host function with the lifted body as its fallback, and `#include`s
`../../spu_hle_cull.h` in front of it. So the host code is compiled inside
`spu/jobmod_50f371dc382d_e3d90/spu_regions.c` with the regions' own flags in
every build (Mac and Android), and **no CMakeLists changes**.

The step is guarded by the sha1 of the whole job module
(`50f371dc...5ec0`) and of the two functions and the jump table; any other
image keeps its regions and the tool prints `0 host function(s)`. It is
idempotent, and a full run of the tool (rebuild.py's jobs step) does it last.

## Knob

`INFAMOUS1_CULL_HLE` (on the tablet: a line in `<root>/env.txt`)

| value | |
|---|---|
| unset, `0`, `off` | the regions' own code (**default**) |
| `1`, `on` | host code |
| `check` | both on every call. The region's result is the one kept, so the game stays correct; every difference in the registers or local store is counted, the first 16 printed (`INFAMOUS1_CULL_HLE_ABORT=1`: abort at the first) |
| `stats` | host code, with counters printed every 2^20 calls and at exit |

One line at the first call says which mode is in force, e.g.
`[cull hle] jobmod_50f371dc382d 0x4778/0x7AE0: on`. **No such line means the
wrapper is not in the build** (the `--native-only` step was not run). Under
`stats` / `check` the `native=` counters say how many calls the host code
took; `bail=` are calls handed to the region (a stack pointer that is not a
multiple of 16).

Other variables: `INFAMOUS1_CULL_HLE_FULL=<n>` (check: all 256 KB of local
store every n-th call, default 64, the stack window otherwise),
`INFAMOUS1_CULL_HLE_DUMP=<file>` (the first differing case's input),
`INFAMOUS1_CULL_HLE_CAPTURE=<file>` with `_CAPTURE_EVERY` (2003) and
`_CAPTURE_MAX` (256): appends real inputs (registers + local store, 258 KB
each) for `fuzz replay`. The capture holds game data: keep it out of the repo.

## Float semantics

The regions' exact model (`runtime/spu/spu_region.h`): FPCR round toward zero
+ flush to zero, checked `spr_r_*` forms where a result could reach FLT_MAX
or an operand has exponent 255. Fast path (plain NEON) when |box| < 2^36 and
|plane| < 2^60 (tested per node); otherwise the same body with the checked
operations.

## What is reproduced

- `0x4778`: r3; r0, r1 and r80-r127 untouched, as the program leaves them;
  pc; every local-store write in program order (the back chain at r1 - 288,
  the pending stack). **Not** reproduced: r2 and r4-r79, the function's
  scratch.
- `0x7AE0`: all 128 registers as the region leaves them (it writes r63 only),
  pc, the two output quadwords.

`live.py` (liveness over the whole lifted image, the record walk's jump table
included) shows no volatile register is read after any of the return sites,
even if the job manager's API calls are assumed to read r3-r79:

```
after return to 0x05384 (call in block 05334): live = 1,3,80-127   volatile live (2,4-79): none
after return to 0x05404 (call in block 053B4): live = 1,3,80-127   volatile live (2,4-79): none
after return to 0x05348 / 0x053C8 (0x7AE0):    live = 1,80-127     volatile live: none
```

Run: `python3 tools/cull_hle/live.py spu/jobmod_50f371dc382d_e3d90/spu_recomp.c 5348 5384 53C8 5404 --ind-uses=3-79`.

## Tests (host, nothing in the tree is written)

```
sh tools/cull_hle/build_fuzz.sh <out dir>          # out dir outside the repo
<out>/fuzz spu/jobmods/jobmod_50f371dc382d_e3d90.bin 300000 7
<out>/fuzz replay <capture file> 16                # inputs captured from the game
<out>/fuzz bench
python3 tools/cull_hle/mutate.py <work dir> 60000 8
```

- `fuzz`: random trees, boxes, edge floats (denormals, infinities, NaN
  patterns, FLT_MAX), a lattice mode (exact ties, signed zeros), ties built
  from the program's own sums, magnitudes around both bounds, trees and boxes
  under the frame, unaligned and out-of-range pointers, stack pointers
  anywhere. Every call compares the registers above, pc and all 256 KB of
  local store. Walks that may not end or may be very long run in a child with
  a time limit.
- `mutate.py`: single-edit bugs put into the host code one at a time; the
  fuzz must fail for each. This is the measure of how much the fuzz can be
  trusted.

Results are in the hand-off report of the session that added this (2026-12-22).
