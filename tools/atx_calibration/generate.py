"""Build a deterministic million-point FileGDB. Refuse to overwrite existing files."""
import sys
from pathlib import Path
from osgeo import ogr, osr

ogr.UseExceptions()
path = Path(sys.argv[1])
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
    point.SetPoint_2D(0, i % 1000, i // 1000)
    f.SetGeometry(point)
    f.SetField(0, (i * 37 + i // 1000) % 1000)
    layer.CreateFeature(f)
f = definition = layer = None
db.ExecuteSQL("CREATE INDEX idx_score ON grid(score)")
db = None
