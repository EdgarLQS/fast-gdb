# 04 百万点查询与性能调优

目标是判断三个因素怎样影响自己的查询耗时。返回多少行？是否实际走了索引？是否需要输出几何？先给每种查询算出答案，再计时。

## 制作一百万个可验证的点

按[准备环境](README.md#准备环境)编译 Release 版 query_lab，确认 `ogr2ogr` 可用。[生成器](../../../examples/reader_lab/labs/fixtures.py) 逐行写出 CSV，用 GDAL 生成本地 FileGDB。实测 CSV 和数据目录合计约 70 MiB，预留额外临时空间。生成耗时不计入读取时间。

```bash
python3 examples/reader_lab/labs/fixtures.py million build-lab/grid
ogrinfo -ro -so build-lab/grid/points.gdb points
./build-lab/query_lab million build-lab/grid/points.gdb
```

确认 `Feature Count: 1000000` 和 `item: Integer`。程序专用于这个样本，使用 `FastOnly`。在普通业务数据里不能假设 FID 连续或等于业务字段。

## 不靠另一个查询算答案

把一百万个点看成 1000 行 × 1000 列。用从 0 开始的行号 r 和列号 c 定位。

- 经度为 116 + c / 1000，纬度为 39 + r / 1000。
- `item = 1000 × r + c + 1`。因此 `item > 500000` 选中第 500 到 999 行。
- 范围 `[116.0995, 116.1995] × [39.3995, 39.5995]` 落在相邻网格点中间，覆盖列 100–199 和行 400–599，共 100 × 200 个点。
- 两个条件的交集只保留行 500–599，共 100 × 100 个点。

[计时程序](../../../examples/reader_lab/labs/query.cpp) 的 `million()` 逐条检查标识范围、重复项、item、网格归属和点 WKB 长度，最后核对数量及游标报告。发现偏差会退出。这里没有逐字节比较坐标，坐标对照见[下一节](05-parity.md)。

## 本次实测

Linux x86-64，2 个 CPU 配额，GCC 14.2，Release，纯 C++ Unified 库，造数使用 GDAL 3.13.3。一次打开 Dataset 和 Layer，预热一轮后轮换五种查询的执行顺序，记录 5 轮中位数。计时从打开游标前开始，包含遍历与逐行校验，不含生成数据、打开库和图层、创建查重位图或终端打印。

| 场景 | 返回行数 | 中位数 ms | 实际路径 |
|---|---:|---:|---|
| scan 全表 | 1,000,000 | 690.59 | cursor:sequential |
| attribute 属性 | 500,000 | 423.07 | where:sequential |
| bbox 空间 | 20,000 | 71.27 | bbox:model:sequential-fallback |
| both 联合 | 10,000 | 68.41 | spatial-where:sequential |
| no_wkb 联合且关闭几何输出 | 10,000 | 64.45 | spatial-where:sequential |

## 怎样据此调优

1. **看路径。** 本次存在 `.spx`，但窗口报告 `sequential-fallback`。只凭文件存在或查询更快无法证明用了空间索引。可与[第 2 节](02-query.md)小样本的 `spx-candidates` 对照，进一步排查需检查索引声明、可用性和候选代价。
2. **控制返回量。** 全表与窗口返回量不同，耗时差包含要素构造和校验成本。只需要属性清单时比较最后两行。两者返回同一批 FID，区别在于是否输出几何。另一次运行中关闭几何反而慢约 2 ms，因此不要把本表的小差距外推到其他数据。
3. **按使用方式复测。** 本节测复用快照的热查询。若应用每次独立运行，另用[命令行对比工具](../../reader-api.md#内存和性能调优)计入进程启动。改变窗口或筛选条件时，同时修改预期数量和逐行校验，保留原始报告。

**练习**　只将属性阈值提高到 550000。第一个命中行变成 550，纯属性应返回 450000 条，联合条件和 no_wkb 各应返回 5000 条。把这三项计数、条件字符串和校验中的阈值一起更新，再测一次。

[上一节](03-geometry.md) · [下一节 · 两种读取接口对照](05-parity.md)
