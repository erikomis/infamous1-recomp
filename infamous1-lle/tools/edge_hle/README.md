# SPU HLE: the triangle loop of the Edge geometry job

Job `jobmod_2e6aac472eee` (image `ec2c0`) is inFAMOUS 1's Edge geometry job.
The loop of its triangle culling has host code in
`infamous1-lle/spu_hle_edge.h`, **off by default** (`INFAMOUS1_EDGE_HLE`).

| SPU code | what it does | host code |
|---|---|---|
| `0xF8B8` (loop `0xF8C0`-`0xFAFC`) | four triangles a turn: two quadwords of 16-bit indices read at r3, twelve transformed vertices looked up, bounds / area / winding tested, the triangles that stay written back at r3, packed, in place | `inf1_spu_hle_edge_f8b8` |

Chosen by weight (profile of 69771 samples): `0xF8B8` 3.44% of all CPU
samples, the hottest function of the job (10.1% self in total). Next:
`0xF400`'s own vertex loop 1.69%, `0xE018` 0.87%; nothing else over 0.4%.
`jobmod_e8de8458194f` is 3.3% in total, its top function 0.96%.

Not replaced: `0xF400` (set-up and the vertex transform loop: its loop is not
at the function's entry, so it cannot be handed over the way this one is, and
it is already straight-line NEON), `0xFB08` (the twin for the other winding:
no samples), the epilogue `0xFDE0` and everything else.

## Not a leaf, and how that is handled

`0xF400` -> `0xF8B8` -> `0xFDE0` is hand-written, software-pipelined assembly
that jumps from piece to piece with the whole register file as its state.
There is no calling convention to rely on, so nothing is argued dead. The
loop has no DMA, no channel access and no call.

The loop's head is the function's entry. The host code runs every turn
**but the last** (while r80 != 0), writes the registers the loop carries back
to the context, and then calls the lifted region, which runs the last turn,
the epilogue and the jump out as it always does. So all 128 registers, pc and
every byte of local store are the region's, on any input.

`sets.py` derives the register sets from the region's text and the host
code's and checks the four statements this rests on:

```
region 0xF8B8 reads at entry (IN, 72): 0-8,12-15,17-18,22-26,28-46,48-62,80-97
the loop assigns every turn (LOOP, 53): 0,2,23-24,30-31,34,36,38-39,41,44,47,49,51-56,58-59,61-73,80-97
  carried, IN & LOOP (41): 0,2,23-24,30-31,34,36,38-39,41,44,49,51-56,58-59,61-62,80-97
  only written, LOOP - IN (12): 47,63-73
the region writes on its way out (OUT, 58): 0-2,6,12-14,23-24,30-31,34,36,38-39,41,44,47,49,51-56,58-59,61-73,80-97
ok    1. host writes == IN & LOOP
ok    2. host writes nothing in IN - LOOP
ok    3. LOOP is a subset of OUT
ok    4. host reads only registers in IN
```

r47 and r63-r73 are written by every turn and read by none before being
written, so the region's last turn leaves them as it would have.

The host code hands the whole call to the region (from the first turn) when
the shuffle masks r6, r7, r13-r15, r17, r18, r28, r29, r32, r40, r57 are not
the constants `0xF400` sets, or r33 (a quadword shift count) is not 0 or
>= 16. In the game neither happens (`not_consts`, `not_shift` in the stats).

## How it is hooked

As `tools/cull_hle`: `tools/apply_spu_regions.py` (table `NATIVE`) renames
the region to `..._region_0F8B8_lifted`, emits a function with the region's
name that calls the host function with the lifted body as its fallback, and
`#include`s `../../spu_hle_edge.h`. Guarded by the sha1 of the job module and
of the loop and epilogue bytes; idempotent; no CMakeLists changes.
`python3 tools/apply_spu_regions.py --native-only` must print
`jobmod_2e6aac472eee_ec2c0: 4 host function(s)`: this one and the three
skinning entries of `tools/edge_skin` (1 when the toolkit's `spu_regions.py`
has no `--merge`).

## Knob

`INFAMOUS1_EDGE_HLE` (on the tablet: a line in `<root>/env.txt`)

| value | |
|---|---|
| unset, `0`, `off` | the region's own code (**default**) |
| `1`, `on` | host code |
| `check` | both on every call, the region's result kept. Registers, pc and local store compared; differences counted, the first ones printed (`INFAMOUS1_EDGE_HLE_ABORT=1`: abort at the first) |
| `stats` | host code, counters printed now and then and at exit |

With `INFAMOUS1_EDGE_HLE` unset, `INFAMOUS1_EDGE_NATIVE` (`tools/edge_skin`:
`1`, `cull`, `check`, `stats`) switches this loop too.

One line at the first call says the mode, e.g.
`[edge hle] jobmod_2e6aac472eee 0xF8B8: on`. **No such line: the wrapper is
not in the build.** Counters: `calls`, `host_turns` (`slow`: turns computed
with the exact operations), `last_turn_only` (calls of one turn, all the
region's), `not_consts`, `not_shift`, and under `check`: `checked`,
`skipped` (calls check cannot bound: the region alone), `MISMATCH`.

Other variables: `INFAMOUS1_EDGE_HLE_FULL=<n>` (check: all 256 KB of local
store every n-th call, default 64; the output window, the count and the
frame slot otherwise), `INFAMOUS1_EDGE_HLE_DUMP=<file>`,
`INFAMOUS1_EDGE_HLE_CAPTURE=<file>` with `_CAPTURE_EVERY` (499) and
`_CAPTURE_MAX` (128): real inputs for `fuzz replay` / `fuzz benchreplay`.
The capture holds game data: keep it out of the repo.

## Float semantics

The regions' model (`runtime/spu/spu_region.h`): FPCR round toward zero +
flush to zero; plain NEON unless a result reaches FLT_MAX or a compare's
operand has exponent 255, which the region tests per turn and then computes
again with the exact `spr_r_*` forms. The host code makes the same test
before the turn stores anything and computes that one turn with the exact
forms, then goes on with plain turns.

Where the time goes: shufb by a known mask is a word shuffle or one TBL;
the twelve vertex addresses are integers; a compare is one FCMGT. The last
is general: with `-frounding-math` clang turns the regions' vector compares
(`_mm_cmpgt_ps` / `_mm_cmpeq_ps` in `spu_region_neon.h`) into four scalar
FCMPE each. Writing them as FCMGT / FCMEQ in the runtime made this region
10-17% faster by itself in the bench; not done here (it is the runtime's).

## Tests (host; nothing in the tree is written)

```
sh tools/edge_hle/build_fuzz.sh <out dir> [-DEDGE_SELFTEST]   # out dir outside the repo
<out>/fuzz spu/jobmods/jobmod_2e6aac472eee_ec2c0.bin 150000 7
<out>/fuzz on spu/jobmods/jobmod_2e6aac472eee_ec2c0.bin 100000 7
<out>/fuzz replay <capture file> 16
<out>/fuzz bench spu/jobmods/jobmod_2e6aac472eee_ec2c0.bin
python3 tools/edge_hle/mutate.py <work dir> 20000 8
MUTATE_EQUIV=1 python3 tools/edge_hle/mutate.py <work dir> 20000 8
python3 tools/edge_hle/sets.py
```

- `fuzz`: whole meshes through `0xF400` (random matrices, vertices, indices,
  windings, viewports) and `0xF8B8` entered directly with random registers
  (edge floats, FLT_MAX exactly, signed zeros, exponent-255 compare operands
  built by selb, counts with lanes at 0, unaligned pointers, wrapped
  windows, wrong masks, r33 anywhere). Three comparisons:
  1. check mode on every call: host turns + region against the region
     alone, 128 registers, pc, return value, all 256 KB of local store;
  2. turn by turn: one host turn against the region's own one-turn code
     (cut mechanically from the region's text by `build_fuzz.sh`), every
     register but r47, r63-r73, and all of local store;
  3. `-DEDGE_SELFTEST`: a plain turn in which any single operation meets the
     region's own "compute again" rule is a failure.
- `fuzz on`: mode `1` against the regions from the same state, the jump out
  included.
- `mutate.py`: single-edit bugs in the host code; the fuzz must fail for
  each. `MUTATE_EQUIV=1`: edits that provably change nothing (reasons in the
  list); the fuzz must not fail for those.

## Results (2026-12-22, Apple M-series)

- fuzz, 8 seeds x 150000 cases (4 plain, 4 `-DEDGE_SELFTEST`): 1.2 M cases,
  29.4 M host turns (about 4.1 M of them exact), **0 differences** at the
  function's end and turn by turn. After `--native-only` on the tree, from
  the wrapped file: 30000 more, 0 differences.
- `fuzz on`: 100000 cases, 0 end differently.
- mutation: 117 of 117 caught; 7 of 7 equivalent edits not caught.
- bench (synthetic meshes, 252 turns a call): region 50-59 ns a turn, host
  27-33 ns: x1.6 to x2.0. The turn has no data-dependent branch but the
  range test, so a capture from the game should show the same ratio
  (`fuzz benchreplay`).
- One hang seen in a fuzz run was the harness's: a random return address of
  0xFB08 made the region's jump out a real call into the twin loop with
  garbage. The generator now moves such an address.
