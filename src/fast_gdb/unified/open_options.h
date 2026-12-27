// 文件说明：fast-gdb 源码实现。
// 实现职责：公开的查询、读取与报告值类型（fast_gdb::unified）。

#ifndef FAST_GDB_UNIFIED_OPEN_OPTIONS_H
#define FAST_GDB_UNIFIED_OPEN_OPTIONS_H

#include "routing.h"
#include "types.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace fast_gdb {
namespace unified {

struct OpenOptions {
    BackendPreference backend = BackendPreference::Auto;
    ConcurrentReadPolicy concurrent_read =
        ConcurrentReadPolicy::SourceBusy;
    RemoteSourcePolicy remote_source =
        RemoteSourcePolicy::AllowMutableUnverified;
    bool include_system_tables = false;
};

struct ConsistencyReport {
    Consistency consistency = Consistency::LocalSnapshot;
    std::uint64_t generation = 0;
};

// Native execution hints only. Other backends keep their own planner.
struct SpatialWhereOptions {
    bool auto_order = false;
    bool sample_points = false;
    bool sample_attributes = false;
    bool sample_joint = false;
    unsigned scan_workers = 1;
    bool explain = false;
};

struct QueryReport {
    std::string execution_path;
    std::uint64_t feature_count = 0;
    std::uint64_t materialized_bytes = 0;
    bool query_preparation_cache_hit = false;
    std::string spatial_where_details;
};

struct CapabilityReport {
    bool streaming = true;
    bool attribute_filter = true;
    bool spatial_bbox = true;
    bool field_projection = true;
    bool fid_64 = true;
    bool native_extensions = false;
};

struct QueryPlan {
    Backend backend = Backend::None;
    std::string execution_path;
    bool materializes_fids = false;
    bool fallback_possible_before_publication = false;
    bool native_auto_order = false;
};

struct Query {
    std::vector<std::string> projected_fields;
    std::string attribute_filter;
    std::optional<Envelope> spatial_filter;
    std::uint64_t offset = 0;
    std::uint64_t limit = 0;
    ResultOrder order = ResultOrder::Native;
    std::uint64_t max_ordered_fid_bytes = 64ULL * 1024 * 1024;
    GeometryReadOptions geometry;
    // When false, preserve attributes and spatial filtering while skipping
    // geometry decoding for returned features.
    bool include_geometry = true;
    std::function<bool()> cancel_requested;
    std::optional<std::chrono::steady_clock::time_point> deadline;
    SpatialWhereOptions spatial_where;
};

struct ReadAllOptions {
    std::uint64_t max_features = 1'000'000;
    std::uint64_t max_materialized_bytes = 512ULL * 1024 * 1024;
    std::uint64_t max_feature_bytes = 64ULL * 1024 * 1024;
    bool unlimited = false;
};

struct ReadBatch {
    std::vector<Feature> features;
    BackendReport backend_report;
    std::uint64_t materialized_bytes = 0;
};

struct LayerInfo {
    std::string name;
    std::string path;
};

struct GroupInfo {
    std::string name;
    std::string path;
};

}  // namespace unified
}  // namespace fast_gdb

#endif  // FAST_GDB_UNIFIED_OPEN_OPTIONS_H
