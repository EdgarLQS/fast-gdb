"""Summarize complete runs. Skip the first four calibration iterations per scenario."""
import csv
import statistics
import sys

with open(sys.argv[1], newline="") as f:
    rows = list(csv.DictReader(f))
print("width cutoff legacy_ms adaptive_ms change_pct adaptive_atx adaptive_fused")
for width in (50, 500, 1000):
    for cutoff in (1, 900):
        times = {}
        for policy in ("legacy", "adaptive"):
            sample = [r for r in rows if int(r["width"]) == width and
                      int(r["cutoff"]) == cutoff and r["policy"] == policy]
            if sorted(int(r["iteration"]) for r in sample) != list(range(15)):
                raise SystemExit("Incomplete benchmark")
            warm = [r for r in sample if int(r["iteration"]) >= 4]
            times[policy] = statistics.median(float(r["ms"]) for r in warm)
        change = (times["adaptive"] / times["legacy"] - 1) * 100
        print(width, cutoff, round(times["legacy"], 3), round(times["adaptive"], 3),
              round(change, 1), sum(int(r["atx"]) for r in warm),
              sum(int(r["fused"]) for r in warm))
