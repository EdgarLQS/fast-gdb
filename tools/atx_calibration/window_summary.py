"""Compare paired CSVs from windows.cpp in the current directory."""
import csv
from statistics import mean, median

for dataset in ("clustered", "uniform"):
    results = {}
    for strategy in ("area", "sample"):
        runs = []
        for i in range(1, 4):
            with open(f"{dataset}-{strategy}-{i}.csv", newline="") as f:
                rows = list(csv.DictReader(f))
            keys = [(k, str(n)) for k in ("bbox", "where") for n in range(14)]
            if [(r["kind"], r["window"]) for r in rows] != keys:
                raise SystemExit("Missing or reordered windows")
            runs.append(rows)
        results[strategy] = runs
    for a, b in zip(results["area"], results["sample"]):
        if any((x["rows"], x["actual"]) != (y["rows"], y["actual"]) for x, y in zip(a, b)):
            raise SystemExit("Mismatched result counts")
    print(dataset)
    rows = results["sample"][0][:14]
    for estimate in ("area", "estimate", "planning"):
        errors = [abs(float(r[estimate]) - float(r["actual"])) * 100 for r in rows]
        print(estimate, "mean and max error in percentage points:", round(mean(errors), 3),
              round(max(errors), 3))
    print("median histogram build ms:", median(float(run[0]["build_ms"]) for run in results["sample"]))
    print("samples:", rows[0]["samples"])
    for strategy, runs in results.items():
        print(strategy, "median directory build ms:",
              round(median(sum(float(r["proof_ms"]) for r in run) for run in runs), 3))
    for label, interval in [("first", slice(0, 1)), ("bbox", slice(0, 14)),
                            ("where", slice(14, 28)), ("total", slice(0, 28))]:
        times = [median(sum(float(r["ms"]) for r in run[interval]) for run in runs)
                 for runs in results.values()]
        print(label, "median ms (area, sample):", *(round(t, 2) for t in times),
              "change %:", round(100 * (times[1] / times[0] - 1), 1))
