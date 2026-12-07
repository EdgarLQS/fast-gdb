> 状态：Current
> 适用版本：v0.2.0+
> 维护入口：docs/governance/

# fast-gdb v0.2.0

> 当前为本地开发候选说明，不代表 v0.2.0 发布门禁已经全部通过。

v0.2.0 在 Reader-only 边界内新增统一 C++ 访问入口和只读 GDAL 插件。本地 `.gdb`

默认走 fast-gdb；S3 和白名单内的能力缺口通过官方 GDAL/OpenFileGDB 处理。

## 新增能力

- `fast_gdb::unified`：
  - `Dataset / Group / Layer / Feature / FeatureCursor`；
  - `Auto / FastOnly / GdalOnly`；
  - 拥有型字段和几何；
  - `Unset / Null / Value` 字段状态；
  - 正数 signed 64-bit FID；
  - Root Group 和 Feature Dataset 层级；
  - Schema freeze 和 fallback parity；

  - `Native / FidAscending`；
  - 有界且原子发布的 `read_all()`；
  - `CapabilityReport / BackendReport / QueryPlan / QueryReport`。
  - 字段投影与可选输出几何；空间过滤仍读取谓词需要的几何。
  - `Dataset::refresh()` 完整重建只读 Dataset 代次，修改结束后由调用方显式刷新或重开。
- 共享 `fast_gdb_runtime`：
  - facade 和插件共用进程级 coordinator；
  - 每个 Cursor 独占 Reader 或 GDALDataset；

  - runtime/plugin build ID 握手。
- `FastFileGDB`：
  - 独立只读 GDAL vector driver；
  - 显式 `-if FastFileGDB` 或 allowed-driver 打开；
  - 不替换官方 `OpenFileGDB`；
  - 暴露 Root Group、Feature Dataset 和 Group 下 Layer；

  - runtime/plugin build ID 不匹配时拒绝注册；
  - update/create/delete/transaction 明确不支持。

## 开发候选的 CLI 与低层索引变更

ATX CLI 根据源 schema 确定类型，独立文件可显式指定；FLOAT32/日期重叠标志按
数值解码，INT64 查询和 dump 保留完整整数。低层 `AttributeIndexEntry` 新增
`integer_value`，使用该低层结构的消费者需要重新编译；typed INT64 使用
`query_int64/query_int64_direct`，其 double 入口拒绝近似查询。详情见
[CLI 教程](../../tutorial/02_只读CLI属性索引.md) 和
[当前证据](../../plan/evidence/2026-11-07-cli-typed-atx.md)。

字符串 ATX 的填充/截断键现在经原字段复核；内部空格、代理对和 UCS-2
折叠冲突有对照测试。当前字符串为保守的有界叶页扫描，排序验证缓存和
安全快速范围检索仍待完成，不声明这部分性能门禁已通过。低层物化解析器
布局亦有调整，消费者需重新编译。见
[字符串正确性与剩余优化](../../plan/evidence/2026-11-07-string-index-semantics.md)。

## 验证入口

- `.github/workflows/unified-routing.yml`：GDAL 3.9–3.13、Linux、macOS、Windows；
- `.github/workflows/s3-characterization.yml`：真实 AWS S3 手动验收；
- GDAL OFF package consumer；
- `.github/workflows/geometry-correctness.yml`：geometry 与 GDAL-free 完整 Reader 的 ASan/UBSan；
- `.github/workflows/codeql.yml` 与 `.github/workflows/dependency-review.yml`：C/C++ 静态分析和新增依赖漏洞审查；
- TSan 定向测试。

兼容性说明：畸形 VarUInt/VarInt 若超过十字节或 64 位值域，现在会抛出
`std::out_of_range`；`INT64_MIN` 编码与解码属于受测试的有效输入。

MultiPatch 的旧 `GdbGeometry::wkt` 视图现在与 ISO WKB 使用同一归一化映射：
已知三角部件输出 TIN，Ring 部件输出 MultiPolygon；未知部件、opaque tail
和坏拓扑分别明确报告 unsupported/invalid，不再按顶点数猜成 Polygon。
此 WKT 不保留 ArcGIS 原始部件标签；需要精确保留时读取结构化 `multipatch`
模型及受限原始 geometry payload。

工作流存在不等于对应矩阵已经通过；发布时必须引用实际运行结果。

2026-07-31 本地 Windows 验收证据：

| 门禁 | 结果 |
|---|---|
| 全部测试运行器 (479 唯一测试) | 465 PASS, 13 SKIPPED, 1 环境限制, **0 产品缺陷** |
| geometry/101 | 101/101 PASS |
| tutorial/303 | 291 PASS, 11 SKIP, 1 环境限制 |
| adaptive/41 | 40 PASS, 1 SKIP |
| unified/27 | 26 PASS, 1 SKIP |
| driver/4 | 4/4 PASS |
| driver-mismatch/1 | 1/1 PASS |
| gdal-boundary/2 | 2/2 PASS |
| linear consumer | ✅ 编译 + 运行 |
| hybrid consumer | ✅ 编译 + 运行 |
| adaptive consumer | ✅ 编译 + 运行 |
| unified consumer | ✅ 编译 + 运行 |

截至 2026-07-31 这份 Windows 记录，GDAL 3.10–3.12、Linux/macOS 与真实 AWS
仍为待取得外部证据的发布门禁；该历史状态由下方当前 macOS 证据更新，但 Linux、
Windows 当前分支、多 GDAL 版本与真实 AWS 仍需对应 artifact。工作流存在本身不算通过。

2026-11-06 当前 macOS 工作区补充证据：

- S0.3：独立 macOS conda-forge GDAL 3.13.3 / GEOS 3.14.1 Release 构建及全 CTest 476/487 通过、11 项按语料/opt-in 边界跳过、0 失败；Linux/Windows 和远程 CI 仍待验证，详见[版本验证记录](../../plan/evidence/2026-11-06-S0.3-gdal-3.13.3.md)。
- S4.5：GDAL 3.13.0 对照的 100K Release 基准完成 101 轮，所测打开、随机读取、全扫和两档 SpatialWhere 的中位数门禁通过；空间 FID 对照覆盖 1K/10K/1M/10M，测量边界见[基准记录](../../plan/evidence/2026-11-06-S4.5-scale-benchmarks.md)。
- S5.2：macOS Release 安装 consumer（linear/hybrid/unified）3/3 通过；Linux 和 Windows 当前分支验证仍待完成。
- S5.3：macOS GDAL-free Reader ASan/UBSan 240/240，Reader/TablxCache TSan 定向测试 2/2；LeakSanitizer runtime 选项不可用，未作泄漏检测通过声明。详见[验证记录](../../plan/evidence/2026-11-06-S5.3-sanitizers.md)。
- 这些结果不关闭缺失真实 ArcGIS 曲线/MultiPatch/附件/高级对象语料、完整原生 64 位 ObjectID 链路、Windows 编辑后重开或 Linux/Windows 平台验收等发布缺口；当前阶段与证据边界以[完整只读升级计划](../../plan/22_完整只读能力与GDAL对照升级计划.md)为准。

## 构建与使用

```bash
cmake -S . -B build \
  -DFAST_GDB_WITH_GDAL=ON \
  -DFAST_GDB_BUILD_UNIFIED=ON \
  -DFAST_GDB_BUILD_GDAL_DRIVER=ON
cmake --build build --parallel
cmake --install build --prefix /path/to/prefix
```

CMake consumer：

```cmake
find_package(fast_gdb 0.2 CONFIG REQUIRED)
target_link_libraries(my_reader PRIVATE fast_gdb::unified)
```

GDAL 插件安装到：

```text
<prefix>/lib/gdalplugins/<gdal-major.minor>/gdal_FastFileGDB
```

调用方自行设置 `GDAL_DRIVER_PATH`，项目不会修改宿主进程的全局配置。

## S3 状态

`s3://bucket/prefix/data.gdb` 会规范化为 `/vsis3/bucket/prefix/data.gdb`，并且只允许

官方 `OpenFileGDB`。当前没有真实 AWS 凭据、目录枚举、Range Read、403/404、超时、

断网和性能证据，因此 S3 状态是 **Experimental / Unverified**。默认返回
`RemoteUnverified`；`ImmutablePrefixAssumed` 必须由调用方显式选择
`ImmutablePrefixRequired`，不能由 URI 自动推断。

MinIO、OSS、COS 和其它 S3-compatible 服务不继承 AWS 的未来验收结论。

## 不变边界

- Reader only；
- 不提供 FileGDB Writer；
- 不提供远程事务、对象锁或原子多对象发布；
- 本地编辑仍要求关闭 Reader、使用 GDAL 编辑、`GDALClose()`、完整重开；
- 已返回 Cursor 不在读取中途切换后端。
