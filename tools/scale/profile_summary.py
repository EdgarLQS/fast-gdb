"""Compare three paired --pan-loop and --profile-pan runs per layer."""
import csv
import sys
from pathlib import Path
from statistics import median


def read_pan(path, layer, profile):
    with path.open(newline="") as stream:
        rows = list(csv.DictReader(stream))
    if len(rows) != 181 or rows[0]["scenario"] != "first":
        raise ValueError(f"{path}: expected a warmup and 180 windows")
    for i, row in enumerate(rows[1:], 1):
        if (row["layer"] != layer or row["scenario"] != "pan"
                or row["path"] != "spatial-where:scan-blocks"
                or (profile and row["profiled"] != "1")):
            raise ValueError(f"{path}: invalid window {i}")
    return rows[1:]


root = Path(sys.argv[1])
fields = ["candidates", "where_tests", "candidate_lookup_ms", "scan_ms",
          "spatial_predicate_ms", "where_ms", "row_overhead_ms", "sort_unique_ms"]
out = csv.writer(sys.stdout, lineterminator="\n")
out.writerow(["layer", "normal_ms", "profiled_ms", *fields])
for layer in ("points", "lines", "parcels"):
    runs = []
    for n in range(1, 4):
        normal = read_pan(root / f"{layer}-pan-loop-{n}.csv", layer, False)
        profiled = read_pan(root / f"{layer}-profile-pan-{n}.csv", layer, True)
        if any(a["rows"] != b["rows"] for a, b in zip(normal, profiled)):
            raise ValueError(f"{layer} run {n}: result counts differ")
        runs.append([median(float(r["query_ms"]) for r in normal)] + [
            median(float(r[key]) for r in profiled) for key in ["query_ms", *fields]])
    out.writerow([layer, *(round(median(values), 6) for values in zip(*runs))])
