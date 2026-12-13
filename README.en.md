# fast-gdb — C++ FileGDB Reader

[中文](README.md) · English · [Documentation](docs/README.md) · [Reader architecture](docs/architecture.md)

fast-gdb is a read-only C++17 library for ESRI FileGDB vector data. It supports FID lookup, sequential scans, combined attribute and spatial filters, field projection, and WKB geometry.

For new applications, link **`fast_gdb::unified`**. You can read local `.gdb` directories without GDAL. With GDAL enabled, `Auto` can route some queries to OpenFileGDB before returning a cursor. The build also provides the optional read-only `FastFileGDB` driver. S3 routing is experimental. See the [capability matrix](docs/gdal/01_GDAL功能对比矩阵.md).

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

Most technical guides are in Chinese.

| Goal | Guide |
|---|---|
| Trace bytes, compare GDAL results and benchmark a million points | [Six practical labs in Chinese](docs/tutorial/labs/README.md) · [Source code](examples/reader_lab/labs/) |
| Inspect layers and export a filtered text column to CSV | [Hands-on guide](docs/tutorial/04_实战查询与导出.md) · [C++ examples](examples/reader_lab/) · [Windows setup](docs/tutorial/03_构建与安装.md#在-windows-上运行实战示例) |
| Check road IDs against the on-disk index | [CLI walkthrough](docs/tutorial/02_只读CLI属性索引.md) |
| Integrate the library | [Build, install and load the plugin](docs/tutorial/03_构建与安装.md) · [C++ queries and errors](docs/tutorial/01_组件库设计与使用.md) |
| Understand routing and refresh | [Architecture, data flow and resource lifetime](docs/architecture.md) |
| Trace a record from disk to WKB | [FileGDB format tutorial](docs/gdb/tutorial/README.md) · [Reader source guide](docs/gdb/source-guide/README.md) |
| Contribute | [Contributing](CONTRIBUTING.md) · [Testing](docs/quality/README.md) · [Roadmap](docs/plan/README.md) |

**Close all readers before editing the same FileGDB.** Edit exclusively with GDAL/OpenFileGDB, close all GDAL objects, then reopen the readers. See the [editing contract](docs/gdal/04_gdal-write-reader-boundary.md).

[Changelog](CHANGELOG.md) · [Online documentation](https://github.com/EdgarLQS/fast-gdb/tree/main/docs) · [Apache-2.0 license](LICENSE) · [Third-party notices](THIRD_PARTY_NOTICES.md) · [Security](SECURITY.md)
