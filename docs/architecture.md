# Reader 架构与查询生命周期

本文以 v1.0.1 的 Reader 为基线。第一次接入请先[运行示例](../README.md#运行第一次查询)。要追踪一条记录的磁盘布局，请读[原生 Reader 源码导读](gdb/source-guide/README.md)。[早期重构草案](superpowers/specs/2026-12-05-fast-gdb-refactor-design.md)保留了当时的方案和分阶段记录，部分目标目录、构建选项和 API 已经调整。

## 一次查询经过哪些模块

以 `root_points` 图层的 `point_id >= 2` 为例。应用链接 `fast_gdb::unified`，从 [unified.h](../src/fast_gdb/unified/unified.h) 调用 `Dataset::open`。本地数据默认交给原生 Reader。若在启用 GDAL 的构建中改用 `point_name LIKE '%Park%'`，同一图层的这次查询会改用 OpenFileGDB。

```mermaid
flowchart TD
    A["C++ 应用 / FastFileGDB 插件"] --> B["Dataset::open · URI 和后端偏好"]
    B --> C["open_layer / open_layer_by_path · 解析名称和路径"]
    C --> D["当前 Dataset 的图层快照缓存"]
    D --> E["Layer::open_cursor · 检查快照和查询参数"]
    E --> F["选择后端并预取第一条"]
    F --> G["FastCursor"]
    F --> H["GdalCursor · 可选"]
    G --> I["Reader / QueryEngine"]
    I --> J["表与索引 · 候选复核 · 几何解码"]
    H --> K["只读 OpenFileGDB Dataset"]
    J --> L["FeatureCursor::next · 交付要素并计数"]
    K --> L
```

| 需要修改的行为 | 从哪里开始 | 核对什么 |
|---|---|---|
| URI 解析、默认后端、S3 限制 | [routing.cpp](../src/fast_gdb/unified/routing.cpp) | [路由测试](../tests/fast_gdb/unified/test_routing.cpp)覆盖无 GDAL 构建和非法 URI |
| 打开图层与刷新 | [unified_dataset.cpp](../src/fast_gdb/unified/unified_dataset.cpp) · [分组与路径](../src/fast_gdb/unified/unified_groups.cpp) · [图层缓存](../src/fast_gdb/unified/unified_layer_cache.cpp) | 精确匹配优先，歧义返回错误，旧快照不能跨刷新复用 |
| 图层结构选择、游标回退与 FID 分派 | [unified_backend.cpp](../src/fast_gdb/unified/unified_backend.cpp) | [后端契约测试](../tests/fast_gdb/unified/test_backend_contract.cpp)检查租约、回退报告和资源释放 |
| 原生查询和字段投影 | [unified_fast.cpp](../src/fast_gdb/unified/unified_fast.cpp) · [查询引擎](../src/fast_gdb/reader/query/query_engine.cpp) | `.spx` 和 `.atx` 生成候选，最终谓词仍要复核 |
| 元数据、字段定义和要素值 | [元数据](../src/fast_gdb/unified/unified_mapping.cpp) · [Schema](../src/fast_gdb/unified/unified_mapping_schema.cpp) · [Feature](../src/fast_gdb/unified/unified_mapping_feature.cpp) | 字段位置、Unset、NULL、日期时区、WKB 和 FID 映射 |
| OpenFileGDB 读取与兼容性 | [unified_gdal.cpp](../src/fast_gdb/unified/unified_gdal.cpp) · [GDAL Schema](../src/fast_gdb/unified/unified_gdal_schema.cpp) | 只读打开、结构一致、过滤和排序预算 |
| 公开游标、批量读取与计量 | [unified_facade.cpp](../src/fast_gdb/unified/unified_facade.cpp) | [接口测试](../tests/fast_gdb/unified/test_unified_fast.cpp)检查取消、超时、内存上限与结果所有权 |

## 空间与属性条件如何选路

Unified 先完成后端选择。原生 Reader 的 [联合查询](../src/fast_gdb/reader/query/query_engine_combined.cpp) 默认使用 Legacy。需要比较索引访问顺序时，向 `open_cursor_with_options` 传入 `SpatialWhereOptionsV1` 并设置 `auto_order`。对高选择性 ATX 条件可再启用 `sample_attributes`，用样本估计候选规模。采样有额外成本，不能保证一定使用索引。

计划意图通过 `explain_with_options` 查看。实际路径读取游标的 `query_report().execution_path`。开启 `hints.explain` 后可读取 `spatial_where_details()`。估计只用于选路，实际候选仍须复核。GDAL 回退不提供原生诊断。[选路示例](../tools/atx_calibration/ORDER.md) · [结果对照](../tools/acceptance/README.md)

## 数据集与图层共享什么

`Dataset::open` 在本地采集[文件身份快照](../src/fast_gdb/reader/format/file_stamp.cpp)，记录图层目录与分组。随后的两种打开方式都先解析出原始名称和规范路径。名称有歧义时，调用方可传入完整路径，例如 `/TransportFD/roads`。

每个 Dataset 有独立的 LRU 缓存，最多保留 64 份图层快照，并按[估算字节预算](reader-api.md)淘汰。键由实际图层名称和完整路径组成。未命中时，代码在锁外读取字段、结构和元数据，复核源文件后再发布快照。并发加载同一个键时，后到者复用已发布的快照。

图层句柄与缓存共享同一个只读快照。快照不持有 Dataset，缓存淘汰也不会使仍在使用的句柄悬空。刷新后，新 Dataset 建立独立缓存。旧句柄上的读取会返回 `ReaderExpired`，不能通过旧图层继续查询。

## 谁决定实际后端

- **数据集**按 URI、构建能力和 `OpenOptions::backend` 路由。本地 `Auto` 优先原生读取，`GdalOnly` 直接进入 OpenFileGDB。S3 需要 GDAL，真实 AWS 访问仍为实验能力。
- **图层**冻结字段和几何定义。遇到同名图层需要按路径消歧等情况，允许回退的构建可在这里选择 GDAL。
- **游标**先校验参数，再选择读取后端。已识别的查询能力缺口或原生准备阶段的 `Unsupported` 可触发 `Auto` 回退。回退使用同一个新开的只读 GDAL Dataset 复核结构和读取要素。结构不符返回 `SchemaMismatch`，不会篡改原图层的报告。
- **调用方**读取 `cursor.backend_report()` 判断该次查询实际使用的后端。游标交付后不再切换。按 FID 读取直接使用图层选定的后端。有界 Binary 读取仅适用于原生图层。

## 一次打开，两个生命周期约束

1. **Dataset 注册**保护 `refresh()`。从进入后端选择到打开成功，整个过程只注册一次。首条预取失败时释放注册，成功则交给游标。只有 `next()` 交付给用户的要素才计入 `query_report()`。即使已到末尾，也应在刷新前 `close()` 或销毁游标。
2. **进程内读取租约**保护协调更新。原生游标和从原生查询正常回退的游标，在关闭底层资源后才释放租约。活动租约会阻止协调写入进入活动状态。显式 `GdalOnly` 和 S3 不走原生租约。显式选择 `Auto + GdalUnverified` 且原生打开返回 `SourceBusy` 时，允许未验证读取，并在游标上报告 `UnverifiedConcurrentRead`。

`read_all()` 走同一个游标，按预算收集结果，返回前再次检查源快照。可选 [Adaptive Reader](governance/adr/ADR-008-adaptive-reader-write-detection-gdal-fallback.md) 的写后恢复另有完整物化和前后校验要求。任何一种路径都不能保证检测到所有外部修改。编辑同一目录仍须遵循[关闭 Reader、独占编辑、关闭 GDAL、重新打开](gdal/04_gdal-write-reader-boundary.md)的顺序。

## 修改后怎样验证

在仓库根目录运行。下列命令针对仓库自带样本，需 CTest 3.20+ 和 GoogleTest。缺少本地 GoogleTest 时，CMake 会尝试下载。将 `FAST_GDB_WITH_GDAL` 改为 `OFF` 并使用新的构建目录，可以复验纯 C++ 路径。

```bash
cmake -S . -B build-check -DCMAKE_BUILD_TYPE=Release \
  -DFAST_GDB_WITH_GDAL=ON -DFAST_GDB_BUILD_FULL_TESTS=OFF -DBUILD_TESTING=ON
cmake --build build-check --config Release --parallel
ctest --test-dir build-check -C Release --output-on-failure -R '^unified\.'
```

公开头清单由 [FastGdbInstall.cmake](../cmake/FastGdbInstall.cmake) 指定。修改安装或链接逻辑后，再运行[安装包消费测试](tutorial/03_构建与安装.md#安装与消费)。`unified` 变体会编译首页示例并核对过滤后的行数。
