// 文件说明：fast-gdb 源码实现。
// 实现职责：Reader 实现的符号可见性控制。
//
// 共享运行时（FAST_GDB_UNIFIED_WITH_GDAL，即 FAST_GDB_BUILD_UNIFIED=ON 且链接 GDAL）以 hidden 可见性构建时，只有公开 API 进入动态符号表；
// Reader 内部的缓存/索引类通过公共头的内联方法被运行时使用，若不加约束会
// 被导出为大写 T 符号；这里用 pragma 在包含期间强制 hidden。静态库构建与
// 非 runtime 构建保持默认可见性。

#ifndef EXPLORGDB_READER_VISIBILITY_H
#define EXPLORGDB_READER_VISIBILITY_H

// Reader 实现空 TU 以 visibility.cpp 编译并展开这些头；运行时存在时它给出
// FAST_GDB_READER_HIDDEN，其余构建（静态库模式、Windows）保持默认可见性。
#if defined(FAST_GDB_READER_HIDDEN) && \
    (defined(__clang__) || defined(__GNUC__))
#  pragma GCC visibility push(hidden)
#  define EXPLORGDB_READER_VISIBILITY_PUSHED 1
#else
#  define EXPLORGDB_READER_VISIBILITY_PUSHED 0
#endif

#endif  // EXPLORGDB_READER_VISIBILITY_H
