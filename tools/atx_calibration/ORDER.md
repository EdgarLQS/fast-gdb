# 联合查询执行顺序

原生 Reader 的 SpatialWhere 新增两种可选策略。默认 Legacy 不变，调用方和库需同步重编。统一接口自 P16 提供原生 AutoOrder 开关，GDAL 后端保留自身策略。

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

## P12.2 整数列统计与基数估算

原生 SpatialWhere 新增可选的列采样。默认关闭，QueryEngine、QueryRequest 和 QueryResult 的 C++ 布局有变，库和调用方需一起重新编译。

```cpp
explorgdb::QueryRequest q;
q.kind = explorgdb::QueryKind::SpatialWhere;
q.xmin = q.ymin = -1;
q.xmax = q.ymax = 1000;
q.where_clause = "score < 10";
q.atx_policy = explorgdb::AtxPolicy::AutoOrder;
q.sample_attribute_density = true;
const auto result = engine.query(q);
std::cout << explorgdb::explain_spatial_where(result) << '\n';
```

- 估算全表活动行中满足 WHERE 的行数，包括几何为空的记录。空间范围、分页和结果上限均不参与这个数字。支持 Int16、Int32、Int64 单列与整数常量的比较，以及最多 256 个整数常量的 IN，列表先去重。IN 只提供诊断，不扩展 ATX 的执行能力。复合表达式、其他类型和带取消回调的请求不采样。
- 按活动行顺序分层，每层取一行，固定随机种子。最多 8192 行，小表全取。出现次数超过一次且至少占非空样本 1% 的值单列计数，其余样本排序后每 128 个组成一个等深桶。保留桶内键，用二分查找统计边界两侧的频数。NULL 不计入任何比较命中数。不同非空值数量用一阶 jackknife 估计，仅作为诊断。
- 每个打开的引擎缓存最近一个成功采样的字段。换条件可复用同一列，重新打开时清空。读取不完整或数据源发生变化时不发布统计。attribute_samples 为 0 表示无统计。estimated_where_rows 是样本命中率乘以活动行数，stats_build_ms 为统计构建耗时。
- 保留既有首次融合扫描和缓存位图的优先级。只有 AutoOrder 进入索引选序、且尚无已验证的全局 ATX 候选总数时，才用样本估值比较工作量。部分采样时给估值增加三个样本命中的余量再向上取整，输出为 sampled_plan_rows。这是保守的规划规则，不是置信区间。样本零命中也须执行真实查询。属性索引实际读取成功后，prior_atx_rows 优先于样本。样本不触发基于已验证高命中率的 DenseSkip。

### 复现与误差

```sh
set -eu
cmake --build build-atx --target fast_gdb_cardinality -j 4
work=$(mktemp -d)
python3 tools/atx_calibration/generate.py "$work/uniform.gdb"
python3 tools/atx_calibration/generate.py "$work/hot.gdb" --skew-null
./build-atx/fast_gdb_cardinality "$work/uniform.gdb"
./build-atx/fast_gdb_cardinality "$work/hot.gdb" --skew-null
```

两张图层各 100 万点，空间窗口覆盖全图。偏斜图层前 10 万行属性为空，随后 60 万行固定为 0，其余沿用均匀规则。每层 10 次查询逐个核对预期有序 FID，另检查重开后统计失效。abs_error_pp 为估算命中率与实际命中率相差的百分点。下表估算行数取整。

|分布|条件|实际行数|估算行数|误差（百分点）|
|---|---|---:|---:|---:|
|均匀|score = 7|1000|1099|0.0099|
|均匀|score < 10|10000|9644|0.0356|
|均匀|score > 899|100000|97412|0.2588|
|偏斜|score = 0|600300|600220|0.0080|
|偏斜|score = 7|300|488|0.0188|
|偏斜|score IN (0,7,7,91)|600900|601196|0.0296|

两层真实 NDV 均为 1000，估计约 1000 和 944。偏斜层 NULL 占比估计为 10.01%。稀有值相对误差可很大，例如偏斜层 score = 7 高估约 63%。本轮仅测试固定种子和两种分布。

在均匀层对 score = 7 做三次新进程对照，预先让样本覆盖冷启动策略的试验版首查中位数为 411.75 ms。保留 cold-fused 的最终版开启采样后首查中位数为 88.39 ms，其中统计构建中位数为 6.49 ms。同期关闭采样为 105.22 ms。操作系统缓存未清空，样本量小且耗时波动大，不能推断采样本身会加速首查。

Linux、g++ -O2 直接构建。环境缺少 Python osgeo，使用现有均匀图层及按上述规则通过 GDAL C API 新建的偏斜图层，Python 生成脚本仅做语法检查。未执行完整 CMake/GTest 和 Windows 构建。

## P12.3 联合选择率

显式开启 sample_joint_density 时，在同一批至多 8192 个活动行上执行空间和属性判断，估算查询分页前的联合行数。AutoOrder 在窗口样本至少 64 条且局部命中率达到一半时省去空间过滤后的 ATX 探测。样本不作为结果。cardinality 的偏斜用例验证全命中窗口和全 NULL 窗口。

## P12.4 读成本校准

AutoOrder 开启 calibrate_order 后，在同一打开周期分别记录离散、连续候选扫描每行耗时。只用成功且未逐行计时的至少 256 行扫描。各两次后以平滑均值之比替代权重 3，限定在 1 到 16。候选数安全上限保持不变，重开清空。该比值包含谓词开销，不能视为磁盘延时。

## P12.5 复合谓词

支持字段 BETWEEN 下界 AND 上界，包含端点。AND 左侧为假、OR 左侧为真时短路，UNKNOWN 仍计算右侧。sample_joint_density 对 4096 字节以内已绑定表达式按同一行求值，保留列间相关性。联合命中率可缩小结果预分配，复合条件不强制走单列索引。

## P13 窗口反馈

AutoOrder 的 use_window_feedback 在同一打开周期记录最多 16 个精确窗口的空间命中数。完整空间阶段的计数优先于面积估算，可跨 WHERE 复用。ATX 优先、掩码、分块扫描、取消回调、结果预算及失败不会产生记录。反馈只参与计划选择，重开清空。

## P14 统计快照

export_attribute_stats() 返回带版本、表和偏移表文件身份的整数列统计字符串。应用可将其保存在受控缓存中，重开后调用 import_attribute_stats(snapshot)，返回 false 时沿用已有缓存或按需重采样。clear_attribute_stats() 显式释放。只缓存一个字段，输入上限 192 KiB，快照包含实际采样值，应按源数据权限保存。文件身份用于新鲜度检查。FGDB-STATS-2 末尾的校验值用于检测意外截断和内容损坏，不提供防篡改保证。旧版 FGDB-STATS-1 会被拒绝，需重新采样。不会自动写入 GDB，窗口反馈和 FID 不持久化。

## P15 可选并行冷扫描

原生 AutoOrder 的 cold-fused 路径支持 scan_workers，默认 1，上限 8，每个工作分区至少约 65536 行。仅并行读取连续活动行的完整映射。按 64 行块切分，按逻辑顺序汇总后统一分页。映射不适用、读取不完整或线程启动失败时丢弃临时分区并串行重试。不会并发调用同一 QueryEngine 的多个 query。

## P16 统一接口

```cpp
fast_gdb::unified::Query q;
q.attribute_filter = "score < 10";
q.spatial_filter = fast_gdb::unified::Envelope{0, 0, 999, 999};
fast_gdb::unified::SpatialWhereOptionsV1 hints;
hints.auto_order = true;
hints.sample_points = true;
hints.sample_attributes = true;
hints.sample_joint = true;
hints.scan_workers = 4;
hints.explain = true;
auto plan = layer.explain_with_options(q, hints);
auto cursor = layer.open_cursor_with_options(q, hints);
if (cursor) std::cout << cursor.value().spatial_where_details();
```

预执行计划 native_auto_order 表示原生后端选路意图，实际执行路径见 query_report().execution_path。默认关闭选项并使用单线程。GDAL 回退时不填原生详情。统一游标独立打开图层，需要跨请求校准、窗口反馈或统计导入导出时请复用原生 QueryEngine。P25 已恢复 Unified 旧值类型布局，底层 Reader 使用 ABI 2，使用方需重新编译。
