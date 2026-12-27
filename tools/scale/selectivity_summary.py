"""Validate paired --selectivity runs after both readers have exited successfully."""
import csv
import sys
from pathlib import Path
from statistics import median

root = Path(sys.argv[1])
baseline, current = sys.argv[2:]


def read_run(layer, percent, reader, run):
    path = root / f"{layer}-{percent}-{reader}-{run}.csv"
    with path.open(newline="") as f:
        rows = list(csv.DictReader(f))
    if [r["scenario"] for r in rows] != ["first"] + ["slide"] * 41 + ["changed"]:
        raise ValueError(f"{path}: missing or reordered windows")
    if any(r["layer"] != layer for r in rows):
        raise ValueError(f"{path}: unexpected layer")
    return rows


out = csv.writer(sys.stdout, lineterminator="\n")
out.writerow(["layer", "percent", "old_candidates", "new_candidates",
              "old_ms", "new_ms", "reduction_pct"])
for layer in ("points", "lines", "parcels"):
    for percent in (1, 10, 90):
        runs = []
        for run in range(1, 4):
            old, new = [read_run(layer, percent, name, run) for name in (baseline, current)]
            for a, b in zip(old, new):
                if (a["path"], a["rows"]) != (b["path"], b["rows"]):
                    raise ValueError(f"{layer} {percent}% run {run}: plan or result changed")
                before, after = int(a["scanned_candidates"]), int(b["scanned_candidates"])
                sparse = percent != 90 and b["scenario"] == "slide"
                if (sparse and after >= before) or (not sparse and after != before):
                    raise ValueError(f"{layer} {percent}% run {run}: unexpected pruning")
            runs.append([median(float(r[key]) for r in rows[1:-1])
                         for key in ("scanned_candidates", "query_ms") for rows in (old, new)])
        a, b, x, y = map(median, zip(*runs))
        out.writerow([layer, percent, int(a), int(b), round(x, 3), round(y, 3),
                      round(100 * (1 - y / x), 1)])
