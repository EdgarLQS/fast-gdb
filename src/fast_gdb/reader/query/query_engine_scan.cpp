// 文件说明：fast-gdb 源码实现。
// 实现职责：查询规划助手（投影、窗口、扫描循环、状态分类），拆分自 query_engine.cpp。

#include "query_engine_internal.h"

#include "explorgdb_constants.h"
#include "query_where_internal.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace explorgdb {


bool projection_is_valid(const QueryRequest& request,
                         const GdbTableParser* parser) {
    if (!request.field_projection.has_value() || parser == nullptr) return true;
    for (size_t index : *request.field_projection) {
        if (index >= parser->fields().size()) return false;
    }
    return true;
}

void apply_result_window(QueryResult& result, const QueryRequest& request) {
    auto& ids = result.matched_fids;
    if (request.sort_fids && !std::is_sorted(ids.begin(), ids.end()))
        std::sort(ids.begin(), ids.end());

    const size_t start = std::min(request.offset, ids.size());
    const size_t remaining = ids.size() - start;
    const size_t count = request.limit ? std::min(request.limit, remaining) : remaining;
    // Copy only a small retained window. Bound temporary storage to 512 KiB
    // and avoid allocating again for modest slack or large result sets.
    if (!count) {
        std::vector<RowSlot>().swap(ids);
    } else if (count <= 65536 && ids.capacity() >= 8192 && count <= ids.capacity() / 8) {
        const auto first = ids.begin() + static_cast<std::ptrdiff_t>(start);
        std::vector<RowSlot>(first, first + static_cast<std::ptrdiff_t>(count)).swap(ids);
    } else {
        ids.resize(start + count);
        if (start) ids.erase(ids.begin(), ids.begin() + static_cast<std::ptrdiff_t>(start));
    }
    if (result.record.has_value() && result.matched_fids.empty()) {
        result.record.reset();
    }
}

void apply_record_projection(QueryResult& result,
                             const QueryRequest& request) {
    if (!result.record.has_value() || !request.field_projection.has_value()) {
        return;
    }
    result.record->materialized_fields.assign(
        result.record->field_values.size(), 0U);
    for (size_t index : *request.field_projection) {
        result.record->materialized_fields[index] = 1U;
    }
    for (size_t index = 0; index < result.record->field_values.size(); ++index) {
        if (result.record->materialized_fields[index] == 0U) {
            result.record->field_values[index] = nullptr;
        }
    }
}

size_t saturated_add(size_t lhs, size_t rhs) {
    const size_t maximum = std::numeric_limits<size_t>::max();
    return lhs > maximum - rhs ? maximum : lhs + rhs;
}

size_t scan_stop_after(const QueryRequest& request) {
    size_t stop_after = std::numeric_limits<size_t>::max();
    if (request.limit != 0) {
        stop_after = saturated_add(request.offset, request.limit);
    }
    if (request.max_result_features != 0) {
        const size_t budget = saturated_add(request.offset,
                                            request.max_result_features);
        stop_after = std::min(stop_after, saturated_add(budget, 1U));
    }
    return stop_after == std::numeric_limits<size_t>::max()
        ? 0 : stop_after;
}

template <class Matches>
size_t scan_result_rows(GdbTableParser& parser, const QueryRequest& request, QueryResult& result, Matches matches) {
    const size_t stop_after = scan_stop_after(request);
    // sequential_scan visits active slots once in ascending FID order.
    // Count predicate hits (including the skipped prefix) for early stop.
    size_t hits = 0;
    size_t received = 0;
    bool cancelled = false, limited = false;
    parser.sequential_scan([&](RowSlot fid, const FieldRef* fields, int count) {
        ++received;
        if (matches(fid, fields, count) && ++hits > request.offset)
            result.matched_fids.push_back(fid);
        if (result.status != QueryStatus::Ok) return false;
        cancelled = request.cancel_requested && request.cancel_requested();
        limited = stop_after != 0 && hits >= stop_after;
        return !cancelled && !limited;
    });
    if (result.status != QueryStatus::Ok) {
        result.matched_fids.clear();
    } else if (cancelled) {
        result.status = QueryStatus::Cancelled;
        result.error = "query cancelled";
        result.matched_fids.clear();
    } else if (!limited && received != parser.active_feature_count()) {
        result.status = QueryStatus::Unsupported;
        result.error = "source field scan could not be completed";
        result.matched_fids.clear();
    }
    return received;
}

void classify_query_status(const QueryRequest& request, QueryResult& result) {
    if (result.status != QueryStatus::Ok) return;
    const bool invalid_path = result.execution_path.size() >= 8U &&
        result.execution_path.compare(
            result.execution_path.size() - 8U, 8U, ":invalid") == 0;
    if (result.fallback_reason == kFallbackInvalidQueryKind || invalid_path ||
        (request.kind == QueryKind::WhereClause &&
         !result.fallback_reason.empty())) {
        result.status = QueryStatus::InvalidRequest;
        result.error = result.fallback_reason.empty()
            ? kFallbackInvalidRequest : result.fallback_reason;
        return;
    }
    if (request.kind == QueryKind::SpatialBbox &&
        (result.execution_path == kPathBboxUnavailable ||
         result.execution_path == kPathBboxModelUnavailable)) {
        result.status = QueryStatus::Unsupported;
        result.error = result.fallback_reason.empty()
            ? "spatial bbox is unsupported for this layer"
            : result.fallback_reason;
    }
}

QueryResult apply_request_options(QueryResult result,
                                  const QueryRequest& request,
                                  const GdbTableParser* parser, bool window_applied) {
    if (!projection_is_valid(request, parser)) {
        result.status = QueryStatus::InvalidRequest;
        result.error = "field projection index is out of range";
        result.fallback_reason = result.error;
        result.matched_fids.clear();
        result.record.reset();
        return result;
    }
    if (request.cancel_requested && request.cancel_requested()) {
        result.status = QueryStatus::Cancelled;
        result.error = "query cancelled";
        result.matched_fids.clear();
        result.record.reset();
        return result;
    }

    if (!window_applied) apply_result_window(result, request);
    if (request.max_result_features != 0 &&
        result.matched_fids.size() > request.max_result_features) {
        result.status = QueryStatus::ResultLimitExceeded;
        result.error = "query result exceeds max_result_features";
        result.fallback_reason = result.error;
        result.matched_fids.clear();
        result.record.reset();
        return result;
    }
    if (parser != nullptr) apply_record_projection(result, request);
    return result;
}


size_t scan_result_rows_bounded(GdbTableParser& parser,
                                const QueryRequest& request,
                                QueryResult& result,
                                const std::function<bool(RowSlot, const FieldRef*,
                                                         int)>& matches) {
    return scan_result_rows(parser, request, result, matches);
}

}  // namespace explorgdb
