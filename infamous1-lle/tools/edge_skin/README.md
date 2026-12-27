# SPU: the skinning of the Edge geometry job as one function a call

Job `jobmod_2e6aac472eee` (image `ec2c0`) is inFAMOUS 1's Edge geometry job.
Its skinning runs as one host function a call, made by the region compiler
(`spu_regions.py --merge`), behind `infamous1-lle/spu_hle_edge_skin.h`,
**off by default** (`INFAMOUS1_EDGE_NATIVE`).

| SPU code | what it does | host code |
|---|---|---|
| `0xDC40` | skin positions | `..._region_0DC40_merged` via `inf1_spu_edge_skin_dc40` |
| `0xDC60` | positions + normals | `..._region_0DC60_merged` via `inf1_spu_edge_skin_dc60` |
| `0xDC78` | positions + normals + tangents | `..._region_0DC78_merged` via `inf1_spu_edge_skin_dc78` |
| `0xF8B8` | the triangle loop of the culling | `inf1_spu_hle_edge_f8b8` (`tools/edge_hle`), also switched by this knob |

Chosen by weight (simpleperf on the tablet, SPU-thread samples): the module
is 12.7%; culling `0xF400`-`0xFFFF` 6.0% (`0xF8B8` 4.0, `0xF400` 1.9),
skinning `0xDC40`-`0xF3FF` 3.1% (`0xE018` 1.0, then five pieces at 0.3-0.4),
functions with no region 1.0%, the other regions 2.5%.

## What the skinning is, and why it was slow

The caller (`0x9740`) calls one of the three entries through a pointer:
r3 matrices (48 bytes each), r4 weights, r5 the bone-link stream, r6 offsets,
r7 control bytes, r8 / r9 / r10 positions / normals / tangents, four vertices
a step, in place. The entry saves r80-r127 in an 800-byte frame (`0xDC90`)
and then runs threaded code: 26 hand-written, software-pipelined pieces
between `0xDFB0` and `0xF3A0` that jump to each other with `bi $rN`, the
address taken from the tables at LS `0x10FC0`-`0x1107F` by the next control
byte. `0xDEE0` takes the registers back and returns.

The region compiler makes a region of every entry, so each piece is its own
C function and every `bi` writes the live registers to the context and reads
them back: dozens of quadwords a jump, for pieces as short as 28
instructions.

## The host code is the region compiler's

An exact version has to do the same fm / fma in the same order with the same
in-place stores (the pieces are pipelined across each other, and padding
vertices are computed and stored like the rest). That is what the region
compiler emits once it sees the pieces as one function, so nothing is written
by hand:

```
spu_regions.py ... --merge DC40:DFB0,E018,E088,...,F3A0 --merge DC60:DFB0,...,E790 --merge DC78:DFB0,...,EFC8
```

(`ROOT[+ROOT..]:MEMBER,...`, toolkit `tools/spu_regions.py`.) For each root it
emits `<prefix>region_<ROOT>_merged(ctx, ls, csr)`: the root and the members
as blocks of one C function. A `bi` whose target is a member is a goto with
the registers in locals; a `bi` to anywhere else leaves as it does from a
region, after writing every register the function changed. Nothing is argued
dead: a merged function's live-out is all 128 registers. The instructions,
their order and the float model (`runtime/spu/spu_region.h`) are the
regions' own. `<prefix>region_<ROOT>_merged_ok(ctx)` says whether local
store holds the constants the function was folded with (the regions' own
test); the wrapper runs the regions when it does not. Without `--merge` the
tool's output is byte for byte what it was, and with it the regions
themselves are unchanged (checked with `cmp` on this module).

Each root gets the pieces its own jump table names (17, 11 and 10 of the
26; `MERGE` in `tools/apply_spu_regions.py`): the line coverage of the fuzz
shows every one of them entered and no other piece ever reached from that
root. The lists decide speed and size only: a jump to a piece that is not in
the list leaves through the context to the regions, as before.

No kernel of the inFAMOUS 2 ports applies here by address (below), so there
was no body to port either.

## How it is hooked

As `tools/edge_hle`: `tools/apply_spu_regions.py` passes its `MERGE` table to
the toolkit, and its `NATIVE` table renames the three regions to
`..._region_0DCxx_lifted`, emits functions with the regions' names that call
`inf1_spu_edge_skin_dcxx` with the region as the fallback, and `#include`s
`../../spu_hle_edge_skin.h`. Guarded by the sha1 of the module, of
`0xDC40`-`0xF400` and of the jump tables; skipped with a note when the
toolkit has no `--merge`; idempotent; no CMakeLists changes.

```
python3 tools/apply_spu_regions.py --toolkit ../ps3recomp-fork --only 2e6aac472eee \
    --skip-at jobmod_2e6aac472eee_ec2c0=0x8520 --extra jobmod_2e6aac472eee_ec2c0=0xE120
```

must print `jobmod_2e6aac472eee_ec2c0: 4 host function(s)` (`tools/rebuild.py`
runs the same for every module).

## Knob

`INFAMOUS1_EDGE_NATIVE` (on the tablet: a line in `<root>/env.txt`)

| value | |
|---|---|
| unset, `0`, `off` | the regions (**default**) |
| `1`, `on`, `all`, `3` | skinning merged + the host triangle loop |
| `skin` or `2`, `cull` | one of the two |
| `check` | both ways on every call, the regions' result kept; 128 registers, pc, the way out and all of local store compared; differences counted, the first ones printed (`INFAMOUS1_EDGE_NATIVE_ABORT=1`: abort at the first). Slow: every skinning call runs twice |
| `stats` | on, counters printed now and then and at exit |

`INFAMOUS1_EDGE_HLE`, when set, still decides the triangle loop by itself.
One line at the first call says the mode:
`[edge native] skinning jobmod_2e6aac472eee 0xDC40/0xDC60/0xDC78: on` and
`[edge hle] jobmod_2e6aac472eee 0xF8B8: on`. **No such line: the wrapper is
not in the build.**

`INFAMOUS1_EDGE_NATIVE_CAPTURE=<file>` with `_CAPTURE_EVERY` (211) and
`_CAPTURE_MAX` (64) writes real calls (registers + local store) for
`t_skin replay`. The capture holds game data: keep it out of the repo.

## Tests (host; nothing in the tree is written)

```
python3 tools/edge_skin/gen.py <gen dir>                 # the module's regions with --merge, outside the tree
python3 tools/edge_skin/mkstage.py <gen dir>/spu_regions.c <stage>   # regions + the lifted reference (exact helpers)
sh tools/edge_skin/mk.sh <stage> <out>
<out>/t_skin fuzz spu/jobmods/jobmod_2e6aac472eee_ec2c0.bin 500000 11 30
<out>/t_skin bench spu/jobmods/jobmod_2e6aac472eee_ec2c0.bin
<out>/t_skin replay <capture file>
python3 tools/edge_skin/mkstage.py <gen dir>/spu_regions.c <stage2> --native && sh tools/edge_skin/mk.sh <stage2> <out2> -DT_GATE
<out2>/t_skin gate ... ; <out2>/t_skin check ...
sh tools/edge_skin/cov.sh <stage> <cov dir>              # line coverage of mut.py's own fuzz runs
python3 tools/edge_skin/mut.py <stage> <work dir> 60 1 <cov dir>/cov.txt
python3 tools/edge_skin/map.py <module A> <module B> 24 <ranges of A>
```

- `fuzz <bin> <cases> <seed> <mutation per 1000>`: three ways from the same
  state: the lifted code (blocks `0xDC40`-`0xF3FF` of `spu_recomp.c` with the
  exact, non-lean helpers), the chain of regions, the merged function. Random
  meshes through each entry (1-4 bones, every control byte the table has,
  1-260 steps, random matrices and weights), with a share of the floats
  replaced by edge values (FLT_MAX, denormals, exponent 255, signed zeros,
  values whose products overflow) and, at the given rate, random bytes in
  the streams, tables and registers, so the code leaves through a register
  to an address that is not a piece. Compared: all 256 KB of local store,
  128 registers, pc, the way out.
- `gate`: the wrapper's `1` against `0` from the same state; `check`: the
  wrapper's own check mode must count no mismatch.
- `mut.py`: single edits in the merged functions' text (an operand, a lane,
  a constant, a store or its address, a jump, a register left out of a
  hand-over, the exact path left out); the fuzz must fail for each. With the
  coverage text only lines the fuzz executes are edited, and the lines it
  never executes are counted by kind.
- `-DSPU_REGION_COVER`: which blocks ran, and how many stretches took the
  exact path.

## Results (2026-12-26, Apple M-series)

- regeneration: with the unpatched toolkit the module's `spu_regions.c`
  comes out byte for byte as it was; with the patched one and no `--merge`
  the same; with `--merge` every old line is still there and only the merged
  functions are new. `spu_recomp.c` and `spu_regions.json` unchanged.
- `fuzz`, 8 runs x 500000 (seeds 11, 12; 0, 3, 30, 300 edge values per
  1000): 4.0 M cases, about 168 M control bytes, 496 M lifted blocks,
  **0 differences** lifted / regions / merged. 10% of the cases leave through
  a register, the rest return. One case never ends (all three ways go round
  for ever on its streams: counted and left out).
- `gate` 300000 and `check` 300000 through the port's wrapper: 0 differences,
  every call taken by the merged functions, the wrapper's own check counts 0.
- The same 4.6 M on the first form (all 26 pieces in every root) and with the
  first generator: 0 differences.
- line coverage (`cov.sh`): 13022 lines of the merged functions counted,
  1154 never run by `mut.py`'s runs: 788 `case .. goto` (a jump from one piece
  to another that no table makes), 354 the hand-over of three ways out,
  12 other.
- mutation, executed lines only: seed 1 54 of 60, seed 2 53 of 60 caught.
  The 13 survivors change nothing that can be seen: for 9 of them
  the same line with garbage in place of the value (or, for a `spr_canon`,
  every +0 made -0; for the select mask, all 31 low bits of the lane) still
  gives 0 differences in 40000 to 150000 cases, so the value is never read again (a
  mask register set again whose uses are folded, a word of r1 that has not
  changed, the sign of a zero that only multiplies and adds read); 2 are a
  lane that the next select replaces; 2 are `spr_canon` of a result of the
  exact forms, which make no -0.
  A 14th, `spr_canon` after an fma left out, did survive the first generator
  for 600000 cases although the sign of that zero is visible: no input made
  a -0 there. The generator now has cases with half of the floats a zero of
  either sign, and values whose products underflow; it catches that edit
  (126 of 50000 cases) and the code still shows 0 differences.
- bench (synthetic meshes, best of 400, 16 / 64 / 256 steps), merged against
  the chain of regions: one bone x1.41 to x1.76, more bones x1.68 to x2.12,
  mixed x1.58 to x1.78; e.g. `0xDC60`, mixed, 256 steps: 19.6 us -> 11.0 us.
  `0xF8B8` (tools/edge_hle): 8602 -> 4697 ns a call, x1.83.
- the tree's regenerated `spu_regions.c` compiles with the regions' flags
  (clang, arm64 Mac), with and without `SPU_REGIONS_NEON`. **Not** built with
  the NDK, not run in the game: no capture exists yet for `t_skin replay`.

What to expect in the game: skinning is 3.1% of the SPU threads' samples and
the triangle loop 4.0%; at these ratios that is about 1.2 + 1.8 points, not
the module's 12.7. `0xF400`'s vertex loop (1.9%) is one region already, its
compares fixed in the runtime; there is nothing left to merge in it.

## Mapping against inFAMOUS 2's Edge job

`map.py` compares two modules word by word and by instruction class (opcode
without operands), printing addresses and lengths only. Against inFAMOUS 2's
Edge module `jobmod_d0d15ec83992_ea2a0` (the EU twin of the US
`6d1c65171899`, for which the PC ports have native kernels: skinning
`0xD0A8`, cull transform `0xA3C8`, culling `0xA798`, vertex decompression
`0x4448`, compression `0x99E8`, indices `0xC7B8`):

- exact words: two common runs of 16 or more instructions, 37 and 16 long
  (`0x10374`, `0x106C0` here), 53 of 13488 words;
- classes: one common run of 24 or more: the 82-instruction entry stub
  (`0x102C0` here, `0xE2A0` there);
- per kernel of theirs, the longest class run found anywhere here: skinning
  30 (register save / restore), cull transform 13 (`0xF5CC`), culling 8,
  decompression 10, compression 11, indices 7;
- per range here: `0xF400` 13, `0xF8B8` 5, `0xFB08` 6, skinning 33.

This is another build of Edge: the same job layout and entry stub, different
kernels (inFAMOUS 1's are the software-pipelined, table-threaded ones). None
of the inFAMOUS 2 kernels can be hooked here by address or reused as a body,
and nothing here corresponds to their decompression / compression kernels.
The other inFAMOUS 2 natives looked at (the PC port's `edge223_native.c`,
the Switch port's `nx_job2xx_native.c`) are for that Edge build and for
other jobs (sort, instance culling, detail levels, water), none for this
module.

Credit: the idea of native Edge kernels checked against the lifted code
register for register and byte for byte, and the capture / compare modes,
come from the inFAMOUS 2 PC port (`edge_kernels_native.c`, MIT, the
infamous2-recomp contributors). No code of it is used.
