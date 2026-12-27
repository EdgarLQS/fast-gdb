# P6 大图层空间与属性联合查询

从仓库根目录运行。需要支持 OpenFileGDB 写入的 GDAL、开发头文件和 Python osgeo。使用新目录，生成的三份数据合计约 742 MiB，另需索引构建临时空间。两个目标均按需构建。

```bash
set -eu
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DFAST_GDB_WITH_GDAL=ON -DFAST_GDB_BUILD_TOOLS=ON
cmake --build build --target fast_gdb_scale fast_gdb_scale_ogr -j 4
mkdir measurements
for k in points lines parcels; do
    python3 tools/scale/generate.py "$k" "$k.gdb"
    for n in 1 2 3; do
        modes="scale scale_ogr"
        if [ "$n" = 2 ]; then modes="scale_ogr scale"; fi
        for m in $modes; do
            "build/fast_gdb_$m" "$k" "$k.gdb" >"measurements/$k-$m-$n.csv"
        done
    done
done
python3 tools/scale/summary.py measurements --check-plan
build/fast_gdb_scale points points.gdb --compare-atx
```

每个进程依次执行全图 1% 查询、重复查询、三个平移窗口、同窗宽属性条件及四个几何探针。网格有 1000 列，坐标间距 10 米。点有 1000 万条，折线和双部件带洞多面各 100 万条。按行号推算 score 和窗口内的预期 FID，OGR FID 减一后比较。逐项检查排序后的全部结果，包括重复项、漏项、洞内、第二部件、顶点及图层外窗口。错误时进程非零退出。汇总时加 --check-plan 会额外检查千万点重复查询走 ATX 优先、平移不走 ATX 优先。旧版本对照可省略此选项。

--compare-atx 单独执行首查、重复、强制 AttributeFirst 和恢复 AutoOrder 四次全图查询，按输出 path 判断实际路径。不要把这组数据混入十场景统计。

## 本次实测

Linux，AMD EPYC 9V74，GCC 14.2 -O2，GDAL 3.10.3。每格为三轮独立进程中位数。时间单位为毫秒，RSS 为 Linux 进程累计峰值 MiB。OpenFileGDB 采用同批基线，修改后重跑原生端。未清空操作系统文件缓存。打开耗时单列，OGR 打开包含驱动注册。查询计时排除外部排序和答案校验。原生端取 FID，OGR 逐个创建要素后取 FID，跨库数据仅反映这两种调用方式。

|图层|读取器|打开|全图首查|重复|平移 1|平移 2|平移 3|宽属性条件|峰值 RSS|
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
|点|AutoOrder|326.50|4967.51|46.22|3906.68|7.07|5.61|6.02|779.95|
|点|OpenFileGDB|35.78|174.51|163.97|80.34|11.25|6.60|1114.20|103.80|
|线|AutoOrder|15.03|528.61|5.04|1031.83|6.82|8.05|7.49|112.90|
|线|OpenFileGDB|23.15|19.10|10.69|41.25|3.20|4.75|138.96|41.85|
|多面|AutoOrder|15.60|431.09|3.95|5789.20|6.71|6.75|6.00|160.76|
|多面|OpenFileGDB|16.46|38.55|29.59|30.95|4.13|2.20|83.56|41.88|

P5 的千万点全图重复查询命中 100000 条，超过 65536 条门槛，三轮均顺序扫描，中位数 690.54 ms。单独对照时强制属性优先为 29.37 ms，恢复自动后为 823.31 ms。P6 在点采样成功、规划空间比例至少 90%、属性比例至多 1% 时将规划上限加倍，重复查询三轮均为 atx-first。阈值属于保守试验值，尚未覆盖极端偏斜和随机物理排列。首次未知属性基数的计划未变。后续应分段测量首次空间目录构建中的读页、源表覆盖校验和内存分配。

本次直接用 g++ 编译，因缺少 GDAL 开发头文件，用临时 C API 声明链接实际 libgdal.so.36。仓库源码使用标准头文件。CMake 目标和完整 GTest 套件尚未验证。
