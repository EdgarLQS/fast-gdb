# P3 点图层窗口选择率实验

原生 QueryEngine 的 SpatialBbox 与 SpatialWhere 支持显式设置 `request.sample_point_density = true`。默认关闭，与 AtxPolicy 独立。修改了 C++ 结构布局，需重编使用原生 Reader 的程序。

## 估算与回退

- 单次打开期间，从连续 FID 空间分成的 4096 个区间各抽一个槽位，用固定种子打散周期性行序。读取源几何包络，按图层范围填入 64 × 64 个 uint16 计数器（8 KiB，不含临时解码空间）。空点不计命中，分母仍是样本总数。重开清除缓存。
- 仅在点表至少 4096 条、槽位与活动行数相同、图层和查询都有二维有效范围时尝试。采样失败则本次打开期间继续使用原有面积策略。线、面、稀疏槽位、小表和退化窗口继续走原路径。
- 根据窗口与各格重叠面积加权，假定格内均匀。空间分布过度集中在格内、元数据范围不准或槽位分布有规律时可能失准。估算只参与融合扫描和直接扫描的选择，不能排除任何 FID。
- 与面积估算相差不超过 2 个百分点时维持面积判断。当前引擎没有仍存活的已验证空间目录时，只允许提高估值，避免宽窗口为低估值触发昂贵的首次索引校验。实际使用索引时仍执行原有校验。
- `spatial_metrics.estimated_coverage` 是面积比。`point_estimate` 包含样本数、原始估值 ratio、建表耗时 build_ms 和索引预热提示 index_warm。调用 planning_ratio(estimated_coverage) 可获得实际决策值。没有采样时 ratio 为 -1。联合查询可使用 explain_spatial_where 查看。

## 复现

采用 [基准工具配置](README.md) 配置 build-atx，在仓库根目录运行。生成器需要支持写入 OpenFileGDB 的 Python GDAL。原始数据与结果保存在临时目录。

```sh
set -eu
cmake --build build-atx --target fast_gdb_window_benchmark -j 4
root="$PWD"
work=$(mktemp -d)
python3 tools/atx_calibration/generate.py "$work/uniform.gdb"
python3 tools/atx_calibration/generate.py "$work/clustered.gdb" --clustered
cd "$work"
for i in 1 2 3; do
  for d in clustered uniform; do
    policies="area sample"
    if [ "$i" = 2 ]; then policies="sample area"; fi
    for p in $policies; do
      "$root/build-atx/fast_gdb_window_benchmark" "$d.gdb" "$d" "$p" > "$d-$p-$i.csv"
    done
  done
done
python3 "$root/tools/atx_calibration/window_summary.py"
```

两份数据各一百万点，聚集样本将 80% 的点压缩在约 10% 的横向范围。每进程先跑 14 个 BBOX，再按同样窗口运行 14 个附加 score < 900 的查询，含平移、缩放、全幅、部分越界和空窗口。按生成公式独立验证完整有序 FID。计时包含 engine.query，不含构造预期结果、文件生成及游标输出。进程独立，未清空操作系统缓存。

## 实测记录

Linux GCC 14.2 C++17 -O2，直接链接原生 Reader，三轮共 336 次查询。以下为每轮各自求和后取中位数。选择率误差仅使用 14 个不同窗口，以空间实际命中比例为基准，单位为百分点。

| 分布 | 面积平均绝对误差 | 原始采样误差 | 保护后决策误差 | 采样构建中位数 | 原策略 28 次 | 采样策略 28 次 |
|---|---:|---:|---:|---:|---:|---:|
| 聚集 | 24.164 | 0.518 | 0.885 | 3.31 ms | 2266.28 ms | 2080.55 ms |
| 均匀 | 0.018 | 0.359 | 0.018 | 3.87 ms | 1761.61 ms | 1890.67 ms |

聚集首窗从 375.28 ms 降到 59.62 ms，但首次空间目录校验推迟至第 4 个窗口，该窗口从 4.8 ms 增至 313.4 ms。后续两个宽而稀疏的窗口分别从 56.8、51.1 ms 降至 12.7、22.0 ms。均匀数据的决策值与原策略一致，整组中位耗时仍增加 7.3%，仅建表时间无法解释全部差异。三轮数据不足以区分环境噪声与额外开销，保留默认关闭。初版未加 2 个百分点保护时，聚集与均匀整组耗时变化分别为 -11.6% 和 +11.1%。

此实验未覆盖面数据、真实生产数据或网络盘。延迟敏感场景应同时关注首次索引使用时的峰值。
