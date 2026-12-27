"""Validate all runs and report medians. Use only after successful reader exits."""
import argparse
import csv
import math
import sys
from pathlib import Path
from statistics import median

parser = argparse.ArgumentParser()
parser.add_argument("root", type=Path)
parser.add_argument("--check-plan", action="store_true")
args = parser.parse_args()
root = args.root
cases = "first repeat pan1 pan2 pan3 dense gap part vertex outside".split()
writer = csv.writer(sys.stdout, lineterminator="\n")
writer.writerow(["layer", "reader", "open_ms", *[c + "_ms" for c in cases], "peak_MiB"])
for layer in ("points", "lines", "parcels"):
    expected = None
    for reader in ("scale", "scale_ogr"):
        runs = []
        for n in range(1, 4):
            path = root / f"{layer}-{reader}-{n}.csv"
            with path.open(newline="") as stream:
                rows = list(csv.DictReader(stream))
            if [r["scenario"] for r in rows] != cases:
                raise SystemExit(f"{path}: missing or reordered scenarios")
            counts = [int(r["rows"]) for r in rows]
            if expected is not None and counts != expected:
                raise SystemExit(f"{path}: inconsistent result counts")
            expected = counts
            for r in rows:
                if r["layer"] != layer or (r["path"] == "OpenFileGDB") != (reader == "scale_ogr"):
                    raise SystemExit(f"{path}: wrong layer or reader")
            if args.check_plan and reader == "scale":
                if any(r["path"] != "spatial-where:scan-blocks" for r in rows[2:6]):
                    raise SystemExit(f"{path}: expected scan blocks on pan and dense")
                if rows[0]["path"] != "spatial-where:cold-fused":
                    raise SystemExit(f"{path}: expected cold joint scan")
                if rows[1]["path"] != "spatial-where:source-mask":
                    raise SystemExit(f"{path}: expected source mask on repeat")
            times = [float(rows[0]["open_ms"]), *(float(r["query_ms"]) for r in rows)]
            if not all(math.isfinite(t) and t >= 0 for t in times):
                raise SystemExit(f"{path}: invalid timing")
            peak = max(int(r["peak_kib"]) for r in rows)
            runs.append([*times, peak / 1024 if peak >= 0 else None])
        writer.writerow([layer, reader, *("NA" if None in col else f"{median(col):.3f}"
                                         for col in zip(*runs))])
