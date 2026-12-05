// 文件说明：fast-gdb 源码实现。
// 实现职责：承载 FeatureCursor 与 Layer 门面方法及原生扩展。

#include "unified_internal.h"

namespace fast_gdb {
namespace unified {

using namespace unified_detail_impl;

FeatureCursor::FeatureCursor() = default;
FeatureCursor::FeatureCursor(
        impl_access_token, std::shared_ptr<detail::CursorState> state)
    : state_(std::move(state)) {}
FeatureCursor FeatureCursor::make_from(
        unified_detail_impl::impl_access<detail::CursorState> access) {
    return FeatureCursor(impl_access_token{}, std::move(access.state));
}

FeatureCursor::FeatureCursor(FeatureCursor&&) noexcept = default;
FeatureCursor& FeatureCursor::operator=(FeatureCursor&&) noexcept = default;
FeatureCursor::~FeatureCursor() = default;

// 方法实现：具体用途、参数和返回值契约见对应头文件或本文件声明。
// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
Result<std::optional<Feature>> FeatureCursor::next() {
    const auto& state = state_.get();
    if (!state_ || state->closed) return std::optional<Feature>{};
    if (state->deadline &&
        std::chrono::steady_clock::now() >= *state->deadline) {
        state->closed = true;
        return make_error(ErrorCode::DeadlineExceeded,
                          "feature cursor deadline exceeded");
    }
    if (state->cancel_requested && state->cancel_requested()) {
        state->closed = true;
        return make_error(ErrorCode::Cancelled,
                          "feature cursor cancelled");
    }
    if (state->prefetched) {
        auto feature = std::move(state->prefetched);
        state->prefetched.reset();
        ++state->query_report.feature_count;
        state->query_report.materialized_bytes += feature_bytes(*feature);
        return feature;
    }
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
    if (state->gdal_dataset != nullptr) {
        auto result = next_gdal(*state_);
        if (result && result.value()) {
            ++state->query_report.feature_count;
            state->query_report.materialized_bytes +=
                feature_bytes(*result.value());
        }
        if (result && !result.value()) state->closed = true;
        return result;
    }
#endif
    explorgdb::QueryFeature source;
    if (state->cursor.next(source)) {
        auto feature = map_feature(
            source, *state->layer_state, *state->layer);
        if (!feature) return feature.error();
        ++state->query_report.feature_count;
        state->query_report.materialized_bytes +=
            feature_bytes(feature.value());
        return std::optional<Feature>{std::move(feature).value()};
    }
    if (!state->cursor.error().empty()) {
        return make_error(
            query_error_code(state->cursor.query_result().status,
                             state->deadline),
            state->cursor.error());
    }
    state->closed = true;
    return std::optional<Feature>{};
}

const BackendReport& FeatureCursor::backend_report() const noexcept {
    const auto& state = state_.get();
    return state_ ? state->report : kEmptyBackendReport;
}

const ConsistencyReport& FeatureCursor::consistency_report() const noexcept {
    const auto& state = state_.get();
    static const ConsistencyReport empty;
    return state_ ? state->consistency : empty;
}

const QueryReport& FeatureCursor::query_report() const noexcept {
    const auto& state = state_.get();
    static const QueryReport empty;
    return state_ ? state->query_report : empty;
}

void FeatureCursor::close() noexcept {
    const auto& state = state_.get();
    state_.reset();
}

Layer::Layer(impl_access_token, std::shared_ptr<detail::LayerState> state)
    : state_(std::move(state)) {}
Layer Layer::make_from(
        unified_detail_impl::impl_access<detail::LayerState> access) {
    return Layer(impl_access_token{}, std::move(access.state));
}


const LayerSchema& Layer::schema() const noexcept {
    const auto& state = state_.get();
    return state_ && state->schema ? *state->schema : kEmptyLayerSchema;
}

Result<FeatureCursor> Layer::open_cursor(const Query& query) const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Layer is closed");
    if (dataset_expired(state->dataset)) return expired_dataset_error();
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);
    if (!state->schema) {
        return make_error(ErrorCode::SchemaMismatch,
                          "frozen Layer schema is unavailable");
    }
    if (const auto error = validate_public_query(query, *state->schema)) {
        return error;
    }
    auto verify_cursor = [this, &state](Result<FeatureCursor> cursor_result)
            -> Result<FeatureCursor> {
        if (!cursor_result) return cursor_result.error();
        if (!source_is_current(state->dataset)) return changed_layer_error(state_);
        return std::move(cursor_result).value();
    };
    auto registration_result = register_cursor(state->dataset);
    if (!registration_result) return registration_result.error();
    auto registration = std::move(registration_result).value();
    if (state->report.selected == Backend::FastGdb) {
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
        if (fast_query_has_known_capability_gap(query)) {
            if (state->dataset->options.backend ==
                BackendPreference::FastOnly) {
                return make_error(ErrorCode::Unsupported,
                                  "query exceeds fast backend capabilities");
            }
            auto fallback = make_gdal_fallback_state(
                state_, FailureKind::UnsupportedQuery);
            if (!fallback) return fallback.error();
            return verify_cursor(open_gdal_cursor(
                fallback.value(), query, std::move(registration)));
        }
#else
        if (fast_query_has_known_capability_gap(query)) {
            return make_error(ErrorCode::BackendUnavailable,
                              "query fallback requires OpenFileGDB");
        }
#endif
        auto result = open_fast_cursor(
            state_, query, std::move(registration));
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
        if (!result && result.error().code == ErrorCode::SourceBusy &&
            state->dataset->options.backend == BackendPreference::Auto &&
            state->dataset->options.concurrent_read ==
                ConcurrentReadPolicy::GdalUnverified) {
            auto fallback = make_gdal_fallback_state(
                state_, FailureKind::CapabilityGap, true);
            if (!fallback) return fallback.error();
            fallback.value()->dataset->consistency.consistency =
                Consistency::UnverifiedConcurrentRead;
            auto fallback_registration = register_cursor(state->dataset);
            if (!fallback_registration) return fallback_registration.error();
            return verify_cursor(open_gdal_cursor(
                fallback.value(), query,
                std::move(fallback_registration).value()));
        }
        if (!result && result.error().code == ErrorCode::Unsupported &&
            state->dataset->options.backend == BackendPreference::Auto) {
            auto fallback = make_gdal_fallback_state(
                state_, FailureKind::UnsupportedQuery);
            if (!fallback) return fallback.error();
            auto fallback_registration = register_cursor(state->dataset);
            if (!fallback_registration) return fallback_registration.error();
            return verify_cursor(open_gdal_cursor(
                fallback.value(), query,
                std::move(fallback_registration).value()));
        }
#endif
        return verify_cursor(std::move(result));
    }
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
    return verify_cursor(
        open_gdal_cursor(state_, query, std::move(registration)));
#else
    return make_error(ErrorCode::BackendUnavailable,
                      "GDAL adapter is unavailable");
#endif
}

Result<Feature> Layer::read_by_fid(Fid fid) const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Layer is closed");
    if (dataset_expired(state->dataset)) return expired_dataset_error();
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);
    explorgdb::RowSlot row_slot = 0;
    if (fid <= 0 || !explorgdb::object_id_to_row_slot(
            static_cast<explorgdb::ObjectId>(fid), row_slot)) {
        return make_error(ErrorCode::Unsupported,
                          "FID must be a positive 64-bit value");
    }

    auto registration_result = register_cursor(state->dataset);
    if (!registration_result) return registration_result.error();
    auto operation_registration =
        std::move(registration_result).value();
    (void)operation_registration;

#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
    if (state_ &&
        state->report.selected == Backend::GdalOpenFileGDB) {
        auto feature = read_gdal_feature_by_fid(state_, fid);
        if (!feature) return feature.error();
        if (!source_is_current(state->dataset)) return changed_layer_error(state_);
        return std::move(feature).value();
    }
#endif
    auto feature = read_fast_feature_by_fid(state_, fid);
    if (!feature) return feature.error();
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);
    return std::move(feature).value();
}

Result<BoundedBinaryValue> Layer::read_binary_field_by_fid(
        Fid fid, std::string_view field_name, std::uint64_t max_bytes) const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Layer is closed");
    if (dataset_expired(state->dataset)) return expired_dataset_error();
    if (state->report.selected != Backend::FastGdb) {
        return make_error(
            ErrorCode::Unsupported,
            "bounded Binary reads require the FastGdb backend");
    }
    explorgdb::RowSlot row_slot = 0;
    if (fid <= 0 || !explorgdb::object_id_to_row_slot(
            static_cast<explorgdb::ObjectId>(fid), row_slot)) {
        return make_error(ErrorCode::InvalidRequest,
                          "FID cannot be mapped to a fast row slot");
    }
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);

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
    auto native_layer = state->dataset->fast_reader->open_layer(
        state->name, &reader_status);
    if (!native_layer) return reader_error(reader_status);
    if (!same_fast_field_schema(state->source_fields,
                                native_layer->fields())) {
        return make_error(
            ErrorCode::SchemaMismatch,
            "Reader field schema differs from the frozen Layer schema");
    }

    const auto size_limit = static_cast<std::size_t>(std::min<std::uint64_t>(
        max_bytes, std::numeric_limits<std::size_t>::max()));
    const auto value = native_layer->read_binary_field_by_fid(
        row_slot, std::string(field_name),
        size_limit);
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);

    switch (value.status) {
        case explorgdb::BinaryValueReadStatus::Available: {
            BoundedBinaryValue result;
            result.byte_size = value.byte_size;
            result.bytes = value.bytes;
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
            return changed_layer_error(state_);
        case explorgdb::BinaryValueReadStatus::ReadFailed:
            return make_error(ErrorCode::ReadFailed, value.diagnostic);
    }
    return make_error(ErrorCode::ReadFailed,
                      "unknown bounded Binary read status");
}

Result<ReadBatch> Layer::read_all(const Query& query,
                                  ReadAllOptions options) const {
    const auto& state = state_.get();
    auto cursor_result = open_cursor(query);
    if (!cursor_result) return cursor_result.error();
    auto cursor = std::move(cursor_result).value();
    ReadBatch batch;
    batch.backend_report = cursor.backend_report();
    std::uint64_t payload_bytes = 0;
    while (true) {
        auto next = cursor.next();
        if (!next) return next.error();
        if (!next.value()) break;
        const auto bytes = feature_payload_bytes(*next.value());
        std::size_t next_capacity = batch.features.capacity();
        if (batch.features.size() == next_capacity) {
            next_capacity = next_capacity == 0
                ? 1
                : (next_capacity >
                           std::numeric_limits<std::size_t>::max() / 2
                       ? std::numeric_limits<std::size_t>::max()
                       : next_capacity * 2);
        }
        const bool container_overflow =
            next_capacity >
            std::numeric_limits<std::uint64_t>::max() / sizeof(Feature);
        const auto container_bytes = container_overflow
            ? std::numeric_limits<std::uint64_t>::max()
            : static_cast<std::uint64_t>(next_capacity) * sizeof(Feature);
        const bool total_overflow =
            container_overflow ||
            bytes > std::numeric_limits<std::uint64_t>::max() -
                        payload_bytes ||
            container_bytes >
                std::numeric_limits<std::uint64_t>::max() -
                    (payload_bytes + std::min(
                        bytes,
                        std::numeric_limits<std::uint64_t>::max() -
                            payload_bytes));
        const auto projected_bytes = total_overflow
            ? std::numeric_limits<std::uint64_t>::max()
            : payload_bytes + bytes + container_bytes;
        if (!options.unlimited &&
            (bytes > options.max_feature_bytes ||
             batch.features.size() >= options.max_features ||
             projected_bytes > options.max_materialized_bytes)) {
            return make_error(ErrorCode::ResultLimitExceeded,
                              "read_all materialization limit exceeded");
        }
        payload_bytes += bytes;
        batch.features.push_back(std::move(*next.value()));
        batch.materialized_bytes =
            payload_bytes + batch.features.capacity() * sizeof(Feature);
    }
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);
    return batch;
}

const BackendReport& Layer::backend_report() const noexcept {
    const auto& state = state_.get();
    return state_ ? state->report : kEmptyBackendReport;
}

const ConsistencyReport& Layer::consistency_report() const noexcept {
    const auto& state = state_.get();
    static const ConsistencyReport empty;
    return state_ ? state->dataset->consistency : empty;
}

Result<CapabilityReport> Layer::capabilities() const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Layer is closed");
    if (dataset_expired(state->dataset)) return expired_dataset_error();
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);
    CapabilityReport report;
    report.native_extensions =
        state->report.selected == Backend::FastGdb;
    return report;
}

Result<LayerMetadataSnapshot> Layer::metadata() const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Layer is closed");
    if (dataset_expired(state->dataset)) return expired_dataset_error();
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);
    if (state->report.selected == Backend::FastGdb) {
        auto lease = acquire_fast_reader_lease(
            state->dataset->source.normalized_uri);
        if (!lease) return lease.error();
        if (lease.value().generation() !=
            state->dataset->consistency.generation) {
            return make_error(
                ErrorCode::SourceChanged,
                "Dataset generation expired; refresh before reading metadata");
        }
        if (!state->metadata) {
            return make_error(ErrorCode::ReadFailed,
                              "FastGdb layer metadata snapshot is unavailable");
        }
        return *state->metadata;
    }
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
    std::unique_ptr<GDALDataset, decltype(&GDALClose)> dataset(
        open_openfilegdb(
            state->dataset->source.normalized_uri,
            state->dataset->options.include_system_tables),
        GDALClose);
    if (!dataset) {
        return gdal_error(ErrorCode::ReadFailed,
                          "OpenFileGDB metadata open failed");
    }
    OGRLayer* layer = open_gdal_layer_by_path(
        *dataset, state->path, state->name);
    if (layer == nullptr) {
        return gdal_error(ErrorCode::LayerNotFound,
                          "OpenFileGDB metadata Layer open failed");
    }
    auto metadata = public_gdal_layer_metadata(*dataset, *layer, *state_);
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);
    return metadata;
#else
    return make_error(ErrorCode::BackendUnavailable,
                      "GDAL metadata adapter is unavailable");
#endif
}

Result<QueryPlan> Layer::explain(const Query& query) const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Layer is closed");
    if (dataset_expired(state->dataset)) return expired_dataset_error();
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);
    if (!state->schema) {
        return make_error(ErrorCode::SchemaMismatch,
                          "frozen Layer schema is unavailable");
    }
    if (const auto error = validate_public_query(query, *state->schema)) {
        return error;
    }
    QueryPlan plan;
    plan.backend = state->report.selected;
    plan.materializes_fids =
        query.order == ResultOrder::FidAscending;
    plan.fallback_possible_before_publication =
        state->dataset->options.backend == BackendPreference::Auto;
    if (plan.backend == Backend::FastGdb) {
        if (query.spatial_filter && !query.attribute_filter.empty()) {
            plan.execution_path = "fast/spatial_where";
        } else if (query.spatial_filter) {
            plan.execution_path = "fast/spatial_bbox";
        } else if (!query.attribute_filter.empty()) {
            plan.execution_path = "fast/where";
        } else {
            plan.execution_path = "fast/sequential";
        }
    } else {
        plan.execution_path = plan.materializes_fids
            ? "gdal/openfilegdb/fid_ascending"
            : "gdal/openfilegdb/native";
    }
    return plan;
}


}  // namespace unified
}  // namespace fast_gdb
