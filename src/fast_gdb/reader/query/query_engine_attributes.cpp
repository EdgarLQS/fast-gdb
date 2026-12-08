// src/fast_gdb/reader/query/query_engine_attributes.cpp
// 属性索引查询（int64/字符串目录与 fused 空间-属性扫描），拆分自 query_engine.cpp。

#include "query_engine.h"
#include "query_engine_internal.h"

#include "attribute_index_binding.h"
#include "catalog_resolver.h"
#include "explorgdb_constants.h"
#include "file_stamp.h"
#include "gdb_geometry.h"
#include "gdb_indexes.h"
#include "query_where_internal.h"
#include "gdb_attribute_value_cache.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <list>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace explorgdb {

QueryResult QueryEngine::query_attribute(const QueryRequest& request, std::optional<int64_t> integer_value) {
    QueryResult result;
    if (request.kind == QueryKind::AttributeDouble && !integer_value && !std::isfinite(request.double_value)) {
        result.status = QueryStatus::InvalidRequest;
        result.error = "attribute query requires a finite numeric value";
        return result;
    }
    result.execution_path = kPathAttributeAtx;
    const auto* atx =
        catalog_.find_atx(resolved_.id, request.index_name);
    std::vector<IndexEntry> index_metadata;
    (void)catalog_.read_index_metadata(resolved_.id, index_metadata);
    FieldType indexed_field_type = FieldType::Int32;
    size_t indexed_field_position = 0;
    const auto binding = detail::resolve_direct_index_field(
        index_metadata, request.index_name, parser_->fields(),
        indexed_field_type, indexed_field_position);
    if (binding == detail::DirectIndexBinding::Ambiguous) {
        result.status = QueryStatus::Unsupported;
        result.error =
            "index name is declared for multiple fields; use a unique index "
            "or an explicit WHERE predicate";
        result.fallback_reason = result.error;
        return result;
    }
    if (binding != detail::DirectIndexBinding::Bound) {
        result.status = QueryStatus::Unsupported;
        result.error = "direct indexed-field metadata unavailable; use an explicit WHERE predicate";
        result.fallback_reason = atx ? result.error : kFallbackAttributeIndexMissing;
        if (!atx) result.execution_path = kPathAttributeSequential;
        return result;
    }
    const bool uuid = indexed_field_type == FieldType::UUID_1 || indexed_field_type == FieldType::UUID_2;
    const bool textual = indexed_field_type == FieldType::String || uuid;
    const auto type = indexed_field_type;
    const bool numeric = type == FieldType::Int16 || type == FieldType::Int32 || type == FieldType::Int64 ||
        type == FieldType::ObjectId || type == FieldType::Float32 || type == FieldType::Float64 ||
        type == FieldType::DateTime || type == FieldType::Date || type == FieldType::Time ||
        type == FieldType::DateTimeWithOffset;
    if (!textual && !numeric) {
        result.status = QueryStatus::Unsupported;
        result.error = "unsupported indexed field type";
        return result;
    }
    if ((request.kind == QueryKind::AttributeString) != textual ||
        (integer_value && indexed_field_type != FieldType::Int64)) {
        result.status = QueryStatus::InvalidRequest;
        result.error = "attribute predicate type does not match the indexed field";
        return result;
    }
    std::string string_literal = request.string_value;
    if (uuid && !attribute_value::uuid(request.string_value, string_literal)) {
        result.status = QueryStatus::InvalidRequest;
        result.error = "invalid UUID attribute literal";
        return result;
    }
    std::optional<std::vector<RowSlot>> validated_candidates;
    const bool complete_string_query = request.kind == QueryKind::AttributeString &&
                                       indexed_field_type == FieldType::String;
    if (atx != nullptr) {
        try {
            GdbAttributeIndexParser index(
                catalog_.path() + "/" + atx->filename, indexed_field_type);
            {
                auto context = make_value_context(indexed_field_position, false, true);
                if (!context) {
                    result.status = QueryStatus::SourceChanged;
                    result.error = "attribute index source changed; reopen the dataset";
                    return result;
                }
                index.set_value_context(std::move(context));
            }
            std::vector<RowSlot> indexed_fids;
            const auto max_fid_count = static_cast<size_t>(std::min<RowSlot>(
                parser_->feature_count(), std::numeric_limits<size_t>::max()));
            const bool indexed = integer_value
                ? index.query_int64_direct(*integer_value, request.attr_op, max_fid_count,
                    indexed_fids, &result.attribute_index_metrics)
                : request.kind == QueryKind::AttributeDouble
                ? index.query_double_direct(
                      request.double_value, request.attr_op,
                      max_fid_count, indexed_fids, &result.attribute_index_metrics)
                : (complete_string_query
                    ? index.query_string_candidates(request.string_value, request.attr_op,
                        max_fid_count, indexed_fids, &result.attribute_index_metrics)
                    : index.query_string_direct(request.string_value, request.attr_op,
                        max_fid_count, indexed_fids, &result.attribute_index_metrics));
            if (indexed) {
                validated_candidates = std::move(indexed_fids);
            }
        } catch (...) {
            // A damaged or concurrently replaced ATX uses the same scan
            // fallback as an explicit parse failure.
        }
    }

    if (!validated_candidates.has_value()) {
        result.execution_path = kPathAttributeSequential;
        result.fallback_reason = atx == nullptr
            ? kFallbackAttributeIndexMissing
            : result.attribute_index_metrics.validated_directory_scan_preferred
                ? "validated attribute range is nonselective; sequential scan preferred"
                : "attribute index could not be parsed; sequential scan used";
    }

    const auto matches = [&](const FieldRef* fields, int count) {
        if (indexed_field_position >= static_cast<size_t>(count)) return false;
        const auto& field = fields[indexed_field_position];
        return textual ? evaluate_index_string(field, string_literal, uuid, request.attr_op) :
            evaluate_index_numeric(field, request.double_value, integer_value, request.attr_op);
    };
    if (validated_candidates) {
        const auto scanned = parser_->scan_field_candidates(*validated_candidates,
            [&](RowSlot fid, const FieldRef* fields, int count) {
                if (matches(fields, count)) result.matched_fids.push_back(fid);
                return true;
            });
        if (scanned == validated_candidates->size()) return result;
        result.matched_fids.clear();
        result.execution_path = kPathAttributeSequential;
        result.fallback_reason = "attribute candidate scan incomplete; sequential scan used";
    }
    const auto scanned = parser_->sequential_scan([&](RowSlot fid, const FieldRef* fields, int count) {
        if (matches(fields, count)) result.matched_fids.push_back(fid);
        return true;
    });
    if (scanned != parser_->active_feature_count()) {
        result.status = QueryStatus::Unsupported;
        result.error = "attribute source field scan incomplete";
        result.matched_fids.clear();
    }
    return result;
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
QueryResult QueryEngine::query_where(const QueryRequest& request) {
    QueryResult result;
    result.execution_path = kPathWhereSequential;
    if (!parser_) {
        result.fallback_reason = kFallbackTableNotOpen;
        return result;
    }

    const CompiledWhere expression = prepare_where(
        request.where_clause, &result.query_preparation_cache_hit);
    if (!expression.valid()) {
        result.fallback_reason = expression.error();
        return result;
    }

    scan_result_rows_bounded(
        *parser_, request, result,
        [&](RowSlot, const FieldRef* fields, int count) {
            return evaluate_where(expression, fields, count);
        });
    return result;
}


}  // namespace explorgdb
