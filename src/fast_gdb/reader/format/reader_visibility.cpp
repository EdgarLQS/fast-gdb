// 文件说明：fast-gdb 源码实现。
// 实现职责：在 Reader 静态库中展开 Header-Library 式可见性标注。
//
// Reader 实现 TU 不编译任何 fast_gdb 源码，CMake 生成的
// -fvisibility=hidden 不会应用到它们；这里把运行时构建标记注入 static
// library 的编译，并通过包含被标注的 Reader 头，让这些类型的定义在
// 共享运行时中保持 hidden（FAST_GDB_UNIFIED_WITH_GDAL 同时提供工具链信号）。

#if !defined(_WIN32)
#  ifndef FAST_GDB_RUNTIME_BUILD
#    define FAST_GDB_RUNTIME_BUILD 1
#  endif
#  ifndef FAST_GDB_READER_HIDDEN
#    define FAST_GDB_READER_HIDDEN 1
#  endif
#endif

#include "gdb_attribute_index.h"
#include "gdb_attribute_value_cache.h"
#include "gdb_spatial_source_cache.h"
#include "gdb_spatial_source_directory.h"
#include "gdb_spatial_source_table.h"
