# SpatialWhere 属性索引自动校准

在原生 QueryEngine 上显式启用。默认 Legacy 不变。更新后要重新编译使用这些 C++ 类型的调用方。仅在直接使用原生 Reader 时生效。

```cpp
explorgdb::QueryRequest q;
q.kind = explorgdb::QueryKind::SpatialWhere;
q.xmax = 499;
q.ymax = 999;
q.where_clause = "score < 900";
q.atx_policy = explorgdb::AtxPolicy::Adaptive;
const auto result = engine.query(q);
std::cout << explorgdb::explain_spatial_where(result) << '\\n';
```

适用于同一打开的引擎上反复执行相同条件的查询。小范围仍优先走已有融合扫描。普通路径在空间精确过滤和去重后，比较直接复核与先查 .atx 并求交再复核。两条路径都执行原始 WHERE。用实际第二阶段耗时进行比较，覆盖索引验证、求交、复核和结果整理，不含之前的空间查询。选择率单独记录，表示求交后待复核行数占输入的比例，不等同于最终命中率。不会把该比例外推到新窗口。

- 初次按原阈值执行。前四次成功采样对两条路径各测两次，每条路径用第二次替换首次读数。之后以 0.25 权重更新耗时。每累计 32 次，下一次试探另一条路径。因此预热及探测可能增加耗时。
- 按 WHERE 原文、精确窗口和输入行数区分样本。每个引擎最多保存 16 组，按插入顺序淘汰。超过 4096 字节的表达式不学习。重开清空，取消或失败不学习。仅保存查询条件和统计，不保存记录或 FID。
- prior_samples 为执行前样本数，sampling 表示本次是否试探。direct_us 和 indexed_us 为历史估计，observed_stage_us 是实际第二阶段耗时。没有可用索引时仍由现有回退逻辑处理。

## 复现

仓库根目录执行。生成器依赖带 OpenFileGDB 写能力的 GDAL Python 绑定。使用新路径，生成的 .gdb 不要提交。测试目标不参与默认构建。

```sh
cmake -S . -B build-atx -DCMAKE_BUILD_TYPE=Release -DFAST_GDB_WITH_GDAL=OFF -DBUILD_TESTING=OFF -DFAST_GDB_BUILD_FULL_TESTS=OFF -DFAST_GDB_BUILD_TOOLS=ON
cmake --build build-atx --target fast_gdb_atx_benchmark -j 4
python3 tools/atx_calibration/generate.py /tmp/atx-grid.gdb
./build-atx/fast_gdb_atx_benchmark /tmp/atx-grid.gdb > /tmp/atx.csv
python3 tools/atx_calibration/summary.py /tmp/atx.csv
```

1000 × 1000 点阵使用 EPSG:3857，score 为确定性整数。每个场景交替运行两种策略各 15 次，按生成公式独立验证完整有序 FID，任何差异退出。汇总各去掉前四次。计时覆盖 engine.query，不含建库、结果校验和游标输出。两个策略共享文件缓存，不代表冷启动。

## 本次基线

Linux GCC 14.2，直接用 C++17 -O2 编译和链接原生 Reader。三次独立进程，每组每种策略汇总 33 个预热后样本取中位数，540 次查询均通过 FID 校验。负数表示耗时减少。

| 窗口占比 | 属性命中率 | Legacy 毫秒 | Adaptive 毫秒 | 耗时变化 |
|---|---|---:|---:|---:|
| 5% | 0.1% | 7.28 | 6.67 | -8.3% |
| 5% | 90.0% | 6.76 | 6.52 | -3.5% |
| 50% | 0.1% | 57.23 | 52.33 | -8.6% |
| 50% | 90.0% | 136.51 | 74.65 | -45.3% |
| 100% | 0.1% | 61.04 | 62.54 | +2.5% |
| 100% | 90.0% | 156.17 | 108.00 | -30.8% |

只有窗口占比 50% 和 100% 且属性命中 90% 的两组在预热后改变了访问路径，三轮中位耗时分别下降 42.4%～46.2% 和 31.0%～33.6%。其他组保持融合扫描或属性索引，差异包含测量波动。此结果不覆盖生产地块、多边形、随机新窗口或网络盘。

点图层首次查询、平移和缩放的实验见 [窗口估算说明](WINDOWS.md)。

属性优先、空间优先及自动选序对照见 [P4 联合查询执行顺序](ORDER.md)。

FID 求交算法、内存口径及对照结果见 [P5 FID 求交](FID.md)。

## P17 发布前验证

原生 SpatialWhere 对照程序同时支持仓库样本和外部只读数据。按路径、图层、查询范围、WHERE 表达式、可选的预期行数传参。使用 CMake 3.20 以上版本可直接运行下列命令。测试依赖 GoogleTest，未安装时 CMake 会尝试下载。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DFAST_GDB_WITH_GDAL=OFF -DFAST_GDB_BUILD_TOOLS=ON -DBUILD_TESTING=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
build/fast_gdb_release_check test_data/gdb/acceptance_metadata.gdb roads -180 -90 180 90 "road_id >= 2" 4
```

Windows 多配置生成器的程序通常在 build/Release 下。CTest 名称为 unified.optimizer-release-check。程序以 Legacy 的有序结果为参照，对照 AutoOrder 的单线程、请求四线程两组，检查首次、重复、分页、重开和可用的统计快照恢复。实际线程数取决于是否满足冷扫描条件。程序保留完整结果集，请从有代表性的有限窗口开始。非零退出值 2 表示参数或数据打开失败，3 表示查询失败，4 表示结果或预期行数不一致，5 和 6 表示重开或恢复失败。

Linux 本地直接构建验证覆盖仓库道路样本、百万均匀点、偏斜及 NULL 点、100 列宽表、空结果。合成图层还通过独立 FID 计算检验。对照版本共享解析代码，生产发布前仍需按业务图层核对独立预期结果，检查 Windows、macOS、Linux 构建矩阵及 GDAL 回退。未通过这些检查前保持默认 Legacy。
