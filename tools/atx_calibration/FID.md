# P5 联合查询 FID 求交

原生 SpatialWhere 已经决定对属性和空间候选求交时，自动启用新实现。没有新增配置项。查询选序不变。读取端必须对两个输入保证升序且唯一。现有支持重复输入的 intersect_sorted_fids 接口保留。修改了 CombinedQueryMetrics，调用方需同步重编。

## 方法与内存

- empty：任一输入为空或范围不相交，直接清空。
- range：升序唯一时，如首尾差恰为长度减一，则这个集合为连续区间。二分裁剪另一个集合。避免在最大 64 位 FID 上加一。
- gallop：集合长度之比至少 32，以小集合为驱动，指数跳跃后在局部二分查找。
- bitmap：小集合至少 4096 条、两边跨度除以记录数均小于 128，且各取 64 对邻居后均不足 56 对连续。每块覆盖 32768 个槽位，复用 4096 字节位图。跳过无数据的块。
- merge：剩余情况线性归并，包括存在长连续段的集合。选择阈值是针对本次样本的性能启发式，不影响结果。

复用较短输入的 vector，在读指针后方原地写回。处理期间仍保留两份输入。旧算法会额外 reserve 两个集合较短长度的 RowSlot 存储。以 100 万与 90 万候选为例，省去的预留请求为 900000 × 8 = 7200000 字节，约 6.87 MiB。这是求交阶段的分配差额，不代表进程 RSS 降幅。位图额外空间指单个位图数组。候选读取、索引缓存和最终结果仍会单独使用内存。

explain_spatial_where 会在执行求交时输出 intersection 和 intersection_ms。仅测求交的时间不含之前的排序和整个查询的其他开销。

## 复现

按 [配置说明](README.md) 配置 build-atx。工作目录使用新建空目录。标准图层用于前后对照，置换图层用于验证非连续 FID 的实际路径。

```sh
set -eu
cmake --build build-atx --target fast_gdb_fid_sets fast_gdb_fid_query -j 4
work=$(mktemp -d)
python3 tools/atx_calibration/generate.py "$work/grid.gdb"
python3 tools/atx_calibration/generate.py "$work/permuted.gdb" --permuted
./build-atx/fast_gdb_fid_sets
./build-atx/fast_gdb_fid_query "$work/permuted.gdb" --permuted
for n in 1 2 3; do
    ./build-atx/fast_gdb_fid_query "$work/grid.gdb" > "$work/fid-5-$n.csv"
done
```

P4 对照使用提交 a3348a0 的代码、头文件与静态库。使用同一 fid_query.cpp，编译基线测试程序时增加 -DFAST_GDB_FID_P4_BASELINE。P4 没有该诊断字段。将两版各三轮结果命名为 fid-4-1.csv 至 fid-4-3.csv、fid-5-1.csv 至 fid-5-3.csv，在 CSV 所在目录执行本目录的 fid_summary.py。对照时交替两版运行顺序。

## Linux GCC 14.2 实测

C++17 -O2 直接链接。每组 7 次查询，丢弃每轮首个时间样本，三轮共 18 个样本取中位数。共 336 次查询均按数据生成公式逐项核对有序 FID。另有 56 次置换图层验证。使用 PreferIndex 触发求交，排除自动选序跳过求交的影响。整体耗时包含本次减少的重复排序开销，计时不含游标物化、构造参考答案和结果比对。

| 窗口 | 属性命中率 | 方法 | 求交 P4 → P5（ms） | 查询 P4 → P5（ms） | 查询耗时变化 |
|---|---:|---|---|---|---:|
| 半幅 | 0.1% | gallop | 0.4099 → 0.0306 | 54.75 → 46.51 | -15.1% |
| 半幅 | 10% | merge | 0.5094 → 0.3239 | 60.84 → 57.83 | -4.9% |
| 半幅 | 50% | merge | 1.8692 → 0.5834 | 96.32 → 84.22 | -12.6% |
| 半幅 | 90% | merge | 1.3632 → 0.7556 | 131.00 → 129.72 | -1.0% |
| 全幅 | 0.1% | range | 0.8242 → 0.0009 | 59.72 → 44.59 | -25.3% |
| 全幅 | 10% | range | 1.0082 → 0.0018 | 77.46 → 63.71 | -17.8% |
| 全幅 | 50% | range | 1.4960 → 0.0027 | 106.39 → 97.74 | -8.1% |
| 全幅 | 90% | range | 1.7442 → 0.0028 | 159.40 → 139.26 | -12.6% |

独立集合测试使用 std::set_intersection 为参考，覆盖 3000 组随机输入、空集、64 位上界、跨块、长度偏斜和连续区间。百万槽位随机稠密案例中，旧求交 5548 µs，自动位图 1619 µs。条带分布下，强制位图 1191 µs，自动归并 523 µs。数值为单次实验中 11 轮中位数，排除准备输入的复制成本。微基准不代表整条 FileGDB 查询耗时。尚未对生产面数据或网络盘标定。
