"""Check forward WHERE pages against OpenFileGDB on a temporary sparse table."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from osgeo import gdal, ogr


def create_table(path):
    db = ogr.GetDriverByName("OpenFileGDB").CreateDataSource(str(path))
    layer = db.CreateLayer("entries", geom_type=ogr.wkbNone)
    layer.CreateField(ogr.FieldDefn("val", ogr.OFTInteger))
    layer.CreateField(ogr.FieldDefn("txt", ogr.OFTString))
    # Exercise projected row parsing on a wide schema.
    for index in range(10):
        layer.CreateField(ogr.FieldDefn(f"v{index}", ogr.OFTReal))
    for index in range(1200):
        row = ogr.Feature(layer.GetLayerDefn())
        if index % 7:
            row.SetField("val", index % 81 - 40)
        row.SetField("txt", "test")
        layer.CreateFeature(row)
    # Growing existing records can relocate them after later logical FIDs.
    for fid in range(5, 1200, 17):
        row = layer.GetFeature(fid)
        row.SetField("txt", "more" * 500)
        layer.SetFeature(row)
    for fid in range(2, 1200, 13):
        layer.DeleteFeature(fid)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    args = parser.parse_args()
    gdal.UseExceptions()
    ogr.UseExceptions()
    with TemporaryDirectory() as temp:
        path = Path(temp) / "sparse.gdb"
        create_table(path)
        predicates = [f"val {op} 0" for op in ("=", "!=", ">", "<", ">=", "<=")]
        predicates.extend(["val IN (-1, 2, 3)", "val > 5 AND val < 20",
                           "val < 1 OR val > 10", "val >= -2147483649", "OBJECTID > 291"])
        jobs = [dict(db=path.name, layer="entries", where=w) for w in predicates]
        manifest = Path(temp) / "cases.json"
        manifest.write_text(json.dumps(jobs), encoding="utf-8")
        for page in (1, 31, 257):
            subprocess.run([sys.executable, str(Path(__file__).with_name("cursor_probe.py")),
                            str(args.binary.resolve()), temp, str(manifest),
                            "--page", str(page), "--runs", "1"], check=True)


if __name__ == "__main__":
    main()
