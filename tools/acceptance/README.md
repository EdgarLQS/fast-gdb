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
