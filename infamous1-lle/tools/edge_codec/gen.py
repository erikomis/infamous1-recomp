#!/usr/bin/env python3
"""gen.py <out dir> [--toolkit DIR] [--no-codec]: the Edge geometry job's regions, generated outside the tree the way
tools/apply_spu_regions.py does it (same entries, same --skip-at, its MERGE and MERGE_COND tables), for the host tests.
Writes <out dir>/spu_regions.c and .json; nothing in the tree is written. --no-codec: without MERGE_COND (the file
must then be the one the tree has, before the NATIVE step)."""
import struct, subprocess, sys
from pathlib import Path
L = Path(__file__).resolve().parents[2]                 # infamous1-lle
R = L.parent
args = sys.argv[1:]
out = Path(args[0]); out.mkdir(parents=True, exist_ok=True)
toolkit = Path(args[args.index("--toolkit") + 1]) if "--toolkit" in args else R / "ps3recomp-fork"
sys.path.insert(0, str(toolkit / "tools")); sys.path.insert(0, str(L / "tools"))
import lift_jobmods as lj
import apply_spu_regions as asr
import rebuild
name = "jobmod_2e6aac472eee_ec2c0"
raw = (L / "spu/jobmods" / (name + ".bin")).read_bytes()
base = lj.BASE
elf = out / "m.elf"
elf.write_bytes(lj.wrap(raw, base=base, entry=base + struct.unpack_from(">I", raw, 0x10)[0]))
extra = {int(x, 0) for m, xs in rebuild.JOBMOD_EXTRA if m == name for x in xs}
skip = {a for m, gs in rebuild.JOBMOD_GUARD if m == name for a, _w, _fn in gs}
ex = {base + 0x30} | set(lj.manual_link_targets(raw)) | set(lj.switch_table_targets(raw)) | extra
cmd = [sys.executable, str(toolkit / "tools/spu_regions.py"), str(elf), "--symbol-prefix", name + "_", "--output", str(out / "spu_regions.c"),
       "--report", str(out / "spu_regions.json"), "--all-calls", "--extra-funcs", ",".join("%x" % x for x in sorted(ex))]
if skip:
    cmd += ["--skip-at", ",".join("%x" % x for x in sorted(skip))]
groups = list(asr.MERGE[name]) if "--no-codec" in args else asr.merge_groups(toolkit, name)
if "--no-codec" not in args and len(groups) == len(asr.MERGE[name]):
    sys.exit("gen.py: this toolkit's spu_regions.py has no MERGE_COND_LEAVE")
for roots, members in groups:
    cmd += ["--merge", "+".join("%x" % x for x in roots) + ":" + ",".join("%x" % x for x in members)]
r = subprocess.run(cmd, capture_output=True, text=True)
elf.unlink()
print((r.stdout.splitlines() or [""])[0], r.stderr[-2000:])
sys.exit(r.returncode)
