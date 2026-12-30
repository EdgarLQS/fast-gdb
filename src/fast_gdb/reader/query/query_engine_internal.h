// src/fast_gdb/reader/query/query_engine_internal.h
// query_engine.cpp 拆分出的 TU 之间共用的查询规划助手（私有，不安装、不导出）。

#ifndef EXPLORGDB_QUERY_ENGINE_INTERNAL_H
#define EXPLORGDB_QUERY_ENGINE_INTERNAL_H

#include "gdb_table.h"
#include "query_engine.h"

#include <cstddef>
#include <functional>

namespace explorgdb {

bool projection_is_valid(const QueryRequest& request,
                         const GdbTableParser* parser);
void apply_result_window(QueryResult& result, const QueryRequest& request);
void apply_record_projection(QueryResult& result,
                             const QueryRequest& request);
size_t saturated_add(size_t lhs, size_t rhs);
size_t scan_stop_after(const QueryRequest& request);
size_t scan_result_rows_bounded(GdbTableParser& parser,
                                const QueryRequest& request,
                                QueryResult& result,
                                const std::function<bool(RowSlot, const FieldRef*,
                                                         int)>& matches);
void classify_query_status(const QueryRequest& request, QueryResult& result);
QueryResult apply_request_options(QueryResult result,
                                   const QueryRequest& request,
                                   const GdbTableParser* parser, bool window_applied);

}  // namespace explorgdb

#endif  // EXPLORGDB_QUERY_ENGINE_INTERNAL_H
