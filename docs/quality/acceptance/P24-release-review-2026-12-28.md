# P24 发布前专项审查

2026-12-28。对照 main 的 b9ddee9 与 P24 的 140823a，复核至 0f44838。可在独立安装目录中重编译后继续验收。禁止直接覆盖 1.0 运行库。

## 发布阻断项

Linux x86-64、GCC 14.2、同一套 libstdc++ 下，分别用两版 unified/open_options.h 编译 C++17 的 sizeof 探针。Query 从 232 增至 248 字节，QueryReport 从 56 增至 88 字节。其他平台需独立测量。

Query 增加 spatial_where，QueryReport 增加 spatial_where_details。unified_fast.cpp 和 unified_backend.cpp 读取新增选项。旧调用方按旧布局分配对象，混用可能越界。FastGdbInstall.cmake 仍按项目主版本设置 SOVERSION，readelf 显示 libfast_gdb_runtime.so.1，加载器无法识别这次布局变化。

验收时隔离安装路径，使用同一提交的头文件、运行库和插件，清理并重新构建所有调用方。正式分发前需恢复旧类型布局并通过版本化接口暴露新功能，或升级 ABI 主版本并验证新旧包隔离。此次未变更版本号。

## 已修复

- 6ab366a 修复 GdbGeomDecoder::peek_bbox 的边界漏查。网格原点为零、比例为 1000 时，分别转换起点 1 和跨度 9 再相加会得到 0.0099999999999999985。精确端点为 0.01。修复前两点折线的端点测试失败。现在先检查无符号加法溢出，再转换网格终点。新增测试覆盖端点命中、相邻外侧浮点数排除及两个方向的溢出。
- 0f44838 修复 Windows 适配层引用 windows.h 与 basetsd.h 的大小写。Linux 区分大小写的文件系统上可使用 MinGW 头文件。

## 验证记录

| 项目 | 结果与边界 |
|---|---|
| Linux Release | 530 项中通过 461、跳过 69、失败 0。原生库未链接 GDAL |
| Debug ASan 和 UBSan | 通过 461、跳过 69、失败 0。受 ptrace 限制，设置 ASAN_OPTIONS=detect_leaks=0，未验证泄漏 |
| 真实数据 | 12 个原库、86 层、2,251,823 条记录。原库 149 组，另有 ATX 副本 16 组。每组对照独立 GDAL OpenFileGDB 的完整有序 FID 两次和分页一次，495 次一致 |
| 复合查询 | fast_gdb_release_check 原库 20 组和副本 8 组全部返回 0。比较默认路径、AutoOrder 请求 1 和 4 个工作线程、分页和重新打开后的结果。存在统计快照时验证回导命中 |
| 索引回退 | 单测覆盖空间索引缺失、无法解析时回退，有效空结果保持空集，自动选路复核候选与重新打开后状态重置 |
| Windows 交叉编译 | Zig 0.13.0，x86_64-windows-gnu，C++17。按 Linux 编译数据库提取宏与包含路径，变更涉及的 32 个 src 和 tools 编译单元生成目标文件。未进行 Windows 链接、MSVC 或原生运行测试 |

跳过项包含外部数据用例和按需启用的性能测试。GDAL 对部分几何发出告警，FID 一致不能证明几何有效或 WKB 输出正确。参见 [P24 数据范围与性能结果](P24-query-2026-12-28.md) 和[复测说明](../../../tools/acceptance/README.md)。发布前还需在目标机验证冷读、长稳、内存泄漏与业务延迟指标。本轮没有重新测量性能增益。
