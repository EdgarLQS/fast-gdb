# P38–P47 Reader 查询与规模验收

本轮在 [P37.5](P37-hardening.md) 基础上推进。原生游标输出的 fid 为零基行槽，SQL OBJECTID 和 Unified FID 从 1 开始。以下场景假设数据源保持不变。

## 能力与限制

| 阶段 | 执行条件及行为 |
|---|---|
| P38 | 单一整数 OBJECTID 等值或范围比较走 where:oid-range。密集表直接定位，稀疏表对有效槽号二分。!=、多值 IN 和复合表达式保留原路径。 |
| P39 | Layer 和 QueryEngine 新增 open_forward_after(request, last_fid)。顺序和 WHERE 只在上一条零基槽号之后查找。要求 offset 为零，WHERE 预算需能覆盖整页。 |
| P40 | 小窗优先尝试已验证的 SPX 候选。候选去重排序后按 128 行分块精确复核，恢复逻辑顺序后分页。首屏仍需构建空间证明并收集候选。 |
| P41 | 显式 AttributeFirst 的有界 SpatialWhere 可走 spatial-where:atx-page。索引不可用时回退，成功时对实际候选复核几何和条件。零候选也需索引验证。 |
| P42 | AutoOrder 有历史基数时比较属性读取成本和页窗口成本。历史只用于选择计划，重新查询索引。无历史、采样、并行等选项保留完整计划。 |
| P43 | 仅投影同一个数值谓词字段、无几何输出且关闭计时时，可复用规范布局的已解码值、记录长度和空值位图。最多保存一块，非规范布局回退原读取。 |
| P44 | Unified 快速后端的顺序、WHERE 和符合条件的有界空间查询使用前向游标。部分错误可能到 next 时才报告，调用者须检查读取结果。完整解释仍使用原空间计划。 |
| P45 | Unified 移入原生要素拥有的 WKB、源载荷与诊断文本。外部要素不持有指向底层扫描缓冲区的视图。 |
| P46 | 逻辑槽数不超过 UINT32_MAX 的稀疏表按 4 字节存储有效槽号。原有宽数组接口按需展开，显式请求它会额外占用内存。文件偏移仍为 64 位。 |
| P47 | [规模门禁及复测命令](../../../tools/acceptance/README.md) 检查 FID、抽样、路径、结果容量、Reader 峰值和首条延迟。常规跨平台发布检查对比前向空间页与完整结果。 |

分页路径的计数可能包含末块中多读的记录，不代表完整结果数。不得将其作为总数或完整查询反馈。空间查询的随机深分页仍可能需要扫描前缀。

## 续读示例

```cpp
explorgdb::QueryRequest q;
q.kind = explorgdb::QueryKind::WhereClause;
q.where_clause = "OBJECTID > 550000";
q.limit = 100;
auto cursor = layer.open_forward_cursor(q);
explorgdb::QueryFeature row;
std::optional<explorgdb::RowSlot> last;
while (cursor.next(row)) last = row.fid;
if (!cursor.error().empty()) throw std::runtime_error(cursor.error());
if (last) {
    auto next = layer.open_forward_after(q, *last);
    // Consume next and check next.error() before advancing the checkpoint.
}
```

只在同一数据版本、相同查询和顺序下复用 last。读满一页后继续调用 next 直至返回 false，或先释放旧游标。需要逐行连续处理时优先保持同一游标。

## Linux Release 本地验收

CTest 479 项通过，69 项跳过。ASan 和 UBSan 定向检查 53 项通过，1 项未配置附件的测试跳过，泄漏检测未启用。另有宽表 1,260 组查询和稀疏表 198 个分页用例无差异。

### 真实数据

158 万条 POI，固定单核，P37.4 和 P46 两个探针交替执行七轮，页长 100，普通属性、无几何、引擎已打开。表中为从申请前向游标到返回首条的毫秒中位数。同期存在规模测试，不能外推到其他查询、冷启动或者完整读页。

| OBJECTID > 550000 | P37.4 | P46 |
|---|---:|---:|
| 首页 | 63.353 | 0.088332 |
| 跳过 516,185 个命中 | 109.862 | 0.086609 |

两页每轮均核对 100 个 FID。真实 POI 顺序扫描 1,582,370 条、属性查询 1,146,008 条与 OpenFileGDB 的有序 FID 和摘要一致，抽查 159 和 115 条属性及几何，均一致。

七组查询共 51 个分页用例与 OpenFileGDB 的有序 FID 一致。下表为运行规模验收期间的单次路径观察，单位 ms，包含验证索引的成本。不能据此判断稳定提速。单命中样本强制 ATX 慢于默认前向路径，零命中样本未走 ATX。

| 场景 | 常规限页 | 默认前向 | 强制属性优先 | 属性优先实际路径 |
|---|---:|---:|---:|---|
| 小窗复合 | 299.264 | 280.261 | 310.477 | spatial-where:spatial-candidates |
| 单命中 | 121.189 | 53.653 | 80.243 | spatial-where:atx-page |
| 零命中 | 146.510 | 99.976 | 108.811 | spatial-where:spatial-candidates |

几何零拷贝、所有查询统一提速或整个进程内存减半均不在此次验收结论内。P45 只移交已经拥有的缓冲区，P46 只缩小满足条件的有效槽号数组。

### 一亿行合成表

用 OpenFileGDB 新建非空间表 entries，包含连续 OBJECTID 和一个 Int32 字段 val，值从 0 到 99,999,999。独立探针与 Python 参考端按 65,536 个 FID 分块，对照全部 100,000,000 行。每 100,000 行从首条开始对照完整记录，共 1,000 次。两轮均通过，FID SHA-256 为 `a1d613c1086614c81820b8245a9923f87b7b0799e89b15716bb4c584fa1ae91e`。

P46 Reader 的完整对照耗时 579.691 秒，含 GDAL、Python 和管道。Linux 原生子进程峰值 1,425,508 KiB，包含文件映射驻留页。首、中、尾三页每页 100 行，三轮首条中位耗时分别为 0.099358、0.097065、0.069764 ms，均为 where:oid-range，保留的结果 FID 数组容量为零。该轮采用原生峰值 3 GiB、首条 5 ms 的本地门槛，不能作为其他硬件的性能保证。

本轮覆盖一亿行密集整数表。尚未验证同等规模的真实空间数据、稀疏删除、多线程、高并发或跨平台峰值。真实 POI 抽样与合成表对照分开统计。
