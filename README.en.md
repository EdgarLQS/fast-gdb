# fast-gdb — C++ FileGDB Reader

[中文](README.md) · English · [Documentation](docs/README.md) · [Reader architecture](docs/architecture.md)

fast-gdb is a read-only C++17 library for ESRI FileGDB vector data. It supports FID lookup, sequential scans, combined attribute and spatial filters, field projection, and WKB geometry.

For new applications, link **`fast_gdb::unified`**. You can read local `.gdb` directories without GDAL. With GDAL enabled, `Auto` can route some queries to OpenFileGDB before returning a cursor. The build also provides the optional read-only `FastFileGDB` driver. S3 routing is experimental. See the [capability matrix](docs/gdal/01_GDAL功能对比矩阵.md).

[v1.1.0 candidate notes](docs/governance/releases/v1.1.0.md) · [v1.1.0 downloads after publication](https://github.com/EdgarLQS/fast-gdb/releases/tag/v1.1.0) · [Download v1.0.1](https://github.com/EdgarLQS/fast-gdb/releases/tag/v1.0.1) · [Release history](docs/governance/releases/README.md) · [Release guide (Chinese)](docs/governance/releases/release-guide.md)

## Selective indexed filters

For a combined spatial and attribute query with a selective ATX filter, try
`SpatialWhereOptionsV1` with both `auto_order` and `sample_attributes` set to true.
Pass these hints to `layer.open_cursor_with_options(q, hints)`. Inspect
`cursor.value().query_report().execution_path` after a successful open.
Sampling adds work and the planner may still choose the spatial path.
The default strategy is unchanged. See the [ABI 3 upgrade notes](docs/governance/releases/v1.1.0.md).

## Run your first query

You need CMake 3.15+ and a C++17 compiler. Run these Bash commands from the repository root to build the [standalone example](examples/unified_reader/main.cpp) against the installed package and query the bundled sample. This build needs neither GDAL nor GoogleTest.

```bash
cmake -S . -B build-local -DCMAKE_BUILD_TYPE=Release \
  -DFAST_GDB_WITH_GDAL=OFF -DFAST_GDB_BUILD_TOOLS=OFF -DBUILD_TESTING=OFF
cmake --build build-local --config Release --parallel
cmake --install build-local --config Release --prefix "$PWD/build-local/install"

cmake -S examples/unified_reader -B build-example -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$PWD/build-local/install"
cmake --build build-example --config Release --parallel
./build-example/read_features test_data/gdb/acceptance_metadata.gdb root_points "point_id >= 2"
```

```text
fid=2 wkb_bytes=21
fid=3 wkb_bytes=21
fid=4 wkb_bytes=0
rows=3
```

Omit the filter to read all four rows. FID 4 has a NULL geometry in this sample. Check `feature.geometry.state` in your application. With Visual Studio, add `build-local/install/bin` to `PATH` and run `build-example/Release/read_features.exe`.

## Where to go next

Most guides are in Chinese.

- [List layers and export CSV](docs/tutorial/04_实战查询与导出.md), then [check the index with the CLI](docs/tutorial/02_只读CLI属性索引.md).
- [Build and install](docs/tutorial/03_构建与安装.md), [handle query errors](docs/tutorial/01_组件库设计与使用.md) or [look up the API](docs/reader-api.md).
- Try the [six hands-on labs](docs/tutorial/labs/README.md), [trace a query in the source](docs/gdb/source-guide/README.md) or [contribute](CONTRIBUTING.md).

**Close all readers before editing the same FileGDB.** Edit exclusively with GDAL/OpenFileGDB, close all GDAL objects, then reopen the readers. See the [editing contract](docs/gdal/04_gdal-write-reader-boundary.md).

[Changelog](CHANGELOG.md) · [Online documentation](https://github.com/EdgarLQS/fast-gdb/tree/main/docs) · [Apache-2.0 license](LICENSE) · [Third-party notices](THIRD_PARTY_NOTICES.md) · [Security](SECURITY.md)
