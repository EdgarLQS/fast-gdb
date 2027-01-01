// 原生读取后端。游标、按 FID 读取和有界 Binary 读取共用代次与字段复核。

#include "unified_internal.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fast_gdb {
namespace unified {
namespace unified_detail_impl {

namespace {

// 先释放本次读取的图层，再释放保护该代次的租约。
struct FastLayerRead {
    explorgdb::FastReaderLease lease;
    explorgdb::Layer layer;
};

Result<FastLayerRead> open_fast_layer_for_read(
        const std::shared_ptr<detail::LayerState>& state) {
    auto lease_result = acquire_fast_reader_lease(
        state->dataset->source.normalized_uri);
    if (!lease_result) return lease_result.error();
    auto lease = std::move(lease_result).value();
    if (lease.generation() != state->dataset->consistency.generation) {
        return make_error(
            ErrorCode::SourceChanged,
            "Dataset generation expired; refresh the Dataset and reopen the Layer");
    }
    if (!state->dataset->fast_reader) {
        return make_error(ErrorCode::OpenFailed,
                          "cached FastGDB Reader snapshot is unavailable");
    }
    explorgdb::ReaderError reader_status;
    auto layer = state->dataset->fast_reader->open_layer(
        state->snapshot->name, &reader_status);
    if (!layer) return reader_error(reader_status);
    if (!same_fast_field_schema(state->snapshot->source_fields, layer->fields())) {
        return make_error(
            ErrorCode::SchemaMismatch,
            "Reader field schema differs from the frozen Layer schema");
    }
    return FastLayerRead{std::move(lease), std::move(*layer)};
}

struct FastCursor final : detail::CursorState {
    FastCursor(const std::shared_ptr<detail::LayerState>& state,
               const Query& query, FastLayerRead&& read)
        : CursorState(state, query), source(std::move(read)) {}

    Result<std::optional<Feature>> read_next() override {
        explorgdb::QueryFeature row;
        const bool available = cursor.next(row);
        // The lazy WHERE probe chooses its actual path during prefetch.
        if (!query_report.feature_count)
            query_report.execution_path = cursor.query_result().execution_path;
        if (available) {
            auto feature = map_feature(std::move(row), *layer_state->snapshot, source.layer);
            if (!feature) return feature.error();
            return std::optional<Feature>{std::move(feature).value()};
        }
        if (!cursor.error().empty()) {
            return make_error(query_error_code(cursor.query_result().status,
                                               deadline),
                              cursor.error());
        }
        return std::optional<Feature>{};
    }

    FastLayerRead source;
    explorgdb::FeatureCursor cursor;
};

Error build_fast_query(const Query& query, const SpatialWhereOptionsV1& options,
                       const detail::LayerStateSnapshot& state,
                       explorgdb::QueryRequest& request) {
    if (query.offset > std::numeric_limits<std::size_t>::max() ||
        query.limit > std::numeric_limits<std::size_t>::max()) {
        return make_error(ErrorCode::ResultLimitExceeded,
                          "offset or limit exceeds platform range");
    }
    request.offset = static_cast<std::size_t>(query.offset);
    request.limit = static_cast<std::size_t>(query.limit);
    request.sort_fids = query.order == ResultOrder::FidAscending;
    if (request.sort_fids) {
        const auto max_fids = query.max_ordered_fid_bytes / sizeof(Fid);
        request.max_result_features = static_cast<std::size_t>(
            std::min<std::uint64_t>(
                max_fids, std::numeric_limits<std::size_t>::max()));
    }
    request.cancel_requested = query.cancel_requested;
    if (query.deadline) {
        const auto deadline = *query.deadline;
        const auto cancelled = request.cancel_requested;
        request.cancel_requested = [deadline, cancelled] {
            return (cancelled && cancelled()) ||
                   std::chrono::steady_clock::now() >= deadline;
        };
    }
    if (!query.projected_fields.empty()) {
        std::vector<std::size_t> projection;
        for (const auto& name : query.projected_fields) {
            auto found = std::find_if(
                state.schema.fields.begin(), state.schema.fields.end(),
                [&name](const FieldDefinition& field) {
                    return field.name == name;
                });
            if (found == state.schema.fields.end()) {
                return make_error(ErrorCode::Unsupported,
                                  "projected field does not exist: " + name);
            }
            const auto public_index = static_cast<std::size_t>(
                std::distance(state.schema.fields.begin(), found));
            projection.push_back(state.source_field_indices[public_index]);
        }
        request.field_projection = std::move(projection);
    }
    if (query.spatial_filter && !query.attribute_filter.empty()) {
        request.kind = explorgdb::QueryKind::SpatialWhere;
        if (options.auto_order) request.atx_policy = explorgdb::AtxPolicy::AutoOrder;
        request.sample_point_density = options.sample_points;
        request.sample_attribute_density = options.sample_attributes;
        request.sample_joint_density = options.sample_joint;
        request.scan_workers = options.scan_workers;
    } else if (query.spatial_filter) {
        request.kind = explorgdb::QueryKind::SpatialBbox;
    } else if (!query.attribute_filter.empty()) {
        request.kind = explorgdb::QueryKind::WhereClause;
    } else {
        request.kind = explorgdb::QueryKind::SequentialScan;
    }
    request.where_clause = query.attribute_filter;
    request.include_geometry = query.include_geometry;
    if (query.spatial_filter) {
        request.xmin = query.spatial_filter->xmin;
        request.ymin = query.spatial_filter->ymin;
        request.xmax = query.spatial_filter->xmax;
        request.ymax = query.spatial_filter->ymax;
    }
    switch (query.geometry.curve_policy) {
        case CurveReadPolicy::PreserveSource:
            request.geometry_read_options.curve_policy =
                explorgdb::CurveReadPolicy::PreserveSource;
            break;
        case CurveReadPolicy::Linearize:
            request.geometry_read_options.curve_policy =
                explorgdb::CurveReadPolicy::Linearize;
            break;
        case CurveReadPolicy::Reject:
            request.geometry_read_options.curve_policy =
                explorgdb::CurveReadPolicy::Reject;
            break;
    }
    request.geometry_read_options.curve_linearization = {
        query.geometry.max_chord_error,
        query.geometry.max_angle_step_degrees,
        query.geometry.max_segments_per_curve == 0
            ? 4096U
            : static_cast<std::size_t>(
                  query.geometry.max_segments_per_curve)};
    request.geometry_read_options.max_source_payload_bytes =
        static_cast<std::size_t>(std::min<std::uint64_t>(
            query.geometry.max_source_payload_bytes,
            std::numeric_limits<std::size_t>::max()));
    request.geometry_read_options.preserve_source_payload =
        query.geometry.preserve_source_payload;
    return {};
}

}  // namespace

CursorResult open_fast_cursor(
        const std::shared_ptr<detail::LayerState>& state, const Query& query,
        const SpatialWhereOptionsV1& hints) {
    auto read = open_fast_layer_for_read(state);
    if (!read) return read.error();
    if (query.order == ResultOrder::FidAscending &&
        read.value().layer.active_feature_count() >
            query.max_ordered_fid_bytes / sizeof(Fid)) {
        return make_error(
            ErrorCode::ResultLimitExceeded,
            "ordered FID candidate set exceeds byte budget");
    }
    explorgdb::QueryRequest request;
    if (auto error = build_fast_query(query, hints, *state->snapshot, request)) {
        return error;
    }

    // 先固定图层的地址，底层游标再借用图层持有的查询资源。
    auto cursor = std::make_shared<FastCursor>(
        state, query, std::move(read).value());
    // Unified publishes features in one direction. Keep full-plan diagnostics
    // and unbounded spatial requests on the existing materialized path.
    const bool forward = request.kind == explorgdb::QueryKind::SequentialScan ||
        request.kind == explorgdb::QueryKind::WhereClause ||
        (request.limit && !hints.explain && !hints.auto_order &&
         !hints.sample_points && !hints.sample_attributes && !hints.sample_joint);
    cursor->cursor = forward ? cursor->source.layer.open_forward_cursor(request)
                             : cursor->source.layer.open_cursor(request);
    const auto& result = cursor->cursor.query_result();
    if (result.status != explorgdb::QueryStatus::Ok) {
        return make_error(query_error_code(result.status, query.deadline),
                          result.error);
    }
    cursor->query_report.execution_path = result.execution_path;
    if (request.kind == explorgdb::QueryKind::SpatialWhere && hints.explain)
        cursor->spatial_where_details = explorgdb::explain_spatial_where(result);
    cursor->query_report.query_preparation_cache_hit =
        result.query_preparation_cache_hit;
    return std::shared_ptr<detail::CursorState>(std::move(cursor));
}

Result<Feature> read_fast_feature_by_fid(
        const std::shared_ptr<detail::LayerState>& state, Fid fid) {
    explorgdb::RowSlot row_slot = 0;
    if (fid <= 0 || !explorgdb::object_id_to_row_slot(
            static_cast<explorgdb::ObjectId>(fid), row_slot)) {
        return make_error(ErrorCode::Unsupported,
                          "FID cannot be mapped to a fast row slot");
    }

    auto read = open_fast_layer_for_read(state);
    if (!read) return read.error();
    auto& layer = read.value().layer;
    explorgdb::QueryRequest request;
    request.kind = explorgdb::QueryKind::ReadByFid;
    request.fid = row_slot;
    auto cursor = layer.open_cursor(request);
    if (cursor.query_result().status != explorgdb::QueryStatus::Ok) {
        const ErrorCode code =
            cursor.query_result().status == explorgdb::QueryStatus::SourceChanged
                ? ErrorCode::SourceChanged
                : ErrorCode::ReadFailed;
        return make_error(code, cursor.query_result().error);
    }
    if (cursor.query_result().matched_fids.empty()) {
        return make_error(ErrorCode::FeatureNotFound, "FID does not exist");
    }

    explorgdb::QueryFeature source;
    if (!cursor.next(source)) {
        return make_error(
            ErrorCode::ReadFailed,
            cursor.error().empty()
                ? "Reader could not materialize the requested FID"
                : cursor.error());
    }
    return map_feature(std::move(source), *state->snapshot, layer);
}

Result<BoundedBinaryValue> read_fast_binary_field_by_fid(
        const std::shared_ptr<detail::LayerState>& state,
        explorgdb::RowSlot row_slot, std::string_view field_name,
        std::uint64_t max_bytes) {
    auto read = open_fast_layer_for_read(state);
    if (!read) return read.error();
    const auto size_limit = static_cast<std::size_t>(std::min<std::uint64_t>(
        max_bytes, std::numeric_limits<std::size_t>::max()));
    auto value = read.value().layer.read_binary_field_by_fid(
        row_slot, std::string(field_name),
        size_limit);
    if (!source_is_current(state->dataset)) return changed_layer_error(state);

    switch (value.status) {
        case explorgdb::BinaryValueReadStatus::Available: {
            BoundedBinaryValue result;
            result.byte_size = value.byte_size;
            result.bytes = std::move(value.bytes);
            return result;
        }
        case explorgdb::BinaryValueReadStatus::NullValue: {
            BoundedBinaryValue result;
            result.is_null = true;
            return result;
        }
        case explorgdb::BinaryValueReadStatus::FieldNotFound:
        case explorgdb::BinaryValueReadStatus::NotBinaryField:
            return make_error(ErrorCode::InvalidRequest, value.diagnostic);
        case explorgdb::BinaryValueReadStatus::FeatureNotFound:
            return make_error(ErrorCode::FeatureNotFound, value.diagnostic);
        case explorgdb::BinaryValueReadStatus::LimitExceeded:
            return make_error(ErrorCode::ResultLimitExceeded,
                value.diagnostic + " (" + std::to_string(value.byte_size) +
                " bytes requested, " + std::to_string(max_bytes) +
                " byte limit)");
        case explorgdb::BinaryValueReadStatus::SourceChanged:
            return changed_layer_error(state);
        case explorgdb::BinaryValueReadStatus::ReadFailed:
            return make_error(ErrorCode::ReadFailed, value.diagnostic);
    }
    return make_error(ErrorCode::ReadFailed,
                      "unknown bounded Binary read status");
}

}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb
