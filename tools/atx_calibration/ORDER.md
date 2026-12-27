# 联合查询执行顺序

原生 Reader 的 SpatialWhere 新增两种可选策略。默认 Legacy 不变，调用方和库需同步重编。统一接口和 GDAL 后端尚未提供该开关。

```cpp
explorgdb::QueryRequest q;
q.kind = explorgdb::QueryKind::SpatialWhere;
q.xmax = q.ymax = 999;
q.where_clause = "score < 1";
q.atx_policy = explorgdb::AtxPolicy::AutoOrder;
const auto first = engine.query(q);
if (first.status == explorgdb::QueryStatus::Ok) {
    q.xmin = 250;
    q.xmax = 749;
    const auto next = engine.query(q);
    std::cout << explorgdb::explain_spatial_where(next) << '\\n';
}
```

- AutoOrder 对未知条件先尝试 [P8 单次联合扫描](../scale/README.md)，条件不满足时沿用原空间路径。成功读取 ATX 后，按 WHERE 原文记录与空间集合求交前的候选总数。只记最近插入的 16 组，表达式不超过 4096 字节。重开引擎清除，失败或取消不更新。若始终在小窗口使用融合扫描，可能一直没有全局属性统计。
- 已知属性候选最多 65536 条、占活动记录不超过 2%，且占比的三倍小于空间预计命中率时，优先读取 ATX。若开启 sample_point_density 且点采样成功、预计空间命中率至少 90%、属性候选占比不超过 1%，则把候选上限放宽到 131072 条。占比至少 50% 时，在空间筛选后跳过第二次索引筛选，直接复核。其余情况沿用原策略。以上是工程启发式；阈值只影响计划选择。AutoOrder 与 P2 的 Adaptive 是不同枚举值。
- AttributeFirst 显式尝试属性优先，适合对照测试。仅支持已有编译器和索引解析器认可的单个比较条件。每次重新读取并校验索引，零候选历史也不例外。索引不可用或候选读取不完整时，放弃局部结果并回到空间过滤。复合 OR 继续走原路径。
- 两种顺序共用候选扫描，逐行验证空间条件，再复核完整 WHERE。最后按 FID 排序、去重，再应用分页和结果上限。属性优先只检查索引候选的几何，不能代替全表损坏检测。Explain 的 atx_candidates 为全局索引候选数，未读 ATX 时为零。spatial_candidates 为待做空间判断的条数。

## P12.1 两阶段成本决策

原生 Reader 的 `query_cost.h` 集中处理两个决策。估算只决定执行路径，不参与结果裁剪。默认 Legacy、显式强制策略和 AutoOrder 的原有阈值保持不变。新增诊断改变了 CombinedQueryMetrics 和 QueryResult 的 C++ 布局，需同步重新编译库和调用方。

1. **选择先查哪个索引。** `combined_metrics.order_plan` 记录选序依据。AutoOrder 用活动行数乘空间估计比例得到 estimated_spatial_rows，拿它与上次验证的属性候选总数乘 3 得到的 weighted_atx_rows 比较。单位是等效行数。相等时选空间优先。无历史和历史候选为零分别处理，前者走空间路径，后者仍需重新探测索引。若预热全表或已缓存的属性位图直接完成查询，选序阶段未执行，两个估值均为 -1。
2. **空间过滤后是否再查 ATX。** 以去重后的空间结果数 N 为输入，Cost 比较直接复核成本 N × 单行复核耗时，与索引和合并开销加预计存活行数 × 单行复核耗时。两者均为微秒。相等时直接复核。负值、非有限值、存活行数超过 N 或计算溢出均回到 Legacy 阈值。Adaptive 使用同一个比较函数处理历史耗时，保留采样和周期性试探。

`explain_spatial_where` 的 planned_first、order_reason 描述原计划。实际路径、used_atx 和 fallback 说明是否成功执行。cost_source 区分调用方的估算与自适应历史，只有存在微秒成本时才输出。空间分块、全表预热和缓存命中的适用性仍由执行器判断。

### 选序示例

在百万点均匀网格上，score < 1 经 ATX 验证得到 1000 个全局候选，折算为 3000 行工作量。全图首次 AutoOrder 建立属性位图，重复全图查询复用位图。第一次半幅查询才取得 ATX 统计。下表取此后的相同条件查询。

|窗口宽度（列）|预计空间行数|加权属性行数|首选路径|
|---:|---:|---:|---|
|500|499499|3000|属性|
|50|49049|3000|属性|
|5|4004|3000|属性|
|2|1001|3000|空间|

这组数据验证了选择规则。2 列窗口下强制属性优先的实测中位数约 0.078 ms，自动选空间约 0.205 ms。固定权重仍需校准，不能据此断定任意图层的最优顺序。

### 回归验证

Linux g++ C++17 -O2，直接编译原生 Reader。P11.6 和 P12.1 分别执行 270 次选序查询，核对预期有序 FID，两版执行路径、候选数、是否使用 ATX 均一致。旧基准对全幅位图命中的断言已按 P11.6 实际行为修订。另执行 180 次 Adaptive 与 Legacy 对照，临时断言程序运行 57 个查询和空间索引用例。损坏的 ATX 在强制属性优先时回退到空间路径并返回预期结果。未运行完整 CMake/GTest 或 Windows 构建。

## 复现

按 [配置说明](README.md) 从仓库根目录配置 build-atx。使用新建的均匀百万点图层，勿使用聚集分布参数。

```sh
set -eu
cmake --build build-atx --target fast_gdb_order_benchmark -j 4
work=$(mktemp -d)
python3 tools/atx_calibration/generate.py "$work/order.gdb"
for i in 1 2 3; do
  ./build-atx/fast_gdb_order_benchmark "$work/order.gdb" > "$work/order-$i.csv"
done
python3 tools/atx_calibration/order_summary.py "$work"/order-*.csv
for p in auto legacy attribute legacy attribute auto attribute auto legacy; do
  ./build-atx/fast_gdb_order_benchmark "$work/order.gdb" "$p"
done
```

## P4 历史实测

Linux，GCC 14.2，C++17 -O2 直接链接原生 Reader。每个进程按全幅、半幅、5%、0.5%、0.2% 的列数顺序缩小到居中窗口。每组 9 轮轮换三种策略，共三个进程。810 次查询逐条核验完整有序 FID 和选序。表中每项为去掉各组首轮后的 24 次中位耗时，单位 ms。计时包含 engine.query，不含建库、计算预期值、输出与游标物化。

| 属性命中率 | 窗口列数占比 | Legacy | AutoOrder | AttributeFirst | 自动策略实际首选 |
|---|---|---:|---:|---:|---|
| 0.1% | 100% | 58.9419 | 0.1105 | 0.0929 | 属性 |
| 0.1% | 50% | 51.0370 | 0.1264 | 0.0883 | 属性 |
| 0.1% | 5% | 6.2562 | 0.1865 | 0.1012 | 属性 |
| 0.1% | 0.5% | 0.4983 | 0.0807 | 0.0768 | 属性 |
| 0.1% | 0.2% | 0.2008 | 0.1852 | 0.0786 | 空间 |
| 90% | 100% | 171.1015 | 115.3750 | 135.8695 | 空间 |
| 90% | 50% | 152.7105 | 85.7980 | 125.2525 | 空间 |
| 90% | 5% | 7.2012 | 7.2346 | 103.4350 | 空间 |
| 90% | 0.5% | 0.9863 | 0.7411 | 104.2430 | 空间 |
| 90% | 0.2% | 0.4562 | 0.2721 | 104.5325 | 空间 |

新进程只执行第一次全幅 score < 1，每种策略各三次，Legacy、AutoOrder 和 AttributeFirst 的中位数分别为 316.87、352.22 和 297.36 ms。操作系统缓存未清空。首次验证开销仍在，预热收益不能外推到首次请求。0.2% 窗口下自动选择偏保守，90% 命中率的 5% 窗口略有回退。建议先用生产图层验证阈值，尤其是大面、磁盘随机读及频繁更换 WHERE 的场景。
