# fast-gdb — C++ FileGDB Reader

[中文](README.md) · English

fast-gdb is a read-only C++17 library for ESRI FileGDB. It reads local vector features, supports FID lookup, sequential scans, spatial and attribute filters, and returns WKB geometry. C++ applications can use the Unified API to read data. Enabling GDAL adds complex geometry fallback, GDAL backend routing, and the read-only `FastFileGDB` plugin.

The current development version is **v0.3.0**. See the [capability matrix](docs/gdal/01_GDAL功能对比矩阵.md) for feature and validation coverage.

To edit a FileGDB, close all readers first, edit it with GDAL/OpenFileGDB, close the GDAL dataset, and reopen the readers.

## Minimal build

Run from the repository root with CMake 3.15+ and a C++17 compiler.

```bash
cmake -S . -B build-linear -DCMAKE_BUILD_TYPE=Release \
  -DFAST_GDB_WITH_GDAL=OFF -DBUILD_TESTING=OFF
cmake --build build-linear --config Release --parallel
```

## Documentation

| What you need | Guide |
|---|---|
| Build, install, and link | [Build and installation guide](docs/tutorial/03_构建与安装.md) |
| Read and query from C++ | [C++ usage guide](docs/tutorial/01_组件库设计与使用.md) |
| Understand FileGDB storage | [FileGDB format tutorial](docs/gdb/tutorial/README.md) |
| Check features and compatibility | [fast-gdb and GDAL capability matrix](docs/gdal/01_GDAL功能对比矩阵.md) |
| Find the roadmap and open work | [Development plans](docs/plan/README.md) |
| Browse the full documentation | [Documentation index](docs/README.md) · [Online documentation](https://github.com/EdgarLQS/fast-gdb/tree/main/docs) |

Detailed technical guides are primarily in Chinese.

[Apache-2.0 license](LICENSE) · [Third-party notices](THIRD_PARTY_NOTICES.md) · [Contributing](CONTRIBUTING.md) · [Security](SECURITY.md)
