// 文件说明：fast-gdb 源码实现。
// 实现职责：fast_gdb::unified Facade 总头；值类型拆分在 types.h / open_options.h。

#ifndef FAST_GDB_UNIFIED_H
#define FAST_GDB_UNIFIED_H

#include "open_options.h"
#include "routing.h"
#include "types.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace fast_gdb {
namespace unified {

namespace unified_detail_impl {
template <typename State>
struct impl_access;
}  // namespace unified_detail_impl


enum class MetadataStatus {
    /** 当前后端无法判定或读取该分项。 */
    Unavailable,
    /** 源中不存在对应元数据项或系统表。 */
    Missing,
    /** 元数据存在且可读，但没有记录。 */
    Empty,
    /** 元数据已读取并结构化。 */
    Available,
    /** 原始载荷存在，但结构校验失败。 */
    Malformed,
    /** XML 合法，但根元素或内部结构不属于已识别的 FileGDB 元数据类型。 */
    UnknownStructure,
    /** 当前后端不提供该元数据能力。 */
    Unsupported,
};

enum class MetadataSource {
    Unknown,
    FastGdb,
    GdalOpenFileGDB,
};

template <typename T>
struct MetadataSection {
    MetadataStatus status = MetadataStatus::Unavailable;
    MetadataSource source = MetadataSource::Unknown;
    std::string diagnostic;
    T value{};
};

struct RawMetadataPayload {
    std::string kind;
    std::string identifier;
    std::string text;
    std::vector<std::uint8_t> bytes;
};

struct CodedDomainValue {
    std::string code;
    std::string name;
};

struct DomainMetadata {
    std::string name;
    std::string type;
    std::string field_type;
    std::string description;
    std::string merge_policy;
    std::string split_policy;
    std::string min_value;
    std::string max_value;
    std::string raw_xml;
    std::vector<CodedDomainValue> coded_values;
};

struct FieldDomainBinding {
    std::string field_name;
    std::string domain_name;
    std::optional<DomainMetadata> domain;
};

struct SubtypeFieldOverride {
    std::string field_name;
    std::optional<std::string> default_value;
    std::string domain_name;
    std::optional<DomainMetadata> domain;
};

struct SubtypeMetadata {
    std::int64_t code = 0;
    std::string name;
    std::optional<std::string> default_value;
    std::string raw_xml;
    std::vector<SubtypeFieldOverride> field_overrides;
};

struct RelationshipClassKeyMetadata {
    std::string object_key_name;
    std::string class_key_name;
    std::string key_role;
};

struct RelationshipClassMetadata {
    std::string uuid;
    std::string name;
    std::string path;
    std::string type;
    std::vector<std::string> origin_class_names;
    std::vector<std::string> origin_class_paths;
    std::vector<std::string> destination_class_names;
    std::vector<std::string> destination_class_paths;
    std::string forward_label;
    std::string backward_label;
    std::string cardinality;
    std::string notification;
    std::string origin_primary_key;
    std::string origin_foreign_key;
    std::string destination_primary_key;
    std::string destination_foreign_key;
    std::string key_type;
    std::string class_key;
    std::vector<RelationshipClassKeyMetadata> keys;
    bool is_attributed = false;
    bool is_composite = false;
    bool is_containment = false;
    bool is_reflexive = false;
    bool is_attachment_relationship = false;
    bool change_tracked = false;
    bool replica_tracked = false;
    std::string raw_definition;
};

struct AttachmentRelationshipMetadata {
    std::string relationship_uuid;
    std::string relationship_name;
    std::string relationship_path;
    std::string origin_class_uuid;
    std::string origin_class_name;
    std::string origin_class_path;
    std::string attachment_table_uuid;
    std::string attachment_table_name;
    std::string attachment_table_path;
    std::string cardinality;
    std::vector<RelationshipClassKeyMetadata> keys;
    std::string raw_definition;
    bool attachment_table_inferred = false;
    bool attachment_table_present = false;
};

struct FeatureDatasetMetadata {
    std::string name;
    std::string path;
    std::vector<LayerInfo> members;
};

struct CatalogRelationshipMetadata {
    std::string uuid;
    std::string type_uuid;
    std::string type_name;
    std::string forward_label;
    std::string backward_label;
    bool is_containment = false;
    std::string origin_uuid;
    std::string origin_name;
    std::string origin_path;
    std::string destination_uuid;
    std::string destination_name;
    std::string destination_path;
};

struct MetadataTableAudit {
    std::string table_name;
    std::string status;
    std::string diagnostic;
    std::size_t row_count = 0;
    std::string digest;
};

enum class CatalogInventoryStatus {
    Unavailable,
    Unsupported,
    Empty,
    Complete,
    Partial,
};

enum class CatalogObjectLookupStatus {
    Available,
    Partial,
    InvalidArgument,
    NotFound,
    Ambiguous,
    Unavailable,
    Unsupported,
    SourceBusy,
    SourceChanged,
};

enum class AdvancedObjectKind {
    None,
    Annotation,
    Dimension,
    Topology,
    GeometricNetwork,
    NetworkDataset,
    NetworkDiagram,
    TraceNetwork,
    UtilityNetwork,
    ParcelFabric,
    Terrain,
    Tin,
    MosaicDataset,
};

enum class AdvancedObjectSemanticStatus {
    NotApplicable,
    RawDefinitionOnly,
    Unsupported,
};

struct CatalogObjectSummaryMetadata {
    std::uint64_t row_slot = 0;
    std::string uuid;
    std::string name;
    std::string physical_name;
    std::string path;
    std::string type;
    std::string type_name;
    std::string dataset_type;
    std::string geometry_type;
    AdvancedObjectKind advanced_kind = AdvancedObjectKind::None;
    AdvancedObjectSemanticStatus semantic_status =
        AdvancedObjectSemanticStatus::NotApplicable;
    bool physical_table_resolves = false;
    bool definition_present = false;
    std::size_t definition_size = 0;
};

struct CatalogIntegrityIssueMetadata {
    std::optional<std::uint64_t> row_slot;
    std::string uuid;
    std::string code;
    std::string diagnostic;
};

struct CatalogInventoryMetadata {
    CatalogInventoryStatus status = CatalogInventoryStatus::Unavailable;
    MetadataSource source = MetadataSource::Unknown;
    std::string diagnostic;
    std::size_t physical_row_slots = 0;
    std::size_t active_rows = 0;
    std::size_t decoded_rows = 0;
    std::vector<CatalogObjectSummaryMetadata> objects;
    std::vector<CatalogIntegrityIssueMetadata> issues;
};

struct CatalogDateTimeOffset {
    double ole_date = 0.0;
    std::int16_t offset_minutes = 0;
};

using CatalogAttributeValue = std::variant<
    std::int32_t, std::int64_t, double, CatalogDateTimeOffset,
    std::string, std::vector<std::uint8_t>>;

struct CatalogObjectAttributeMetadata {
    std::string name;
    std::string source_type;
    bool is_null = false;
    std::optional<CatalogAttributeValue> value;
};

struct CatalogObjectMetadata {
    CatalogObjectSummaryMetadata summary;
    std::vector<CatalogObjectAttributeMetadata> attributes;
    bool definition_present = false;
    std::string raw_definition;
};

struct CatalogObjectLookupResult {
    CatalogObjectLookupStatus status = CatalogObjectLookupStatus::Unavailable;
    std::optional<CatalogObjectMetadata> object;
    std::string diagnostic;
    std::vector<CatalogIntegrityIssueMetadata> integrity_issues;
};

struct LayerMetadataProperties {
    std::string name;
    std::string path;
    std::string physical_name;
    std::string uuid;
    std::string type;
    std::string catalog_path;
    std::string dataset_type;
    std::unordered_map<std::string, std::string> items;
};

struct WorkspaceMetadataSnapshot {
    MetadataSection<std::vector<DomainMetadata>> domains;
    MetadataSection<std::vector<RelationshipClassMetadata>> relationships;
    MetadataSection<std::vector<AttachmentRelationshipMetadata>> attachments;
    MetadataSection<std::vector<CatalogRelationshipMetadata>> catalog_relationships;
    MetadataSection<std::vector<FeatureDatasetMetadata>> feature_datasets;
    MetadataSection<std::vector<MetadataTableAudit>> system_table_audit;
    CatalogInventoryMetadata catalog_objects;
    std::vector<RawMetadataPayload> raw_payloads;
};

struct LayerMetadataSnapshot {
    std::string name;
    std::string path;
    MetadataSection<LayerMetadataProperties> definition;
    MetadataSection<std::vector<FieldDomainBinding>> field_domains;
    MetadataSection<std::vector<SubtypeMetadata>> subtypes;
    MetadataSection<std::vector<RelationshipClassMetadata>> relationships;
    MetadataSection<std::vector<AttachmentRelationshipMetadata>> attachments;
    std::vector<RawMetadataPayload> raw_payloads;
};

namespace detail {
struct DatasetState;
struct LayerState;
struct GroupState;
struct CursorState;
}  // namespace detail

struct FAST_GDB_EXPORT FeatureCursor {
public:
    /** 创建空游标。 */
    FeatureCursor();
    FeatureCursor(FeatureCursor&&) noexcept;
    FeatureCursor& operator=(FeatureCursor&&) noexcept;
    FeatureCursor(const FeatureCursor&) = delete;
    FeatureCursor& operator=(const FeatureCursor&) = delete;
    ~FeatureCursor();

    /** 读取下一条要素。正常结束时返回空 optional，失败时返回 Error。 */
    Result<std::optional<Feature>> next();
    /** 后端选择和回退信息。 */
    const BackendReport& backend_report() const noexcept;
    /** 读取一致性报告。 */
    const ConsistencyReport& consistency_report() const noexcept;
    /** 游标查询统计。 */
    const QueryReport& query_report() const noexcept;
    /** Empty for legacy, non-combined, closed and fallback cursors. */
    const std::string& spatial_where_details() const noexcept;
    /** 关闭游标并释放底层资源；重复调用安全。 */
    void close() noexcept;

    static FeatureCursor make_from(
        ::fast_gdb::unified::unified_detail_impl::impl_access<detail::CursorState> access);

private:
    struct impl_access_token {};
    FeatureCursor(impl_access_token,
                  std::shared_ptr<detail::CursorState> state);
    std::shared_ptr<detail::CursorState> state_;
    friend class Layer;

};

struct FAST_GDB_EXPORT Layer {
public:
    Layer() = default;

    /** 图层 Schema 快照。 */
    const LayerSchema& schema() const noexcept;
    /** 按 FID 读取一条要素。 */
    Result<Feature> read_by_fid(Fid fid) const;
    /** 在严格载荷预算内读取一个 Binary 字段。 */
    Result<BoundedBinaryValue> read_binary_field_by_fid(
        Fid fid, std::string_view field_name, std::uint64_t max_bytes) const;
    /** 按查询条件一次性读取要素。 */
    Result<ReadBatch> read_all(const Query& query = {},
                               ReadAllOptions options = {}) const;
    /** Opt-in hints for combined native queries. */
    Result<FeatureCursor> open_cursor_with_options(
        const Query& query, const SpatialWhereOptionsV1& hints) const;
    Result<ReadBatch> read_all_with_options(
        const Query& query, const SpatialWhereOptionsV1& hints,
        ReadAllOptions options = {}) const;
    Result<SpatialWherePlanV1> explain_with_options(
        const Query& query, const SpatialWhereOptionsV1& hints) const;
    /** 创建流式要素游标。 */
    Result<FeatureCursor> open_cursor(const Query& query = {}) const;
    /** 当前图层能力。 */
    Result<CapabilityReport> capabilities() const;
    /** 图层元数据快照；各分项包含来源、状态和可追溯原始载荷。 */
    Result<LayerMetadataSnapshot> metadata() const;
    /** 解释查询计划而不执行查询。 */
    Result<QueryPlan> explain(const Query& query) const;
    /** 后端选择报告。 */
    const BackendReport& backend_report() const noexcept;
    /** 读取一致性报告。 */
    const ConsistencyReport& consistency_report() const noexcept;

    static Layer make_from(
        ::fast_gdb::unified::unified_detail_impl::impl_access<detail::LayerState> access);

private:
    struct impl_access_token {};
    Layer(impl_access_token, std::shared_ptr<detail::LayerState> state);
    std::shared_ptr<detail::LayerState> state_;
    friend class Dataset;
    friend class Group;

};

struct FAST_GDB_EXPORT Group {
public:
    /** 枚举子分组。 */
    Result<std::vector<GroupInfo>> groups() const;
    /** 枚举当前分组下的图层。 */
    Result<std::vector<LayerInfo>> layers() const;
    /** 按名称打开子分组。 */
    Result<Group> open_group(std::string_view name) const;

    static Group make_from(
        ::fast_gdb::unified::unified_detail_impl::impl_access<detail::GroupState> access);

private:
    struct impl_access_token {};
    Group(impl_access_token, std::shared_ptr<detail::GroupState> state);
    std::shared_ptr<detail::GroupState> state_;
    friend class Dataset;

};

struct FAST_GDB_EXPORT Dataset {
public:
    /** 按 GDAL 风格 URI 打开数据源并选择后端。 */
    static Result<Dataset> open(std::string uri,
                                OpenOptions options = {});

    /** 完整重建当前数据源快照并使旧 Dataset/Layer 过期。 */
    Result<Dataset> refresh() const;

    /** 根分组。 */
    Result<Group> root_group() const;
    /** 数据源中的图层名称。 */
    Result<std::vector<std::string>> layer_names() const;
    /** 工作空间元数据快照。 */
    Result<WorkspaceMetadataSnapshot> metadata() const;
    /** 按 FileGDB UUID 读取目录对象的原始 Definition 与 typed 属性。 */
    CatalogObjectLookupResult catalog_object_by_uuid(
        std::string_view uuid) const;
    /** 按名称打开图层。 */
    Result<Layer> open_layer(std::string_view name) const;
    /** 按层级路径打开图层。 */
    Result<Layer> open_layer_by_path(std::string_view path) const;
    /** 数据集后端报告。 */
    const BackendReport& backend_report() const noexcept;
    /** 数据集一致性报告。 */
    const ConsistencyReport& consistency_report() const noexcept;

    static Dataset make_from(
        ::fast_gdb::unified::unified_detail_impl::impl_access<detail::DatasetState> access);

private:
    struct impl_access_token {};
    Dataset(impl_access_token, std::shared_ptr<detail::DatasetState> state);
    std::shared_ptr<detail::DatasetState> state_;

};

}  // namespace unified
}  // namespace fast_gdb

#endif  // FAST_GDB_UNIFIED_H
