# Inspect a FileGDB and export a text column

[中文实战教程](../../docs/tutorial/04_实战查询与导出.md) · [Windows setup](../../docs/tutorial/03_构建与安装.md#在-windows-上运行实战示例)

For [six further experiments](../../docs/tutorial/labs/README.md), run `query_lab trace` with the bundled sample or `query_lab million` with the generated grid. Enable `READER_LAB_OGR` to build the optional geometry and GDAL comparison program.

Run the [first query](../../README.en.md#run-your-first-query) to install the Unified library in `build-local/install`. Use the following commands from the repository root with a single-configuration CMake generator. The examples use C++17 and work without GDAL.

```bash
cmake -S examples/reader_lab -B build-lab -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$PWD/build-local/install"
cmake --build build-lab --parallel
ctest --test-dir build-lab --output-on-failure

gdb=test_data/gdb/acceptance_metadata.gdb
./build-lab/inspect_gdb "$gdb"
./build-lab/inspect_gdb "$gdb" /TransportFD/roads
./build-lab/export_names "$gdb" /TransportFD/roads name "status = 'OPEN'"
```

Expect four roads with FIDs 1, 2, 5 and 6. The [inspector](inspect_gdb.cpp) lists full layer paths or shows the selected layer's fields and spatial reference. The [exporter](export_names.cpp) accepts a layer name or path, a String field and an optional filter. Both programs read the source without modifying it.

To filter by location, append `xmin ymin xmax ymax` in the layer's coordinate system. Use an empty filter argument `""` for a spatial query alone.

```bash
./build-lab/export_names test_data/gdb/acceptance_metadata.gdb root_points \
  point_name "point_id >= 2" 116 39 117 40
```

```csv
fid,is_null,value
2,0,"Olympic Park"
3,0,"CBD Center"
```

The CSV goes to stdout. The plan, execution path and row count go to stderr. A 1 in the second column means the selected attribute is NULL. If the process exits with a nonzero status, discard any partial output. The [export tests](verify.cmake) compare the sample CSV, including NULL and empty results. Running them with `ctest --test-dir` requires CTest 3.20+ and the repository fixtures.
