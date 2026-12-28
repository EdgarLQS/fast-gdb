# Real-data query parity

Use a Release build with tools enabled and Python 3 with GDAL OpenFileGDB and GEOS. The native reader can be built without GDAL. Input databases must remain unchanged throughout each run. Keep databases, query manifests and result logs outside the source tree.

```sh
cmake --build build --target fast_gdb_parity
python3 tools/acceptance/parity.py build/bin/fast_gdb_parity test_data/gdb/acceptance_metadata.gdb
python3 tools/acceptance/parity.py build/bin/fast_gdb_parity /data --queries /private/windows.json > /private/results.jsonl
```

By default every layer in every .gdb under the root gets a sequential scan. An optional UTF-8 JSON array adds attribute, rectangle and combined cases. The database key is the relative POSIX path, or the directory name when the root itself is a database. Example for the bundled fixture with root test_data/gdb follows.

```json
[
  {"db":"acceptance_metadata.gdb","layer":"roads","where":"road_id >= 2","box":[-180,-90,180,90]}
]
```

Use --only-queries for selected cases, --workers 0 to disable the second AutoOrder pass on combined queries and --rounds N for N full runs per process. The last run additionally checks a page of up to 31 rows starting halfway through the expected IDs. A missing database, reference failure, empty suite, timeout or mismatched result fails the run. Each JSON line includes the zero-based manifest index (null for scans), mode, expected count and pass strings with query milliseconds, rows, path and actual combined scan workers. First pass includes first-query work after open. Later passes reuse the engine. Neither includes reference construction, process start or comparison.

The Python oracle sends sorted one-based OpenFileGDB FIDs through stdin. The C++ executable normalizes to zero-based row slots and compares every ID, including duplicates and order. Tests cover selection and pagination only. Attribute materialization, WKB validity and topology repair need separate tests. For complex polygons, rectangle filtering tests boundary segments and uses even-odd membership if no boundary crosses the rectangle. Feature decoding still validates topology. On invalid inputs parity is workload-specific.
