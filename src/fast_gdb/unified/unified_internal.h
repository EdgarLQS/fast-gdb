// Internal shared state and helpers for the unified runtime.
// Not installed. Every unified*.cpp translation unit includes this header so
// the pimpl states stay layout-identical across translation units.

#ifndef FAST_GDB_UNIFIED_INTERNAL_H
#define FAST_GDB_UNIFIED_INTERNAL_H

#include "unified.h"

#include "adaptive_reader.h"
#include "file_stamp.h"
#include "gdb_tablx_cache.h"
#include "ole_date.h"
#include "reader.h"
#include "metadata_reader.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <iterator>
#include <limits>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
#include <cpl_error.h>
#include <gdal_priv.h>
#include <ogrsf_frmts.h>
#endif

namespace fast_gdb {
namespace unified {

namespace detail {

struct DatasetLifetime {
    std::mutex mutex;
    bool expired = false;
    std::size_t active_cursors = 0;
};

struct LayerState;

struct LayerStateSnapshot {
    std::string name;
    std::string path;
    std::shared_ptr<const LayerSchema> schema;
    std::vector<std::size_t> source_field_indices;
    std::vector<explorgdb::FieldDescriptor> source_fields;
    std::optional<LayerMetadataSnapshot> metadata;
    BackendReport report;
};

struct LayerStateCacheEntry {
    std::weak_ptr<LayerState> live_state;
    std::shared_ptr<const LayerStateSnapshot> snapshot;
    std::list<std::string>::iterator lru_position;
};

struct LayerStateCache {
    std::mutex mutex;
    std::list<std::string> lru;
    std::unordered_map<std::string, LayerStateCacheEntry> entries;
};

constexpr std::size_t kLayerStateSnapshotCacheCapacity = 64;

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
    std::shared_ptr<LayerStateCache> layer_state_cache =
        std::make_shared<LayerStateCache>();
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
    std::shared_ptr<DatasetState> dataset;
    std::string name;
    std::string path;
    std::shared_ptr<const LayerSchema> schema;
    std::vector<std::size_t> source_field_indices;
    std::vector<explorgdb::FieldDescriptor> source_fields;
    std::optional<LayerMetadataSnapshot> metadata;
    BackendReport report;
};

struct GroupState {
    std::shared_ptr<DatasetState> dataset;
    std::string path;
    std::vector<GroupInfo> groups;
    std::vector<LayerInfo> layers;
};

struct CursorState {
    // Reverse member destruction drops the Cursor and Layer parser before
    // releasing the generation lease that protects refresh and file access.
    std::optional<CursorRegistration> registration;
    std::optional<explorgdb::FastReaderLease> fast_lease;
    std::optional<explorgdb::Layer> layer;
    explorgdb::FeatureCursor cursor;
    std::shared_ptr<LayerState> layer_state;
    BackendReport report;
    ConsistencyReport consistency;
    QueryReport query_report;
    std::optional<Feature> prefetched;
    bool closed = false;
    bool include_geometry = true;
    std::function<bool()> cancel_requested;
    std::optional<std::chrono::steady_clock::time_point> deadline;
    GeometryReadOptions geometry_options;
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
    GDALDataset* gdal_dataset = nullptr;
    OGRLayer* gdal_layer = nullptr;
    std::vector<std::string> projected_fields;
    std::vector<GIntBig> ordered_fids;
    std::size_t ordered_index = 0;
    std::uint64_t remaining_skip = 0;
    std::uint64_t remaining_limit = 0;
    bool limit_enabled = false;
#endif

    ~CursorState() {
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
        if (gdal_dataset != nullptr) GDALClose(gdal_dataset);
#endif
    }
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
    static impl_access<State> owned(std::unique_ptr<State> s) {
        return impl_access<State>{std::shared_ptr<State>(std::move(s))};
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
bool valid_canonical_path(std::string_view path);
void index_group_layer(detail::DatasetState& state, std::string name,
                       std::string path);
void index_group(detail::DatasetState& state, std::string group_path);
Error reader_error(const explorgdb::ReaderError& error);
ErrorCode query_error_code(
    explorgdb::QueryStatus status,
    const std::optional<std::chrono::steady_clock::time_point>& deadline);
Error validate_public_query(const Query& query, const LayerSchema& schema);
FieldType public_field_type(explorgdb::FieldType type);
std::uint64_t feature_payload_bytes(const Feature& feature);
bool fast_query_has_known_capability_gap(const Query& query);
std::uint64_t feature_bytes(const Feature& feature);
Result<FeatureCursor> open_cursor_for_state(
    const std::shared_ptr<detail::LayerState>& state, const Query& query,
    detail::CursorRegistration registration);
Result<FeatureCursor> open_fast_cursor(
    const std::shared_ptr<detail::LayerState>& state, const Query& query,
    detail::CursorRegistration registration);
Result<Feature> read_fast_feature_by_fid(
    const std::shared_ptr<detail::LayerState>& state, Fid fid);
/** 按当前后端派发一次 FID 读取（fast 或 GDAL），是 FID 读取的唯一选择点。 */
Result<Feature> read_feature_for_state(
    const std::shared_ptr<detail::LayerState>& state, Fid fid);
/** 为“重名图层需精确路径解析”改写选中后端；返回错误表示当前构建无法完成。 */
Error select_layer_backend_for_ambiguous_path(detail::DatasetState& selected);

// Shared field/data mapping (unified_mapping.cpp).
explorgdb::LayerDefinitionDefaults parse_layer_definition_defaults(
    const std::optional<explorgdb::LayerMetadata>& metadata);
std::optional<std::string> public_default_value(
    const explorgdb::FieldDescriptor& descriptor,
    const explorgdb::LayerDefinitionDefaults& defaults);
Result<LayerSchema> freeze_schema(
    explorgdb::Layer& layer, std::vector<std::size_t>& indices,
    explorgdb::LayerMetadataSnapshot* metadata_snapshot = nullptr);
Error validate_query(const Query& query, const detail::LayerState& state,
                     explorgdb::QueryRequest& request);
bool same_fast_field_schema(
    const std::vector<explorgdb::FieldDescriptor>& frozen,
    const std::vector<explorgdb::FieldDescriptor>& current);
Error changed_layer_error(const std::shared_ptr<detail::LayerState>& state);
Result<Feature> map_feature(const explorgdb::QueryFeature& source,
                            const detail::LayerState& state,
                            const explorgdb::Layer& layer);

// Metadata/catalog views (unified_mapping_metadata.cpp).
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

// Group indexing and path helpers (unified_mapping_metadata.cpp).
Error populate_fast_groups(detail::DatasetState& state,
                           explorgdb::Reader& reader);

// GDAL schema/metadata mapping (unified_gdal_schema.cpp).
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
void ensure_gdal_initialized();
LayerSchema freeze_gdal_schema(OGRLayer& layer);
Error load_gdal_layer_schema(const std::shared_ptr<detail::LayerState>& state,
                             FailureKind reason);
LayerMetadataSnapshot public_gdal_layer_metadata(
    GDALDataset& dataset, OGRLayer& layer, const detail::LayerState& state);
WorkspaceMetadataSnapshot public_gdal_workspace_metadata(
    GDALDataset& dataset, const detail::DatasetState& state);
bool schemas_compatible(const LayerSchema& frozen, const LayerSchema& current);
#endif

// GDAL-coupled fast helpers (unified_gdal.cpp).
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
GDALDataset* open_openfilegdb(const std::string& uri,
                              bool include_system_tables = false);
Error gdal_error(ErrorCode code, std::string prefix);
Error populate_gdal_groups(detail::DatasetState& state,
                           const std::shared_ptr<GDALGroup>& group,
                           const std::string& path = "/");
Result<std::shared_ptr<detail::LayerState>> make_gdal_fallback_state(
    const std::shared_ptr<detail::LayerState>& state, FailureKind reason,
    bool allow_unverified_concurrent_read = false);
OGRLayer* open_gdal_layer_by_path(GDALDataset& dataset, std::string_view path,
                                  std::string_view fallback_name);
Result<Feature> read_gdal_feature_by_fid(
    const std::shared_ptr<detail::LayerState>& state, Fid fid);
Result<std::optional<Feature>> next_gdal(detail::CursorState& state);
Result<FeatureCursor> open_gdal_cursor(
    const std::shared_ptr<detail::LayerState>& state, const Query& query,
    detail::CursorRegistration registration);
#endif

}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb

#endif  // FAST_GDB_UNIFIED_INTERNAL_H
