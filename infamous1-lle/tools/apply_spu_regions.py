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
"""
import argparse
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys

TASK_IMAGES = ("spu_0002_at_00691480", "spu_0003_at_006A4E80", "spu_0004_at_006C0B00")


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
        if src.startswith(call, i + len(head)):
            n += 1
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
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stderr.write(r.stdout + r.stderr)
        raise SystemExit(f"spu_regions.py failed for {name}")
    head = r.stdout.splitlines()[0] if r.stdout else ""
    n = hook(outdir / "spu_recomp.c", name + "_", rep)
    print(f"{name}: {head.split(': ', 1)[-1]}; {n} hooks")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--toolkit", required=True, type=Path)
    ap.add_argument("--skip-at", action="append", default=[], metavar="IMAGE=ADDR")
    ap.add_argument("--extra", action="append", default=[], metavar="IMAGE=ADDR",
                    help="an entry the lift has besides its own (rebuild.py's JOBMOD_EXTRA)")
    ap.add_argument("--jobmods-only", action="store_true", help="leave the task images to the lifted code")
    ap.add_argument("--no-gap-seeds", action="store_true",
                    help="task images: seed the regions with the lift's own function starts, not relift_spu_returns.py's gap seeds")
    a = ap.parse_args()
    toolkit = a.toolkit.resolve()
    root = Path(__file__).resolve().parents[1]
    spu = root / "spu"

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

    for name in [] if a.jobmods_only else TASK_IMAGES:
        elf = spu / "images" / (name + ".elf")
        if (spu / name / "spu_recomp.c").exists():
            if a.no_gap_seeds:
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
        if not (outdir / "spu_recomp.c").exists():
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


if __name__ == "__main__":
    main()
