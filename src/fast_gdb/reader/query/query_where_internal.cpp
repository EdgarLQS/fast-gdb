// src/fast_gdb/reader/query/query_where_internal.cpp
// WHERE 子句入口 TU。
//
// 实现拆分在同目录的 query_where_compile.cpp（词法/语法/绑定/编译）与
// query_where_eval.cpp（求值/index 辅助）；两个 TU 共用的 AST 声明在
// query_where_ast.h（私有，不安装）。本文件不含实现。

#include "query_where_internal.h"
