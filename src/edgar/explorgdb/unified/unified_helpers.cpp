// 文件说明：fast-gdb 源码实现。
// 实现职责：承载 unified Facade 共用的源快照、错误、路径与查询门禁辅助函数。

#include "unified_internal.h"

namespace fast_gdb {
namespace unified {
namespace unified_detail_impl {

const BackendReport kEmptyBackendReport{};
const LayerSchema kEmptyLayerSchema{};


Error make_error(ErrorCode code, std::string message) {
    return {code, std::move(message)};
}

bool dataset_expired(
        const std::shared_ptr<detail::DatasetState>& state) noexcept {
    if (!state || !state->lifetime) return true;
    std::lock_guard<std::mutex> lock(state->lifetime->mutex);
    return state->lifetime->expired;
}

Error expired_dataset_error() {
    return make_error(
        ErrorCode::ReaderExpired,
        "Dataset snapshot expired; retry refresh or open a new Dataset");
}

bool capture_source_snapshot(
        const std::string& path,
        std::unordered_map<std::string, explorgdb::TablxCacheKey>& snapshot) {
    try {
        snapshot.clear();
        std::error_code error;
        std::filesystem::directory_iterator iterator(
            std::filesystem::u8path(path), error);
        if (error) return false;
        for (const auto& entry : iterator) {
            if (!entry.is_regular_file(error)) {
                if (error) return false;
                continue;
            }
            explorgdb::TablxCacheKey identity;
            if (!explorgdb::TablxCache::make_key(
                    entry.path().u8string(), identity)) {
                return false;
            }
            snapshot.emplace(entry.path().filename().u8string(), identity);
        }
        return !error;
    } catch (...) {
        return false;
    }
}

bool source_is_current(
        const std::shared_ptr<detail::DatasetState>& state) noexcept {
    if (!state) return false;
    if (!state->has_source_snapshot) return true;
    try {
        std::unordered_map<std::string, explorgdb::TablxCacheKey> current;
        return capture_source_snapshot(
                   state->source.normalized_uri, current) &&
               current == state->source_snapshot;
    } catch (...) {
        return false;
    }
}

void invalidate_tablx_cache(
        const std::unordered_map<std::string,
                                 explorgdb::TablxCacheKey>& snapshot) {
    constexpr std::string_view extension = ".gdbtablx";
    auto& cache = explorgdb::TablxCache::instance();
    for (const auto& entry : snapshot) {
        if (entry.first.size() >= extension.size() &&
            entry.first.compare(entry.first.size() - extension.size(),
                                extension.size(), extension) == 0) {
            cache.invalidate(entry.second);
        }
    }
}

Error changed_source_error() {
    return make_error(
        ErrorCode::SourceChanged,
        "GDB files changed since this Dataset snapshot; refresh before reading");
}

Result<detail::CursorRegistration> register_cursor(
        const std::shared_ptr<detail::DatasetState>& state) {
    if (!state || !state->lifetime) {
        return make_error(ErrorCode::OpenFailed, "Dataset is closed");
    }
    {
        std::lock_guard<std::mutex> lock(state->lifetime->mutex);
        if (state->lifetime->expired) return expired_dataset_error();
        ++state->lifetime->active_cursors;
    }
    return detail::CursorRegistration(state->lifetime);
}

Result<explorgdb::FastReaderLease> acquire_fast_reader_lease(
        const std::string& source) {
    explorgdb::InProcessGdbCoordinator coordinator;
    auto lease = coordinator.try_acquire_fast_reader(source);
    if (!lease.valid()) {
        return make_error(ErrorCode::SourceBusy,
                          "coordinated Writer is pending or active");
    }
    return std::move(lease);
}

Error validate_public_query(const Query& query,
                            const LayerSchema& schema) {
    if (query.attribute_filter.size() > 64U * 1024U) {
        return make_error(ErrorCode::InvalidRequest,
                          "attribute filter exceeds 64 KiB");
    }
    for (const auto& name : query.projected_fields) {
        const auto found = std::find_if(
            schema.fields.begin(), schema.fields.end(),
            [&name](const FieldDefinition& field) {
                return field.name == name;
            });
        if (found == schema.fields.end()) {
            return make_error(ErrorCode::InvalidRequest,
                              "projected field does not exist: " + name);
        }
    }
    if (query.spatial_filter) {
        const auto& box = *query.spatial_filter;
        if (!std::isfinite(box.xmin) || !std::isfinite(box.ymin) ||
            !std::isfinite(box.xmax) || !std::isfinite(box.ymax) ||
            box.xmin > box.xmax || box.ymin > box.ymax) {
            return make_error(ErrorCode::InvalidRequest,
                              "spatial filter envelope is invalid");
        }
    }
    if (query.order == ResultOrder::FidAscending &&
        query.max_ordered_fid_bytes < sizeof(Fid)) {
        return make_error(ErrorCode::ResultLimitExceeded,
                          "ordered FID budget cannot hold one FID");
    }
    return {};
}

bool fast_query_has_known_capability_gap(const Query& query) {
    std::string upper = query.attribute_filter;
    std::transform(upper.begin(), upper.end(), upper.begin(),
                   [](unsigned char value) {
                       return static_cast<char>(std::toupper(value));
                   });
    return upper.find(" LIKE ") != std::string::npos ||
           upper.find(" IS NULL") != std::string::npos ||
           upper.find(" IS NOT NULL") != std::string::npos;
}

std::uint64_t feature_payload_bytes(const Feature& feature) {
    std::uint64_t bytes = feature.geometry.wkb.capacity() +
                          feature.geometry.srs_wkt.capacity();
    bytes += feature.fields.capacity() * sizeof(Field);
    for (const auto& field : feature.fields) {
        if (!field.value) continue;
        if (const auto* text = std::get_if<std::string>(&*field.value)) {
            bytes += text->capacity();
        } else if (const auto* binary =
                       std::get_if<std::vector<std::uint8_t>>(&*field.value)) {
            bytes += binary->capacity();
        } else if (const auto* date = std::get_if<DateValue>(&*field.value)) {
            bytes += date->iso8601.capacity();
        } else if (const auto* time = std::get_if<TimeValue>(&*field.value)) {
            bytes += time->iso8601.capacity();
        } else if (const auto* datetime =
                       std::get_if<DateTimeValue>(&*field.value)) {
            bytes += datetime->iso8601.capacity();
        }
    }
    return bytes;
}

std::uint64_t feature_bytes(const Feature& feature) {
    const auto payload = feature_payload_bytes(feature);
    return payload > std::numeric_limits<std::uint64_t>::max() -
                         sizeof(Feature)
        ? std::numeric_limits<std::uint64_t>::max()
        : payload + sizeof(Feature);
}

ErrorCode query_error_code(
        explorgdb::QueryStatus status,
        const std::optional<std::chrono::steady_clock::time_point>& deadline) {
    switch (status) {
        case explorgdb::QueryStatus::Unsupported:
            return ErrorCode::Unsupported;
        case explorgdb::QueryStatus::SourceChanged:
            return ErrorCode::SourceChanged;
        case explorgdb::QueryStatus::ResultLimitExceeded:
            return ErrorCode::ResultLimitExceeded;
        case explorgdb::QueryStatus::Cancelled:
            return deadline &&
                           std::chrono::steady_clock::now() >= *deadline
                ? ErrorCode::DeadlineExceeded : ErrorCode::Cancelled;
        default:
            return ErrorCode::ReadFailed;
    }
}

Result<FeatureCursor> open_fast_cursor(
        const std::shared_ptr<detail::LayerState>& state,
        const Query& query,
        detail::CursorRegistration registration) {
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
        state->name, &reader_status);
    if (!layer) return reader_error(reader_status);
    if (!same_fast_field_schema(state->source_fields, layer->fields())) {
        return make_error(
            ErrorCode::SchemaMismatch,
            "Reader field schema differs from the frozen Layer schema");
    }
    if (query.order == ResultOrder::FidAscending &&
        layer->active_feature_count() >
            query.max_ordered_fid_bytes / sizeof(Fid)) {
        return make_error(
            ErrorCode::ResultLimitExceeded,
            "ordered FID candidate set exceeds byte budget");
    }

    explorgdb::QueryRequest request;
    if (const auto error = validate_query(query, *state, request)) {
        return error;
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
    auto cursor = layer->open_cursor(request);
    if (cursor.query_result().status != explorgdb::QueryStatus::Ok) {
        return make_error(
            query_error_code(cursor.query_result().status, query.deadline),
            cursor.query_result().error);
    }
    auto cursor_state = std::make_unique<detail::CursorState>();
    cursor_state->registration.emplace(std::move(registration));
    cursor_state->layer.emplace(std::move(*layer));
    cursor_state->cursor = std::move(cursor);
    cursor_state->layer_state = state;
    cursor_state->report = state->report;
    cursor_state->consistency = state->dataset->consistency;
    cursor_state->fast_lease.emplace(std::move(lease));
    cursor_state->cancel_requested = query.cancel_requested;
    cursor_state->deadline = query.deadline;
    cursor_state->query_report.execution_path =
        cursor_state->cursor.query_result().execution_path;
    cursor_state->query_report.query_preparation_cache_hit =
        cursor_state->cursor.query_result().query_preparation_cache_hit;

    explorgdb::QueryFeature prefetched;
    if (cursor_state->cursor.next(prefetched)) {
        auto feature = map_feature(
            prefetched, *state, *cursor_state->layer);
        if (!feature) return feature.error();
        cursor_state->prefetched = std::move(feature).value();
    } else if (!cursor_state->cursor.error().empty()) {
        return make_error(query_error_code(
                cursor_state->cursor.query_result().status, query.deadline),
            cursor_state->cursor.error());
    }
    return FeatureCursor::make_from(
        impl_access<detail::CursorState>::owned(std::move(cursor_state)));
}

Result<Feature> read_fast_feature_by_fid(
        const std::shared_ptr<detail::LayerState>& state, Fid fid) {
    explorgdb::RowSlot row_slot = 0;
    if (fid <= 0 || !explorgdb::object_id_to_row_slot(
            static_cast<explorgdb::ObjectId>(fid), row_slot)) {
        return make_error(ErrorCode::Unsupported,
                          "FID cannot be mapped to a fast row slot");
    }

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
        state->name, &reader_status);
    if (!layer) return reader_error(reader_status);
    if (!same_fast_field_schema(state->source_fields, layer->fields())) {
        return make_error(
            ErrorCode::SchemaMismatch,
            "Reader field schema differs from the frozen Layer schema");
    }

    explorgdb::QueryRequest request;
    request.kind = explorgdb::QueryKind::ReadByFid;
    request.fid = row_slot;
    auto cursor = layer->open_cursor(request);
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
    return map_feature(source, *state, *layer);
}


}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb
