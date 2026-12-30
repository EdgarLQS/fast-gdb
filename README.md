# fast-gdb — FileGDB C++ Reader

中文 · [English](README.en.md) · [文档索引](docs/README.md) · [Reader 架构](docs/architecture.md)

fast-gdb 是一个 C++17 只读库，用于从 ESRI FileGDB 读取矢量要素。支持按 FID 读取、顺序扫描、属性与空间联合过滤、字段投影和 WKB 几何输出。

新应用建议链接 **`fast_gdb::unified`**。读取本地 `.gdb` 可以关闭 GDAL。启用 GDAL 后，`Auto` 可在返回游标前把部分查询交给 OpenFileGDB，也可构建只读插件 `FastFileGDB`。S3 路由仍处于实验阶段，详见[功能矩阵](docs/gdal/01_GDAL功能对比矩阵.md)。

[v1.1.0 候选说明](docs/governance/releases/v1.1.0.md) · [发布后下载 v1.1.0](https://github.com/EdgarLQS/fast-gdb/releases/tag/v1.1.0) · [下载 v1.0.1](https://github.com/EdgarLQS/fast-gdb/releases/tag/v1.0.1) · [版本说明](docs/governance/releases/README.md) · [发布手册](docs/governance/releases/release-guide.md)

## 空间与属性联合查询优化器

默认沿用 Legacy。复合查询可设置 `SpatialWhereOptionsV1 hints;` 和 `hints.auto_order = true;`，调用 `layer.open_cursor_with_options(q, hints)`。对有 ATX 索引且预计只命中少量记录的条件，可同时设置 `hints.sample_attributes = true;` 帮助估计候选数。启用 `hints.explain` 后，通过游标的 `spatial_where_details()` 查看实际选路。v1.1.0 使用 ABI 3，请按[升级说明](docs/governance/releases/v1.1.0.md)重新编译所有调用方。

[配置、执行顺序和统计信息](tools/atx_calibration/ORDER.md) · [基线与并行测试](tools/scale/README.md) · [发布前验证](tools/atx_calibration/README.md#p17-发布前验证)

## 运行第一次查询

需要 CMake 3.15+ 和 C++17 编译器。在仓库根目录运行以下 Bash 命令，使用随仓库提供的样本和[独立 C++ 示例](examples/unified_reader/main.cpp)。全程无须安装 GDAL 或 GoogleTest。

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

去掉过滤条件可读到全部 4 行。样本中 FID 4 的几何为 NULL，实际应用请检查 `feature.geometry.state`。Windows 多配置构建的可执行文件位置和 DLL 路径见[安装指南](docs/tutorial/03_构建与安装.md#安装与消费)。

## 选择下一步

- **用自己的数据**，先[列出图层并导出 CSV](docs/tutorial/04_实战查询与导出.md)，再用 [CLI 核对索引](docs/tutorial/02_只读CLI属性索引.md)。
- **接入 C++ 项目**，查看[构建与安装](docs/tutorial/03_构建与安装.md)、[查询与错误处理](docs/tutorial/01_组件库设计与使用.md)和 [API 速查](docs/reader-api.md)。
- **动手学习**，从[六个实战实验](docs/tutorial/labs/README.md)开始，对照[源码导读](docs/gdb/source-guide/README.md)跟踪查询。参与开发前请读[贡献指南](CONTRIBUTING.md)。

**编辑同一个 FileGDB 前，先关闭所有 Reader。** 使用 GDAL/OpenFileGDB 独占编辑，关闭所有 GDAL 对象后再重新打开 Reader。[编辑边界](docs/gdal/04_gdal-write-reader-boundary.md)

[版本记录](CHANGELOG.md) · [在线文档](https://github.com/EdgarLQS/fast-gdb/tree/main/docs) · [Apache-2.0](LICENSE) · [第三方说明](THIRD_PARTY_NOTICES.md) · [安全策略](SECURITY.md)
