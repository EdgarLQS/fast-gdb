# Real-data query parity

Use a Release build with tools enabled and Python 3 with GDAL OpenFileGDB and GEOS. The native reader can be built without GDAL. Input databases must remain unchanged throughout each run. Keep databases, query manifests and result logs outside the source tree.

```sh
cmake --build build --target fast_gdb_parity
python3 tools/acceptance/parity.py build/bin/fast_gdb_parity test_data/gdb/acceptance_metadata.gdb
python3 tools/acceptance/parity.py build/bin/fast_gdb_parity /data --queries /private/windows.json > /private/results.jsonl
```

By default every layer in every .gdb under the root gets a sequential scan. An optional UTF-8 JSON array adds attribute, rectangle and combined cases. The database key is the relative POSIX path, or the directory name when the root itself is a database. Example for the bundled fixture with root test_data/gdb follows.

```json
[
  {"db":"acceptance_metadata.gdb","layer":"roads","where":"road_id >= 2","box":[-180,-90,180,90]}
]
```

Use --only-queries for selected cases, --workers 0 to disable the second AutoOrder pass on combined queries and --rounds N for N full runs per process. The last run additionally checks a page of up to 31 rows starting halfway through the expected IDs. A missing database, reference failure, empty suite, timeout or mismatched result fails the run. Each JSON line includes the zero-based manifest index (null for scans), mode, expected count and pass strings with query milliseconds, rows, path and actual combined scan workers. First pass includes first-query work after open. Later passes reuse the engine. Neither includes reference construction, process start or comparison.

The Python oracle sends sorted one-based OpenFileGDB FIDs through stdin. The C++ executable normalizes to zero-based row slots and compares every ID, including duplicates and order. Tests cover selection and pagination only. Attribute materialization, WKB validity and topology repair need separate tests. For complex polygons, rectangle filtering tests boundary segments and uses even-odd membership if no boundary crosses the rectangle. Feature decoding still validates topology. On invalid inputs parity is workload-specific.

## Concurrent reads and cache checks (Linux)

Use the same inputs and manifest as parity.py. Keep outputs private. These tools run read-only clients, each with a separate process and engine. They do not test a shared engine or concurrent writers.

```sh
export PYTHONDONTWRITEBYTECODE=1
python3 tools/acceptance/load.py build/bin/fast_gdb_parity /data /private/windows.json --clients 1 4 8 --rounds 30 --workers 4
python3 tools/acceptance/load.py build/bin/fast_gdb_parity /data /private/one-window.json --clients 4 --rounds 3000 --workers 4 --timeout 1200
python3 tools/acceptance/cold.py build/bin/fast_gdb_parity /data /private/windows.json --trials 3 --workers 4
```

The barrier starts independent clients together. Each full result and the final page must match the reference. Throughput divides full queries by wall time including process startup, delivery of the reference, validation and final page. Latency measures only engine.query and excludes the first full pass and the final page. Percentiles use nearest rank across the remaining calls. Linux RSS samples include mapped files and reference IDs. They are per-process observations, not sums of uniquely allocated memory. The RSS peak is sampled every 100 ms and may miss short peaks.

The cache probe requires temporary space for one whole database. It copies regular files into a private directory, syncs each copy and issues POSIX_FADV_DONTNEED only there. It records mincore resident/total pages before each run and child input blocks and major faults for the whole process. The second process reopens the same copy. A hint is not proof of eviction. Fully resident or unverified samples cannot establish cold disk latency. No system-wide cache drop is performed.

## P25 Unified ABI 复测

使用相同编译器分别构建 main 基线和本分支的 Release 运行库。Linux 下将 BASE 指向 1.0 源码目录，OLD 和 NEW 分别指向两版库目录。在本分支仓库根目录执行以下命令。

```bash
set -eu
tmp=$(mktemp -d)
for src in "$BASE" "$PWD"; do
  c++ -std=c++17 -I"$src/src/fast_gdb/unified" -c tools/acceptance/unified_abi.cpp -o "$tmp/client.o"
  for lib in "$OLD" "$NEW"; do
    if [ "$src" = "$PWD" ] && [ "$lib" = "$OLD" ]; then continue; fi
    c++ "$tmp/client.o" -L"$lib" -lfast_gdb_runtime -o "$tmp/probe"
    readelf -d "$tmp/probe" | grep libfast_gdb_runtime
    LD_LIBRARY_PATH="$lib" "$tmp/probe" test_data/gdb/acceptance_metadata.gdb
  done
done
```

GCC 14.2、Linux x86-64 下以 b9ddee9 为基线，三次输出均为 `232 56 48 4`，依次为 Query、QueryReport、QueryPlan 的字节数和命中数。依赖主版本依次为 1、2、2。跨平台时比较同一工具链的新旧结果。此测试覆盖 Unified 的部分接口，不能推导出底层 Reader 二进制兼容。部署时仍须重新编译。

## P27 Linux 持续运行、堆对照与页缓存

```sh
bin=build/bin/fast_gdb_parity
python3 tools/acceptance/load.py "$bin" /data /private/one.json --workers 4 --clients 4 --rounds 250000 --seconds 3600 --timeout 3900
python3 tools/acceptance/heap.py "$bin" /data /private/windows.json --workers 4
python3 tools/acceptance/cold.py "$bin" /data /private/windows.json --scratch /disk/tmp --workers 4 --trials 5 --require-cold
```

- 指定正数 --seconds 后，每个客户端完成打开后，至少执行两次完整查询且达到指定秒数，最后校验一次分页。--rounds 是每个客户端的完整查询上限。提前达到上限时测试失败。按预计速率留出余量，并为打开和分页预留超时时间。父进程缓存测量行，内存开销随客户端数和轮数增长。RSS 只采样子进程。
- heap.py 需要 Linux 上支持 profiling 的 libjemalloc.so.2。空输入在初始化流后、打开库前退出，给出对照堆。程序按映射文件与文件偏移消除地址随机化差异，逐栈比较对象数和字节数。2 轮和 50 轮退出时任一栈不同都会失败，需定位缓存或泄漏来源。相同只能说明本次退出剖面无新增留存，运行期间的增长需结合 RSS 观察。
- --scratch 选择临时副本所在卷。--require-cold 要求每份副本首次查询前文件驻留页为零，且进程有块输入。无法确认时返回非零。该结果只覆盖 Linux 页缓存层，底层设备、宿主机和存储服务仍可能命中缓存。

## P28 主分支与优化分支配对测试

在本分支根目录运行。BASE 为 b9ddee9 源码目录，OLD 和 NEW 分别为两边 Release 构建目录，均使用相同工具链、默认内置曲线后端、关闭 GDAL、启用工具。两边使用同一份比较程序。基线宏仅屏蔽旧版缺少的优化选项和线程统计。

```bash
set -eu
cmake --build "$OLD" --target fast_gdb_internal
cmake --build "$NEW" --target fast_gdb_parity
g++ -O3 -DNDEBUG -std=c++17 -DFAST_GDB_BASELINE \
  -I"$BASE"/src/fast_gdb/common -I"$BASE"/src/fast_gdb/reader/{api,format,index,io,geometry,query} \
  tools/acceptance/parity.cpp -L"$OLD" -lfast_gdb_internal -lfast_gdb_geometry -lfast_gdb_common \
  -pthread -o "$OLD/bin/parity_main"
python3 tools/acceptance/compare.py "$OLD/bin/parity_main" "$NEW/bin/fast_gdb_parity" \
  /data /private/windows.json --pairs 3 --warm 5 > /private/comparison.jsonl
```

每对测试反转版本顺序，不同对之间轮换首个版本。每轮独立启动进程、首查一次、热查五次、最后分页一次。每次都与同一份参考 FID 核对。复合条件额外测试 AutoOrder 与采样、反馈、校准及最多 4 个扫描线程的组合。输出 runs_ms 中每组首项是首查，后续为热查。change_pct 为相对主分支热耗时中位数的百分比变化，负值代表耗时降低。完整结果只在进程退出码为 0 且记录数等于清单长度时有效。

运行 `python3 tools/acceptance/test_oracle.py` 可验证全图层窗口对空几何的处理。部分 OpenFileGDB 版本可能在覆盖整层时放行无几何记录。参考程序对空间条件显式剔除空几何，纯属性和整表查询保留这些记录。

以下记录对应发布前的候选验证。正式平台构建与发布结果见 [v1.0.1 复盘](../../docs/governance/releases/retrospective-v1.0.1.md)。

## 1.0.1 发布候选 ATX 单条命中复核

使用 Linux 上安装的 Unified 运行库。PREFIX 指向安装目录。指定已知只返回一条记录的空间和属性组合，并从独立参考端取得期望 FID。

```bash
g++ -std=c++17 -O3 -I"$PREFIX/include/fast_gdb/unified" tools/acceptance/atx_single.cpp \
  -L"$PREFIX/lib" -Wl,-rpath,"$PREFIX/lib" -lfast_gdb_runtime -o atx_single
./atx_single "$DB" "$LAYER" "$XMIN" "$YMIN" "$XMAX" "$YMAX" "$WHERE" "$EXPECTED_FID"
```

2026-12-29，在 P28 的 10 万面 ATX 副本上复核。Linux x86-64、GCC 14.2、Release，单逻辑 CPU。三种配置轮换顺序，各打开 12 次游标，关闭几何输出。计时从打开游标到读完唯一记录并确认结束，包含属性读取，排除数据集和图层打开时间。36 次均与 OpenFileGDB 的参考 FID 一致。输入错误的期望 FID 时工具按预期返回 6。

| Unified 选项 | ATX 优先次数 | 耗时中位数 |
|---|---:|---:|
| 默认 | 0/12 | 60.14 ms |
| 仅 auto_order | 0/12 | 59.11 ms |
| auto_order 和 sample_attributes | 12/12 | 4.85 ms |

另按 P28 的底层引擎口径，主分支 b9ddee9 与候选查询内核 c65326a 比较 9 对、每进程 15 个热样本。每模式 270 个热样本。主分支 54.27 ms、默认 54.43 ms、完整自动配置 4.61 ms。默认总体中位数高 0.29%，18 轮中有 10 轮的中位数低于主分支。未据此修改默认选路。两个测试计时范围不同，不宜直接比较绝对值。高选择性结论只适用于本次样本。

Linux Linear 和无 GDAL 的 Unified 本地候选包分别通过 1 项和 6 项安装消费端测试。未覆盖含 GDAL 的发行包、macOS 与 Windows。

## Native cursor latency (P30)

Use the JSON array above as /private/windows.json. Omit both filters for a whole-layer scan. Use a directory containing the databases as root. The oracle sorts and retains all reference IDs in Python, so allow memory for the full result. Only use native-order cases where ascending FID order is expected. A different valid native ordering will also fail this strict comparison.

```sh
cmake --build build --target fast_gdb_cursor_probe
python3 tools/acceptance/cursor_probe.py build/bin/fast_gdb_cursor_probe test_data/gdb /private/windows.json --page 2 --runs 1
```

Defaults are 100 rows and five runs with rotating case order. Each process opens its engine before timing. JSONL reports median cumulative milliseconds from just before open_cursor to open, first next (or EOF) and page completion. Geometry output is off. fid_count and fid_bytes describe the size and allocated capacity in bytes of matched_fids at open, excluding transient buffers. combined_matches is meaningful only for combined paths. The probe checks ordered page FIDs and EOF after a limited page, not feature values.

- prefix stops consuming after one page without requesting a limit. projected-prefix also explicitly requests an empty native field projection.
- limit requests page one. middle skips half the reference matches. sorted requests page one with sort_fids.
- auto sets only AutoOrder for combined page one. Each process starts without prior query feedback.

See the [P30 audit](../../docs/quality/acceptance/P30-cursor-audit.md) for measurement boundaries and findings.

The forward-prefix and forward-middle cases use open_forward_cursor with explicit empty projection. They do not materialize a sequential result FID array.

Spatial-page and spatial-middle use open_forward_cursor with a finite limit. Check paths before comparing counters. On bbox:ordered-page or spatial-where:ordered-page only the visited prefix contributes metrics. Other paths use the existing planner. See [P31–P33](../../docs/quality/acceptance/P31-P33-reader.md).

For WHERE-only jobs, where-prefix consumes the first page without a query limit and where-middle uses a limited forward scan after half the matches. Both return normal attributes with geometry output off. See [P34–P37](../../docs/quality/acceptance/P34-P37-reader.md).

Run `python3 tools/acceptance/where_blocks.py build/bin/fast_gdb_cursor_probe` with a writable OpenFileGDB driver to create a temporary wide table with NULLs, growing records and deletions. The driver compares 11 predicates at page sizes 1, 31 and 257. Each JSON line represents a checked case.

For P37 on Linux, compare two Release probes with a manifest containing only sequential and WHERE-only jobs. Run `python3 tools/acceptance/cursor_memory.py BEFORE AFTER ROOT MANIFEST`. This uses the original cursor without a limit, explicit empty projection for sequential jobs and normal attributes for WHERE. Three fresh processes per build run in alternating order. The script checks agreement on up to 100 FIDs across runs and reports median peak process RSS in KiB and first-row latency. Run cursor_probe.py separately for GDAL parity. The memory driver intentionally does not load GDAL or retain the full reference list before spawning children.

### Streaming comparison (P37.5)

Use a read-only, stable dataset with strictly increasing positive OpenFileGDB FIDs. The page driver now keeps only the first and middle reference pages, using a second pass for the middle. For unordered reference results use parity.py on small datasets. Its sorted comparison retains all FIDs.

For sequential and WHERE jobs, omit box or set it to null. Spatial forward queries require a finite page limit, so keep them in cursor_probe.py.

```sh
python3 tools/acceptance/test_stream_parity.py build/bin/fast_gdb_cursor_probe
python3 tools/acceptance/stream_parity.py build/bin/fast_gdb_cursor_probe ROOT MANIFEST --block 65536 --sample-every 10000
```

The driver checks two packed FID buffers per block, the final partial block, count, end marker and child exit. Each SHA-256 covers ordered one-based unsigned 64-bit little-endian FIDs only. JSONL reader_peak_kib is the native process Linux VmHWM including resident mappings, or null when unavailable. It excludes Python and GDAL. This measures a verification run with pipe I/O, not query latency.

By default only IDs are requested. With a positive stride N the cursor reads attributes and geometry on every row and sends samples at zero-based positions 0, N, 2N and so on. Use 1 for every row. Samples compare column names in order, nulls, integers, real values as double bits, UTF-8 strings/XML, binary and exact little-endian ISO WKB. Unsupported non-null types fail. Equivalent geometries with different encodings can fail this strict comparison. See [results and limits](../../docs/quality/acceptance/P37-hardening.md).

### Reader scale gate (P47)

Build fast_gdb_cursor_probe in Release mode and use Python with a writable OpenFileGDB driver. The gate generates a temporary dense table with one integer column and no shapes, compares every ordered FID against OpenFileGDB, samples complete records, and checks the first, middle and last 100 FIDs of an OBJECTID range. The queried path must retain zero result FIDs. Page latency starts after engine open. The comparison timer includes Python, GDAL and pipe I/O. The Linux RSS limit applies to the native comparison process only.

```sh
python3 tools/acceptance/reader_scale_gate.py build/bin/fast_gdb_cursor_probe --rows 100000 --sample-every 1000
python3 tools/acceptance/reader_scale_gate.py build/bin/fast_gdb_cursor_probe --rows 100000000 --max-peak-kib 3145728 --max-first-ms 5
```

Use --existing PATH.gdb to reuse a generated entries table. Defaults are three runs per page and disabled timing and memory thresholds. Set budgets for a controlled host. The 100 million row generation needs about 1.4 GiB on disk plus temporary space. The built-in optimizer release check separately compares native forward spatial pages against the full result without clock thresholds.

The cursor probe also checks attribute-page for each combined job. This requests a bounded AttributeFirst forward page. Inspect the reported plan to distinguish ATX execution from a fallback. A table containing an index need not use it.
