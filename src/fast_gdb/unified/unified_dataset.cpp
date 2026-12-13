// 文件说明：fast-gdb 源码实现。
// 实现职责：承载 Dataset 与 Group 门面方法及快照/路由。

#include "unified_internal.h"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace fast_gdb {
namespace unified {

using namespace unified_detail_impl;

Dataset::Dataset(impl_access_token,
                  std::shared_ptr<detail::DatasetState> state)
    : state_(std::move(state)) {}
Dataset Dataset::make_from(
        unified_detail_impl::impl_access<detail::DatasetState> access) {
    return Dataset(impl_access_token{}, std::move(access.state));
}

Result<Dataset> Dataset::open(std::string uri, OpenOptions options) {
    Source source;
    if (auto error = parse_source(uri, source)) return error;
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
    constexpr bool gdal_available = true;
#else
    constexpr bool gdal_available = false;
#endif
    const auto routed = route(
        {source, options.backend, true, FailureKind::None, gdal_available});
    if (!routed) return routed.error;
    std::optional<explorgdb::FastReaderLease> metadata_lease;
    if (routed.report.selected == Backend::FastGdb) {
        auto lease = acquire_fast_reader_lease(source.normalized_uri);
        if (!lease) return lease.error();
        metadata_lease.emplace(std::move(lease).value());
    }
    auto state = std::make_shared<detail::DatasetState>();
    state->source = std::move(source);
    state->options = options;
    state->report = routed.report;
    if (state->source.kind == SourceKind::LocalFileGdb) {
        std::error_code directory_error;
        if (!std::filesystem::is_directory(
                std::filesystem::u8path(state->source.normalized_uri),
                directory_error)) {
            return make_error(
                ErrorCode::SourceNotFound,
                "FileGDB directory does not exist or is inaccessible");
        }
        state->has_source_snapshot = unified_detail_impl::capture_source_snapshot(
            state->source.normalized_uri, state->source_snapshot);
        if (!state->has_source_snapshot) {
            return make_error(
                ErrorCode::OpenFailed,
                "failed to capture the initial GDB file identity snapshot");
        }
    }
    if (metadata_lease) {
        state->consistency.generation = metadata_lease->generation();
    }
    state->consistency.consistency =
        state->source.kind == SourceKind::LocalFileGdb
            ? Consistency::LocalSnapshot
            : (options.remote_source ==
                       RemoteSourcePolicy::ImmutablePrefixRequired
                   ? Consistency::ImmutablePrefixAssumed
                   : Consistency::RemoteUnverified);
    if (routed.report.selected == Backend::FastGdb) {
        explorgdb::ReaderError status;
        auto reader = explorgdb::Reader::open(
            state->source.normalized_uri, {}, &status);
        if (!reader) return reader_error(status);
        state->fast_reader = std::make_shared<explorgdb::Reader>(
            std::move(*reader));
        state->layer_names = state->fast_reader->layer_names();
    } else {
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
        if (auto error = load_gdal_dataset(*state)) return error;
#else
        return make_error(ErrorCode::BackendUnavailable,
                          "GDAL adapter is unavailable");
#endif
    }
    if (!options.include_system_tables) {
        state->layer_names.erase(
            std::remove_if(state->layer_names.begin(),
                           state->layer_names.end(),
                           is_system_layer),
            state->layer_names.end());
    }
    if (routed.report.selected == Backend::FastGdb) {
        if (!state->fast_reader) {
            return make_error(ErrorCode::OpenFailed,
                              "FastGDB Reader snapshot is unavailable");
        }
        if (auto error = populate_fast_groups(*state, *state->fast_reader)) {
            return error;
        }
        if (!state->fast_reader->source_is_current()) {
            return make_error(
                ErrorCode::SourceChanged,
                "GDB source changed while building Dataset metadata");
        }
    } else if (state->paths_by_name.empty()) {
        for (const auto& name : state->layer_names) {
            index_group_layer(*state, name, "/" + name);
        }
    }
    if (!source_is_current(state)) return changed_source_error();
    return Dataset::make_from(
        unified_detail_impl::impl_access<detail::DatasetState>::shared(
            std::move(state)));
}

Result<Dataset> Dataset::refresh() const {
    const auto& state = state_.get();
    if (!state_ || !state->lifetime) {
        return make_error(ErrorCode::OpenFailed, "Dataset is closed");
    }
    {
        std::lock_guard<std::mutex> lock(state->lifetime->mutex);
        if (state->lifetime->active_cursors != 0) {
            return make_error(
                ErrorCode::SourceBusy,
                "Dataset refresh is blocked while a feature cursor is active");
        }
        state->lifetime->expired = true;
    }
    // Invalidate old and current source identities without evicting other GDBs.
    invalidate_tablx_cache(state->source_snapshot);
    explorgdb::SourceSnapshot current_snapshot;
    if (unified_detail_impl::capture_source_snapshot(
            state->source.normalized_uri, current_snapshot)) {
        invalidate_tablx_cache(current_snapshot);
    }
    auto fresh = Dataset::open(state->source.normalized_uri, state->options);
    if (!fresh) {
        auto error = fresh.error();
        error.message += " (old handles expired; retry refresh or reopen the Dataset)";
        return error;
    }
    return fresh;
}

Result<std::vector<std::string>> Dataset::layer_names() const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Dataset is closed");
    if (dataset_expired(state_)) return expired_dataset_error();
    if (!source_is_current(state_)) return changed_source_error();
    return state->layer_names;
}

Result<WorkspaceMetadataSnapshot> Dataset::metadata() const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Dataset is closed");
    if (dataset_expired(state_)) return expired_dataset_error();
    if (!source_is_current(state_)) return changed_source_error();
    if (state->report.selected == Backend::FastGdb) {
        auto lease = acquire_fast_reader_lease(
            state->source.normalized_uri);
        if (!lease) return lease.error();
        if (lease.value().generation() != state->consistency.generation) {
            return make_error(
                ErrorCode::SourceChanged,
                "Dataset generation expired; refresh before reading metadata");
        }
    }
    return state->metadata;
}

CatalogObjectLookupResult Dataset::catalog_object_by_uuid(
        std::string_view uuid) const {
    const auto& state = state_.get();
    CatalogObjectLookupResult result;
    if (!state_) {
        result.status = CatalogObjectLookupStatus::Unavailable;
        result.diagnostic = "Dataset is closed";
        return result;
    }
    if (dataset_expired(state_)) {
        result.status = CatalogObjectLookupStatus::SourceChanged;
        result.diagnostic = "Dataset generation expired; reopen after refresh";
        return result;
    }
    if (!source_is_current(state_)) {
        result.status = CatalogObjectLookupStatus::SourceChanged;
        result.diagnostic = "GDB source changed; reopen the Dataset";
        return result;
    }
    if (state->report.selected != Backend::FastGdb) {
        result.status = CatalogObjectLookupStatus::Unsupported;
        result.diagnostic =
            "catalog object attributes and raw definitions require the FastGdb backend";
        return result;
    }

    auto lease_result = acquire_fast_reader_lease(
        state->source.normalized_uri);
    if (!lease_result) {
        result.status = lease_result.error().code == ErrorCode::SourceBusy
            ? CatalogObjectLookupStatus::SourceBusy
            : CatalogObjectLookupStatus::SourceChanged;
        result.diagnostic = lease_result.error().message;
        return result;
    }
    auto lease = std::move(lease_result).value();
    if (lease.generation() != state->consistency.generation) {
        result.status = CatalogObjectLookupStatus::SourceChanged;
        result.diagnostic =
            "Dataset generation expired; reopen before reading catalog metadata";
        return result;
    }

    if (!state->fast_reader) {
        result.status = CatalogObjectLookupStatus::Unavailable;
        result.diagnostic = "cached FastGDB Reader snapshot is unavailable";
        return result;
    }
    auto source_result = state->fast_reader->read_catalog_object_by_uuid(
        std::string(uuid));
    result.status = catalog_object_status(source_result.status);
    result.diagnostic = std::move(source_result.diagnostic);
    result.integrity_issues.reserve(source_result.integrity_issues.size());
    for (const auto& issue : source_result.integrity_issues) {
        result.integrity_issues.push_back(
            public_catalog_integrity_issue(issue));
    }
    if (source_result.object) {
        result.object = public_catalog_object(*source_result.object);
    }
    if (!source_is_current(state_)) {
        result.status = CatalogObjectLookupStatus::SourceChanged;
        result.object.reset();
        result.diagnostic = "GDB source changed while reading catalog metadata";
    }
    return result;
}

namespace {

enum class LayerLookup { Name, Path };

Result<Layer> open_layer_impl(const std::shared_ptr<detail::DatasetState>& state,
                              std::string_view key, LayerLookup lookup) {
    if (!state) return make_error(ErrorCode::OpenFailed, "Dataset is closed");
    if (dataset_expired(state)) return expired_dataset_error();
    if (!source_is_current(state)) return changed_source_error();

    std::optional<explorgdb::FastReaderLease> metadata_lease;
    if (state->report.selected == Backend::FastGdb) {
        auto lease = acquire_fast_reader_lease(state->source.normalized_uri);
        if (!lease) return lease.error();
        metadata_lease.emplace(std::move(lease).value());
        if (metadata_lease->generation() != state->consistency.generation) {
            return make_error(
                ErrorCode::SourceChanged,
                "Dataset generation expired; refresh before opening a Layer");
        }
    }

    auto info = lookup == LayerLookup::Name
        ? resolve_layer_name(*state, key) : resolve_layer_path(*state, key);
    if (!info) return info.error();
    const auto& selected = info.value();
    const auto cache_key = selected.name + '\0' + selected.path;
    auto& cache = state->layer_state_cache;
    auto snapshot = cache.find(cache_key);
    if (!snapshot) {
        // 在锁外读取文件。仅将经过源复核的完整快照交给缓存。
        auto candidate = std::make_shared<detail::LayerStateSnapshot>();
        candidate->name = selected.name;
        candidate->path = selected.path;
        candidate->report = state->report;
        if (auto error = load_layer_schema(*state, *candidate)) return error;
        if (!source_is_current(state)) return changed_source_error();
        snapshot = cache.publish(cache_key, std::move(candidate));
    }
    return Layer::make_from(impl_access<detail::LayerState>::shared(
        std::make_shared<detail::LayerState>(state, std::move(snapshot))));
}

Group make_group(const std::shared_ptr<detail::DatasetState>& dataset,
                 const std::string& path) {
    auto group = std::make_shared<detail::GroupState>();
    group->dataset = dataset;
    group->path = path;
    const auto layers = dataset->layers_by_group.find(path);
    if (layers != dataset->layers_by_group.end()) group->layers = layers->second;
    for (const auto& candidate : dataset->groups) {
        if (parent_path(candidate.path) == path) {
            group->groups.push_back(candidate);
        }
    }
    return Group::make_from(impl_access<detail::GroupState>::shared(
        std::move(group)));
}

}  // namespace

Result<Layer> Dataset::open_layer(std::string_view name) const {
    return open_layer_impl(state_, name, LayerLookup::Name);
}

Result<Layer> Dataset::open_layer_by_path(std::string_view path) const {
    return open_layer_impl(state_, path, LayerLookup::Path);
}

Result<Group> Dataset::root_group() const {
    if (!state_) return make_error(ErrorCode::OpenFailed, "Dataset is closed");
    if (dataset_expired(state_)) return expired_dataset_error();
    if (!source_is_current(state_)) return changed_source_error();
    return make_group(state_, "/");
}

const BackendReport& Dataset::backend_report() const noexcept {
    const auto& state = state_.get();
    return state_ ? state->report : kEmptyBackendReport;
}

const ConsistencyReport& Dataset::consistency_report() const noexcept {
    const auto& state = state_.get();
    static const ConsistencyReport empty;
    return state_ ? state->consistency : empty;
}

Group::Group(impl_access_token, std::shared_ptr<detail::GroupState> state)
    : state_(std::move(state)) {}
Group Group::make_from(
        unified_detail_impl::impl_access<detail::GroupState> access) {
    return Group(impl_access_token{}, std::move(access.state));
}

Result<std::vector<GroupInfo>> Group::groups() const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Group is closed");
    if (dataset_expired(state->dataset)) return expired_dataset_error();
    if (!source_is_current(state->dataset)) return changed_source_error();
    return state->groups;
}

Result<std::vector<LayerInfo>> Group::layers() const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Group is closed");
    if (dataset_expired(state->dataset)) return expired_dataset_error();
    if (!source_is_current(state->dataset)) return changed_source_error();
    return state->layers;
}

Result<Group> Group::open_group(std::string_view name) const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Group is closed");
    if (dataset_expired(state->dataset)) return expired_dataset_error();
    if (!source_is_current(state->dataset)) return changed_source_error();
    const GroupInfo* found = nullptr;
    const auto exact = std::find_if(
        state->groups.begin(), state->groups.end(),
        [name](const GroupInfo& group) {
            return group.name == name;
        });
    if (exact != state->groups.end()) {
        found = &*exact;
    } else {
        for (const auto& group : state->groups) {
            if (!ascii_equal(group.name, name)) continue;
            if (found != nullptr) {
                return make_error(
                    ErrorCode::AmbiguousLayer,
                    "Group name is ambiguous under ASCII case folding");
            }
            found = &group;
        }
    }
    if (found == nullptr) {
        return make_error(ErrorCode::LayerNotFound, "Group does not exist");
    }
    return make_group(state->dataset, found->path);
}

}  // namespace unified
}  // namespace fast_gdb
