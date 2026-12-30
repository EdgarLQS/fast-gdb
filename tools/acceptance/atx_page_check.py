"""Validate single-hit ATX paging against a private indexed database."""
import argparse
from collections import Counter
import json
from pathlib import Path
import statistics
import subprocess

from parity import gdal, ogr, reference_rows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("probe", type=Path)
    parser.add_argument("database", type=Path)
    parser.add_argument("layer")
    parser.add_argument("where")
    parser.add_argument("box", nargs=4, type=float, metavar="coordinate")
    parser.add_argument("--pairs", type=int, default=12)
    parser.add_argument("--repeat", type=int, default=1)
    args = parser.parse_args()
    if not 1 <= args.repeat <= 10000:
        parser.error("repeat must be in 1..10000")
    if args.pairs < 2:
        parser.error("at least two pairs required")
    gdal.UseExceptions()
    ogr.UseExceptions()
    db = gdal.OpenEx(str(args.database), gdal.OF_VECTOR, allowed_drivers=["OpenFileGDB"])
    rows = reference_rows(db, args.layer, args.where, args.box)
    first = next(rows, None)
    if first is None or next(rows, None) is not None:
        parser.error("expected a single reference hit")
    expected = str(first.GetFID())
    # Asking for two catches an unexpected duplicate or second hit.
    cmd = [str(args.probe.resolve()), str(args.database), args.layer, "C",
           *map(str, args.box), args.where, "0", "2", "2"]
    times = {"page": [], "atx-page": []}
    warm = {mode: [] for mode in times}
    paths = {mode: Counter() for mode in times}
    for i in range(args.pairs):
        for mode in (reversed(list(times)) if i % 2 else times):
            result = subprocess.check_output(cmd + [mode, str(args.repeat)],
                                             text=True, timeout=180)
            lines = result.splitlines()
            if len(lines) != 2 * args.repeat:
                raise RuntimeError("unexpected result size")
            for j in range(args.repeat):
                header, fid = lines[2*j:2*j+2]
                path, _, _, elapsed, *_ = header.split()
                if fid != expected:
                    raise RuntimeError(f"{mode} returned the wrong FID")
                if mode == "atx-page" and path != "spatial-where:atx-page":
                    raise RuntimeError(f"ATX path not exercised: {path}")
                paths[mode][path] += 1
                (warm if j else times)[mode].append(float(elapsed))
    for mode, values in times.items():
        print(json.dumps(dict(mode=mode, paths=paths[mode],
                              first_ms=statistics.median(values),
                              warm_ms=statistics.median(warm[mode]) if warm[mode] else None,
                              processes=len(values))))


if __name__ == "__main__":
    main()
