"""Summarize alternating baseline and candidate measurements from fid_query."""
import csv
from statistics import median

runs = {}
widths = [500, 1000]
cutoffs = [1, 100, 500, 900]
keys = [(w, c, i) for w in widths for c in cutoffs for i in range(7)]
for version in [4, 5]:
    runs[version] = []
    for sample in range(1, 4):
        with open(f"fid-{version}-{sample}.csv", newline="") as stream:
            rows = list(csv.DictReader(stream))
        if [(int(r["width"]), int(r["cutoff"]), int(r["iteration"])) for r in rows] != keys:
            raise SystemExit("Incomplete benchmark")
        runs[version].extend(rows)

print("width cutoff method old_intersection_ms new_intersection_ms old_ms new_ms change_pct")
for w in widths:
    for c in cutoffs:
        stats = []
        for version in [4, 5]:
            valid = [r for r in runs[version] if int(r["width"]) == w and
                     int(r["cutoff"]) == c and int(r["iteration"]) > 0]
            stats.append([median(float(r[k]) for r in valid) for k in ("intersection_ms", "total_ms")])
        (old, old_ms), (new, new_ms) = stats
        print(w, c, valid[0]["method"], round(old, 4), round(new, 4),
              round(old_ms, 2), round(new_ms, 2), round(100 * (new_ms / old_ms - 1), 1))
