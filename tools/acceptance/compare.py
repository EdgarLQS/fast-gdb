"""Paired Release comparison using the same OpenFileGDB reference for all modes."""
import argparse
import json
import math
from pathlib import Path
import statistics
import subprocess

from parity import command, reference, gdal, ogr


def measure(cmd, payload, rounds, timeout):
    proc = subprocess.run(cmd, input=payload, capture_output=True, timeout=timeout)
    lines = proc.stdout.decode().splitlines()
    if proc.returncode or len(lines) != rounds + 1:
        raise RuntimeError(f"parity failure {proc.returncode}: {proc.stderr[:200]!r}")
    times = [float(line.split()[0]) for line in lines[:-1]]
    if any(not math.isfinite(t) or t <= 0 for t in times):
        raise ValueError("invalid query time")
    return times


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("root", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--pairs", type=int, default=3)
    parser.add_argument("--warm", type=int, default=5)
    parser.add_argument("--timeout", type=float, default=180)
    args = parser.parse_args()
    if args.baseline.samefile(args.candidate):
        parser.error("select distinct executables")
    if args.pairs < 1 or not 1 <= args.warm < 100000:
        parser.error("need at least one pair and 1..99999 warm runs")
    gdal.UseExceptions()
    ogr.UseExceptions()
    jobs = json.loads(args.manifest.read_text(encoding="utf-8"))
    if not jobs:
        parser.error("empty manifest")
    for index, item in enumerate(jobs):
        path = args.root / item["db"]
        name, where, box = item["layer"], item.get("where", ""), item.get("box")
        db = gdal.OpenEx(str(path), gdal.OF_VECTOR, allowed_drivers=["OpenFileGDB"])
        count, payload = reference(db, name, where, box)
        db = None
        modes = [("main", args.baseline, 0), ("default", args.candidate, 0)]
        if where and box is not None:
            modes.append(("auto", args.candidate, 4))
        measurements = {key: [] for key, _, _ in modes}
        for rep in range(2 * args.pairs):
            # Rotate positions within each pair, then reverse to balance order.
            offset = (rep // 2) % len(modes)
            order = modes[offset:] + modes[:offset]
            for key, binary, workers in (reversed(order) if rep % 2 else order):
                cmd = command(binary.resolve(), path, name, where, box, workers, args.warm + 1)
                times = measure(cmd, payload, args.warm + 1, args.timeout)
                measurements[key].append(times)
        results = {}
        for key, runs in measurements.items():
            warm = sorted(t for run in runs for t in run[1:])
            median = statistics.median(warm)
            results[key] = dict(first_ms=statistics.median(run[0] for run in runs),
                                warm_ms=median, warm_p95_ms=warm[math.ceil(.95*len(warm))-1],
                                warm_count=len(warm), runs_ms=runs)
            if key != "main":
                results[key]["change_pct"] = 100 * (median / results["main"]["warm_ms"] - 1)
        print(json.dumps(dict(query=index, rows=count, results=results)), flush=True)


if __name__ == "__main__":
    main()
