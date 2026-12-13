"""Generate disposable data via GDAL. Never update an existing directory."""
import argparse
import csv
from pathlib import Path
import subprocess


def create(root, name, kind, rows):
    source = root / (name + ".csv")
    with source.open("x", newline="", encoding="utf-8") as out:
        writer = csv.writer(out)
        writer.writerow(["WKT", "item"])
        writer.writerows(rows)
    subprocess.run(["ogr2ogr", "-f", "OpenFileGDB", "-nlt", kind, "-a_srs",
                    "EPSG:4326", "-oo", "AUTODETECT_TYPE=YES", "-select", "item",
                    "-nln", name, str(root / (name + ".gdb")), str(source)], check=True)


def grid():
    for i in range(1_000_000):
        y, x = divmod(i, 1000)
        yield f"POINT (116.{x:03d} 39.{y:03d})", i + 1


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kind", choices=["shapes", "million"])
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True)
    if args.kind == "million":
        create(args.output, "points", "POINT", grid())
    else:
        create(args.output, "lines", "MULTILINESTRING", [
            ("MULTILINESTRING ((0 0,1 1),(3 1,4 0,5 1))", 1)])
        create(args.output, "areas", "MULTIPOLYGON", [
            ("MULTIPOLYGON (((0 0,0 6,6 6,6 0,0 0),(1 1,2 1,2 2,1 2,1 1)),"
             "((8 0,8 1,9 1,9 0,8 0)))", 2)])
        create(args.output, "arcs", "MULTICURVE", [
            ("MULTICURVE (CIRCULARSTRING (0 0,1 1,2 0))", 3)])
