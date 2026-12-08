// src/fast_gdb/reader/query/query_where_impl.h
// CompiledWhere 的不可变实现（私有，仅供 query_where_compile/eval 两个 TU 使用，
// 不安装、不导出）。

#ifndef EXPLORGDB_QUERY_WHERE_IMPL_H
#define EXPLORGDB_QUERY_WHERE_IMPL_H

#include "query_where_ast.h"
#include "query_where_internal.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

namespace explorgdb {

struct CompiledWhereImpl {
    std::unique_ptr<query_where_detail::Expr> root;
    std::vector<size_t> referenced_fields;
    std::optional<IndexableWherePredicate> indexable;
};

}  // namespace explorgdb

#endif  // EXPLORGDB_QUERY_WHERE_IMPL_H
