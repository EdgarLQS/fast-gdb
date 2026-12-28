// 公开游标与图层操作。校验参数、复核源快照并计量交付给调用方的结果。

#include "unified_internal.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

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

Result<std::optional<Feature>> FeatureCursor::next() {
    if (!state_ || state_->closed) return std::optional<Feature>{};
    if (state_->deadline &&
        std::chrono::steady_clock::now() >= *state_->deadline) {
        state_->closed = true;
        return make_error(ErrorCode::DeadlineExceeded,
                          "feature cursor deadline exceeded");
    }
    if (state_->cancel_requested && state_->cancel_requested()) {
        state_->closed = true;
        return make_error(ErrorCode::Cancelled, "feature cursor cancelled");
    }

    // 预取的首条和后续行在同一处计数，后端预取本身不计入已交付的结果。
    auto result = state_->prefetched
        ? Result<std::optional<Feature>>(
              std::exchange(state_->prefetched, std::nullopt))
        : state_->read_next();
    if (!result) return result.error();
    if (!result.value()) {
        state_->closed = true;
    } else {
        ++state_->query_report.feature_count;
        state_->query_report.materialized_bytes += feature_bytes(*result.value());
    }
    return result;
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

const std::string& FeatureCursor::spatial_where_details() const noexcept {
    static const std::string empty;
    return state_ ? state_->spatial_where_details : empty;
}

void FeatureCursor::close() noexcept {
    state_.reset();
}

Layer::Layer(impl_access_token, std::shared_ptr<detail::LayerState> state)
    : state_(std::move(state)) {}
Layer Layer::make_from(
        unified_detail_impl::impl_access<detail::LayerState> access) {
    return Layer(impl_access_token{}, std::move(access.state));
}

const LayerSchema& Layer::schema() const noexcept {
    return state_ ? state_->snapshot->schema : kEmptyLayerSchema;
}

Result<FeatureCursor> Layer::open_cursor(const Query& query) const {
    return open_cursor_with_options(query, {});
}

Result<FeatureCursor> Layer::open_cursor_with_options(
        const Query& query, const SpatialWhereOptionsV1& hints) const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Layer is closed");
    if (dataset_expired(state->dataset)) return expired_dataset_error();
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);
    if (const auto error = validate_public_query(query, schema())) {
        return error;
    }
    auto result = open_cursor_for_state(state_, query, hints);
    if (!result) return result.error();
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);
    return std::move(result).value();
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

    auto registration = register_cursor(state->dataset);
    if (!registration) return registration.error();

    auto feature = read_feature_for_state(state_, fid);
    if (!feature) return feature.error();
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);
    return std::move(feature).value();
}

Result<BoundedBinaryValue> Layer::read_binary_field_by_fid(
        Fid fid, std::string_view field_name, std::uint64_t max_bytes) const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Layer is closed");
    if (dataset_expired(state->dataset)) return expired_dataset_error();
    if (state->snapshot->report.selected != Backend::FastGdb) {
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

    auto registration = register_cursor(state->dataset);
    if (!registration) return registration.error();
    return read_fast_binary_field_by_fid(state_, row_slot, field_name, max_bytes);
}

Result<ReadBatch> Layer::read_all(const Query& query,
                                  ReadAllOptions options) const {
    return read_all_with_options(query, {}, options);
}

Result<ReadBatch> Layer::read_all_with_options(
        const Query& query, const SpatialWhereOptionsV1& hints, ReadAllOptions options) const {
    const auto& state = state_.get();
    auto cursor_result = open_cursor_with_options(query, hints);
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
        // Keep growth predictable on platforms with different vector growth factors.
        if (next_capacity > batch.features.capacity()) {
            batch.features.reserve(next_capacity);
            if (!options.unlimited && batch.features.capacity() >
                (options.max_materialized_bytes - payload_bytes - bytes) / sizeof(Feature)) {
                return make_error(ErrorCode::ResultLimitExceeded,
                                  "allocated feature capacity exceeds read_all budget");
            }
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
    return state_ ? state_->snapshot->report : kEmptyBackendReport;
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
        state->snapshot->report.selected == Backend::FastGdb;
    return report;
}

Result<LayerMetadataSnapshot> Layer::metadata() const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Layer is closed");
    if (dataset_expired(state->dataset)) return expired_dataset_error();
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);
    if (state->snapshot->report.selected == Backend::FastGdb) {
        auto lease = acquire_fast_reader_lease(
            state->dataset->source.normalized_uri);
        if (!lease) return lease.error();
        if (lease.value().generation() !=
            state->dataset->consistency.generation) {
            return make_error(
                ErrorCode::SourceChanged,
                "Dataset generation expired; refresh before reading metadata");
        }
        if (!state->snapshot->metadata) {
            return make_error(ErrorCode::ReadFailed,
                              "FastGdb layer metadata snapshot is unavailable");
        }
        return *state->snapshot->metadata;
    }
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
    auto metadata = read_gdal_layer_metadata(*state_);
    if (!metadata) return metadata.error();
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);
    return metadata;
#else
    return make_error(ErrorCode::BackendUnavailable,
                      "GDAL metadata adapter is unavailable");
#endif
}

Result<SpatialWherePlanV1> Layer::explain_with_options(
        const Query& query, const SpatialWhereOptionsV1& hints) const {
    auto plan = explain(query);
    if (!plan) return plan.error();
    const bool native_auto = hints.auto_order && plan.value().backend == Backend::FastGdb &&
                             query.spatial_filter && !query.attribute_filter.empty();
    return SpatialWherePlanV1{std::move(plan).value(), native_auto};
}

Result<QueryPlan> Layer::explain(const Query& query) const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Layer is closed");
    if (dataset_expired(state->dataset)) return expired_dataset_error();
    if (!source_is_current(state->dataset)) return changed_layer_error(state_);
    if (const auto error = validate_public_query(query, schema())) {
        return error;
    }
    return plan_query(*state, query);
}

}  // namespace unified
}  // namespace fast_gdb
