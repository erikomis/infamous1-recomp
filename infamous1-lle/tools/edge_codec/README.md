# SPU: the vertex attribute codecs of the Edge geometry job as one function a call

Job `jobmod_2e6aac472eee` (image `ec2c0`) is inFAMOUS 1's Edge geometry job.
Its generic vertex attribute decoders and encoders run as one host function a
call. The region compiler makes these functions (`spu_regions.py --merge`, with
`MERGE_COND_LEAVE`). They sit behind `infamous1-lle/spu_hle_edge_codec.h` and
are **off by default** (`INFAMOUS1_NATIVE_EDGE`).

| SPU entry | what it does | host code |
|---|---|---|
| `0x9AC0` | decode F32 | `..._region_09AC0_merged` via `inf1_spu_edge_codec_9ac0` |
| `0x9C40` | decode F16 | `..._region_09C40_merged` via `inf1_spu_edge_codec_9c40` |
| `0x9E40` | decode U8 / U8N | `..._region_09E40_merged` via `inf1_spu_edge_codec_9e40` |
| `0x9E50` | decode S16 / S16N | `..._region_09E50_merged` via `inf1_spu_edge_codec_9e50` |
| `0xA000` | decode X11Y11Z10N | `..._region_0A000_merged` via `inf1_spu_edge_codec_a000` |
| `0x6318` → `0xAE00` | encode F32 | `..._region_06318_merged` via `inf1_spu_edge_codec_6318` |
| `0x62E8` → `0xB300` | encode F16 | `..._region_062E8_merged` via `inf1_spu_edge_codec_62e8` |
| `0x62B8` → `0xB080` | encode S16 | `..._region_062B8_merged` via `inf1_spu_edge_codec_62b8` |
| `0x62D0` → `0xB600` | encode U8 | `..._region_062D0_merged` via `inf1_spu_edge_codec_62d0` |
| `0x6300` → `0xB880` | encode X11Y11Z10N | `..._region_06300_merged` via `inf1_spu_edge_codec_6300` |

The decoders are reached through the format table at LS `0x10640`
(`bisl $r0, $r54` at `0x93E4`, so they return to `0x93E8`). The encoders are
reached through the switch at `0x6280` inside `0x5E90`, which `0x4914` calls.
Each stub at `0x62B8`-`0x6318` sets r3, r4, r8, r9 and r10 and branches to its
encoder.

## Not inFAMOUS 2's kernels

inFAMOUS 2's port has three hand-written kernels for its Edge job:
`dec_pos_u16`, `dec_uv24` and `enc_f3_2x111110` (infamous2-pc, MIT). They do
not apply here. inF1's module has none of their signatures:

- no UV24 selector rows (`0x80010203`, `0x90111213`);
- no `0x46352E7C` / `0xC6353150` constants;
- no `0x003FF800` mask;
- no `cuflt` at all (inF2's module has 27).

So inF1 has no u16 fixed-point position stream. It uses Edge's stock
per-attribute codecs instead, listed above. Only the method carries over: the
same per-call wrapper and check mode as inF2's port. No code was copied.

## Why they were slow

Each loop of these codecs leaves its body with `binz $rc, $rt`, a
conditional return through a register. The region compiler rejected any piece
with such a "computed conditional jump", so the 12 pieces `9B78`, `9D40`,
`9F40`, `A050`, `A7C0`, `AF58`, `B1D8`, `B478`, `B758`, `BA20`, `CB78` and
`D1C8` stayed lifted code. Each lifted turn (four vertices) costs:

- a trampoline;
- `spu_indirect_branch`;
- a region hook;
- context memory traffic on every instruction.

## The change

- **`ps3recomp-fork/tools/spu_regions.py`:** under `--merge` only, when a
  member of a merge group has `binz $rc, $rt`, the piece is split into an `if`
  and a `leave` through the register, with the group as its successors. The
  flag `MERGE_COND_LEAVE = True` marks a toolkit that can do this. Without
  merges the output is byte-identical to before; this was checked against the
  tree's `spu_regions.c`.
- **`tools/apply_spu_regions.py`:** adds the `MERGE_COND` groups, which are
  used only with such a toolkit, and a third NATIVE entry. That entry is
  guarded by the sha1 of each code range and of the format table. It is
  skipped with a note when the merged functions are missing.

## Knob

`INFAMOUS1_NATIVE_EDGE`:

| value | mode |
|---|---|
| unset / `0` | off: the region and the lifted loops, exactly as before |
| `1` | on |
| `2` | check: run both ways on copies and compare every register and every LS byte; print `[native-edge] calls N, native M, fallback F, check C, MISMATCH X` every ~5 s and at exit |
| `3` | stats only |

Related variables:

- `INFAMOUS1_NATIVE_EDGE_ABORT=1`: abort on the first mismatch.
- `INFAMOUS1_NATIVE_EDGE_CAPTURE=<file>`: record calls ("ECDC" records) for
  `t_codec replay`.

This knob is not the same as `INFAMOUS1_EDGE_NATIVE`, the skinning knob.

The codecs touch local store only. They do no DMA and use no channels, so the
spurt v2 fence skip (`ctx->mfc_fence_ok`) does not concern them.

## Tests (host, arm64 Mac)

```sh
python3 gen.py W/gA                          # regions with the codec merges (scratch)
python3 mkstage.py W/gA/spu_regions.c W/st1  # reduced regions + lifted reference
sh mk.sh W/st1 W/o1
W/o1/t_codec fuzz ../../spu/jobmods/jobmod_2e6aac472eee_ec2c0.bin 20000 <seed> <mut>
python3 mkstage.py W/gA/spu_regions.c W/stN --native && sh mk.sh W/stN W/oN -DT_GATE
W/oN/t_codec gate  <bin> 5000 7 0            # wrapper off vs on
INFAMOUS1_NATIVE_EDGE=2 W/oN/t_codec check <bin> 5000 8 30
W/o1/t_codec bench <bin> 100
python3 mut.py W/st1 W/o1 <bin> 60 1 1500    # mutation check of the harness
```

The fuzz compares three ways on every case: the lifted code with the exact
helpers, the old way (the root's region, then the lifted pieces through the
trampolines), and the merged function. It leaves out cases that never end on
the reference. It also leaves out cases whose reference stores over the
module image: on any SPU such a stream would overwrite the job's own code.
Every region folds the module's tables into constants, so such cases cannot
be compared.

## Results (2026-12-27, Mac arm64)

### Fuzz

- **Lifted vs old way vs merged:** 0 differences over 16 runs of 20,000
  cases (seeds 2-5, odd-float rates 0, 3, 30 and 300 per 1000). Two of
  those runs (seeds 4 and 5 at rate 300) first stopped at the 60 s alarm on
  one case each. The cause was a 0xA000 stride between 0x200 and 0x3FF,
  which makes the SPU's own loop counter (`mpy`, 16 bits) run for ages, on
  the lifted reference as well. The generator now caps fuzzed strides at
  0x1FF, and both runs were done again with 0 differences.
- **Every block reached:** all 140 blocks of the ten merged functions run
  (llvm-cov). The only lines never run are the defaults of the switches on a
  computed target. The target is picked from constant addresses inside the
  group, so no input can reach those defaults.
- **Tables spoiled (`T_CODEC_SPOIL=1`):** a bit of the module's data is
  flipped in a quarter of the cases. Over 8,000 cases, 830 did not run the
  merged function (`_merged_ok` said no) and the rest showed 0 differences.

### Wrapper (`-DT_GATE`)

- **gate (off vs on):** 0 differences, including with spoiled tables, where
  about 10% of calls fall back.
- **check (`INFAMOUS1_NATIVE_EDGE=2`):** `MISMATCH 0` in every run, including
  422 fallbacks with spoiled tables.

### Mutation

- **Merged functions, `mut.py` with an even mix of edit kinds and
  `--cover`:** 76 of 80 mutants caught. The 4 survivors are equivalent
  mutants:
  - three change a local copy of a constant that is never read again (the
    ways out write the folded constant);
  - one changes a shuffle byte that picks an equal byte (every word of the
    source is the same).
- **Same, without `--cover`:** 45 of 60 caught. Of the 15 survivors:
  - 11 are on the unreachable switch defaults;
  - 4 change dead constant copies.
- **The toolkit change itself**, both mutants built through
  `gen.py --toolkit` and run on 1,500 cases:
  - `if` targets swapped: caught, 1466 differences;
  - condition inverted: caught, 1466 differences.

### Speed (`t_codec bench`)

The merged function is x1.5-5.1 faster than the old way per call (x2-4 at
64-256 vertices). The old way here pays only for the trampoline. In the game
each turn also goes through the dispatcher (`spu_indirect_branch`, the hook,
the per-hop work), so the gain there is larger.
