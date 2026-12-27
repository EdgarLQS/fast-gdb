"""Generate one deterministic OpenFileGDB layer in a new directory."""
import sys
from pathlib import Path
from osgeo import ogr, osr

ogr.UseExceptions()
kind, path = sys.argv[1:]
types = dict(points=ogr.wkbPoint, lines=ogr.wkbLineString, parcels=ogr.wkbMultiPolygon)
if kind not in types or Path(path).exists() or not path.endswith(".gdb"):
    raise SystemExit("generate.py points|lines|parcels NEW_PATH.gdb")
db = ogr.GetDriverByName("OpenFileGDB").CreateDataSource(path)
sr = osr.SpatialReference()
sr.ImportFromEPSG(3857)
layer = db.CreateLayer("grid", sr, types[kind])
layer.CreateField(ogr.FieldDefn("score", ogr.OFTInteger))
definition = layer.GetLayerDefn()
point = ogr.Geometry(ogr.wkbPoint)
for i in range(10000000 if kind == "points" else 1000000):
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
    f.SetField(0, (i * 37 + i // 1000) % 1000)
    layer.CreateFeature(f)
f = definition = layer = None
db.ExecuteSQL("CREATE INDEX idx_score ON grid(score)")
db = None
