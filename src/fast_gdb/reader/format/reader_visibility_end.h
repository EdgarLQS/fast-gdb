// 文件说明：fast-gdb 源码实现。
// 实现职责：与 reader_visibility.h 配对，恢复默认可见性。

#ifndef EXPLORGDB_READER_VISIBILITY_END_H
#define EXPLORGDB_READER_VISIBILITY_END_H

#if EXPLORGDB_READER_VISIBILITY_PUSHED
#  pragma GCC visibility pop
#  undef EXPLORGDB_READER_VISIBILITY_PUSHED
#endif

#endif  // EXPLORGDB_READER_VISIBILITY_END_H
