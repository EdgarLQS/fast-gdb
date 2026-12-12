// 决定游标后端，在首次交付前完成预取和回退。保留同一次 Dataset 注册。

#include "unified_internal.h"

#include <memory>
#include <utility>

namespace fast_gdb {
namespace unified {
namespace unified_detail_impl {

namespace {

CursorResult prefetch(CursorResult opened) {
    if (!opened) return opened.error();
    auto& cursor = *opened.value();
    auto first = cursor.read_next();
    if (!first) return first.error();
    cursor.prefetched = std::move(first).value();
    cursor.closed = !cursor.prefetched;
    return opened;
}

CursorResult select_cursor(const std::shared_ptr<detail::LayerState>& state,
                           const Query& query) {
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
    if (state->snapshot->report.selected == Backend::GdalOpenFileGDB) {
        return prefetch(open_gdal_cursor(state, query, GdalCursorMode::Direct));
    }
    const auto& options = state->dataset->options;
    if (fast_query_has_known_capability_gap(query)) {
        if (options.backend == BackendPreference::FastOnly) {
            return make_error(ErrorCode::Unsupported,
                              "query exceeds fast backend capabilities");
        }
        return prefetch(open_gdal_cursor(
            state, query, GdalCursorMode::QueryFallback));
    }

    auto fast = prefetch(open_fast_cursor(state, query));
    if (fast || options.backend != BackendPreference::Auto) return fast;
    if (fast.error().code == ErrorCode::Unsupported) {
        return prefetch(open_gdal_cursor(
            state, query, GdalCursorMode::QueryFallback));
    }
    if (fast.error().code == ErrorCode::SourceBusy &&
        options.concurrent_read == ConcurrentReadPolicy::GdalUnverified) {
        return prefetch(open_gdal_cursor(
            state, query, GdalCursorMode::UnverifiedConcurrentRead));
    }
    return fast.error();
#else
    if (state->snapshot->report.selected != Backend::FastGdb) {
        return make_error(ErrorCode::BackendUnavailable,
                          "GDAL adapter is unavailable");
    }
    if (fast_query_has_known_capability_gap(query)) {
        return make_error(ErrorCode::BackendUnavailable,
                          "query fallback requires OpenFileGDB");
    }
    return prefetch(open_fast_cursor(state, query));
#endif
}

}  // namespace

Result<FeatureCursor> open_cursor_for_state(
        const std::shared_ptr<detail::LayerState>& state, const Query& query) {
    // 在尝试原生后端和回退之间也要阻止 refresh()，失败则由局部对象解除注册。
    auto registration = register_cursor(state->dataset);
    if (!registration) return registration.error();
    auto selected = select_cursor(state, query);
    if (!selected) return selected.error();
    auto cursor = std::move(selected).value();
    cursor->registration.emplace(std::move(registration).value());
    return FeatureCursor::make_from(
        impl_access<detail::CursorState>::shared(std::move(cursor)));
}

Result<Feature> read_feature_for_state(
        const std::shared_ptr<detail::LayerState>& state, Fid fid) {
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
    if (state->snapshot->report.selected == Backend::GdalOpenFileGDB) {
        return read_gdal_feature_by_fid(state, fid);
    }
#endif
    return read_fast_feature_by_fid(state, fid);
}

Error load_layer_schema(const detail::DatasetState& dataset,
                        detail::LayerStateSnapshot& layer) {
    if (dataset.report.selected == Backend::GdalOpenFileGDB) {
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
        return load_gdal_layer_schema(dataset, layer, FailureKind::None);
#else
        return make_error(ErrorCode::BackendUnavailable,
                          "GDAL adapter is unavailable");
#endif
    }

    // 按名称打开已拒绝重名。只有按路径打开才可能需要由 GDAL 消歧。
    const auto names = dataset.paths_by_name.find(layer.name);
    if (names != dataset.paths_by_name.end() && names->second.size() > 1) {
        if (dataset.options.backend == BackendPreference::FastOnly) {
            return make_error(
                ErrorCode::Unsupported,
                "duplicate layer names require OpenFileGDB path resolution");
        }
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
        return load_gdal_layer_schema(dataset, layer, FailureKind::CapabilityGap);
#else
        return make_error(
            ErrorCode::BackendUnavailable,
            "duplicate layer names require OpenFileGDB path resolution");
#endif
    }
    if (!dataset.fast_reader) {
        return make_error(ErrorCode::OpenFailed,
                          "cached FastGDB Reader snapshot is unavailable");
    }
    explorgdb::ReaderError status;
    auto source = dataset.fast_reader->open_layer(layer.name, &status);
    if (!source) {
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
        if (status.status == explorgdb::ReaderStatus::FidRangeUnsupported &&
            dataset.options.backend == BackendPreference::Auto) {
            return load_gdal_layer_schema(
                dataset, layer, FailureKind::UnsupportedFid);
        }
#endif
        return reader_error(status);
    }
    explorgdb::LayerMetadataSnapshot metadata;
    auto schema = freeze_schema(*source, layer.source_field_indices, metadata);
    if (!schema) {
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
        if (dataset.options.backend == BackendPreference::Auto &&
            schema.error().code != ErrorCode::SourceChanged) {
            layer.source_field_indices.clear();
            return load_gdal_layer_schema(
                dataset, layer, FailureKind::CapabilityGap);
        }
#endif
        return schema.error();
    }
    layer.source_fields = source->fields();
    layer.schema = std::move(schema).value();
    layer.metadata = public_layer_metadata(metadata, layer.path);
    return {};
}

}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb
