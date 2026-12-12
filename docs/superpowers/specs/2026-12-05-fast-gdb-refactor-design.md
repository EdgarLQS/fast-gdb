# fast-gdb Reader 架构重构设计（Spec）

> 本文记录早期设计和迁移过程。当前的目录、后端选择与资源生命周期见 [Reader 架构](../../architecture.md)，实际导出目标见[构建与安装](../../tutorial/03_构建与安装.md)。

> 状态：Draft for review
> 日期：2026-12-05
> 基线：分支 `Refactoring_v1`，提交 `7b58d39`，版本 `0.2.0`
> 适用范围：`src/edgar/explorgdb` 的 Reader 产品代码、`CMakeLists.txt`、`cmake/FastGdbInstall.cmake`、`tests/`、`.github/workflows/`，以及 `docs/tutorial`、`docs/gdb` 中描述内部结构的章节。
> 约束来源：`CLAUDE.md`、[ADR-007](../../governance/adr/ADR-007-reader-only-gdal-edit-boundary.md)、[ADR-008](../../governance/adr/ADR-008-adaptive-reader-write-detection-gdal-fallback.md)、[ADR-009](../../governance/adr/ADR-009-unified-filegdb-routing.md)。

---

## 1. Context 与目标

fast-gdb 是一个 FileGDB **只读** Reader，经过多轮迭代后，`src/edgar/explorgdb` 约 108 个文件、3.56 万行源码，阅读和维护成本持续上升。本次重构的目标是：

1. **更好理解**：每个源文件单一职责、规模受控；模块边界与依赖方向明确，新人可以从目录结构直接建立心智模型。
2. **更好的架构**：原生解析、GDAL 回退、Adaptive 协调三条读取路径收敛为同一个内部后端接口，消除三套并存的后端机制。
3. **更强的扩展性**：新增读取后端（如未来其他索引源、其他格式变体）只需实现内部接口并在选择器中注册，不改动 Facade 与调用方。
4. **更清晰的发布面**：对外只交付一个动态库和少量头文件，用户通过 `find_package(fast_gdb)` + `fast_gdb::unified` 直接使用。

### 1.1 已确认的决策

| 决策 | 结论 |
|---|---|
| 公共入口 | `fast_gdb::unified` 的 `Dataset / Group / Layer / FeatureCursor` 是**唯一公共入口** |
| 公共 API 兼容性 | 允许 breaking change，需同步更新示例、教程与 consumer 契约 |
| 后端抽象 | **内部接口**，不对外提供插件式后端注册 |
| Adaptive Reader | 作为 Facade 的后端策略内置，`InProcessGdbCoordinator` 不再公开 |
| 迁移方式 | 增量迁移，每阶段可构建、可发布 |
| 默认发布形态 | **单个 SHARED 库 + CMake 包**；`FAST_GDB_BUILD_SHARED=OFF` 退化为单静态库 |
| 产出 | 本文档与实施计划；本阶段不写产品代码 |

### 1.2 现状问题（按证据）

| 问题 | 证据 |
|---|---|
| God 文件 | `unified/unified.cpp` 3865 行；`reader/format/metadata_reader.cpp` 1901 行；`reader/query/query_where_internal.cpp` 1203 行；`reader/cli/explorgdb_cli.cpp` 1030 行；`gdb_table_geometry_scan.cpp` 901 行 |
| 三套后端机制并存 | ① `unified.cpp` 内 fast/GDAL 分支，回退逻辑分散在 `open_cursor`、`open_layer`、`open_layer_by_path`；② ADR-008 的 `AdaptiveReadSession` + `BackendReadResult`/`BackendCursor` + `InProcessGdbCoordinator`；③ `curve_gdal/HybridGeometryReader`/`HybridQueryEngine`（产品路径不可达，仅测试与 consumer 引用） |
| 两套协调机制 | `unified.cpp` 直接调用 `acquire_fast_reader_lease()`，与 Adaptive 的 `InProcessGdbCoordinator` 各管一套源状态 |
| 解析与 I/O 耦合 | `GdbTableParser` 同时持有 `fd_`、`mapped_data_`、Windows 滑动映射、tablx 偏移、行/字段解析、几何解码、扫描调度与 `source_is_current()`；`gdb_spatial_source_index.cpp` 通过 `friend` 从外部 `munmap` 解析器内存；`peek_*` 返回仅映射期有效的裸指针 |
| 过期判断重复 | `ReaderState::source_is_current`、`unified::source_is_current`、`QueryEngine::source_current`、`GdbTableParser`、`GdbTablxParser` 各自 stat/fstat |
| 索引实现重复 | `.spx` 与 `.atx` 各实现一套 B+ 页头/尾部解析与 LRU 页缓存；atx 用 `ifstream` 全量加载，spx 用 mmap |
| 公共面过宽 | 安装目录同时含 `unified/`、`common/`、`reader/`（含 `reader/sys/mmap.h` shim）、`curve_gdal/`、`adaptive/`；`reader.h → query_engine.h → gdb_table.h` 把 `GdbTableParser` 布局带入公共 ABI |
| 私有类型泄漏 | `unified.h` 以 `shared_ptr<const explorgdb::MultiPatchModel>` 暴露几何内部类型；`FeatureCursor(unique_ptr<detail::CursorState>)` 作为公共构造 |
| 编译期配置控制流程 | `FAST_GDB_UNIFIED_WITH_GDAL`（PUBLIC 宏）、`FAST_GDB_CURVE_BACKEND_*`、`FAST_GDB_SPATIAL_*` 等 |
| 错误处理风格混合 | 解析层 `bool` + `std::cerr`；内部控制流用异常；API 层状态枚举并逐层重映射 |

### 1.3 现状数据流

```
调用方
  └─ fast_gdb::unified::Dataset::open(uri, OpenOptions)
       ├─ routing::parse_source → route()                       （unified/routing.cpp）
       └─ DatasetState                                            （unified.cpp）
            ├─ fast 路径：explorgdb::Reader::open
            │    └─ Reader::open_layer → QueryEngine
            │         └─ GdbTableParser（fd + mmap + tablx + 扫描调度）
            │              └─ GdbGeomDecoder → GeometryModel → WkbWriter
            ├─ GDAL 路径：#if FAST_GDB_UNIFIED_WITH_GDAL 分支，在 unified.cpp 内直接操作 OGR
            └─ 并发协调：acquire_fast_reader_lease()（与 Adaptive 的协调器并存）

Adaptive（独立公共面）
  AdaptiveReadSession(executors) → InProcessGdbCoordinator → fast/gdal 后端

Hybrid（独立公共面，产品路径不可达）
  HybridGeometryReader / HybridQueryEngine → GdbTableParser + GdalCurveBackendBridge
```

---

## 2. 非目标（Non-goals）

1. **不引入任何写入能力**：不新增 Writer/Append/Update 目标、头文件或 API。
2. **不改变 Reader-only 外部编辑边界**（ADR-007）：仍然是“关闭 Reader → GDAL 写 → 关闭 GDAL → 重开 Reader”。
3. **不改 ADR-008 的可观察语义**：协调 Writer 活动 → `SourceBusy` 且不调用任何后端；读完代次不符 → 丢弃结果、过期旧 Reader 图；GDAL 恢复只在源静止后以 fresh 只读 Dataset 进行；非协调外部写入检测保持 best-effort。重构只改变实现位置与内部接口，不改变上述行为。
4. **不对外提供后端插件接口**：`backend/` 是内部架构，不是 ABI 或扩展合同；对外扩展点仅为 `OpenOptions` 枚举与既有能力报告。
5. **不承诺“任意非协调外部 Writer 总能被检测”**。
6. **不动 `src/reference/usegdal`**：继续保持不构建、不安装、不导出。
7. **不重构算法本身**：解析、索引、几何、查询算法保持不变；重构是组织与边界层面的调整，行为以 P0 基线为准。

---

## 3. 基线 Oracle 与度量

重构的正确性以**可复现的基线**判定，而不是以单元测试中的人工期望为准。

### 3.1 P0 基线采集

| 产物 | 内容 | 位置 |
|---|---|---|
| `baseline/test-inventory.txt` | 当前全套 CTest 用例名、label、RESOURCE_LOCK | `docs/plan/evidence/refactor-2026-12/` |
| `baseline/ctest-macos-release.log` | 本机 macOS Release 全套结果（历史记录 654 项、621 通过、33 跳过、0 失败；P0 以当次重跑为准） | 同上 |
| `baseline/result-oracle.json` | 对 `test_data/gdb/` 各夹具（含 `testcurve.gdb`、`dltb_999999.gdb`、`acceptance_metadata.gdb`、合成库）执行固定查询集后的 FID/字段/WKB/错误分类快照 | 同上 |
| `baseline/installed-headers.txt` | `cmake --install` 后的头文件完整清单与路径 | 同上 |
| `baseline/exported-symbols.txt` | `fast_gdb_runtime` 动态符号表（`nm -D` / `dumpbin /exports`） | 同上 |
| `baseline/backend-behavior.json` | unified 在 Auto/FastOnly/GdalOnly 下的后端报告、一致性报告、错误码矩阵 | 同上 |

### 3.1.1 P0 已采集基线（2026-12-05）

| 文件 | 位置 |
|---|---|
| 全套测试清单（654 项） | `docs/plan/evidence/refactor-2026-12/baseline/test-inventory.txt` |
| macOS Release 全套结果（654 通过 / 0 失败） | `baseline/ctest-release.log`、`ctest-summary.txt` |
| CLI oracle（5 个夹具，`explore` + `dump-records`） | `baseline/result-oracle.json`（sha256 `4ebf38d2…`） |
| 安装头清单（39 个；O5 后 adaptive 仅安装 adaptive_reader.h） | `baseline/installed-headers.txt` |
| unified 导出符号（43 个，demangle 后） | `baseline/unified-exports.txt`、`baseline/exported-symbols-baseline.txt` |
| GDAL 变体（695 项全通过） | `variant-gdal/` |
| no-GDAL 变体（475 项全通过） | `variant-gdal-off/` |

三种变体的 oracle sha256 完全相同，说明 CLI oracle 与 GDAL 配置无关，可作为每阶段门禁。门禁脚本：`tools/ci/refactor_gate.sh <build-dir>`；采集与对比：`tools/ci/collect_refactor_baseline.py`、`tools/ci/compare_oracle.py`。

### 3.1.2 阶段执行记录

| 阶段 | 状态 | 证据 | 备注 |
|---|---|---|---|
| P0 | ✅ 2026-12-05 | `docs/plan/evidence/refactor-2026-12/baseline/` | 基线 oracle + 门禁脚本 |
| P1 | ✅ 2026-12-05 | `docs/plan/evidence/refactor-2026-12/phase-p1/` | `unified.h` 拆为 `types.h`/`open_options.h`/`unified.h`；`unified.cpp` 拆为 helpers/mapping/gdal/dataset/facade 五个 TU；删除公共 `FastLayerExtensions`/`fast_extensions`/公共 `FeatureCursor` 构造；`MultiPatch` 值化；`unified_internal.h` 不安装。654/475/695 全通过，oracle 不变。残余：`unified_mapping.cpp`（1259 行）与 `unified_gdal.cpp`（1056 行）仍超 800 行目标，将在 P2b/P3 按元数据类别与 GDAL 读/写拆细。 |
| P4 | ✅ 2026-12-05 | `docs/plan/evidence/refactor-2026-12/phase-p4/` | 删除不可达的 `HybridGeometryReader`/`HybridQueryEngine`，保留真实 `gdal_curve_backend`；`fast_gdb_hybrid` 目标与 `hybrid` consumer 继续存在并改测曲线契约（`test_gdal_curve_backend.cpp`）。新增 `FAST_GDB_SINGLE_SHARED=ON`：只构建/安装**一个** `libfast_gdb_runtime` 动态库（无独立静态库），`unified`/`linear`/`hybrid` consumer 均可对其编译运行；`curve_gdal` 在单库模式下折入 runtime。默认构建保持向后兼容（652/475/693/474 TSAN、四个 consumer 全通过），oracle 不变。 |
| P3 | ✅ 2026-12-05 | `docs/plan/evidence/refactor-2026-12/phase-p3/` | 新增 `unified/unified_backend.cpp`：把原先散落在 `Layer::open_cursor` 的 fast/GDAL 选择与回退（能力缺口、`SourceBusy`+`GdalUnverified`、`Unsupported` 回退）收敛为单一 `open_cursor_for_state`；`Layer::open_cursor` 变为 守卫→分派→读后复核。协调层验证为**同一机制**：unified 的 `acquire_fast_reader_lease` 与 Adaptive 的 `AdaptiveReadSession` 都走进程级 `InProcessGdbCoordinator` 注册表（`process_registry()` 单例），不存在两套协调器。`read_all` 本已委托 `open_cursor`，因此全部分派集中在此。654/475/695/474(TSAN)、四个 consumer 全通过，oracle 不变。残余：完整的 `Backend`/`BackendLayer`/`BackendCursor` 抽象类型（native/GDAL 实现同一接口）与曲线 tier 合并留作可继续的增量，当前以“单一分派函数 + 单一协调器”达成统一。 |
| P2b | ✅ 2026-12-05 | `docs/plan/evidence/refactor-2026-12/phase-p2b/` | 新增 `reader/io/mapped_byte_source.{h,cpp}` 作为 fd+mmap+文件身份的唯一所有者；`GdbTableParser` 的 `open`/`close_file`/`read_at` 委托给它（`fd_`/`file_size_`/`mapped_data_` 为同步镜像，扫描热点代码不变）；删除 `gdb_spatial_source_index.cpp` 对解析器映射的外部 `munmap`（原双释放风险）。654/475/695/474(TSAN) 全通过，oracle 不变。后续：`GdbSpatialIndexParser`（.spx）也已改为组合 `MappedByteSource`（fd/mmap 镜像同步，析构与错误路径统一走 `source_.close()`），贯穿 .gdbtable/.spx 的 fd/mmap 现由该类型独占持有。`.atx` 保持 `ifstream` 全量物化——它不持有 fd/mmap，不违反“单一 fd/mmap 所有者”目标。Windows 滑动映射（`FastGdbSlidingMap`）不拥有 fd：它借用 `MappedByteSource` 持有的 fd 只做只读映射，并在 `reset()` 释放自身映射句柄，因此“单一 fd 所有者”已满足；其代码留在 `GdbTableParser`，通过已同步的 `fd_` 镜像使用。macOS 上该分支不编译，故未在本机运行验证（依赖 `windows-spatial-acceptance.yml`）。 |
| P2a | ✅ 2026-12-05 | `docs/plan/evidence/refactor-2026-12/phase-p2a/` | 新增 `reader/format/file_stamp.{h,cpp}` 作为 `FileStamp` 唯一表示与唯一 `fstat` 采集点；`TablxCacheKey` 变为 `FileStamp` 别名，`TablxCache::make_key*` 委托；`gdb_table.cpp`、`gdb_spatial_index.cpp` 的裸 `fstat` 改为 `capture_file_stamp`。此后源码树中除 `file_stamp.cpp` 外无 `fstat` 调用。654/475/695/474(TSAN) 全通过，oracle 不变。 |
| O6 | ✅ 2026-12-07 | 待提交 | `git mv tests/edgar/explorgdb tests/fast_gdb`；CMakeLists 源清单、`tools/learning/course_core.py`、`tests/INDEX.md`、4 个 workflow 与学习文档链接同步；测试数量不变（697），oracle 不变。 |
| 收尾1 | ✅ 2026-12-08 | `aa29d3a` | Reader 缓存/索引符号本地化：runtime 导出的 explorgdb 符号 540→约 136，统一公开符号 51 个保持。 |
| 收尾2 | ✅ 2026-12-08 | `a3da85a`、`e536e50` | `query_engine.cpp` 818→518、`unified_mapping.cpp` 1160→1019；库内无 >1019 行文件。 |
| 收尾3 | ✅ 2026-12-08 | `37ac023` | macOS 包不再嵌入构建机 GDAL 绝对路径：安装时改写为 `@rpath/libgdal.dylib`，runtime/插件带 `@loader_path`/`@executable_path` 搜索项；宿主 GDAL 放入安装树 `lib/` 后 unified consumer 端到端通过。 |
| S1 | ✅ 2026-12-07 | `bd3b1e2` | `metadata_reader.cpp`(1901) 拆为 5 TU + 私有 `metadata_reader_internal.h`，最大 658 行；oracle 不变。 |
| S2 | ✅ 2026-12-07 | `9f66142` + `7dbd56f` | `query_where_internal`(1203)、`gdb_geometry_model`(969)、`gdb_table_geometry_scan`(901)、`curve_geometry`(823) 全部拆分，私有 AST/impl/内部头不安装；修复 GCC 拒绝的命名空间自限定定义；oracle 不变。 |
| S3 | ✅ 2026-12-07 | `3742ebc` | 安装面复核：`metadata_reader.h`/`query_engine.h` 是 `fast_gdb::linear` 公开 API 的类型依赖，不能移除；改为标注支持面并指向 `fast_gdb::unified`，四 consumer 通过。 |
| S4 | ✅ 2026-12-07/08 | `c683624`、`d0d5ac8` | POSIX runtime 启用 `-fvisibility=hidden`；`FAST_GDB_RUNTIME_API` 在 runtime 构建下为 `visibility("default")`，新增 `FAST_GDB_EXPORT`；adaptive 协调类型显式导出；Reader 缓存/索引头通过 `reader_visibility.h` 的 pragma 在隐藏 runtime 构建中本地化（`-fvisibility=hidden` 应用于 `fast_gdb_internal`），导出表只剩 unified/adaptive 公开 API 与本应导出的 Reader 类。 |
| 遗留修复 | ✅ 2026-12-08 | `267fba4`、`d982b30` | Windows `FileStamp` 单位统一为 Unix 秒 + 纳秒（FILETIME/ChangeTime 采集时换算）；还原 mtime 的过期测试因 NTFS ChangeTime 粒度在 Windows 跳过并注明原因。 |
| S5 | ✅ 2026-12-07 | `1278e76` | 新增 `FileStamp` 原语测试（6 项）与 unified Dataset 同尺寸改写过期测试；门禁 704 项测试。 |
| S6 | ✅ 2026-12-07 | `47a5a11` | 拆分后 100k 空间游标中位 0.883 ms（对照 GDAL 1.06 ms），无回退；证据记录于 `docs/plan/evidence/refactor-2026-12/phase-s6/`。 |
| O1 | ✅ 2026-12-07 | `37c26be` | `read_by_fid` 与重名路径选择并入 `unified_backend.cpp`（`read_feature_for_state`、`select_layer_backend_for_ambiguous_path`），facade 保留读后复核；oracle 不变。 |
| O2 | ✅ 2026-12-07 | `012616d` | 新增 `FileStamp` 目录快照与 `file_source_is_current`/`source_path_matches_stamp`；Reader、unified Dataset、Table/Tablx、SpatialSourceIndex、QueryEngine 全部委托；目录快照改用 `FileStamp`（含 ctime）；oracle 不变。 |
| O3 | ✅ 2026-12-07 | `a64fa01` | `open_options.h`/`unified.h` 补显式 include；`unified_gdal.cpp` 拆出 `unified_gdal_schema.cpp`（490 行）；`unified_mapping.cpp` 元数据视图拆到 `unified_mapping_metadata.cpp`；oracle 不变。 |
| O4 | ✅ 2026-12-07 | `98cd09c` | 新增 `test_backend_contract.cpp` 锁定四条分派路径；build-matrix 纳入 `adaptive-reader` 子集并新增 Linux single-shared job（构建、安装、消费、断言只安装一个运行库）。 |
| O5 | ✅ 2026-12-07 | `1e684a7` + PIC 修复 | 默认安装面收窄为单一 `libfast_gdb_runtime` + 四个消费者目标（`unified/linear/hybrid/adaptive`），内部静态库不再安装/导出；四个 consumer 变体在新契约下通过；文档路径与已删符号修正；CHANGELOG 记 breaking。 |
| P1.5 | ✅ 2026-12-05 | `docs/plan/evidence/refactor-2026-12/phase-p1-5/` | `git mv src/edgar/explorgdb → src/fast_gdb`；内部目标改名为 `fast_gdb_internal`/`fast_gdb_common`/`fast_gdb_geometry`（不再作为消费者直接依赖）；安装路径 `include/fast_gdb/*`、导出名 `fast_gdb::linear/hybrid/adaptive/unified` 不变；CI/tools 路径同步。654/475/695 全通过，四个 consumer 变体 OK。**范围调整**：安装面收窄到仅 `api/`+`common/`（移除 reader/curve_gdal/adaptive 头）推迟到 P4，与 `linear` consumer 退役同步，避免 P1.5 同时改变目录与消费者契约。 |

### 3.2 度量

| 度量 | 目标 |
|---|---|
| 单文件行数 | 产品源码每个 `.cpp` / `.h` ≤ 800 行（其余以 `gdb_table_*` 类已知拆分拆分）；超过 800 行需在计划中登记理由 |
| 公共安装头数量 | 仅 `fast_gdb/api.h` 及其子头 + `common/`；`storage/`、`format/`、`query/`、`index/`、`backend/`、`reader/sys` 零安装 |
| 每阶段门禁 | 全套 ctest 0 失败；5 种构建变体成功；安装后 consumer 成功；oracle diff 为空 |
| 导出符号 | 只含 `Dataset/Group/Layer/FeatureCursor`、公开值类型构造/析构、`runtime_build_id()` |

---

## 4. 目标结构

```text
src/fast_gdb/
├── common/        # binary reader, varint, utf16, ole_date, uuid, 公共类型与常量   （安装）
├── storage/       # ByteSource（fd/mmap/滑动窗口的唯一所有者）、FileStamp/SourceFingerprint
├── format/        # catalog / table / tablx / metadata —— 只对 ByteSource 做纯解析
├── geometry/      # model、decoder、topology、predicates、wkb/wkt、curve（公开值类型经 api 暴露）
├── index/         # atx、spx（共享 B+ 基类与页缓存）、indexes、源几何证明
├── query/         # where 解析/求值、查询计划、执行引擎
├── backend/       # 内部后端接口与实现
│   ├── backend.h        # Backend / BackendLayer / BackendCursor / ReadResult / SourceLease
│   ├── selection.*      # OpenOptions → BackendSelection 归一化
│   ├── native/          # 原生解析后端（原 reader 层折叠进来）
│   ├── gdal/            # OpenFileGDB 读取后端与曲线回退
│   └── adaptive/        # 协调器、代次、SourceBusy、过期（ADR-008）
├── api/           # 唯一公共面
│   ├── api.h            # 总头
│   ├── dataset.h  group.h  layer.h  feature_cursor.h  open_options.h  types.h
│   └── detail/          # DatasetState/LayerState/CursorState 及其实现
├── driver/        # gdal_FastFileGDB 插件（只依赖 api 与 runtime_build_id）
└── cli/           # explorgdb_cli（只依赖 api，兼作外部面回归）
```

### 4.1 依赖规则（单向，构建期由 target 依赖强制）

```
api → backend → { native | gdal | adaptive } → query / index / format / storage → common
geometry：被 api、query、backend 依赖，自身不依赖 storage
index：只通过接口供 query/backend 使用
driver / cli：只依赖 api（driver 另依赖 runtime_build_id）
```

禁止反向依赖：`format/` 不得引用 `query/`；`storage/` 不得引用 `format/` 之上的模块；`api/` 不得包含任何 `backend/`、`format/`、`GdbTableParser`、GDAL、mmap 头文件。

### 4.2 职责边界

| 模块 | 职责 | 不负责 |
|---|---|---|
| `storage/` | 打开文件、mmap/滑动窗口/`pread`、字节读写、指纹（`FileStamp`） | 格式解析、行语义 |
| `format/` | 头部、字段布局、记录、元数据 XML 的纯解析（输入 `ByteSource` 视图） | 查询、索引、I/O 策略 |
| `geometry/` | 几何模型、解码、拓扑、谓词、WKB/WKT、曲线 | 文件访问、索引 |
| `index/` | `.atx`、`.spx` 的 B+ 遍历与页缓存（共享基类） | 索引选择、查询语义 |
| `query/` | WHERE 编译求值、查询计划、执行 | 文件打开、后端选择 |
| `backend/` | 统一后端接口、选择、LEASE/代次、`SourceBusy`、fresh GDAL 回退、Adaptive 协调 | 对外 API、类型映射 |
| `api/` | 公共类型、Facade、`OpenOptions`、错误映射 | 解析、索引、I/O |

---

## 5. 公共 API 契约（`fast_gdb::unified`）

### 5.1 安装面

```text
include/fast_gdb/
├── api.h               # 总头：include dataset/layer/feature_cursor/types/open_options
├── dataset.h           # Dataset
├── group.h             # Group
├── layer.h             # Layer
├── feature_cursor.h    # FeatureCursor
├── open_options.h      # OpenOptions / BackendPreference / 一致性/并发/远程策略
├── types.h             # Feature / Field / FieldValue / Geometry / LayerSchema / Envelope /
│                       # Query / ReadBatch / 各报告与元数据快照值类型
└── common/             # 保留：binary_reader、varint、utf16、ole_date、uuid_value、explorgdb_types
```

不再安装：`reader/`（含 `reader/api/reader.h`、`query_engine.h`、`gdb_table.h` 等）、`reader/sys/`、`curve_gdal/`、`adaptive/`。

### 5.2 类契约

| 类 | 公共方法（保持） | 变化 |
|---|---|---|
| `Dataset` | `open(uri, OpenOptions)`、`refresh()`、`root_group()`、`layer_names()`、`open_layer()`、`open_layer_by_path()`、`metadata()`、`catalog_object_by_uuid()`、`backend_report()`、`consistency_report()` | 无签名变化；`refresh()` 的 `SourceBusy` 语义不变 |
| `Group` | `groups()`、`layers()`、`open_group()` | 无变化 |
| `Layer` | `schema()`、`read_by_fid()`、`read_binary_field_by_fid()`、`read_all()`、`open_cursor()`、`capabilities()`、`metadata()`、`explain()`、`backend_report()`、`consistency_report()` | **删除** `fast_extensions()` 与 `FastLayerExtensions`；原生扩展按需时移入 `api/detail/` 或删除 |
| `FeatureCursor` | `next()`、`backend_report()`、`consistency_report()`、`query_report()`、`close()` | **删除** 公共构造 `FeatureCursor(unique_ptr<detail::CursorState>)`；只由 `Layer::open_cursor()` 工厂产生 |

### 5.3 值类型

- `Geometry` 的 `multipatch` 成员由 `shared_ptr<const explorgdb::MultiPatchModel>` 改为**所有权值类型** `MultiPatch`（在 `types.h` 定义，包含 `parts` 等公开字段），不再泄漏私有命名空间。
- `OpenOptions` 保持 `backend`（Auto/FastOnly/GdalOnly）、`concurrent_read`（SourceBusy/GdalUnverified）、`remote_source`、`include_system_tables`；新增/明确 `curve_policy` 由现有 `CurveReadPolicy` 承担。
- 错误模型统一为 `Result<T>`（`value()` 或 `error()`）；`Error`/`ErrorCode` 在 `types.h` 统一定义，内部各层错误在 `api/detail/` 集中映射一次，不再逐层重映射。

### 5.4 用户使用方式

```cmake
find_package(fast_gdb REQUIRED)
target_link_libraries(my_app PRIVATE fast_gdb::unified)
```

```cpp
#include <fast_gdb/api.h>
using namespace fast_gdb::unified;

auto ds = Dataset::open("path/to/data.gdb");
auto layer = ds.value().open_layer("roads");
auto cursor = layer.value().open_cursor();
while (auto f = cursor.value().next()) { /* ... */ }
```

---

## 6. 内部后端接口（`backend/`）

### 6.1 关键类型

```cpp
// backend/backend.h（内部，不安装）
struct SourceFingerprint {           // storage/ 提供，FileStamp 唯一实现
    std::uint64_t device, inode, size;
    std::int64_t  mtime_ns, ctime_ns;
    bool operator==(const SourceFingerprint&) const noexcept;
};

class SourceLease {                  // 证明源静止并携带代次；析构释放
public:
    ~SourceLease();
    std::uint64_t generation() const noexcept;
    const SourceFingerprint& fingerprint() const noexcept;
    bool still_valid() const;        // 唯一过期判定点（重新取指纹并比较）
};

enum class BackendKind { Native, GdalFallback, Adaptive };

struct ReadResult {                  // 不要与 adaptive/adaptive_reader.h 的 BackendReadResult 混名
    Status status;                   // Ok / SourceBusy / SourceChanged / Unsupported / ReadFailed
    std::optional<QueryFeature> feature;
    std::optional<QueryResult>   batch;
};

struct BackendSelection {
    BackendKind kind;
    bool gdal_available;             // 编译期能力经 gdal_available() 单点暴露
};

class Backend {                      // 工厂
public:
    virtual ~Backend() = default;
    virtual Result<std::unique_ptr<BackendSource>> open_source(
        const std::string& path, const OpenOptions&) = 0;
    virtual BackendSelection select(const OpenOptions&) const = 0;
};

class BackendLayer {                 // 生命周期持有 SourceLease
public:
    virtual Result<std::unique_ptr<BackendCursor>> open_cursor(const Query&) = 0;
    virtual Result<ReadResult> read(const Query&) = 0;
    virtual LayerSchema schema() const = 0;
    virtual CapabilityReport capabilities() const = 0;
};

class BackendCursor {                // 借用 BackendLayer 的 SourceLease
public:
    virtual Result<ReadResult> next() = 0;   // 每条记录前检查协调器，读后复核指纹
    virtual void close() noexcept = 0;
};
```

### 6.2 所有权与生命周期

- `BackendSource` 持有 `SourceLease`；`BackendLayer` 从 `BackendSource` 派生并共享该 lease；`BackendCursor` 借用，不延长 lease 生命周期。
- `SourceLease` 是**唯一**的存活证明；`ReaderState`、`unified::DatasetState`、`QueryEngine`、`GdbTableParser`、`GdbTablxParser` 中现有的 `source_is_current` 全部删除，统一走 `SourceLease::still_valid()`。
- `TablxCacheKey` 由 `SourceFingerprint` 派生，缓存失效判定复用同一比较。

### 6.3 读取流程（fail-closed）

每次 `BackendCursor::next()` 与 `BackendLayer::read()`：

1. 查询协调器 `writer_pending / writer_active`；任一为真 → 返回 `SourceBusy`，**不调用任何后端**。
2. 由后端读取一条（或一批）记录。
3. 读后重新采集指纹；与 lease 指纹不一致，或协调器代次变化 → **丢弃结果**，返回 `SourceChanged`，并使旧 Reader 图过期（不返回部分行）。
4. 只有全部满足时才返回 `Ok`。

### 6.4 后端选择

```text
OpenOptions::backend
  ├─ FastOnly    → Native        （不支持的能力返回 Unsupported，不回退）
  ├─ GdalOnly    → GdalFallback   （gdal_available=false 时返回 Unsupported）
  └─ Auto        → 由 selection 决定：
       ├─ 源处于协调状态且读者计数安全 → Native
       ├─ 原生能力缺口（如 .spx/.atx 缺失且策略要求）/ 未验证并发 → GdalFallback（fresh 只读 Dataset）
       └─ Adaptive 协调启用时，协调器输出作为判据
```

`FAST_GDB_UNIFIED_WITH_GDAL` 不再作为 `unified.cpp` 的控制流宏；编译期能力只在 `backend/gdal/available.cpp` 中以 `bool gdal_available()` 单点给出（未链接 GDAL 时恒为 false）。

### 6.5 Adaptive 内置

- `InProcessGdbCoordinator` 移入 `backend/adaptive/`，成为内部类型；unified 不再直接调用 `acquire_fast_reader_lease`，原生后端与 GDAL 后端都经同一协调器获取 lease。
- 对外协调契约体现在 `OpenOptions::concurrent_read` 与 `Dataset::refresh()`；若需要外部 GDAL Writer 与 Reader 协调，以 ADR-008 条款为准，实施时可新增一个 Facade 级入口（例如 `Dataset` 上的准备/收尾方法），**不暴露协调器类型**。
- ADR-008 的 `SourceBusy`、`ReaderExpired`、`GdalUnverified`、best-effort 标注在 `ConsistencyReport` / `BackendReport` 中原样保留。

### 6.6 曲线策略

- GDAL 曲线回退成为 `backend/gdal/` 内的一种能力，由 `OpenOptions` / `GeometryReadOptions::curve_policy` 选择。
- `HybridGeometryReader`/`HybridQueryEngine`（重复 bbox 规划、产品路径不可达）在 P4 删除；其顶层能力（fast 精确谓词优先 + 曲线 GDAL 回退）由后端 `Auto` 选择实现。
- `fast_gdb_hybrid` 目标名予以保留（`CLAUDE.md` 现有目标），最终指向同一个库的曲线能力，避免破坏现有文档与脚本。

---

## 7. 旧 → 新职责映射

| 旧位置 | 新位置 | 说明 |
|---|---|---|
| `unified/unified.h`（799 行） | `api/types.h`、`api/open_options.h`、`api/dataset.h`、`api/group.h`、`api/layer.h`、`api/feature_cursor.h`、`api/api.h`、`api/detail/*` | 值类型与门面分离 |
| `unified/unified.cpp`（3865 行） | `api/detail/dataset_impl.*`、`group_impl.*`、`layer_impl.*`、`cursor_impl.*`、`schema_bridge.*`、`field_mapping.*`、`metadata_bridge.*`；后端路径 → `backend/native/`、`backend/gdal/` | 每个 TU 单一职责；GDAL 分支移出 Facade |
| `unified/routing.*` | `api/detail/source_uri.*` + `backend/selection.*` | URI 解析与后端选择分离 |
| `reader/api/reader.{h,cpp}` | `api/detail/reader_impl.*`（内部）+ `backend/native/` | `Reader`/`Layer` 不再公共 |
| `reader/query/query_engine*` | `query/engine.*`（+ `query/engine_combined.*`、`query/engine_geometry.*` 拆分） | 去掉对 `ReaderState` 的依赖，改由 lease 提供过期判定 |
| `reader/query/query_where_internal.{h,cpp}`（1203 行） | `query/where/lexer.*`、`parser.*`、`evaluator.*`、`coercion.*` | 4 个 TU |
| `reader/format/gdb_catalog.*`、`catalog_resolver.*` | `format/catalog/*` | |
| `reader/format/gdb_table.{h,cpp}` + `gdb_table_*` | `format/table/*`（header/fields/records/feature/geometry/scan） | I/O 抽到 `storage/` |
| `reader/format/gdb_tablx*` | `format/tablx/*` | |
| `reader/format/metadata_reader.{h,cpp}`（1901 行） | `format/metadata/system_tables.*`、`spatial_ref.*`、`domains.*`、`relationships.*`、`xml.*` | 按元数据类别拆分 |
| `reader/format/field_layout.h`、`common/explorgdb_types.h` | `format/field_layout.h`、`common/types.h` | 保持安装的公共类型留在 `common/` |
| `reader/geometry/*` | `geometry/*`（model/decoder/topology/predicate/wkb/wkt/curve） | 模块名变化，类名保持 |
| `reader/index/gdb_attribute_index*`、`gdb_spatial_index*`、`gdb_indexes*`、`gdb_spatial_source_*` | `index/atx/*`、`index/spx/*`、`index/catalog.*`、`index/source_proof/*`；提取 `index/bplus/*` 共享页解析与页缓存 | 删除两份重复的 B+ 代码 |
| `reader/io/*`、`reader/io/sys/*` | `storage/*`（`ByteSource`、`MappedFile`、`SlidingWindow`、`posix_compat`） | shim 头不再安装 |
| `adaptive/*` | `backend/adaptive/*`；`adaptive_backend_internal.inc` 删除，改为内部头文件 | 消除 `.inc` 技巧 |
| `curve_gdal/*` | `backend/gdal/curve.*`；`hybrid_geometry_reader.*`、`HybridQueryEngine` 删除 | 保留 `fast_gdb_hybrid` 目标名 |
| `gdal_driver/fastfilegdb_driver.cpp` | `driver/fastfilegdb_driver.cpp` | 只依赖 `api` 与 `runtime_build_id()` |
| `reader/cli/explorgdb_cli.cpp`（1030 行） | `cli/main.cpp` + `cli/commands/*` | 只依赖 `api` |
| `common/*` | `common/*`（保留安装） | |

---

## 8. 阶段计划

每阶段统一出口门禁（除非另有标注）：

```bash
# 1) 全套测试（macOS Release）
cmake --build build-s4-release --parallel
ctest --test-dir build-s4-release -C Release --output-on-failure

# 2) 五种构建变体验证
#    linear / hybrid / adaptive / unified / gdal_driver —— 以 P0 test-inventory 覆盖

# 3) 安装后 consumer
cmake --install <build-dir> --prefix <install-dir>
#    分别以 FAST_GDB_CONSUMER_TARGET 变体编译 tests/package_consumer

# 4) oracle 对比
python3 tools/ci/compare_oracle.py baseline/result-oracle.json <new-result.json>
```

**CI 绿色是硬门禁**：任何提交（任意分支、任意阶段）都必须让 `build-matrix`
工作流在 Linux x64、macOS arm64、Windows x64 三个平台全部 `success`。该工作流在每次
push 时运行，使用跨平台子集测试（`geometry|hybrid|unified|fastfilegdb|adaptive`，
`FAST_GDB_BUILD_FULL_TESTS=OFF`）。红灯时不得在其上继续堆叠新提交；先修复或回滚。
规则同时记录在 `CLAUDE.md` 与 `CONTRIBUTING.md`。

### P0 — 基线 Oracle

- **入口**：`Refactoring_v1` 干净工作区。
- **工作**：采集 §3.1 全部基线产物；编写 `tools/ci/compare_oracle.py` 与 oracle 生成脚本；登记到计划文档。
- **出口**：全套 ctest 0 失败；基线产物入库；`compare_oracle.py` 对自身基线 diff 为空。
- **不改产品代码**。

### P1 — 公共面收敛（原地，不改目录）

- **入口**：P0 完成。
- **工作**：
  1. 拆分 `unified.h` 为 `api/` 下的多个头文件；过渡期 `unified.h` 保留为兼容转发头（仍安装），P4 删除，安装面只剩 `api.h` 及子头。
  2. 拆分 `unified.cpp` 为 §7 中列出的 TU；GDAL 代码块收敛到 `backend/gdal/`（仍可暂时保留 `#if` 包装）。
  3. `MultiPatch` 值化；删除 `FastLayerExtensions` 公共暴露与 `FeatureCursor` 公共构造。
  4. `reader.h` 降级为非安装内部头（安装清单同步）。
- **出口**：全套 ctest；driver build-id 检查（`fast_gdb_driver_test_runner`、`fast_gdb_driver_mismatch_test_runner`）；导出符号表与基线一致（除有意删除项）。

### P1.5 — 目录改名 + 内部目标降级

- **入口**：P1 完成。
- **工作**：
  1. `git mv src/edgar/explorgdb src/fast_gdb`；调整所有 include 路径与 CMake 源清单。
  2. `explorgdb_reader_lib` → `fast_gdb_internal`（STATIC，**不安装**）；`explorgdb_common_lib` → `fast_gdb_common`；`fast_gdb_geometry_core` → `fast_gdb_geometry`。
  3. 安装面只保留 `api/` + `common/`；**安装路径 `include/fast_gdb/*` 与头名不变**（消费者视角零变化）。
  4. `fast_gdb_linear` 只提供 `api/` include 路径（不再提供 `reader/`）。
- **出口**：全部 consumer 变体通过；`cmake --install` 后 consumer（shared/static 各一次）；`release.yml` 打包 job。

### P2a — 指纹统一

- **入口**：P1.5 完成。
- **工作**：引入 `storage/FileStamp` 与 `SourceFingerprint`；删除 §6.2 列出的 5 处重复 `source_is_current`；`TablxCacheKey` 改为从指纹派生。
- **出口**：全套 ctest；oracle diff 为空；TSAN（`build-s4-tsan`）。

### P2b — ByteSource 迁移

- **入口**：P2a 完成。
- **工作**：逐组件迁移 tablx → table → spx → atx：解析只读 `ByteSource` 视图；mmap/滑动窗口/`pread` 统一由 `storage/` 实现；`peek_*` 裸指针改为短生命周期 `ByteView`；`gdb_spatial_source_index` 不再通过 `friend` 访问映射。
- **出口**：全套 ctest；`windows-spatial-acceptance.yml`；`posix-spatial-regression.yml`；TSAN；oracle diff 为空。

### P3 — 后端统一

- **入口**：P2b 完成。
- **工作**：
  - 3.1 `backend/backend.h` + `SourceLease` + 统一协调器；`selection.*` 实现 §6.4。
  - 3.2 原生后端接入（包住 `format/` + `query/`）。
  - 3.3 GDAL 后端接入（fresh OpenFileGDB Dataset）。
  - 3.4 Adaptive 并入协调器，删除 `adaptive_backend_internal.inc`、`on_*` 执行器；unified 删除直接 `acquire_fast_reader_lease`。
  - 3.5 曲线回退按 §6.6 回归后端选择；`HybridQueryEngine` 停止被产品路径引用（保留 `fast_gdb_hybrid` 目标名）。
- **出口**：`unified-routing.yml`、`adaptive-reader.yml`、`spatial-query.yml`、`gdal-write-reader-boundary.yml`；ADR-008 fail-closed 测试（`writer_active` 不调后端、读后代次变化丢弃结果、文件夹无证据）。

### P4 — 清理与发布形态

- **入口**：P3 完成。
- **工作**：
  1. 删除 `HybridGeometryReader`、`HybridQueryEngine`、`adaptive_backend_internal.inc`、旧 fd/mmap 路径、废弃兼容头、`reader/sys` 安装项。
  2. 收敛默认发布形态（§9）：一个 SHARED 库 + CMake 包；`FAST_GDB_BUILD_SHARED=OFF` 退化为单静态库。
  3. 导出面收敛（`-fvisibility=hidden` + `FAST_GDB_API`）；`runtime_build_id` 由公共头哈希派生。
  4. 重写 `docs/tutorial/01_组件库设计与使用.md`、`docs/gdb/06_Reader读取流程专题.md`、`docs/gdb/09_Reader查询流程与WKB输出.md` 中描述内部结构的部分。
- **出口**：全套 ctest；`release.yml` 打包 job；安装后 consumer（shared/static 各一次）；导出符号表符合 §9.3。

---

## 9. CMake / 安装 / Driver / ABI 策略

### 9.1 目标依赖图（P4 终态）

```text
fast_gdb_common        STATIC   （不安装）
fast_gdb_geometry      STATIC   （不安装）
fast_gdb_internal      STATIC   （不安装：format + index + query + storage + backend）
        ↓ PRIVATE
fast_gdb_runtime       SHARED   （安装：对外唯一动态库）
fast_gdb_unified       INTERFACE（导出名 fast_gdb::unified）

gdal_FastFileGDB       MODULE   （可选，只依赖 api 与 runtime_build_id）
explorgdb_cli          EXECUTABLE（内部工具，可选安装）
```

### 9.2 发布形态（已确认）

| 平台 | 默认产物 |
|---|---|
| Linux | `libfast_gdb.so.<SOVERSION>` |
| macOS | `libfast_gdb.<SOVERSION>.dylib` |
| Windows | `fast_gdb.dll` + `fast_gdb.lib` 导入库 |

- 所有内部静态库以 `PRIVATE` 链接进 `fast_gdb_runtime`，不安装、不导出。
- `FAST_GDB_BUILD_SHARED=OFF`：产出单个静态库 `libfast_gdb.a`（Windows 下 `fast_gdb.lib`），导出目标名不变；不作为默认、不作为 CI 主矩阵。
- 安装内容：`include/fast_gdb/{api.h,dataset.h,group.h,layer.h,feature_cursor.h,open_options.h,types.h}`、`include/fast_gdb/common/*`、库文件、CMake 包（`fast_gdbTargets.cmake`、`fast_gdbConfig.cmake`）。
- 保留向量（中间形态，P1–P3）：`fast_gdb_linear`（INTERFACE 仅 api include）、`fast_gdb_hybrid`（同一目标名，指向曲线能力）、`fast_gdb_adaptive`（可选 target，仅内部使用）。

### 9.3 导出与 ABI

- `FAST_GDB_API` 宏只标注 `Dataset`、`Group`、`Layer`、`FeatureCursor` 的成员与值类型公开构造/析构、`runtime_build_id()`。
- 其余符号 `-fvisibility=hidden`；`detail::*` 永不导出。
- `runtime_build_id()` 由 `api/` + `common/` 公共头的规范化哈希派生（内部头变化不改变它），供 GDAL 插件加载时校验；`FAST_GDB_PLUGIN_BUILD_ID` 的语义保持不变。
- `tests/package_consumer` 保持 `FAST_GDB_CONSUMER_TARGET=linear|hybrid|adaptive|unified`；P4 增加 `shared|static` 两组安装后 consumer。

### 9.4 Driver

- `gdal_FastFileGDB` 仅包含 `api` 与 `runtime_build_id()` 两个依赖；不再包含任何 `reader/` 或 `adaptive/` 头。
- 构建 ID 校验、`FAST_GDB_BUILD_GDAL_DRIVER` 选项开关保持不变。

---

## 10. 风险与缓解

| 风险 | 影响 | 缓解 |
|---|---|---|
| 双 API 共存期 | 调用方同时看到新旧入口 | 兼容 shim 最多保留一个阶段，P4 删除；consumer 变体在每阶段验证 |
| 测试大量重命名 | 测试目录/命名注释变动导致 diff 噪声 | 以 P0 oracle 为准；测试文件按目录搬迁，不改断言 |
| `Reader`/`QueryEngine` 降级 | 现有依赖 `explorgdb::Reader` 的消费者失效 | P1 保留兼容头一个阶段；文档与示例同步更新；`package_consumer` 的 `linear` 变体改为 api 契约断言 |
| SHARED runtime ABI | 插件装载失败 | 导出符号表对照 + 公共头哈希 build_id |
| Windows 滑动映射 | 平台行为回退 | 仅 P2b 改动，必须过 `windows-spatial-acceptance.yml` |
| Adaptive 协调语义变化 | 违反 ADR-008 | 协调器行为逐项测试：`writer_active` 不调后端、读后代次丢弃、fresh GDAL 只在静止后 |
| CI 矩阵扩容 | 构建时间增加 | 新增 `tsan` 与 `install-consumer` job；保留 5 变体循环 |
| `FAST_GDB_BUILD_TOOLS`/`FULL_TESTS` 的旧路径耦合 | 构建失败 | P1.5 统一 include 目录后再切换测试源清单 |

---

## 11. 测试与 CI 矩阵

| 用例/Label | 现状 | 重构后责任 |
|---|---|---|
| `gdb_tutorial_test_runner`（native + parity + real data） | macOS 654 项全套 | 每阶段 |
| `fast_gdb_unified_test_runner` | unified | 每阶段 |
| `fast_gdb_driver_test_runner` / `_mismatch_test_runner` | driver | P1 起每阶段 |
| `fast_gdb_geometry_test_runner` | geometry | 每阶段 |
| `fast_gdb_hybrid_test_runner` | hybrid/curve | 至 P4（删除后按 api 曲线测试） |
| `fast_gdb_adaptive_reader_test_runner` | adaptive | 每阶段 |
| `fast_gdb_gdal_read_write_boundary_test_runner` | 边界 | 每阶段 |
| `tests/package_consumer` | `linear/hybrid/adaptive/unified` | 每阶段；P4 加 shared/static |
| `tests/fast_gdb/**` | 目录迁移 | P1.5 搬到 `tests/fast_gdb/**`（名称随目录） |
| `.github/workflows/` | 12 个 workflow | 逐阶段按表验证 |

新增门禁：

- `tools/ci/compare_oracle.py`（oracle 对比，P0 交付物）。
- `install-consumer` job（shared/static 安装后编译）。
- `tsan` job（`build-s4-tsan`）。

---

## 12. 回滚与弃用时间线

| 阶段 | 回滚单位 | 兼容窗口 |
|---|---|---|
| P1 | 单次提交可 `git revert`；`unified.h` 兼容转发头保持到 P4 | P1–P3 |
| P1.5 | 目录移动可整体回滚 | 安装路径不变，消费者无感知 |
| P2a/P2b | 按组件回滚（tablx → table → spx → atx） | 旧 fd 路径保留到 P4 |
| P3 | 后端按 3.1–3.5 逐项回滚 | `HybridQueryEngine` 保留到 P4 |
| P4 | 清理项逐项删除 | 导出兼容头与符号在 P4 一次删除，CHANGELOG 标注 breaking |

**弃用时间线**：`explorgdb::Reader/Layer/QueryEngine/FeatureCursor`、`FastLayerExtensions`、`HybridGeometryReader`、`AdaptiveReadSession`、`InProcessGdbCoordinator` 在 P1.5 标记 deprecated（编译告警），P4 移除。

---

## 附录 A：行为不变清单（每阶段核对）

1. 所有夹具上的 FID、字段值、NULL/Unset 位图、ISO WKB 字节与 P0 基线一致。
2. 错误码与分类（`SourceNotFound`、`LayerNotFound`、`Unsupported`、`SourceBusy`、`SourceChanged` 等）与基线一致。
3. Auto/FastOnly/GdalOnly 下的后端报告与一致性报告语义一致。
4. 空间/属性查询结果（含 `.spx/.atx` 候选与源证明回退路径）一致。
5. 元数据快照（域、子类型、关系、附件、系统表审计）一致。
6. `Dataset::refresh()` 在活动游标存在时的 `SourceBusy` 行为一致。
7. ADR-008 的 `SourceBusy` 不调后端、读后代次不符丢弃结果、uncoordinated best-effort 标注一致。

## 附录 B：实施顺序速查

```
P0 → P1 → P1.5 → P2a → P2b → P3(3.1→3.5) → P4
```

每步之间都满足 §8 的统一出口门禁；任一步不满足即停止并回滚到上一个绿点。
