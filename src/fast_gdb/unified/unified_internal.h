// Internal shared state and helpers for the unified runtime.
// Not installed. Every unified*.cpp translation unit includes this header so
// the pimpl states stay layout-identical across translation units.

#ifndef FAST_GDB_UNIFIED_INTERNAL_H
#define FAST_GDB_UNIFIED_INTERNAL_H

#include "unified.h"

#include "adaptive_reader.h"
#include "file_stamp.h"
#include "reader.h"
#include "metadata_reader.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fast_gdb {
namespace unified {

namespace detail {

struct DatasetLifetime {
    std::mutex mutex;
    bool expired = false;
    std::size_t active_cursors = 0;
};

// 一个快照仅保存不可变的图层信息，不反向持有 Dataset 或活动游标。
struct LayerStateSnapshot {
    std::string name;
    std::string path;
    LayerSchema schema;
    std::vector<std::size_t> source_field_indices;
    std::vector<explorgdb::FieldDescriptor> source_fields;
    std::optional<LayerMetadataSnapshot> metadata;
    BackendReport report;
};

class LayerStateCache {
public:
    using Snapshot = std::shared_ptr<const LayerStateSnapshot>;
    Snapshot find(const std::string& key);
    Snapshot publish(const std::string& key, Snapshot snapshot);

private:
    struct Entry {
        Snapshot snapshot;
        std::size_t weight;
        std::list<std::string>::iterator position;
    };
    static constexpr std::size_t byte_budget = 16 * 1024 * 1024;
    std::size_t cached_bytes_ = 0;
    static constexpr std::size_t capacity = 64;
    std::mutex mutex_;
    std::list<std::string> lru_;
    std::unordered_map<std::string, Entry> entries_;
};

struct DatasetState {
    Source source;
    OpenOptions options;
    std::shared_ptr<DatasetLifetime> lifetime =
        std::make_shared<DatasetLifetime>();
    explorgdb::SourceSnapshot source_snapshot;
    bool has_source_snapshot = false;
    BackendReport report;
    ConsistencyReport consistency;
    WorkspaceMetadataSnapshot metadata;
    std::vector<std::string> layer_names;
    std::vector<GroupInfo> groups;
    std::unordered_map<std::string, std::vector<LayerInfo>> layers_by_group;
    std::unordered_map<std::string, std::vector<std::string>> paths_by_name;
    std::shared_ptr<explorgdb::Reader> fast_reader;
    std::unordered_map<std::string, std::vector<LayerInfo>> layers_by_folded_path;
    LayerStateCache layer_state_cache;
};

struct CursorRegistration {
    explicit CursorRegistration(std::shared_ptr<DatasetLifetime> owner)
        : lifetime(std::move(owner)) {}
    CursorRegistration(const CursorRegistration&) = delete;
    CursorRegistration& operator=(const CursorRegistration&) = delete;
    CursorRegistration(CursorRegistration&& other) noexcept
        : lifetime(std::move(other.lifetime)) {}
    CursorRegistration& operator=(CursorRegistration&& other) noexcept {
        if (this != &other) {
            release();
            lifetime = std::move(other.lifetime);
        }
        return *this;
    }
    ~CursorRegistration() { release(); }

    void release() noexcept {
        if (!lifetime) return;
        auto owner = std::move(lifetime);
        std::lock_guard<std::mutex> lock(owner->mutex);
        if (owner->active_cursors > 0) --owner->active_cursors;
    }

    std::shared_ptr<DatasetLifetime> lifetime;
};

struct LayerState {
    LayerState(std::shared_ptr<DatasetState> owner,
               std::shared_ptr<const LayerStateSnapshot> frozen)
        : dataset(std::move(owner)), snapshot(std::move(frozen)) {}

    std::shared_ptr<DatasetState> dataset;
    std::shared_ptr<const LayerStateSnapshot> snapshot;
};

struct GroupState {
    std::shared_ptr<DatasetState> dataset;
    std::string path;
    std::vector<GroupInfo> groups;
    std::vector<LayerInfo> layers;
};

// 每个游标只有一个后端。派生类先释放自己的句柄和租约，最后才解除
// Dataset 的注册，保证 refresh() 无法与仍在使用数据源的游标重叠。
struct CursorState {
    CursorState(const std::shared_ptr<LayerState>& state, const Query& query)
        : layer_state(state), report(state->snapshot->report),
          consistency(state->dataset->consistency),
          cancel_requested(query.cancel_requested), deadline(query.deadline) {}
    virtual ~CursorState() = default;
    virtual Result<std::optional<Feature>> read_next() = 0;

    std::optional<CursorRegistration> registration;
    std::shared_ptr<const LayerState> layer_state;
    BackendReport report;
    ConsistencyReport consistency;
    QueryReport query_report;
    std::string spatial_where_details;
    std::optional<Feature> prefetched;
    bool closed = false;
    std::function<bool()> cancel_requested;
    std::optional<std::chrono::steady_clock::time_point> deadline;
};

}  // namespace detail

namespace unified_detail_impl {

// Internal-only construction token for the four facade classes. Only unified
// translation units (which include this header) can form it; the public classes
// expose no constructor that accepts it.
template <typename State>
struct impl_access {
    std::shared_ptr<State> state;

    static impl_access<State> shared(std::shared_ptr<State> s) {
        return impl_access<State>{std::move(s)};
    }
};

// ---- Shared helper declarations (definitions live in the TUs) ----

extern const BackendReport kEmptyBackendReport;
extern const LayerSchema kEmptyLayerSchema;

Error make_error(ErrorCode code, std::string message);
Error reader_error(const explorgdb::ReaderError& error);
bool dataset_expired(const std::shared_ptr<detail::DatasetState>& state) noexcept;
Error expired_dataset_error();
bool capture_source_snapshot(
    const std::string& path,
    explorgdb::SourceSnapshot& snapshot);
bool source_is_current(const std::shared_ptr<detail::DatasetState>& state) noexcept;
void invalidate_tablx_cache(
    const explorgdb::SourceSnapshot& snapshot);
Error changed_source_error();
Result<detail::CursorRegistration> register_cursor(
    const std::shared_ptr<detail::DatasetState>& state);
Result<explorgdb::FastReaderLease> acquire_fast_reader_lease(
    const std::string& source);
bool is_system_layer(std::string_view name);
std::string canonical_path(std::string value);
std::string parent_path(std::string_view path);
std::string path_name(std::string_view path);
bool ascii_equal(std::string_view lhs, std::string_view rhs);
void index_group_layer(detail::DatasetState& state, std::string name,
                       std::string path);
void index_group(detail::DatasetState& state, std::string group_path);
ErrorCode query_error_code(
    explorgdb::QueryStatus status,
    const std::optional<std::chrono::steady_clock::time_point>& deadline);
Error validate_public_query(const Query& query, const LayerSchema& schema);
std::uint64_t feature_payload_bytes(const Feature& feature);
bool fast_query_has_known_capability_gap(const Query& query);
std::uint64_t feature_bytes(const Feature& feature);

// 后端只负责准备读取资源和实现 read_next()，预取与发布统一由分派层负责。
Result<QueryPlan> plan_query(const detail::LayerState& state, const Query& query);
using CursorResult = Result<std::shared_ptr<detail::CursorState>>;
Result<FeatureCursor> open_cursor_for_state(
    const std::shared_ptr<detail::LayerState>& state, const Query& query,
    const SpatialWhereOptionsV1& hints);
CursorResult open_fast_cursor(
    const std::shared_ptr<detail::LayerState>& state, const Query& query,
    const SpatialWhereOptionsV1& hints);
Result<BoundedBinaryValue> read_fast_binary_field_by_fid(
    const std::shared_ptr<detail::LayerState>& state, explorgdb::RowSlot row_slot,
    std::string_view field_name, std::uint64_t max_bytes);
Result<Feature> read_fast_feature_by_fid(
    const std::shared_ptr<detail::LayerState>& state, Fid fid);
/** 按当前后端派发一次 FID 读取（fast 或 GDAL），是 FID 读取的唯一选择点。 */
Result<Feature> read_feature_for_state(
    const std::shared_ptr<detail::LayerState>& state, Fid fid);
Error load_layer_schema(const detail::DatasetState& dataset,
                        detail::LayerStateSnapshot& layer);

// Native schema and feature mapping.
Result<LayerSchema> freeze_schema(
    explorgdb::Layer& layer, std::vector<std::size_t>& indices,
    explorgdb::LayerMetadataSnapshot& metadata_snapshot);
bool same_fast_field_schema(
    const std::vector<explorgdb::FieldDescriptor>& frozen,
    const std::vector<explorgdb::FieldDescriptor>& current);
Error changed_layer_error(const std::shared_ptr<detail::LayerState>& state);
Result<Feature> map_feature(const explorgdb::QueryFeature& source,
                            const detail::LayerStateSnapshot& state,
                            const explorgdb::Layer& layer);

// Metadata/catalog views (unified_mapping.cpp).
CatalogObjectLookupStatus catalog_object_status(
    explorgdb::CatalogObjectReadStatus status);
CatalogIntegrityIssueMetadata public_catalog_integrity_issue(
    const explorgdb::CatalogIntegrityIssue& source);
CatalogObjectMetadata public_catalog_object(
    const explorgdb::CatalogObject& source);
WorkspaceMetadataSnapshot public_workspace_metadata(
    const explorgdb::WorkspaceMetadataSnapshot& source);
LayerMetadataSnapshot public_layer_metadata(
    const explorgdb::LayerMetadataSnapshot& source, std::string path);

// Group indexing and path helpers (unified_groups.cpp).
Result<LayerInfo> resolve_layer_name(const detail::DatasetState& state,
                                     std::string_view name);
Result<LayerInfo> resolve_layer_path(const detail::DatasetState& state,
                                     std::string_view path);
Error populate_fast_groups(detail::DatasetState& state,
                           explorgdb::Reader& reader);

// No GDAL types escape the adapter. Only a query fallback needs to verify the
// fast schema against the newly opened OpenFileGDB layer.
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
enum class GdalCursorMode { Direct, QueryFallback, UnverifiedConcurrentRead };
Error load_gdal_dataset(detail::DatasetState& state);
Error load_gdal_layer_schema(const detail::DatasetState& dataset_state,
                             detail::LayerStateSnapshot& layer_state,
                             FailureKind reason);
Result<LayerMetadataSnapshot> read_gdal_layer_metadata(
    const detail::LayerState& state);
Result<Feature> read_gdal_feature_by_fid(
    const std::shared_ptr<detail::LayerState>& state, Fid fid);
CursorResult open_gdal_cursor(
    const std::shared_ptr<detail::LayerState>& state, const Query& query,
    GdalCursorMode mode);
#endif

}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb

#endif  // FAST_GDB_UNIFIED_INTERNAL_H
