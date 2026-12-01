# Synthetic dense v4 OpenFileGDB reference

This fixture was produced by GDAL's OpenFileGDB writer and then converted from
the writer's v3 table/index headers to the dense v4 headers read by GDAL's
OpenFileGDB reader. The data rows, field descriptors, geometries, and spatial
index were emitted by GDAL; only `a00000009.gdbtable` and
`a00000009.gdbtablx` headers/trailer were changed.

The fixture contains four contiguous rows (`OBJECTID` 1 through 4), a point
geometry, a string field, and an `Integer64` field. GDAL 3.13.3 and 3.13.0
successfully read all four rows from the converted fixture. It is a synthetic
GDAL-reader reference, not an ArcGIS-authored sample. It does not cover sparse
or high ObjectIDs, deleted records, or the v4 bitmap section.

Regenerate it with GDAL command-line tools:

```sh
python3 tests/createdata/python/generate_v4_dense_gdal_reference.py \
  --output /tmp/synthetic_v4_dense_gdal_reference.gdb
```

The generator refuses to overwrite an existing output directory. Its format
conversion follows the upstream OpenFileGDB v4 table and tablx reader:

- https://github.com/OSGeo/gdal/blob/master/ogr/ogrsf_frmts/openfilegdb/filegdbtable.cpp
- https://github.com/OSGeo/gdal/blob/master/ogr/ogrsf_frmts/openfilegdb/filegdbtable.h
