#include <type_traits>

// Installed reader headers live under include/fast_gdb/reader (P1.5 layout).
#ifndef FAST_GDB_CONSUMER_UNIFIED
#include <fast_gdb/reader/reader.h>

static_assert(!std::is_copy_constructible<explorgdb::Reader>::value,
              "installed Reader must be move-only");
static_assert(!std::is_copy_constructible<explorgdb::Layer>::value,
              "installed Layer must be move-only");
constexpr auto kReadMetadata = &explorgdb::Layer::read_metadata;
static_assert(kReadMetadata != nullptr,
              "installed Layer must expose structured metadata reads");
#endif

#ifdef FAST_GDB_CONSUMER_UNIFIED
#include <unified.h>

static_assert(!std::is_copy_constructible<
                  fast_gdb::unified::FeatureCursor>::value,
              "installed unified cursor must be move-only");

// Smoke probe for the Windows unified consumer contract: windows-latest failed
// to compile a unified consumer after the runtime API became shared-only, so
// the installed headers must keep their inline Result/Dataset templates usable.
inline fast_gdb::unified::Result<fast_gdb::unified::Dataset>
fast_gdb_consumer_probe(fast_gdb::unified::Dataset dataset) {
    return fast_gdb::unified::Dataset(std::move(dataset));
}

int main() {
    fast_gdb::unified::OpenOptions options;
    fast_gdb::unified::ReadAllOptions limits;
    return options.backend == fast_gdb::unified::BackendPreference::Auto &&
                   limits.max_features == 1'000'000 &&
                   *fast_gdb::unified::runtime_build_id() != '\0'
        ? 0 : 1;
}
#elif defined(FAST_GDB_CONSUMER_HYBRID)
#include <gdal_curve_backend.h>

int main() {
    explorgdb::GdalCurveRequest request;
    request.gdb_path = "consumer.gdb";
    request.layer_name = "consumer";
    explorgdb::GdalCurveBackendBridge bridge;
    (void)bridge;
    return request.fid == -1 ? 0 : 1;
}
#elif defined(FAST_GDB_CONSUMER_ADAPTIVE)
#include <adaptive_reader.h>

int main() {
    explorgdb::InProcessGdbCoordinator coordinator;
    return coordinator.state("consumer.gdb").generation == 0 ? 0 : 1;
}
#else
#include <geometry_model.h>
#include <query_engine.h>

#include <cstdint>
#include <limits>
#include <utility>

static_assert(!std::is_copy_constructible<explorgdb::FeatureCursor>::value,
              "installed FeatureCursor must be move-only");
static_assert(std::is_nothrow_move_constructible<
                  explorgdb::FeatureCursor>::value,
              "installed FeatureCursor move must be noexcept");
static_assert(!std::is_copy_constructible<explorgdb::QueryEngine>::value,
              "installed QueryEngine must not be copyable");
static_assert(std::is_nothrow_move_constructible<
                  explorgdb::QueryEngine>::value,
              "installed QueryEngine move construction must be noexcept");
static_assert(!std::is_move_assignable<explorgdb::QueryEngine>::value,
              "installed QueryEngine must not be move-assignable");

int main() {
    explorgdb::ReaderError open_error;
    if (explorgdb::Reader::open("", {}, &open_error).has_value() ||
        open_error.status != explorgdb::ReaderStatus::InvalidArgument) return 1;

    explorgdb::GeometryModel geometry;
    if (!geometry.is_empty()) return 1;

    explorgdb::GeometryValue empty_geometry;
    if (empty_geometry.to_wkt().has_value()) return 1;

    explorgdb::GdbCatalog catalog;
    explorgdb::ResolvedTable table;
    explorgdb::QueryEngine engine(catalog, table);
    const auto integral = engine.query_attribute_int64("value_idx", std::numeric_limits<int64_t>::max(),
                                                      explorgdb::AttrOp::Eq);
    if (integral.status != explorgdb::QueryStatus::EngineNotOpen || !integral.matched_fids.empty() ||
        integral.attribute_index_metrics.index_validation_rows != 0) return 1;

    explorgdb::QueryRequest request;
    request.kind = explorgdb::QueryKind::SpatialWhere;
    request.xmin = 0.0;
    request.ymin = 0.0;
    request.xmax = 10.0;
    request.ymax = 10.0;
    request.where_clause = "population >= 1000";
    request.profile_feature_reads = true;

    explorgdb::QueryResult result;
    explorgdb::QueryFeature feature;
    explorgdb::FeatureCursorMetrics profile;
    auto open_cursor = &explorgdb::QueryEngine::open_cursor;
    auto next = &explorgdb::FeatureCursor::next;
    auto move_to = &explorgdb::FeatureCursor::move_to;
    auto done = &explorgdb::FeatureCursor::done;
    auto error = &explorgdb::FeatureCursor::error;
    auto to_wkt = &explorgdb::GeometryValue::to_wkt;

    if (request.kind != explorgdb::QueryKind::SpatialWhere ||
        !request.profile_feature_reads ||
        !result.matched_fids.empty() ||
        result.combined_metrics.final_match_count != 0 ||
        result.feature_cursor_metrics.feature_count != 0 ||
        profile.feature_count != 0 || feature.fid != 0 ||
        open_cursor == nullptr || next == nullptr || move_to == nullptr ||
        done == nullptr || error == nullptr || to_wkt == nullptr) {
        return 1;
    }
    return 0;
}
#endif
