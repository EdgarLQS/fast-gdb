"""Count native geometry outcomes and check exceptions with OpenFileGDB."""
import argparse
from collections import Counter
import json
from pathlib import Path
import subprocess

from osgeo import gdal, ogr


def audit(probe, path, layer):
    name = layer.GetName()
    cmd = [str(probe.resolve()), str(path), name, "A", "0", "0", "0", "0",
           "", "0", "0", "0", "geometry-audit"]
    lines = subprocess.check_output(cmd, text=True, timeout=900).splitlines()
    label, total = lines.pop().split()
    if label != "rows" or int(total) != layer.GetFeatureCount():
        raise ValueError(f"row count mismatch in {name}")
    counts = Counter(wkb=int(total) - len(lines))
    seen = set()
    for line in lines:
        fid, status = map(int, line.split())
        if fid in seen or status <= 0:
            raise ValueError(f"bad audit record in {name}")
        seen.add(fid)
        feature = layer.GetFeature(fid)
        if feature is None:
            raise ValueError(f"unknown FID in {name}")
        shape = feature.GetGeometryRef()
        if shape is None:
            state = "null"
        elif shape.IsEmpty():
            state = "empty"
        else:
            # GEOS validity warnings may contain private coordinates.
            gdal.PushErrorHandler("CPLQuietErrorHandler")
            try:
                state = "valid" if shape.IsValid() else "invalid"
            finally:
                gdal.PopErrorHandler()
        counts[f"{status}_{state}"] += 1
    return dict(db=path.name, layer=name, rows=int(total), counts=counts)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("probe", type=Path)
    parser.add_argument("root", type=Path)
    args = parser.parse_args()
    gdal.UseExceptions()
    ogr.UseExceptions()
    paths = [args.root] if args.root.suffix == ".gdb" else sorted(args.root.glob("*.gdb"))
    checked = 0
    for path in paths:
        db = gdal.OpenEx(str(path), gdal.OF_VECTOR, allowed_drivers=["OpenFileGDB"])
        for layer in db:
            if layer.GetGeomType() == ogr.wkbNone or not layer.GetFeatureCount():
                continue
            print(json.dumps(audit(args.probe, path, layer), ensure_ascii=False), flush=True)
            checked += 1
    if not checked:
        parser.error("no populated spatial layers")


if __name__ == "__main__":
    main()
