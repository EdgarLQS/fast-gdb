"""Compare native queries with a read-only GDAL OpenFileGDB oracle."""
import argparse
import json
from pathlib import Path
import subprocess

from osgeo import gdal, ogr


def reference_rows(db, name, where, box):
    layer = db.GetLayerByName(name)
    if layer is None:
        raise ValueError(f"no such layer: {name}")
    layer.SetSpatialFilter(None)
    if layer.SetAttributeFilter(where or None) != 0:
        raise ValueError("reference filter failed")
    if box is not None:
        if len(box) != 4:
            raise ValueError("expected four coordinates")
        layer.SetSpatialFilterRect(*box)
    layer.ResetReading()
    # OpenFileGDB may elide a rectangle covering the full layer extent,
    # admitting null shapes. A null or empty geometry cannot intersect a box.
    for feature in layer:
        if box is not None:
            shape = feature.GetGeometryRef()
            if shape is None or shape.IsEmpty():
                continue
        yield feature


def reference(db, name, where, box):
    ids = [f.GetFID() for f in reference_rows(db, name, where, box)]
    ids.sort()
    return len(ids), (str(len(ids)) + "\n" + "\n".join(map(str, ids)) + "\n").encode()


def command(binary, path, name, where, box, workers, rounds):
    kind = ("C" if where else "S") if box is not None else ("W" if where else "A")
    return [str(binary), str(path), name, kind, *map(str, box or [0]*4),
            where, str(workers), str(rounds)]


def run(args):
    gdal.UseExceptions()
    ogr.UseExceptions()
    extra = json.loads(args.queries.read_text(encoding="utf-8")) if args.queries else []
    pending = set(range(len(extra)))
    total = failed = 0
    paths = [args.root] if args.root.suffix == ".gdb" else sorted(args.root.rglob("*.gdb"))
    for path in paths:
        if not path.is_dir():
            continue
        key = path.relative_to(args.root).as_posix() if path != args.root else path.name
        db = gdal.OpenEx(str(path), gdal.OF_VECTOR, allowed_drivers=["OpenFileGDB"])
        jobs = [] if args.only_queries else [(layer.GetName(), "", None, None) for layer in db]
        for idx in sorted(pending):
            item = extra[idx]
            if item["db"] == key:
                jobs.append((item["layer"], item.get("where", ""), item.get("box"), idx))
                pending.remove(idx)
        for name, where, box, index in jobs:
            count, payload = reference(db, name, where, box)
            for workers in ([0, args.workers] if args.workers and where and box is not None else [0]):
                total += 1
                cmd = command(args.binary, path, name, where, box, workers, args.rounds)
                record = dict(db=key, layer=name, query=index, workers=workers, expected=count)
                try:
                    p = subprocess.run(cmd, input=payload, capture_output=True, timeout=args.timeout)
                    ok = p.returncode == 0 and len(p.stdout.splitlines()) == args.rounds + 1
                    record.update(ok=ok, passes=p.stdout.decode().splitlines(),
                                  error=p.stderr.decode(errors="replace")[:300])
                except subprocess.TimeoutExpired:
                    record.update(ok=False, error="timeout")
                failed += not record["ok"]
                print(json.dumps(record, ensure_ascii=False), flush=True)
        db = None
    if pending or not total:
        raise SystemExit(f"missing datasets or empty run: {sorted(pending)}")
    return int(failed > 0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("root", type=Path)
    parser.add_argument("--queries", type=Path)
    parser.add_argument("--only-queries", action="store_true")
    parser.add_argument("--workers", type=int, default=4)
    parser.add_argument("--rounds", type=int, default=2)
    parser.add_argument("--timeout", type=float, default=120)
    args = parser.parse_args()
    args.binary = args.binary.resolve()
    raise SystemExit(run(args))
