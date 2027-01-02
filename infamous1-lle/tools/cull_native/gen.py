#!/usr/bin/env python3
"""The visibility job's record walker as host code: tools/cull_native/gen.py <spu_regions.c> [--no-hand] [-o out | --apply]

Job jobmod_50f371dc382d's walker is one merged region function, <module>_region_05028_merged (spu_regions.py
--merge): the program's own operations on 108 register variables. This makes cn_walk_gen() from it, the function
spu_hle_cull_native.h runs under INFAMOUS1_CULL_NATIVE:

  1. slice: only r1, r3 and r80-r127 (what the program's ABI keeps, and what its callees save to their frames) and
     local store are the program's state between records. Every statement that only feeds a volatile register
     (r2, r4-r79) nothing reads again is dropped -- a backward liveness over the merged function's own blocks, with
     the context slot of a register a variable of its own, so a value a callee passes through stays stored. What
     is left computes the kept registers and every store with the merged function's own statements, in its order.
  2. the three places the merged function leaves through the context become straight code: the record dispatch
     (0x4D70/0x4D98 `bi $r2`: one byte, the program's jump table read from local store, a switch), the table skip
     (0x4DD8) and the tag wait (0x5008/0x5010, the tail call of region_05010 and back in through region_05028):
     HAND below. The walker then stays in one host frame from one chunk of records to the next.
  3. hand blocks (hand_blocks.c next to this file, `//@block`): blocks written out by hand over the same state --
     scalar big-endian loads and stores where the program builds 16-byte shuffles -- each tested against its
     slice (--no-hand makes the function without them).

Prints the function; --apply puts it into that spu_regions.c instead, as apply_spu_regions.py (NATIVE "gen") does."""
import re
import sys
from pathlib import Path

MOD = "jobmod_50f371dc382d_e3d90"
ROOT = 0x5028
KEEP = {1, 3} | set(range(80, 128))                     # the registers that are state
WAIT = {6, 7, 13, 16, 43}                               # ...and what the tag wait hands from 0x4F58 to 0x5028
# what a callee reads of the context (its arguments, r0 its return address, r1; r80.. where it saves them)
ARGS = {
    0x7AE0: {0, 1, 3, 4},
    0x7598: {0, 3, 4, 5},
    0x4778: {0, 1, 3, 4},
    0x4030: {0, 1, 3, 4},
    0x70D8: {0, 3, 4, 5, 6},
    0x4460: {0, 1, 3, 4, 5, 6, 7, 8, 9, 10, 11},
}
FLUSH = 0x4460                                          # the output flush: PUTs, not run twice by "check"
ID = re.compile(r"\b([trs]\d+)\b")
GPR = re.compile(r"ctx->gpr\[(\d+)\]")


class St:
    __slots__ = ("kind", "lines", "defs", "uses", "target", "inner", "k", "callee", "keep")

    def __init__(self, kind, lines, defs=(), uses=(), target=None):
        self.kind, self.lines, self.defs, self.uses, self.target = kind, lines, set(defs), set(uses), target
        self.inner, self.k, self.callee, self.keep = [], None, None, True


def ids(s):
    return set(ID.findall(s)) | {"g%s" % k for k in GPR.findall(s)}


def parse_stmt(s):
    """One statement line (stripped) of a block."""
    m = re.match(r"(?:const )?(?:V|uint32_t|int) (t\d+) = (.*);$", s)
    if m:
        return St("def", [s], [m.group(1)], ids(m.group(2)))
    m = re.match(r"([trs]\d+) = (.*);$", s)
    if m:
        return St("def", [s], [m.group(1)], ids(m.group(2)))
    m = re.match(r"spr_st\(ls, (.*)\);$", s)
    if m:
        return St("eff", [s], [], ids(m.group(1)))
    m = re.match(r"ctx->gpr\[(\d+)\] = spr_u\((.*)\);$", s)
    if m:
        st = St("gpr", [s], ["g" + m.group(1)], ids(m.group(2)))
        st.k = int(m.group(1))
        return st
    m = re.match(r"if \((t\d+)\) goto L_(\w+);$", s)
    if m:
        return St("cbr", [s], [], [m.group(1)], m.group(2))
    m = re.match(r"goto L_(\w+);$", s)
    if m:
        return St("goto", [s], [], [], m.group(1))
    m = re.match(r"if \(SPR_UNLIKELY\(%s_region_([0-9A-F]{5})\(ctx, ls, csr\) != 0x[0-9A-F]+u\)\) spr_drain\(ctx, csr, 0x[0-9A-F]+u\);$" % MOD, s)
    if m:
        st = St("call", [s])
        st.callee = int(m.group(1), 16)
        if st.callee not in ARGS:
            raise SystemExit(f"gen.py: a call of 0x{st.callee:X}, which ARGS does not know")
        st.uses = {"g%d" % k for k in ARGS[st.callee]} | {"g%d" % k for k in range(80, 128)}
        return st
    m = re.match(r"ctx->pc = (t\d+); return \(uint32_t\)ctx->pc;$", s)
    if m:
        st = St("ret", [s], [], [m.group(1)])
        st.uses |= {"g%d" % k for k in KEEP | {0}}
        return st
    raise SystemExit("gen.py: a statement this does not know: " + s)


def parse(src):
    head = f"static uint32_t {MOD}_region_{ROOT:05X}_merged(spu_context* ctx, uint8_t* ls, uint32_t csr)\n{{\n"
    i = src.find(head)
    if i < 0:
        raise SystemExit("gen.py: no merged function for the walker (spu_regions.py --merge)")
    body = src[i + len(head):src.index("\n}\n", i)].split("\n")
    decl, loads, blocks, n = [], [], [], 0
    while not body[n].startswith("L_"):
        s = body[n].strip()
        n += 1
        m = re.match(r"(r\d+) = spr_v\(ctx->gpr\[(\d+)\]\);$", s)
        if m:
            loads.append((m.group(1), int(m.group(2))))
        elif re.match(r"(V|uint32_t) [rs]\d+(, [rs]\d+)*;$", s):
            decl.append(s)
        elif s not in ("(void)csr; (void)ls;", ""):
            raise SystemExit("gen.py: in front of the blocks: " + s)
    while n < len(body):
        m = re.match(r"L_([0-9A-F]{5}): SPR_BLOCK\(0x[0-9A-F]+\);$", body[n])
        if not m or body[n + 1] != "  {":
            raise SystemExit("gen.py: no block at: " + body[n])
        lab, n, raw = m.group(1), n + 2, []
        while body[n] != "  }":
            raw.append(body[n])
            n += 1
        n += 1
        blocks.append((lab, raw))
    return decl, loads, blocks


def stmts(raw):
    out, n = [], 0
    while n < len(raw):
        s = raw[n].strip()
        n += 1
        if s.startswith("if (SPR_UNLIKELY(spr_bad"):
            if not s.endswith("{"):
                raise SystemExit("gen.py: " + s)
            st = St("slow", [s], [], ids(s))
            while raw[n] != "    }":
                x = raw[n].strip()
                n += 1
                if x != "SPR_SLOW;":
                    y = parse_stmt(x)
                    if y.kind != "def":
                        raise SystemExit("gen.py: in a replay: " + x)
                    st.inner.append(y)
            n += 1
            out.append(st)
        else:
            out.append(parse_stmt(s))
    return out


def hand_blocks(path):
    """//@block LABEL uses=a,b defs=c,d succ=L1,L2 [fall]  ... text ...  (till the next //@block)"""
    out = {}
    if not path.exists():
        return out
    cur = None
    for line in path.read_text().split("\n"):
        m = re.match(r"//@block (\w+)(.*)$", line)
        if m:
            f = dict(x.split("=", 1) for x in m.group(2).split() if "=" in x)

            def names(v):
                r = set()
                for x in filter(None, v.split(",")):
                    if x == "KEEP":
                        r |= {"r%d" % k for k in sorted(KEEP) if k <= 108}
                    elif x == "WAIT":
                        r |= {"r%d" % k for k in WAIT}
                    else:
                        r.add(x)
                return r
            cur = {"uses": names(f.get("uses", "")), "defs": names(f.get("defs", "")),
                   "succ": [x for x in f.get("succ", "").split(",") if x], "fall": " fall" in m.group(2), "text": [],
                   "core": "core" in m.group(2).split()}
            out[m.group(1)] = cur
        elif cur is not None:
            cur["text"].append(line)
    return out


BEGIN = "/* apply_spu_regions.py (NATIVE gen): tools/cull_native/gen.py -- do not edit, made again by --native-only */\n"
END = "/* end of NATIVE gen */\n"
DEFINE = "#define INF1_CULL_NATIVE_GEN 1\n"
INCLUDE = '#include "../../spu_hle_cull_walk.h"\n'


def generate(src, use_hand=True):
    """cn_walk_gen() for the spu_regions.c text `src` (any earlier one in it is ignored). (text, note)."""
    src = strip(src)
    here = Path(__file__).resolve().parent
    hand = hand_blocks(here / "hand_blocks.c")
    if not use_hand:
        hand = {k: v for k, v in hand.items() if v["core"]}
    decl, loads, raw = parse(src)
    order = [lab for lab, _ in raw]
    blk = {}
    for lab, r in raw:
        blk[lab] = None if lab in hand else stmts(r)
    for lab in hand:
        if lab not in blk:
            raise SystemExit(f"gen.py: hand block {lab} is no block of the merged function")
    def succs(lab):
        i = order.index(lab)
        nxt = order[i + 1] if i + 1 < len(order) else None
        if blk[lab] is None:
            h = hand[lab]
            return h["succ"] + ([nxt] if h["fall"] and nxt else [])
        out, fall = [], True
        for st in blk[lab]:
            if st.kind in ("cbr", "goto"):
                out.append(st.target)
            if st.kind in ("goto", "ret"):
                fall = False
        return out + ([nxt] if fall and nxt else [])

    live_in = {lab: set() for lab in order}

    def flow(lab, mark):
        live = set()
        for s in succs(lab):
            live |= live_in[s]
        if blk[lab] is None:
            h = hand[lab]
            return (live - h["defs"]) | h["uses"]
        for st in reversed(blk[lab]):
            if st.kind == "def":
                keep = bool(st.defs & live)
                if keep:
                    # `t = f(t)` reads the name it writes; a declaration kills, a plain register write kills
                    live = (live - st.defs) | st.uses
            elif st.kind == "gpr":
                keep = bool(st.defs & live)
                if keep:
                    live = (live - st.defs) | st.uses
            elif st.kind == "slow":
                keep = False
                inner_live = set(live)
                for y in reversed(st.inner):
                    yk = bool(y.defs & inner_live)
                    if mark:
                        y.keep = yk
                    if yk:
                        keep = True
                        inner_live |= y.uses              # no kill: the replay may not run
                if keep:
                    live = inner_live | st.uses
            else:
                keep = True
                live = live | st.uses                     # a call kills no context slot: a callee may pass it through
            if mark:
                st.keep = keep
        return live

    changed = True
    while changed:
        changed = False
        for lab in reversed(order):
            new = flow(lab, False)
            if new != live_in[lab]:
                live_in[lab], changed = new, True
    for lab in order:
        flow(lab, True)

    entry = "%05X" % ROOT
    need = live_in[entry]
    out = []
    w = out.append
    w(f"/* tools/cull_native/gen.py: {MOD}_region_{ROOT:05X}_merged, sliced to r1, r3, r80-r127 and local store"
      + ("" if use_hand else " (no hand blocks)") + " */")
    w(f"static uint32_t {MOD}_region_{ROOT:05X}_lifted(spu_context* ctx, uint8_t* ls, uint32_t csr);")
    w("static uint32_t cn_walk_gen(spu_context* ctx, uint8_t* ls, uint32_t csr, const int cn_stop)")
    w("{")
    used = set()
    for lab in order:
        if blk[lab] is None:
            used |= hand[lab]["uses"] | hand[lab]["defs"]
            continue
        for st in blk[lab]:
            if st.keep:
                used |= st.defs | st.uses
                for y in st.inner:
                    if y.keep:
                        used |= y.defs | y.uses
    rs = sorted((x for x in used if x[0] == "r"), key=lambda x: int(x[1:]))
    ss = sorted((x for x in used if x[0] == "s"), key=lambda x: int(x[1:]))
    for i in range(0, len(rs), 16):
        w("    V " + ", ".join(rs[i:i + 16]) + ";")
    if ss:
        w("    uint32_t " + ", ".join(ss) + ";")
    for r, k in loads:
        if r in need:
            w(f"    {r} = spr_v(ctx->gpr[{k}]);")
    missing = sorted(x for x in need if not (x[0] == "g" or x in {r for r, _ in loads}))
    if missing:
        raise SystemExit("gen.py: live at the entry and not loaded there: " + ", ".join(missing))
    w("    (void)csr; (void)ls; (void)cn_stop;")
    w(f"    goto L_{entry};")
    nk = nd = 0
    for lab in order:
        w(f"L_{lab}: SPR_BLOCK(0x{lab});")
        w("  {")
        if blk[lab] is None:
            out.extend(hand[lab]["text"])
            w("  }")
            continue
        for st in blk[lab]:
            if not st.keep:
                nd += 1
                continue
            nk += 1
            if st.kind == "slow":
                w("    " + st.lines[0])
                w("        SPR_SLOW;")
                for y in st.inner:
                    if y.keep:
                        w("        " + y.lines[0])
                w("    }")
            elif st.kind == "call" and st.callee == FLUSH:
                w("    if (cn_stop & CN_STOP_FLUSH) return CN_FLUSH;       /* check: the flush is the lifted code's alone */")
                w("    " + st.lines[0])
            else:
                w("    " + st.lines[0])
        w("  }")
    w("}")
    text = "\n".join(out) + "\n"
    return text, f"{nk} statements kept, {nd} dropped; {len(rs)} registers, {len(hand)} hand block(s)"


def strip(src):
    """`src` without the generated function and its define."""
    i = src.find(BEGIN)
    if i >= 0:
        src = src[:i] + src[src.index(END, i) + len(END):]
    return src.replace(DEFINE + INCLUDE, INCLUDE)


def apply(regc, use_hand=True):
    """Put cn_walk_gen() into the module's spu_regions.c, behind the include of spu_hle_cull_walk.h (which must be
    there: apply_spu_regions.py NATIVE). Idempotent; made again from the file's merged function each time.
    Returns the note, or None when the file has no walker wrapper."""
    src = strip(regc.read_text())
    if INCLUDE not in src:
        return None
    try:
        text, note = generate(src, use_hand)
    except SystemExit:
        regc.write_text(src)        # no stale host code: without the define the knob does nothing
        raise
    src = src.replace(INCLUDE, DEFINE + INCLUDE + BEGIN + text + END, 1)
    regc.write_text(src)
    return note


def main():
    a = [x for x in sys.argv[1:] if not x.startswith("-")]
    hand = "--no-hand" not in sys.argv
    if "--apply" in sys.argv:
        note = apply(Path(a[0]), hand)
        print("gen.py: " + (note or "no include of spu_hle_cull_walk.h in the file; nothing done"))
        return
    text, note = generate(Path(a[0]).read_text(), hand)
    if "-o" in sys.argv:
        Path(sys.argv[sys.argv.index("-o") + 1]).write_text(text)
    else:
        sys.stdout.write(text)
    sys.stderr.write("gen.py: " + note + "\n")


if __name__ == "__main__":
    main()
