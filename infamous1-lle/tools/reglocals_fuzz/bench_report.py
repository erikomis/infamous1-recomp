#!/opt/homebrew/bin/python3.14
"""bench_report.py <fz --bench output>...   per-function cost ratios (rewritten / original).
"fast path only" keeps the functions whose runs never left the inline guest accessors,
which is the game's normal case; random inputs take the out-of-line path far more often."""
import re, sys, statistics
rows = []; bad = 0; to = 0
for f in sys.argv[1:]:
    for l in open(f):
        m = re.match(r'(func_\w+) ins (\d+) -> (\d+) .*cycles (\d+) -> (\d+) \S+\s+slow (\d+)', l)
        if m: rows.append((m.group(1),) + tuple(int(x) for x in m.groups()[1:]))
        elif l.startswith('MISMATCH'): bad += 1
        elif 'TIMEOUT' in l: to += 1
print(f'functions {len(rows)}, timeouts {to}, MISMATCHED {bad}')
def rep(tag, rs):
    big = [r for r in rs if r[1] > 50000]          # enough work above the harness noise
    if not big: return
    ri = [r[2] / r[1] for r in big]; rc = [r[4] / r[3] for r in big if r[3] > 30000 and r[4] > 30000]
    cap = sorted(r[1] for r in big)[int(len(big) * 0.95)]
    w = [(min(r[1], cap), r) for r in big]
    print(f'{tag}: {len(big)} functions; instructions rewritten/original: geomean {statistics.geometric_mean(ri):.3f}  median {statistics.median(ri):.3f}  '
          f'weighted {sum(c * r[2] / r[1] for c, r in w) / sum(c for c, r in w):.3f}  (fewer in {sum(x < 0.995 for x in ri)}, more in {sum(x > 1.005 for x in ri)});  '
          f'cycles: geomean {statistics.geometric_mean(rc):.3f}  median {statistics.median(rc):.3f} over {len(rc)}')
rep('all           ', rows)
rep('fast path only', [r for r in rows if r[5] == 0])
