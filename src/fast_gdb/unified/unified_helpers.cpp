// 源快照、读取租约、错误映射、公开查询校验与结果计量。

#include "unified_internal.h"
#include "gdb_tablx_cache.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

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
        explorgdb::SourceSnapshot& snapshot) {
    return explorgdb::capture_source_snapshot(path, snapshot);
}

bool source_is_current(
        const std::shared_ptr<detail::DatasetState>& state) noexcept {
    if (!state) return false;
    if (!state->has_source_snapshot) return true;
    try {
        return explorgdb::source_snapshot_is_current(
            state->source.normalized_uri, state->source_snapshot);
    } catch (...) {
        return false;
    }
}

void invalidate_tablx_cache(const explorgdb::SourceSnapshot& snapshot) {
    constexpr std::string_view extension = ".gdbtablx";
    auto& cache = explorgdb::TablxCache::instance();
    for (const auto& entry : snapshot) {
        if (entry.first.size() >= extension.size() &&
            entry.first.compare(entry.first.size() - extension.size(),
                                extension.size(), extension) == 0) {
            cache.invalidate(explorgdb::TablxCacheKey{entry.second});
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
    return lease;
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
    bytes += feature.geometry.source_payload.capacity();
    bytes += feature.geometry.diagnostic.capacity();
    if (feature.geometry.multipatch) {
        const auto& patch = *feature.geometry.multipatch;
        bytes += patch.vertices.capacity() * sizeof(MultiPatchVertex);
        bytes += patch.parts.capacity() * sizeof(MultiPatchPart);
        bytes += patch.ring_groups.capacity() * sizeof(MultiPatchRingGroup);
        for (const auto& group : patch.ring_groups) {
            bytes += group.part_indices.capacity() * sizeof(std::size_t);
        }
    }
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

Error reader_error(const explorgdb::ReaderError& error) {
    switch (error.status) {
        case explorgdb::ReaderStatus::SourceNotFound:
            return make_error(ErrorCode::SourceNotFound, error.message);
        case explorgdb::ReaderStatus::LayerNotFound:
            return make_error(ErrorCode::LayerNotFound, error.message);
        case explorgdb::ReaderStatus::SourceChanged:
            return make_error(ErrorCode::SourceChanged, error.message);
        case explorgdb::ReaderStatus::FidRangeUnsupported:
            return make_error(ErrorCode::Unsupported, error.message);
        default:
            return make_error(ErrorCode::OpenFailed, error.message);
    }
}

Error changed_layer_error(
        const std::shared_ptr<detail::LayerState>& state) {
    if (!state || state->snapshot->report.selected != Backend::FastGdb) {
        return changed_source_error();
    }
    // 已确认快照失效。仅当能够复核字段时，才把错误细化为 SchemaMismatch。
    // 文件已删除或损坏时，重新打开失败不能覆盖原来的 SourceChanged。
    auto lease = acquire_fast_reader_lease(state->dataset->source.normalized_uri);
    if (!lease) return changed_source_error();
    explorgdb::ReaderError status;
    auto reader = explorgdb::Reader::open(
        state->dataset->source.normalized_uri, {}, &status);
    if (!reader) return changed_source_error();
    auto layer = reader->open_layer(state->snapshot->name, &status);
    if (!layer) return changed_source_error();
    if (!same_fast_field_schema(state->snapshot->source_fields, layer->fields())) {
        return make_error(
            ErrorCode::SchemaMismatch,
            "Reader field schema differs from the frozen Layer schema");
    }
    return changed_source_error();
}

}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb
