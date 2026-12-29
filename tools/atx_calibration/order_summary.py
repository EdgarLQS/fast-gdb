"""Compare steady-state medians across complete interleaved order runs."""
import csv
from statistics import median
import sys

if not sys.argv[1:]:
    raise SystemExit("order_summary.py order-1.csv [order-2.csv ...]")
policies = ("legacy", "auto", "attribute")
widths = (1000, 500, 50, 5, 2)
expected = {(c, w, p, i) for c in (1, 900) for w in widths for p in policies for i in range(9)}
runs = []
for name in sys.argv[1:]:
    with open(name, newline="") as f:
        rows = list(csv.DictReader(f))
    run = {(int(r["cutoff"]), int(r["width"]), r["policy"], int(r["iteration"])): r for r in rows}
    if len(rows) != len(expected) or run.keys() != expected:
        raise SystemExit("Incomplete or duplicated measurements in " + name)
    runs.append(run)
print("cutoff width legacy_ms auto_ms attribute_ms auto_first_count")
for cutoff in (1, 900):
    for width in widths:
        times = []
        for policy in policies:
            values = [run[cutoff, width, policy, i] for run in runs for i in range(1, 9)]
            times.append(round(median(float(r["ms"]) for r in values), 4))
            if policy == "auto":
                count = sum(int(r["first"]) for r in values)
        print(cutoff, width, *times, count)
