// 文件说明：fast-gdb 源码实现。
// 实现职责：统一后端选择与回退。Facade 不再内含 fast/GDAL 分支，所有游标
// 打开的后端决策集中在此，便于把 native / GDAL 收敛到同一选择点（P3）。

#include "unified_internal.h"

namespace fast_gdb {
namespace unified {

using namespace unified_detail_impl;

namespace {

namespace detail = ::fast_gdb::unified::detail;

}  // namespace

namespace unified_detail_impl {

Result<FeatureCursor> open_cursor_for_state(
        const std::shared_ptr<detail::LayerState>& state,
        const Query& query,
        detail::CursorRegistration registration) {
    if (state->report.selected != Backend::FastGdb) {
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
        return open_gdal_cursor(state, query, std::move(registration));
#else
        (void)registration;
        return make_error(ErrorCode::BackendUnavailable,
                          "GDAL adapter is unavailable");
#endif
    }

    // Fast-only semantics: capability gaps are rejected, not routed.
    if (fast_query_has_known_capability_gap(query)) {
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
        if (state->dataset->options.backend ==
            BackendPreference::FastOnly) {
            return make_error(ErrorCode::Unsupported,
                              "query exceeds fast backend capabilities");
        }
        auto fallback = make_gdal_fallback_state(
            state, FailureKind::UnsupportedQuery);
        if (!fallback) return fallback.error();
        return open_gdal_cursor(
            fallback.value(), query, std::move(registration));
#else
        return make_error(ErrorCode::BackendUnavailable,
                          "query fallback requires OpenFileGDB");
#endif
    }

    auto result = open_fast_cursor(state, query, std::move(registration));
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
    if (!result && result.error().code == ErrorCode::SourceBusy &&
        state->dataset->options.backend == BackendPreference::Auto &&
        state->dataset->options.concurrent_read ==
            ConcurrentReadPolicy::GdalUnverified) {
        auto fallback = make_gdal_fallback_state(
            state, FailureKind::CapabilityGap, true);
        if (!fallback) return fallback.error();
        fallback.value()->dataset->consistency.consistency =
            Consistency::UnverifiedConcurrentRead;
        auto fallback_registration = register_cursor(state->dataset);
        if (!fallback_registration) return fallback_registration.error();
        return open_gdal_cursor(
            fallback.value(), query,
            std::move(fallback_registration).value());
    }
    if (!result && result.error().code == ErrorCode::Unsupported &&
        state->dataset->options.backend == BackendPreference::Auto) {
        auto fallback = make_gdal_fallback_state(
            state, FailureKind::UnsupportedQuery);
        if (!fallback) return fallback.error();
        auto fallback_registration = register_cursor(state->dataset);
        if (!fallback_registration) return fallback_registration.error();
        return open_gdal_cursor(
            fallback.value(), query,
            std::move(fallback_registration).value());
    }
#endif
    return result;
}

Result<Feature> read_feature_for_state(
        const std::shared_ptr<detail::LayerState>& state, Fid fid) {
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
    if (state->report.selected == Backend::GdalOpenFileGDB) {
        return read_gdal_feature_by_fid(state, fid);
    }
#else
    (void)fid;
#endif
    return read_fast_feature_by_fid(state, fid);
}

Error select_layer_backend_for_ambiguous_path(detail::DatasetState& selected) {
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
    selected.report.selected = Backend::GdalOpenFileGDB;
    selected.report.reason = RouteReason::FastCapabilityGap;
    selected.report.fallback_reason = FailureKind::CapabilityGap;
    return {};
#else
    (void)selected;
    return make_error(
        ErrorCode::BackendUnavailable,
        "duplicate layer names require OpenFileGDB path resolution");
#endif
}

}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb
