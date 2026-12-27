"""Build a deterministic million-point FileGDB. Refuse to overwrite existing files."""
import sys
from pathlib import Path
from osgeo import ogr, osr

ogr.UseExceptions()
if len(sys.argv) not in (2, 3) or (len(sys.argv) == 3 and sys.argv[2] not in ("--clustered", "--permuted")):
    raise SystemExit("generate.py path.gdb [--clustered|--permuted]")
path = Path(sys.argv[1])
clustered = len(sys.argv) == 3 and sys.argv[2] == "--clustered"
if path.exists() or path.suffix != ".gdb":
    raise SystemExit("Pass a new path ending in .gdb")
db = ogr.GetDriverByName("OpenFileGDB").CreateDataSource(str(path))
srs = osr.SpatialReference()
srs.ImportFromEPSG(3857)
layer = db.CreateLayer("grid", srs, ogr.wkbPoint)
layer.CreateField(ogr.FieldDefn("score", ogr.OFTInteger))
point = ogr.Geometry(ogr.wkbPoint)
definition = layer.GetLayerDefn()
for i in range(1_000_000):
    f = ogr.Feature(definition)
    x = i % 1000
    if len(sys.argv) == 3 and sys.argv[2] == "--permuted":
        x = (x * 317) % 1000
    if clustered:
        x = x / 8 if x < 800 else 100 + (x - 800) * 4.5
    point.SetPoint_2D(0, x, i // 1000)
    f.SetGeometry(point)
    f.SetField(0, (i * 37 + i // 1000) % 1000)
    layer.CreateFeature(f)
f = definition = layer = None
db.ExecuteSQL("CREATE INDEX idx_score ON grid(score)")
db = None
