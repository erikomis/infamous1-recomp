#!/usr/bin/env python3
"""Compile inFAMOUS 1's SPU code a second time as regions, and hook them in.

Run with Python 3.10+ and --toolkit /path/to/ps3recomp-fork, after the SPU
images and the job modules are lifted (rebuild.py runs it last in the jobs
step).

The toolkit's spu_regions.py compiles every function it can of a lifted image
again as one C function with the SPU registers in C locals and single
precision done by the host under round toward zero (runtime/spu/spu_region.h).
Each lifted function that has a region starts with a call to its hook, which
runs the region and returns 1, or returns 0 when it cannot (PS3_SPU_REGIONS=0,
no host frame to return to, different constants in local store) and the lifted
code runs as before.

Images: the three SPURS task images and every job module. Not the relocatable
modules (lifted at LS 0 for any load address, which regions do not handle) and
not the policy modules.

--skip-at IMAGE=ADDR keeps every function that runs the instruction at ADDR on
the lifted code: rebuild.py passes the instructions it lifts with
--insn-guard, which the regions would not see.

NATIVE: region functions that host code stands in for (spu_hle_cull.h, the
visibility job's tree walk and box unpack; spu_hle_edge.h, the Edge geometry
job's triangle loop; spu_hle_edge_skin.h, the same job's skinning, whose host
functions the toolkit makes: MERGE below; spu_hle_edge_codec.h, the same job's
vertex attribute decoders and encoders, merged the same way: MERGE_COND). The region keeps its body under
the name <region>_lifted and the region's own name becomes a call of the host
function, which gets the region as its fallback; the host code is #included
into the module's spu_regions.c, so it is built with the regions' flags and
no CMakeLists changes. Every caller, the other regions and the hook alike,
reaches the host code, which does nothing but call the region unless
its knob (INFAMOUS1_CULL_HLE, INFAMOUS1_EDGE_HLE, INFAMOUS1_EDGE_NATIVE,
INFAMOUS1_NATIVE_EDGE) is set. Guarded by the sha1 of the module's bytes: any
other image keeps its regions as they are. A full run does this step last;
--native-only does just this step on the spu_regions.c that are there (no
toolkit needed). Idempotent. --no-native leaves it out.

MERGE: threaded code (pieces that jump to each other through a register) that the toolkit also compiles as one
function a root, spu_regions.py --merge: <module>_region_<root>_merged, next to the regions, which come out as
without it. Only a NATIVE wrapper calls a merged function. A toolkit without --merge: the regions alone, and the
NATIVE part that needs the merged functions is left out with a note.

MERGE_COND: more groups of the same kind whose pieces leave through `binz $rc, $rt` (a conditional return through a
register), which only a toolkit with MERGE_COND_LEAVE in spu_regions.py compiles; with an older toolkit they are
left out, and so is the NATIVE codec part (tools/edge_codec/README.md). Their merged functions are the regions'
float model throughout, which is the lifted loops' only under SPU_FLOAT_RZ=1: spu_hle_edge_codec.h runs them only
then.

--only NAME (a substring of a job module's name): just that module, e.g. after a change to NATIVE or MERGE.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys

TASK_IMAGES = ("spu_0002_at_00691480", "spu_0003_at_006A4E80", "spu_0004_at_006C0B00")
POLICY_IMAGES = ("wwsjob_pm_at_0069E400",)

# Host code for whole region functions. "sha1": of the module's bytes, which the host code and the liveness
# argument for the registers it leaves alone (tools/cull_hle/README.md, tools/edge_hle/README.md) were written from; "code": (lo, hi, sha1)
# of the functions themselves, to say which part differs. A module whose bytes differ keeps its regions.
NATIVE = {
    "jobmod_50f371dc382d_e3d90": {
        "sha1": "50f371dc382ded0c0abc2c9700c1a496f58a5ec0",
        "code": ((0x4778, 0x4A8C, "54570c996d676fb4005f52d5621a51df27b383cc"),      # box against the plane tree
                 (0x7AE0, 0x7C08, "b4a7c200b53e72e4a3cf8c81d2a5232db1a52fcb"),      # box unpack
                 (0x4D9C, 0x4DD8, "2617b668b128b765314ede3ace91089e318a7099")),     # the record walk's jump table
        "include": "../../spu_hle_cull.h",                                          # from spu/<module>/spu_regions.c
        "funcs": {0x4778: "inf1_spu_hle_cull_4778", 0x7AE0: "inf1_spu_hle_cull_7ae0"},
        "more": ({
            "code": ((0x4A90, 0x6D50, "3b566bf341c2e90247175ff72aaa7c497613d53f"),  # record walker + 14 handlers
                     (0x4D9C, 0x4DD8, "2617b668b128b765314ede3ace91089e318a7099")), # jump table
            "include": "../../spu_hle_cull_walk.h",
            "funcs": {0x5028: "inf1_spu_cull_walk_5028", 0x6CF8: "inf1_spu_cull_walk_6cf8"},
            "needs": "_region_{addr:05X}_merged(spu_context* ctx, uint8_t* ls, uint32_t csr)\n{{",
            "gen": "cull_native/gen.py",    # INFAMOUS1_CULL_NATIVE: the walker as host code, made from the merged function
        },),
    },
    "jobmod_2e6aac472eee_ec2c0": {
        "sha1": "2e6aac472eee911ddd5a3551966623a9edaf6c26",
        "code": ((0xF8B8, 0xFB08, "a9013a2070a3ca3175ed86971753c2e9a4e991f7"),      # the triangle loop
                 (0xFDE0, 0xFED8, "143ca983fdd3696769a9590b2bf65b5ae09073d9")),     # its epilogue
        "include": "../../spu_hle_edge.h",
        "funcs": {0xF8B8: "inf1_spu_hle_edge_f8b8"},
        # a second header for the same module: the skinning, by the toolkit's merged functions (MERGE)
        "more": ({
            "code": ((0xF400, 0xF8B8, "19b11d795f6c5ad1f46ea0134ac92b180275cfd0"),),    # 4-vertex MVP screen transform loop
            "include": "../../spu_hle_edge_xform.h",
            "funcs": {0xF400: "inf1_spu_hle_edge_f400"},
        }, {
            "code": ((0xDC40, 0xF400, "e7b3e4604e4a5ed90d7029282d639b742263bfd2"),                                # entries, threaded pieces, epilogue
                     (0x10FC0, 0x11080, "9e344d0d998ec2768df35b0fcd1fedcc0fb069fb")),                              # the pieces' jump tables
            "include": "../../spu_hle_edge_skin.h",
            "funcs": {0xDC40: "inf1_spu_edge_skin_dc40", 0xDC60: "inf1_spu_edge_skin_dc60", 0xDC78: "inf1_spu_edge_skin_dc78"},
            "needs": "_region_{addr:05X}_merged(spu_context* ctx, uint8_t* ls, uint32_t csr)\n{{",   # per function
        }, {
            # the vertex attribute codecs, by the toolkit's merged functions (MERGE_COND); INFAMOUS1_NATIVE_EDGE
            "code": ((0x62B8, 0x6330, "db92e031e34c1ccf7f9bda2928fc2c31df3b8146"),     # the compression stubs
                     (0x9AC0, 0xA1C0, "c01853cede3eeb7efa84603f56bedbbd1a5f2f2f"),     # decompression
                     (0xAE00, 0xBB80, "83e6e8e56b9971652385354b0ea3b7ac7245b40f"),     # compression
                     (0x10640, 0x106C0, "2bb1727ac9a59d6693bfcbd74bee4d024d1d0857")),  # the format table, shift and mask tables
            "include": "../../spu_hle_edge_codec.h",
            "funcs": {0x9AC0: "inf1_spu_edge_codec_9ac0", 0x9C40: "inf1_spu_edge_codec_9c40", 0x9E40: "inf1_spu_edge_codec_9e40",
                      0x9E50: "inf1_spu_edge_codec_9e50", 0xA000: "inf1_spu_edge_codec_a000",
                      0x62B8: "inf1_spu_edge_codec_62b8", 0x62D0: "inf1_spu_edge_codec_62d0", 0x62E8: "inf1_spu_edge_codec_62e8",
                      0x6300: "inf1_spu_edge_codec_6300", 0x6318: "inf1_spu_edge_codec_6318"},
            "needs": "_region_{addr:05X}_merged(spu_context* ctx, uint8_t* ls, uint32_t csr)\n{{",
        }),
    },
}
NATIVE_BASE = 0x4000            # lift_jobmods.BASE

# Threaded code for spu_regions.py --merge: module -> ((roots, members), ...), LS addresses. The roots are the
# functions a caller enters; the members are the pieces their `bi`s go to. A root gets the pieces its own jump
# table names and no others (tools/edge_skin: line coverage of the fuzz, every member of every root is entered
# and every other piece never is): a piece that is missing only sends its jump out through the context to the
# regions, as before, so the lists decide speed and size, never the result. tools/edge_skin/README.md.
MERGE = {
    "jobmod_50f371dc382d_e3d90": (
        ((0x5028, 0x6CF8),      # visibility record walker + all 14 jump-table handlers at 0x4D9C
         (0x4DD8, 0x5040, 0x5088, 0x51A8, 0x51F0, 0x5310, 0x5334,
          0x53B4, 0x5460, 0x548C, 0x55B0, 0x5870, 0x593C, 0x5A58)),
    ),
    "jobmod_2e6aac472eee_ec2c0": (
        ((0xDC40,),             # positions
         (0xDFB0, 0xE018, 0xE088, 0xE090, 0xE098, 0xE120, 0xE1C0, 0xE1C4, 0xE1C8,
          0xF0B0, 0xF160, 0xF174, 0xF18C, 0xF1A4, 0xF1D8, 0xF290, 0xF3A0)),
        ((0xDC60,),             # + normals
         (0xDFB0, 0xE018, 0xE090, 0xE098, 0xE120, 0xE1C4, 0xE1C8, 0xE230, 0xE438, 0xE598, 0xE790)),
        ((0xDC78,),             # + tangents
         (0xDFB0, 0xE018, 0xE098, 0xE120, 0xE1C8, 0xE818, 0xEAE8, 0xED08, 0xEF1C, 0xEFC8)),
    ),
}

# Threaded loops with a conditional jump through a register (`binz $rc, $rt`: the loop's back edge and its ways out):
# the region compiler leaves such a piece to the lifted code, so every turn of the loop (four vertices) goes through
# the dispatcher twice. A toolkit whose spu_regions.py has MERGE_COND_LEAVE compiles them in a merged function; with
# an older one these groups are not passed (and the NATIVE part that needs them is left out with a note).
# The Edge geometry job's vertex attribute codecs (tools/edge_codec/README.md), one group a format:
MERGE_COND = {
    "jobmod_2e6aac472eee_ec2c0": (
        # decompression, entered through the table at 0x10640 (format 1..7) from 0x93E4 (`bisl $r0, $r54`)
        ((0x9AC0,), (0x9B00, 0x9B58, 0x9B78)),                  # F32
        ((0x9C40,), (0x9C98, 0x9D20, 0x9D40)),                  # F16
        ((0x9E40, 0x9E50), (0x9E58, 0x9E98, 0x9F20, 0x9F40)),   # U8N / U8, S16N / S16
        ((0xA000,), (0xA050, 0xA0E0)),                          # X11Y11Z10N
        # compression, entered through the switch at 0x6280 (`bi $r20`) by stubs that set r3/r4/r8-r10 and `br`
        ((0x6318,), (0xAE00, 0xAE80, 0xAF20, 0xAF58)),          # F32
        ((0x62B8,), (0xB080, 0xB0E8, 0xB198, 0xB1D8)),          # S16N / S16
        ((0x62E8,), (0xB300, 0xB380, 0xB438, 0xB478)),          # F16
        ((0x62D0,), (0xB600, 0xB668, 0xB718, 0xB758)),          # U8N / U8
        ((0x6300,), (0xB880, 0xB900, 0xB9E0, 0xBA20)),          # X11Y11Z10N
    ),
}


def merge_groups(toolkit, name):
    """The --merge groups for `name` this toolkit can compile."""
    text = (toolkit / "tools/spu_regions.py").read_text()
    if "--merge" not in text:
        return []
    return list(MERGE.get(name, ())) + (list(MERGE_COND.get(name, ())) if "MERGE_COND_LEAVE" in text else [])


def native(regc, name, raw):
    """Put the host functions of NATIVE[name] in front of their regions. Returns how many are in place."""
    spec = NATIVE.get(name)
    if not spec or not regc.exists():
        return 0
    if hashlib.sha1(raw).hexdigest() != spec["sha1"]:
        print(f"{name}: the module is not the one the host code was written from; regions kept")
        return 0
    n = 0
    for part in (spec,) + tuple(spec.get("more", ())):
        n += native_part(regc, name, raw, part)
    return n


def native_part(regc, name, raw, spec):
    """One header's host functions (a NATIVE entry, or one of its "more"). All of them or none."""
    for lo, hi, sha in spec["code"]:
        if hashlib.sha1(raw[lo - NATIVE_BASE:hi - NATIVE_BASE]).hexdigest() != sha:
            print(f"{name}: code at 0x{lo:X} is not what the host code was written from; regions kept")
            return 0
    src = regc.read_text()
    args = "(spu_context* ctx, uint8_t* ls, uint32_t csr)"
    if "needs" in spec:
        gone = [addr for addr in spec["funcs"] if spec["needs"].format(addr=addr) not in src]
        if gone:
            print(f"{name}: {spec['include']} left out, the file has no merged function for " +
                  ", ".join(f"0x{a:X}" for a in gone) + " (spu_regions.py --merge)")
            return 0
    heads = {addr: f"static uint32_t {name}_region_{addr:05X}{args}\n{{" for addr in spec["funcs"]}
    done = [f"static uint32_t {name}_region_{addr:05X}_lifted{args}\n{{" in src for addr in spec["funcs"]]
    if not all(done):
        # all or nothing: a region that is not there (another lift, PS3_SPU_REGIONS skip lists) leaves the file alone
        missing = [addr for addr, h in heads.items() if h not in src]
        if missing:
            print(f"{name}: regions " + ", ".join(f"0x{a:X}" for a in missing) + " not as expected; regions kept")
            return 0
    inc = f'#include "{spec["include"]}"\n'
    n = 0
    for addr, sym in sorted(spec["funcs"].items()):
        fn = f"{name}_region_{addr:05X}"
        if f"static uint32_t {fn}_lifted{args}\n{{" in src:
            n += 1
            continue
        i = src.find(heads[addr])
        wrap = (f"/* apply_spu_regions.py (NATIVE): host code for this function; the region below is its fallback */\n"
                + ("" if inc in src else inc) +
                f"static uint32_t {fn}_lifted{args};\n"
                f"static uint32_t {fn}{args}\n{{\n    return {sym}(ctx, ls, csr, {fn}_lifted);\n}}\n"
                f"static uint32_t {fn}_lifted{args}\n{{")
        src = src[:i] + wrap + src[i + len(heads[addr]):]
        n += 1
    regc.write_text(src)
    if "gen" in spec:
        native_gen(regc, name, spec["gen"])
    return n


def native_gen(regc, name, script):
    """Host code a script of tools/ makes from the file's own merged function (its apply(regc): idempotent, made again
    each time). A script that can not read the function leaves the file without it, and its knob then does nothing."""
    import importlib.util
    path = Path(__file__).resolve().parent / script
    mod_spec = importlib.util.spec_from_file_location("native_gen_" + path.stem, path)
    mod = importlib.util.module_from_spec(mod_spec)
    try:
        mod_spec.loader.exec_module(mod)
        note = mod.apply(regc)
    except (SystemExit, OSError) as e:
        print(f"{name}: {script} left out: {e}")
        return
    if note:
        print(f"{name}: {script}: {note}")


def hook(srcc, prefix, report):
    """Make each lifted function that has a region start with its hook. Idempotent."""
    src = srcc.read_text()
    funcs = json.loads(report.read_text())["functions"]
    n = 0
    for a in funcs:
        addr = int(a, 16)
        fn = f"{prefix}region_hook_{a}"
        head = f"void {prefix}spu_func_{addr:08X}(spu_context* ctx) {{\n"
        call = f"        if ({fn}(ctx)) return;   /* spu_regions.py */\n"
        i = src.find(head)
        if i < 0:
            continue                      # a region with no lifted function of its own: reached from regions only
        j = i + len(head)
        if src.startswith(call, j) or src.startswith("    SPU_LSDBG_LOCALS\n" + call, j):
            n += 1                        # there already (the lifter may have put its debug locals first)
            continue
        proto = f"int {fn}(spu_context* ctx);\n"
        src = src[:i] + proto + head + call + src[i + len(head):]
        n += 1
    srcc.write_text(src)
    return n


def regions(toolkit, elf, name, outdir, extra, skip):
    out, rep = outdir / "spu_regions.c", outdir / "spu_regions.json"
    cmd = [sys.executable, str(toolkit / "tools/spu_regions.py"), str(elf), "--symbol-prefix", name + "_",
           "--output", str(out), "--report", str(rep), "--all-calls"]
    if extra:
        cmd += ["--extra-funcs", ",".join("%x" % x for x in sorted(extra))]
    if skip:
        cmd += ["--skip-at", ",".join("%x" % x for x in sorted(skip))]
    for roots, members in merge_groups(toolkit, name):
        cmd += ["--merge", "+".join("%x" % x for x in roots) + ":" + ",".join("%x" % x for x in members)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stderr.write(r.stdout + r.stderr)
        raise SystemExit(f"spu_regions.py failed for {name}")
    head = r.stdout.splitlines()[0] if r.stdout else ""
    n = hook(outdir / "spu_recomp.c", name + "_", rep)
    print(f"{name}: {head.split(': ', 1)[-1]}; {n} hooks")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--toolkit", type=Path)
    ap.add_argument("--skip-at", action="append", default=[], metavar="IMAGE=ADDR")
    ap.add_argument("--extra", action="append", default=[], metavar="IMAGE=ADDR",
                    help="an entry the lift has besides its own (rebuild.py's JOBMOD_EXTRA)")
    ap.add_argument("--jobmods-only", action="store_true", help="leave the task images to the lifted code")
    ap.add_argument("--no-gap-seeds", action="store_true",
                    help="task images: seed the regions with the lift's own function starts, not relift_spu_returns.py's gap seeds")
    ap.add_argument("--native-only", action="store_true",
                    help="only put the host functions (NATIVE) into the spu_regions.c that are there")
    ap.add_argument("--no-native", action="store_true", help="leave the host functions (NATIVE) out")
    ap.add_argument("--only", metavar="NAME", help="only the job modules whose name has NAME in it (no task images)")
    a = ap.parse_args()
    root = Path(__file__).resolve().parents[1]
    spu = root / "spu"
    if a.native_only:
        for name in sorted(NATIVE):
            b = spu / "jobmods" / (name + ".bin")
            n = native(spu / name / "spu_regions.c", name, b.read_bytes()) if b.exists() else 0
            print(f"{name}: {n} host function(s)")
        return
    if not a.toolkit:
        ap.error("--toolkit is required (except with --native-only)")
    toolkit = a.toolkit.resolve()

    def per_image(specs):
        d = {}
        for s in specs:
            k, v = s.split("=", 1)
            d.setdefault(k, set()).update(int(x, 0) for x in v.split(","))
        return d
    skip, extras = per_image(a.skip_at), per_image(a.extra)

    sys.path.insert(0, str(toolkit / "tools"))
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import lift_jobmods as lj                       # noqa: E402
    from relift_spu_returns import gap_seeds        # noqa: E402

    for name in [] if a.jobmods_only or a.only else TASK_IMAGES + POLICY_IMAGES:
        elf = spu / "images" / (name + ".elf")
        if (spu / name / "spu_recomp.c").exists():
            if a.no_gap_seeds or name in POLICY_IMAGES:
                # the lift's own function starts: a region for each, so every lifted function gets a hook
                seeds = {int(x, 16) for x in re.findall(r"^void " + name + r"_spu_func_([0-9A-F]{8})\(spu_context\* ctx\) \{",
                                                        (spu / name / "spu_recomp.c").read_text(), re.M)}
            else:
                seeds = set(gap_seeds(toolkit, elf))
            regions(toolkit, elf, name, spu / name, seeds | extras.get(name, set()),
                    skip.get(name))

    jobmods = spu / "jobmods"
    for b in sorted(jobmods.glob("jobmod_*.bin")) if jobmods.is_dir() else []:
        name = b.stem
        outdir = spu / name
        if not (outdir / "spu_recomp.c").exists() or (a.only and a.only not in name):
            continue
        raw = b.read_bytes()
        base = lj.BASE
        entry = base + struct.unpack_from(">I", raw, 0x10)[0]
        elf = outdir / "spu_regions.elf"
        elf.write_bytes(lj.wrap(raw, base=base, entry=entry))
        ex = {base + 0x30} | set(lj.manual_link_targets(raw)) | set(lj.switch_table_targets(raw)) | extras.get(name, set())
        try:
            regions(toolkit, elf, name, outdir, ex, skip.get(name))
        finally:
            elf.unlink()
        if name in NATIVE and not a.no_native:
            print(f"{name}: {native(outdir / 'spu_regions.c', name, raw)} host function(s)")


if __name__ == "__main__":
    main()
