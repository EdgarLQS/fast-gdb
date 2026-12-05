// 文件说明：fast-gdb 源码实现。
// 实现职责：承载 Dataset 与 Group 门面方法及快照/路由。

#include "unified_internal.h"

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


// 方法实现：具体用途、参数和返回值契约见对应头文件或本文件声明。
// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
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
        state->has_source_snapshot = capture_source_snapshot(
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
        std::unique_ptr<GDALDataset, decltype(&GDALClose)> dataset(
            open_openfilegdb(
                state->source.normalized_uri,
                options.include_system_tables),
            GDALClose);
        if (!dataset) {
            return gdal_error(ErrorCode::OpenFailed,
                              "OpenFileGDB Dataset open failed");
        }
        for (int i = 0; i < dataset->GetLayerCount(); ++i) {
            OGRLayer* layer = dataset->GetLayer(i);
            if (layer != nullptr) state->layer_names.push_back(layer->GetName());
        }
        if (auto error = populate_gdal_groups(
                *state, dataset->GetRootGroup())) {
            return error;
        }
        state->metadata = public_gdal_workspace_metadata(*dataset, *state);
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
    std::unordered_map<std::string, explorgdb::TablxCacheKey> current_snapshot;
    if (capture_source_snapshot(
            state->source.normalized_uri, current_snapshot)) {
        invalidate_tablx_cache(current_snapshot);
    }
    return Dataset::open(
        state->source.normalized_uri, state->options);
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

Result<Layer> Dataset::open_layer(std::string_view name) const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Dataset is closed");
    if (dataset_expired(state_)) return expired_dataset_error();
    if (!source_is_current(state_)) return changed_source_error();
    std::optional<explorgdb::FastReaderLease> metadata_lease;
    if (state->report.selected == Backend::FastGdb) {
        auto lease =
            acquire_fast_reader_lease(state->source.normalized_uri);
        if (!lease) return lease.error();
        metadata_lease.emplace(std::move(lease).value());
        if (metadata_lease->generation() !=
            state->consistency.generation) {
            return make_error(
                ErrorCode::SourceChanged,
                "Dataset generation expired; refresh before opening a Layer");
        }
    }
    std::vector<std::pair<std::string, const std::vector<std::string>*>>
        matches;
    const auto exact = state->paths_by_name.find(std::string(name));
    if (exact != state->paths_by_name.end()) {
        matches.push_back({exact->first, &exact->second});
    } else {
        for (const auto& candidate : state->paths_by_name) {
            if (ascii_equal(candidate.first, name)) {
                matches.push_back({candidate.first, &candidate.second});
            }
        }
    }
    if (matches.empty()) {
        return make_error(ErrorCode::LayerNotFound, "Layer does not exist");
    }
    std::size_t path_count = 0;
    for (const auto& match : matches) path_count += match.second->size();
    if (path_count > 1) {
        return make_error(ErrorCode::AmbiguousLayer, "Layer name is ambiguous");
    }
    const std::string selected_name = matches.front().first;
    const std::string selected_path = matches.front().second->front();
    std::string layer_cache_key = selected_name;
    layer_cache_key.push_back('\0');
    layer_cache_key += selected_path;
    {
        auto& cache = *state->layer_state_cache;
        std::lock_guard<std::mutex> lock(cache.mutex);
        const auto cached = cache.entries.find(layer_cache_key);
        if (cached != cache.entries.end()) {
            cache.lru.splice(cache.lru.end(), cache.lru,
                             cached->second.lru_position);
            if (auto layer_state = cached->second.live_state.lock()) {
                return Layer::make_from(
            unified_detail_impl::impl_access<detail::LayerState>::shared(
                std::move(layer_state)));
            }
            if (cached->second.snapshot) {
                const auto& snapshot = *cached->second.snapshot;
                auto layer_state =
                    std::make_shared<detail::LayerState>();
                layer_state->dataset = state_;
                layer_state->name = snapshot.name;
                layer_state->path = snapshot.path;
                layer_state->schema = snapshot.schema;
                layer_state->source_field_indices =
                    snapshot.source_field_indices;
                layer_state->source_fields = snapshot.source_fields;
                layer_state->metadata = snapshot.metadata;
                layer_state->report = snapshot.report;
                cached->second.live_state = layer_state;
                return Layer::make_from(
            unified_detail_impl::impl_access<detail::LayerState>::shared(
                std::move(layer_state)));
            }
            cache.lru.erase(cached->second.lru_position);
            cache.entries.erase(cached);
        }
    }
    auto layer_state = std::make_shared<detail::LayerState>();
    layer_state->dataset = state_;
    layer_state->name = selected_name;
    layer_state->path = selected_path;
    layer_state->report = state->report;
    if (state->report.selected == Backend::FastGdb) {
        if (!state->fast_reader) {
            return make_error(ErrorCode::OpenFailed,
                              "cached FastGDB Reader snapshot is unavailable");
        }
        explorgdb::ReaderError status;
        auto source_layer = state->fast_reader->open_layer(
            selected_name, &status);
        if (!source_layer) {
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
            if (status.status ==
                    explorgdb::ReaderStatus::FidRangeUnsupported &&
                state->options.backend == BackendPreference::Auto) {
                if (auto error = load_gdal_layer_schema(
                        layer_state,
                        FailureKind::UnsupportedFid)) {
                    return error;
                }
            } else {
                return reader_error(status);
            }
#else
            return reader_error(status);
#endif
        } else {
            layer_state->source_fields = source_layer->fields();
            explorgdb::LayerMetadataSnapshot native_metadata;
            auto schema = freeze_schema(
                *source_layer, layer_state->source_field_indices,
                &native_metadata);
            if (schema) {
                layer_state->schema = std::make_shared<const LayerSchema>(
                    std::move(schema).value());
                layer_state->metadata = public_layer_metadata(
                    native_metadata, layer_state->path);
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
            } else if (state->options.backend ==
                       BackendPreference::Auto) {
                layer_state->source_field_indices.clear();
                if (auto error = load_gdal_layer_schema(
                        layer_state,
                        FailureKind::CapabilityGap)) {
                    return error;
                }
#endif
            } else {
                return schema.error();
            }
        }
    } else {
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
        if (auto error = load_gdal_layer_schema(
                layer_state, FailureKind::None)) {
            return error;
        }
#else
        return make_error(ErrorCode::BackendUnavailable,
                          "GDAL adapter is unavailable");
#endif
    }
    if (!source_is_current(state_)) return changed_source_error();
    if (!layer_state->schema) {
        return make_error(ErrorCode::SchemaMismatch,
                          "frozen Layer schema is unavailable");
    }
    auto snapshot = std::make_shared<detail::LayerStateSnapshot>();
    snapshot->name = layer_state->name;
    snapshot->path = layer_state->path;
    snapshot->schema = layer_state->schema;
    snapshot->source_field_indices = layer_state->source_field_indices;
    snapshot->source_fields = layer_state->source_fields;
    snapshot->metadata = layer_state->metadata;
    snapshot->report = layer_state->report;
    {
        auto& cache = *state->layer_state_cache;
        std::lock_guard<std::mutex> lock(cache.mutex);
        const auto existing = cache.entries.find(layer_cache_key);
        if (existing != cache.entries.end()) {
            if (auto live_state = existing->second.live_state.lock()) {
                cache.lru.splice(cache.lru.end(), cache.lru,
                                 existing->second.lru_position);
                return Layer::make_from(
            unified_detail_impl::impl_access<detail::LayerState>::shared(
                std::move(live_state)));
            }
            cache.lru.erase(existing->second.lru_position);
            cache.entries.erase(existing);
        }
        cache.lru.push_back(layer_cache_key);
        auto lru_position = std::prev(cache.lru.end());
        cache.entries.emplace(
            layer_cache_key,
            detail::LayerStateCacheEntry{
                layer_state, std::move(snapshot), lru_position});
        while (cache.entries.size() >
               detail::kLayerStateSnapshotCacheCapacity) {
            const auto oldest = cache.lru.begin();
            cache.entries.erase(*oldest);
            cache.lru.erase(oldest);
        }
    }
    return Layer::make_from(
            unified_detail_impl::impl_access<detail::LayerState>::shared(
                std::move(layer_state)));
}

Result<Layer> Dataset::open_layer_by_path(std::string_view path) const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Dataset is closed");
    if (dataset_expired(state_)) return expired_dataset_error();
    if (!source_is_current(state_)) return changed_source_error();
    if (!valid_canonical_path(path)) {
        return make_error(ErrorCode::InvalidUri, "invalid canonical layer path");
    }
    const std::string canonical(path);
    std::vector<std::pair<std::string, std::string>> matches;
    for (const auto& named_paths : state->paths_by_name) {
        for (const auto& candidate : named_paths.second) {
            if (candidate == canonical) {
                matches.push_back({named_paths.first, candidate});
            }
        }
    }
    if (matches.empty()) {
        for (const auto& named_paths : state->paths_by_name) {
            for (const auto& candidate : named_paths.second) {
                if (ascii_equal(candidate, canonical)) {
                    matches.push_back({named_paths.first, candidate});
                }
            }
        }
    }
    if (matches.empty()) {
        return make_error(ErrorCode::LayerNotFound,
                          "Layer path does not exist");
    }
    if (matches.size() > 1) {
        return make_error(ErrorCode::AmbiguousLayer,
                          "Layer path is ambiguous");
    }
    const auto& name = matches.front().first;
    const auto& selected_path = matches.front().second;
    auto selected = std::make_shared<detail::DatasetState>(*state_);
    selected->paths_by_name[name] = {selected_path};
    const auto original = state->paths_by_name.find(name);
    if (state->report.selected == Backend::FastGdb &&
        original != state->paths_by_name.end() &&
        original->second.size() > 1) {
        if (state->options.backend == BackendPreference::FastOnly) {
            return make_error(
                ErrorCode::Unsupported,
                "duplicate layer names require OpenFileGDB path resolution");
        }
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
        selected->report.selected = Backend::GdalOpenFileGDB;
        selected->report.reason = RouteReason::FastCapabilityGap;
        selected->report.fallback_reason = FailureKind::CapabilityGap;
#else
        return make_error(
            ErrorCode::BackendUnavailable,
            "duplicate layer names require OpenFileGDB path resolution");
#endif
    }
    return Dataset::make_from(
        unified_detail_impl::impl_access<detail::DatasetState>::shared(
            std::move(selected))).open_layer(name);
}

Result<Group> Dataset::root_group() const {
    const auto& state = state_.get();
    if (!state_) return make_error(ErrorCode::OpenFailed, "Dataset is closed");
    if (dataset_expired(state_)) return expired_dataset_error();
    if (!source_is_current(state_)) return changed_source_error();
    auto group = std::make_shared<detail::GroupState>();
    group->dataset = state_;
    group->path = "/";
    group->layers = state->layers_by_group["/"];
    for (const auto& candidate : state->groups) {
        if (parent_path(candidate.path) == "/") {
            group->groups.push_back(candidate);
        }
    }
    return Group::make_from(
        unified_detail_impl::impl_access<detail::GroupState>::shared(
            std::move(group)));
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
    auto child = std::make_shared<detail::GroupState>();
    child->dataset = state->dataset;
    child->path = found->path;
    child->layers = state->dataset->layers_by_group[found->path];
    for (const auto& candidate : state->dataset->groups) {
        if (parent_path(candidate.path) == found->path) {
            child->groups.push_back(candidate);
        }
    }
    return Group::make_from(
        unified_detail_impl::impl_access<detail::GroupState>::shared(
            std::move(child)));
}

}  // namespace unified
}  // namespace fast_gdb
