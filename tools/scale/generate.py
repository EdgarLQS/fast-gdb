"""Generate one deterministic OpenFileGDB layer in a new directory."""
import sys
from pathlib import Path
from osgeo import ogr, osr

ogr.UseExceptions()
kind, path = sys.argv[1:]
types = dict(points=ogr.wkbPoint, lines=ogr.wkbLineString, parcels=ogr.wkbMultiPolygon)
width = {"wide50": 50, "wide100": 100}.get(kind, 0)
if width:
    kind = "points"
if kind not in types or Path(path).exists() or not path.endswith(".gdb"):
    raise SystemExit("generate.py points|lines|parcels|wide50|wide100 NEW_PATH.gdb")
db = ogr.GetDriverByName("OpenFileGDB").CreateDataSource(path)
sr = osr.SpatialReference()
sr.ImportFromEPSG(3857)
layer = db.CreateLayer("grid", sr, types[kind])
for j in range(width - 1):
    layer.CreateField(ogr.FieldDefn(f"col{j}", ogr.OFTString if j % 10 == 0 else ogr.OFTInteger))
layer.CreateField(ogr.FieldDefn("score", ogr.OFTInteger))
definition = layer.GetLayerDefn()
point = ogr.Geometry(ogr.wkbPoint)
rows = 100000 if width else (10000000 if kind == "points" else 1000000)
for i in range(rows):
    x, y = i % 1000 * 10, i // 1000 * 10
    if kind == "points":
        point.SetPoint_2D(0, x, y)
        geom = point
    elif kind == "lines":
        geom = ogr.CreateGeometryFromWkt(
            f"LINESTRING ({x} {y},{x+4} {y+8},{x+8} {y})")
    else:
        outer = f"{x} {y},{x} {y+8},{x+6} {y+8},{x+6} {y},{x} {y}"
        hole = f"{x+1} {y+1},{x+4} {y+1},{x+4} {y+5},{x+1} {y+5},{x+1} {y+1}"
        part = f"{x+7} {y},{x+7} {y+2},{x+9} {y+2},{x+9} {y},{x+7} {y}"
        geom = ogr.CreateGeometryFromWkt(f"MULTIPOLYGON ((({outer}),({hole})),(({part})))")
    f = ogr.Feature(definition)
    f.SetGeometry(geom)
    if width:
        for j in range(width - 1):
            if (i + j) % 11:
                f.SetField(j, "sample" if j % 10 == 0 else i + j)
    f.SetField(max(0, width - 1), (i * 37 + i // 1000) % 1000)
    layer.CreateFeature(f)
f = definition = layer = None
db.ExecuteSQL("CREATE INDEX idx_score ON grid(score)")
db = None
