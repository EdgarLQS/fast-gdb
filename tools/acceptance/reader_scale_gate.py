"""Check a dense OpenFileGDB integer table using the native forward cursor."""
import argparse
import json
from pathlib import Path
import statistics
import subprocess
from tempfile import TemporaryDirectory
import time

from parity import command, gdal, ogr
from stream_parity import check


def generate(path, count):
    db = ogr.GetDriverByName("OpenFileGDB").CreateDataSource(str(path))
    layer = db.CreateLayer("entries", geom_type=ogr.wkbNone)
    layer.CreateField(ogr.FieldDefn("val", ogr.OFTInteger))
    row = ogr.Feature(layer.GetLayerDefn())
    for i in range(count):
        row.SetFID(-1)
        row.SetField(0, i)
        if layer.CreateFeature(row) != 0:
            raise RuntimeError(f"failed to generate row {i}")


def gate(args, path):
    args.root = path.parent
    start = time.monotonic()
    result = check(args, dict(db=path.name, layer="entries"))
    result["comparison_seconds"] = round(time.monotonic() - start, 3)
    if result["rows"] != args.rows or result["samples"] != (args.rows - 1) // args.sample_every + 1:
        raise RuntimeError(f"unexpected counts: {result}")
    if args.max_peak_kib and (result["reader_peak_kib"] is None or
                              result["reader_peak_kib"] > args.max_peak_kib):
        raise RuntimeError(f"peak memory unavailable or over budget: {result}")
    timings = []
    for lower in (0, args.rows // 2, args.rows - 100):
        prefix = command(args.binary.resolve(), path, "entries", f"OBJECTID > {lower}", None, 0, 1)[:-2]
        values = []
        for _ in range(args.runs):
            header, *rows = subprocess.check_output(
                prefix + ["0", "100", "100", "page"], timeout=300, text=True).splitlines()
            plan, _, first, _, count, capacity, _ = header.split()
            if (plan != "where:oid-range" or int(count) or int(capacity)
                    or list(map(int, rows)) != list(range(lower + 1, lower + 101))):
                raise RuntimeError(f"incorrect page, plan or retained FIDs at {lower}: {header}")
            values.append(float(first))
        timings.append(statistics.median(values))
    result["first_ms"] = timings
    print(json.dumps(result), flush=True)
    if args.max_first_ms and max(timings) > args.max_first_ms:
        raise RuntimeError("median first-row time over budget")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("binary", type=Path)
    p.add_argument("--existing", type=Path, help="read an existing synthetic entries table")
    p.add_argument("--rows", type=int, default=100000)
    p.add_argument("--sample-every", type=int, default=100000)
    p.add_argument("--block", type=int, default=65536)
    p.add_argument("--runs", type=int, default=3)
    p.add_argument("--max-peak-kib", type=int, default=0)
    p.add_argument("--max-first-ms", type=float, default=0)
    args = p.parse_args()
    if (not 100 <= args.rows <= 100000000 or min(args.sample_every, args.block, args.runs) < 1
            or args.max_peak_kib < 0 or not 0 <= args.max_first_ms < float("inf")):
        p.error("need 100..100000000 rows, positive sizes and nonnegative finite budgets")
    gdal.UseExceptions()
    ogr.UseExceptions()
    if args.existing:
        gate(args, args.existing)
    else:
        with TemporaryDirectory() as root:
            path = Path(root) / "dense.gdb"
            generate(path, args.rows)
            gate(args, path)


if __name__ == "__main__":
    main()
