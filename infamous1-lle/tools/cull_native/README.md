# cull_native: the visibility job's record walker as one host function

`jobmod_50f371dc382d` walks a record stream (opcode byte, jump table at LS
0x4D9C) and culls boxes against the view.  Its region build already has a
"merged" function for the walker (`..._region_05028_merged`), but that function
leaves through the context at every chunk end (spill ~100 registers, tail call
the tag wait region, come back through the 0x5028 wrapper and load 108
registers again) and reloads 75 registers after each helper call.

`gen.py` makes `cn_walk_gen()` out of that same merged function:

* **slice**: backward liveness over the merged function's statements, keeping
  only what reaches an LS store, a call, a channel access, a branch, or one of
  the registers in KEEP (r1, r3 and r80..r127).  Everything else is dropped.
  Arguments of each callee are in `ARGS` in gen.py.
* **hand blocks** (`hand_blocks.c`): the three places where the merged function
  left through the context are replaced by straight code:
  `04D98` (jump table dispatch as a `switch`), `05008` (tag wait: the body of
  region 0x5010 inline, then `goto L_05028`), `05010` (not reachable any more).
  A block marked `core` is always used; any other block is an optimisation and
  is left out by `--no-hand`, which gives the plain slice to compare against.

What is exact: every LS byte, the DMA/channel sequence, and r1, r3, r80..r127 at
every exit.  Scratch registers (r0, r2, r4..r79) are **not** reproduced at exit;
the SPU ABI makes them dead there, and `spu_hle_cull.h` already relies on the
same rule.  The 0x4460 output flush spills r80..r88 into its frame, which is
why the callee-saved set is kept exact and not just "live".

Left on the old path: the 0x06CF8 entry, an unknown jump table target
(counted as `odd_target`, never seen), the interrupt exits of the tag wait, and
any module state where `..._merged_ok()` is false.

## Knob

`INFAMOUS1_CULL_NATIVE` (read once; on its own, whatever `INFAMOUS1_CULL_WALK` says; the helpers it calls,
0x4778 and 0x7AE0, are still chosen by `INFAMOUS1_CULL_HLE`):

| value   | effect |
|---------|--------|
| `0`/`off` | old behaviour |
| unset/`1` | native walker (default: +5% fps in the in-run A/B on the tablet; `check` found 0 differences in 6.29M chunks) |
| `check` | run native, then put the state back and run the old walker on the same input; keep the old result; count and print differences in way out, registers, MFC fields and LS |
| `stats` | native, with per chunk counters |

With `check`: `INFAMOUS1_CULL_NATIVE_CAPTURE=<file>` writes every Nth chunk
(input and old result) for the host tests (`_CAPTURE_EVERY`, `_CAPTURE_MAX`),
`INFAMOUS1_CULL_NATIVE_DUMP=<file>` writes the first differing chunks,
`INFAMOUS1_CULL_NATIVE_ABORT=1` stops at the first difference.

A unit of check is "0x5028 to the next 0x5028 or the exit".  Units where the
native walker reaches the 0x4460 flush are not compared (the flush does PUTs and
atomics that can not be run twice); they are counted as `skipped(flush)`.

## Tests

    WALK_SRC=<spu_hle_cull_walk.h> sh tools/cull_native/build_test.sh <dir> [--no-hand]
    <dir>/cntest replay <capture> [variants [seed]]   # old vs native, chunk by chunk
    <dir>/cntest bench  <capture> [rounds]            # ns per chunk, old vs native

`replay` with variants also runs each captured chunk with its record stream and
registers disturbed, in a child process with a time limit, and compares again.

## After a toolkit change

`apply_spu_regions.py` calls gen.py's `apply()` in its NATIVE step (also with
`--native-only`).  If the merged function's text changes shape, gen.py stops
with an error, the file is left without `cn_walk_gen` and the knob does nothing; fix gen.py, then run the tests
and a `check` session before turning the knob on.
