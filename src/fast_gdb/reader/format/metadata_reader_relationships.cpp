// 文件说明：fast-gdb 源码实现。
// 实现职责：承载域结果、关系摘要与关系类定义（metadata_reader 拆分子 TU，不安装、不导出）。

#include "metadata_reader_internal.h"
#include "gdb_table.h"
#include "pugixml.hpp"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <map>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace explorgdb {
namespace metadata_detail {
}  // namespace metadata_detail

using namespace metadata_detail;

WorkspaceDomainsReadResult MetadataReader::read_workspace_domains_result() const {
    WorkspaceDomainsReadResult result;
    if (!resolver_.resolve("GDB_Items")) {
        result.inspection = {MetadataXmlStatus::Missing,
                             "GDB_Items is missing from GDB_SystemCatalog"};
        return result;
    }

    metadata_detail::ParsedTableRows items;
    if (!metadata_detail::load_table_rows(resolver_, "GDB_Items", items)) {
        result.inspection = {MetadataXmlStatus::Unavailable,
                             "GDB_Items could not be read to inspect domain definitions"};
        return result;
    }

    std::unordered_map<std::string, std::string> item_type_names;
    metadata_detail::ParsedTableRows item_types;
    if (metadata_detail::load_table_rows(resolver_, "GDB_ItemTypes", item_types)) {
        for (const auto& row : item_types.rows) {
            const auto uuid = metadata_detail::lookup_text(item_types.columns, row, "UUID");
            const auto name = metadata_detail::lookup_text(item_types.columns, row, "Name");
            if (!uuid.empty() && !name.empty()) {
                item_type_names.emplace(metadata_detail::lower(uuid), name);
            }
        }
    }

    bool found_domain_item = false;
    MetadataXmlInspection issue;
    for (const auto& row : items.rows) {
        const auto type_uuid = metadata_detail::lower(metadata_detail::lookup_text(items.columns, row, "Type"));
        const auto type = item_type_names.find(type_uuid);
        const bool is_domain_item = type != item_type_names.end() &&
            metadata_detail::lower(type->second).find("domain") != std::string::npos;
        if (!is_domain_item && !item_type_names.empty()) continue;
        const auto definition =
            metadata_detail::lookup_optional_text(items.columns, row, "Definition");
        if (!definition) {
            if (is_domain_item) {
                found_domain_item = true;
                issue = {MetadataXmlStatus::Missing,
                         "a domain item has a NULL Definition field"};
            }
            continue;
        }
        const auto inspection = inspect_metadata_xml(
            std::string_view(*definition), MetadataXmlKind::WorkspaceDomains);
        if (inspection.status == MetadataXmlStatus::Available) {
            found_domain_item = true;
            auto domains = decode_workspace_domains_xml(*definition);
            if (domains.empty()) {
                issue = {MetadataXmlStatus::UnknownStructure,
                         "recognized domain XML has no supported domain values"};
            } else {
                result.domains.insert(result.domains.end(),
                                      std::make_move_iterator(domains.begin()),
                                      std::make_move_iterator(domains.end()));
            }
        } else if (is_domain_item) {
            found_domain_item = true;
            if (inspection.status == MetadataXmlStatus::Malformed ||
                inspection.status == MetadataXmlStatus::UnknownStructure) {
                if (issue.status != MetadataXmlStatus::Malformed ||
                    inspection.status == MetadataXmlStatus::Malformed) {
                    issue = inspection;
                }
            } else if (inspection.status == MetadataXmlStatus::Empty &&
                       issue.status == MetadataXmlStatus::Missing) {
                issue = inspection;
            }
        }
    }

    if (issue.status == MetadataXmlStatus::Malformed ||
        issue.status == MetadataXmlStatus::UnknownStructure) {
        result.inspection = std::move(issue);
        return result;
    }
    if (!result.domains.empty()) {
        result.inspection = {MetadataXmlStatus::Available, issue.diagnostic};
    } else if (found_domain_item &&
               (issue.status == MetadataXmlStatus::Missing ||
                issue.status == MetadataXmlStatus::Empty)) {
        result.inspection = std::move(issue);
    } else {
        result.inspection = {MetadataXmlStatus::Empty,
            found_domain_item ? "domain items have no XML definitions"
                              : "workspace contains no domain definitions"};
    }
    return result;
}

std::vector<RelationshipClassInfo>
MetadataReader::read_relationship_classes() const {
    return read_relationship_classes_result().relationships;
}

WorkspaceRelationshipClassesReadResult
MetadataReader::read_relationship_classes_result() const {
    WorkspaceRelationshipClassesReadResult result;
    if (!resolver_.resolve("GDB_Items")) {
        result.inspection = {MetadataXmlStatus::Missing,
                             "GDB_Items is missing from GDB_SystemCatalog"};
        return result;
    }
    metadata_detail::ParsedTableRows items;
    if (!metadata_detail::load_table_rows(resolver_, "GDB_Items", items)) {
        result.inspection = {MetadataXmlStatus::Unavailable,
                             "GDB_Items could not be read to inspect relationship definitions"};
        return result;
    }

    std::unordered_map<std::string, std::string> item_type_names;
    metadata_detail::ParsedTableRows item_types;
    if (metadata_detail::load_table_rows(resolver_, "GDB_ItemTypes", item_types)) {
        for (const auto& row : item_types.rows) {
            const auto uuid = metadata_detail::lookup_text(item_types.columns, row, "UUID");
            const auto name = metadata_detail::lookup_text(item_types.columns, row, "Name");
            if (!uuid.empty() && !name.empty()) {
                item_type_names.emplace(metadata_detail::lower(uuid), name);
            }
        }
    }

    std::unordered_set<std::string> relationship_item_uuids;
    MetadataXmlInspection issue;
    for (const auto& row : items.rows) {
        const auto uuid = metadata_detail::lower(metadata_detail::lookup_text(items.columns, row, "UUID"));
        const auto type_uuid = metadata_detail::lower(metadata_detail::lookup_text(items.columns, row, "Type"));
        const auto type = item_type_names.find(type_uuid);
        const bool is_relationship_item = type != item_type_names.end() &&
            metadata_detail::lower(type->second).find("relationship class") != std::string::npos;
        if (!is_relationship_item && !item_type_names.empty()) continue;

        const auto definition =
            metadata_detail::lookup_optional_text(items.columns, row, "Definition");
        if (!definition) {
            if (is_relationship_item && issue.status == MetadataXmlStatus::Missing) {
                issue = {MetadataXmlStatus::Missing,
                         "a relationship class item has a NULL Definition field"};
            }
            continue;
        }
        const auto inspection = inspect_metadata_xml(
            std::string_view(*definition), MetadataXmlKind::RelationshipClass);
        if (inspection.status == MetadataXmlStatus::Available) {
            relationship_item_uuids.insert(uuid);
        } else if (is_relationship_item &&
                   (inspection.status == MetadataXmlStatus::Malformed ||
                    inspection.status == MetadataXmlStatus::UnknownStructure)) {
            if (issue.status != MetadataXmlStatus::Malformed ||
                inspection.status == MetadataXmlStatus::Malformed) {
                issue = inspection;
            }
        } else if (is_relationship_item &&
                   inspection.status == MetadataXmlStatus::Empty &&
                   issue.status == MetadataXmlStatus::Missing) {
            issue = inspection;
        }
    }

    std::unordered_map<std::string, LayerMetadata> items_by_name;
    std::vector<LayerMetadata> all_items;
    all_items.reserve(items.rows.size());
    for (const auto& row : items.rows) {
        const std::string uuid = metadata_detail::lookup_text(items.columns, row, "UUID");
        std::optional<LayerMetadata> decoded;
        if (!uuid.empty()) {
            decoded = metadata_detail::decode_layer_metadata_by_uuid(items.columns, row, uuid);
        }
        if (!decoded) {
            decoded = decode_layer_metadata_row(
                items.columns, row, metadata_detail::lookup_text(items.columns, row, "Name"));
        }
        if (!decoded) continue;
        items_by_name.emplace(metadata_detail::lower(decoded->name), *decoded);
        all_items.push_back(std::move(*decoded));
    }

    for (const auto& item : all_items) {
        if (relationship_item_uuids.find(metadata_detail::lower(item.uuid)) ==
                relationship_item_uuids.end() &&
            item.dataset_type != "esriDTRelationshipClass") {
            continue;
        }
        auto relationship = decode_relationship_class_definition_xml(item);
        for (const auto& name : relationship.origin_class_names) {
            const auto found = items_by_name.find(metadata_detail::lower(name));
            relationship.origin_class_paths.push_back(
                found == items_by_name.end()
                    ? std::string{}
                    : (found->second.catalog_path.empty()
                           ? found->second.path
                           : found->second.catalog_path));
            relationship.origin_class_uuids.push_back(
                found == items_by_name.end() ? std::string{}
                                             : found->second.uuid);
        }
        for (const auto& name : relationship.destination_class_names) {
            const auto found = items_by_name.find(metadata_detail::lower(name));
            relationship.destination_class_paths.push_back(
                found == items_by_name.end()
                    ? std::string{}
                    : (found->second.catalog_path.empty()
                           ? found->second.path
                           : found->second.catalog_path));
            relationship.destination_class_uuids.push_back(
                found == items_by_name.end() ? std::string{}
                                             : found->second.uuid);
        }
        result.relationships.push_back(std::move(relationship));
    }

    if (issue.status == MetadataXmlStatus::Malformed ||
        issue.status == MetadataXmlStatus::UnknownStructure) {
        result.inspection = std::move(issue);
    } else if (!result.relationships.empty()) {
        result.inspection = {MetadataXmlStatus::Available, {}};
    } else if (issue.status == MetadataXmlStatus::Empty) {
        result.inspection = std::move(issue);
    } else {
        result.inspection = {MetadataXmlStatus::Empty,
                             "workspace contains no relationship class definitions"};
    }

    result.attachments = summarize_attachment_relationships(
        result.relationships, resolver_);
    if (result.attachments.empty() &&
        (result.inspection.status == MetadataXmlStatus::Available ||
         result.inspection.status == MetadataXmlStatus::Empty)) {
        result.attachments_inspection = {
            MetadataXmlStatus::Empty,
            "workspace contains no attachment relationships"};
    } else {
        result.attachments_inspection = result.inspection;
    }
    return result;
}

WorkspaceAttachmentsReadResult
MetadataReader::read_attachment_relationships_result() const {
    auto relationships = read_relationship_classes_result();
    WorkspaceAttachmentsReadResult result;
    result.attachments = std::move(relationships.attachments);
    result.inspection = std::move(relationships.attachments_inspection);
    return result;
}

std::vector<AttachmentRelationshipInfo>
MetadataReader::summarize_attachment_relationships(
        const std::vector<RelationshipClassInfo>& relationships,
        const CatalogResolver& resolver) {
    constexpr std::string_view attachment_suffix = "__attach";
    const auto has_attachment_suffix = [attachment_suffix](
            const std::string& name) {
        const auto normalized = metadata_detail::lower(name);
        return normalized.size() >= attachment_suffix.size() &&
            normalized.compare(normalized.size() - attachment_suffix.size(),
                               attachment_suffix.size(), attachment_suffix) == 0;
    };
    const auto endpoint_value = [](const std::vector<std::string>& values,
                                   std::size_t index) -> std::string {
        return index < values.size() ? values[index] : std::string{};
    };

    std::vector<AttachmentRelationshipInfo> result;
    for (const auto& relationship : relationships) {
        if (!relationship.is_attachment_relationship) continue;

        bool table_is_origin = false;
        std::size_t table_index = 0;
        bool suffix_identified = false;
        for (std::size_t index = 0;
             index < relationship.destination_class_names.size(); ++index) {
            if (has_attachment_suffix(
                    relationship.destination_class_names[index])) {
                table_index = index;
                suffix_identified = true;
                break;
            }
        }
        if (!suffix_identified) {
            for (std::size_t index = 0;
                 index < relationship.origin_class_names.size(); ++index) {
                if (has_attachment_suffix(
                        relationship.origin_class_names[index])) {
                    table_is_origin = true;
                    table_index = index;
                    suffix_identified = true;
                    break;
                }
            }
        }

        AttachmentRelationshipInfo attachment;
        attachment.relationship_uuid = relationship.uuid;
        attachment.relationship_name = relationship.name;
        attachment.relationship_path = relationship.path;
        attachment.cardinality = relationship.cardinality;
        attachment.keys = relationship.keys;
        attachment.raw_definition = relationship.raw_definition;
        attachment.attachment_table_inferred = !suffix_identified;

        if (suffix_identified && table_is_origin) {
            attachment.attachment_table_name = endpoint_value(
                relationship.origin_class_names, table_index);
            attachment.attachment_table_uuid = endpoint_value(
                relationship.origin_class_uuids, table_index);
            attachment.attachment_table_path = endpoint_value(
                relationship.origin_class_paths, table_index);
            if (!relationship.destination_class_names.empty()) {
                attachment.origin_class_name =
                    relationship.destination_class_names.front();
                attachment.origin_class_uuid = endpoint_value(
                    relationship.destination_class_uuids, 0);
                attachment.origin_class_path = endpoint_value(
                    relationship.destination_class_paths, 0);
            }
        } else {
            if (relationship.destination_class_names.empty() &&
                !relationship.origin_class_names.empty()) {
                table_is_origin = true;
                table_index = 0;
            }
            const auto& table_names = table_is_origin
                ? relationship.origin_class_names
                : relationship.destination_class_names;
            const auto& table_uuids = table_is_origin
                ? relationship.origin_class_uuids
                : relationship.destination_class_uuids;
            const auto& table_paths = table_is_origin
                ? relationship.origin_class_paths
                : relationship.destination_class_paths;
            attachment.attachment_table_name =
                endpoint_value(table_names, table_index);
            attachment.attachment_table_uuid =
                endpoint_value(table_uuids, table_index);
            attachment.attachment_table_path =
                endpoint_value(table_paths, table_index);

            const auto& origin_names = table_is_origin
                ? relationship.destination_class_names
                : relationship.origin_class_names;
            const auto& origin_uuids = table_is_origin
                ? relationship.destination_class_uuids
                : relationship.origin_class_uuids;
            const auto& origin_paths = table_is_origin
                ? relationship.destination_class_paths
                : relationship.origin_class_paths;
            if (!origin_names.empty()) {
                attachment.origin_class_name = origin_names.front();
                attachment.origin_class_uuid = endpoint_value(origin_uuids, 0);
                attachment.origin_class_path = endpoint_value(origin_paths, 0);
            }
        }

        if (attachment.attachment_table_path.empty()) {
            attachment.attachment_table_path = attachment.attachment_table_name;
        }
        if (attachment.origin_class_path.empty()) {
            attachment.origin_class_path = attachment.origin_class_name;
        }
        attachment.attachment_table_present =
            !attachment.attachment_table_name.empty() &&
            resolver.resolve(attachment.attachment_table_name).has_value();
        result.push_back(std::move(attachment));
    }
    return result;
}

AdvancedObjectKind MetadataReader::classify_advanced_object(
        const std::string& type_name,
        const std::string& dataset_type,
        const std::string& geometry_type) {
    const std::string type = metadata_detail::lower(type_name);
    const std::string dataset = metadata_detail::lower(dataset_type);
    const std::string geometry = metadata_detail::lower(geometry_type);
    const auto contains = [](const std::string& value,
                             std::string_view fragment) {
        return value.find(fragment) != std::string::npos;
    };
    if (contains(type, "annotation") || contains(dataset, "annotation") ||
        contains(geometry, "annotation")) {
        return AdvancedObjectKind::Annotation;
    }
    if (contains(type, "dimension") || contains(dataset, "dimension") ||
        contains(geometry, "dimension")) {
        return AdvancedObjectKind::Dimension;
    }
    if (contains(type, "topology") || contains(dataset, "topology")) {
        return AdvancedObjectKind::Topology;
    }
    if (contains(type, "geometric network") ||
        contains(dataset, "geometric network")) {
        return AdvancedObjectKind::GeometricNetwork;
    }
    if (contains(type, "network dataset") ||
        contains(dataset, "network dataset")) {
        return AdvancedObjectKind::NetworkDataset;
    }
    if (contains(type, "network diagram") ||
        contains(dataset, "network diagram")) {
        return AdvancedObjectKind::NetworkDiagram;
    }
    if (contains(type, "trace network") ||
        contains(dataset, "trace network")) {
        return AdvancedObjectKind::TraceNetwork;
    }
    if (contains(type, "utility network") ||
        contains(dataset, "utility network")) {
        return AdvancedObjectKind::UtilityNetwork;
    }
    if (contains(type, "parcel fabric") ||
        contains(dataset, "parcel fabric")) {
        return AdvancedObjectKind::ParcelFabric;
    }
    if (contains(type, "terrain") || contains(dataset, "terrain")) {
        return AdvancedObjectKind::Terrain;
    }
    if (contains(type, "mosaic dataset") ||
        contains(dataset, "mosaic dataset")) {
        return AdvancedObjectKind::MosaicDataset;
    }
    if (type == "tin" || contains(dataset, "tin")) {
        return AdvancedObjectKind::Tin;
    }
    return AdvancedObjectKind::None;
}

/** 读取指定图层的字段-域绑定。 */
std::vector<FieldDomainBinding> MetadataReader::read_field_domain_bindings(
        const std::string& layer_name) const {
    const auto metadata = read_layer_metadata(layer_name);
    if (!metadata) return {};
    const auto domains = read_workspace_domains();
    return decode_field_domain_bindings_xml(metadata->definition, domains);
}

/**
 * 读取 GDB_Items / GDB_ItemRelationships / GDB_ItemRelationshipTypes 三表
 * 关联数据，生成关系摘要列表。
 */
std::vector<RelationshipSummary> MetadataReader::read_relationship_summaries() const {
    metadata_detail::ParsedTableRows items;
    metadata_detail::ParsedTableRows relationships;
    metadata_detail::ParsedTableRows relationship_types;
    if (!metadata_detail::load_table_rows(resolver_, "GDB_Items", items)) return {};
    if (!metadata_detail::load_table_rows(resolver_, "GDB_ItemRelationships", relationships)) return {};
    if (!metadata_detail::load_table_rows(resolver_, "GDB_ItemRelationshipTypes", relationship_types)) return {};

    std::unordered_map<std::string, LayerMetadata> items_by_uuid;
    for (const auto& row : items.rows) {
        if (const auto decoded = metadata_detail::decode_layer_metadata_by_uuid(items.columns, row,
                                                               metadata_detail::lookup_text(items.columns, row, "UUID"))) {
            items_by_uuid.emplace(metadata_detail::lower(decoded->uuid), *decoded);
        }
    }

    struct RelationshipTypeSummary {
        std::string name;
        std::string forward_label;
        std::string backward_label;
        bool is_containment = false;
    };
    std::unordered_map<std::string, RelationshipTypeSummary> type_by_uuid;
    for (const auto& row : relationship_types.rows) {
        const std::string uuid = metadata_detail::lookup_text(relationship_types.columns, row, "UUID");
        if (uuid.empty()) continue;
        RelationshipTypeSummary type;
        type.name = metadata_detail::lookup_text(relationship_types.columns, row, "Name");
        type.forward_label = metadata_detail::lookup_text(relationship_types.columns, row, "ForwardLabel");
        type.backward_label = metadata_detail::lookup_text(relationship_types.columns, row, "BackwardLabel");
        type.is_containment = metadata_detail::as_int(row.field_values[relationship_types.columns["iscontainment"]]) != 0;
        type_by_uuid.emplace(metadata_detail::lower(uuid), std::move(type));
    }

    std::vector<RelationshipSummary> summaries;
    summaries.reserve(relationships.rows.size());
    for (const auto& row : relationships.rows) {
        RelationshipSummary summary;
        summary.uuid = metadata_detail::lookup_text(relationships.columns, row, "UUID");
        summary.origin_uuid = metadata_detail::lookup_text(relationships.columns, row, "OriginID");
        summary.destination_uuid = metadata_detail::lookup_text(relationships.columns, row, "DestID");
        summary.type_uuid = metadata_detail::lookup_text(relationships.columns, row, "Type");

        const auto type_it = type_by_uuid.find(metadata_detail::lower(summary.type_uuid));
        if (type_it != type_by_uuid.end()) {
            summary.type_name = type_it->second.name;
            summary.forward_label = type_it->second.forward_label;
            summary.backward_label = type_it->second.backward_label;
            summary.is_containment = type_it->second.is_containment;
        }

        const auto origin_it = items_by_uuid.find(metadata_detail::lower(summary.origin_uuid));
        if (origin_it != items_by_uuid.end()) {
            summary.origin_name = origin_it->second.name;
            summary.origin_path = origin_it->second.catalog_path.empty()
                ? origin_it->second.path : origin_it->second.catalog_path;
        }
        const auto dest_it = items_by_uuid.find(metadata_detail::lower(summary.destination_uuid));
        if (dest_it != items_by_uuid.end()) {
            summary.destination_name = dest_it->second.name;
            summary.destination_path = dest_it->second.catalog_path.empty()
                ? dest_it->second.path : dest_it->second.catalog_path;
        }
        summaries.push_back(std::move(summary));
    }
    return summaries;
}

/**
 * 读取关系类定义（包括基数、外键映射、类型层级）。
 *
 * 联合 GDB_Items / GDB_ItemTypes / GDB_ItemRelationships / GDB_ItemRelationshipTypes
 * 四表数据，构建完整的关系类信息。
 */
std::vector<RelationshipClassDefinition> MetadataReader::read_relationship_class_definitions() const {
    metadata_detail::ParsedTableRows items;
    metadata_detail::ParsedTableRows item_types;
    metadata_detail::ParsedTableRows relationships;
    metadata_detail::ParsedTableRows relationship_types;
    if (!metadata_detail::load_table_rows(resolver_, "GDB_Items", items)) return {};
    if (!metadata_detail::load_table_rows(resolver_, "GDB_ItemTypes", item_types)) return {};
    if (!metadata_detail::load_table_rows(resolver_, "GDB_ItemRelationships", relationships)) return {};
    if (!metadata_detail::load_table_rows(resolver_, "GDB_ItemRelationshipTypes", relationship_types)) return {};

    std::unordered_map<std::string, LayerMetadata> items_by_uuid;
    for (const auto& row : items.rows) {
        const std::string uuid = metadata_detail::lookup_text(items.columns, row, "UUID");
        if (uuid.empty()) continue;
        if (const auto decoded = metadata_detail::decode_layer_metadata_by_uuid(items.columns, row, uuid)) {
            items_by_uuid.emplace(metadata_detail::lower(decoded->uuid), *decoded);
        }
    }

    struct ItemTypeInfo {
        std::string name;
        std::string parent_type_uuid;
    };
    std::unordered_map<std::string, ItemTypeInfo> item_types_by_uuid;
    for (const auto& row : item_types.rows) {
        const std::string uuid = metadata_detail::lookup_text(item_types.columns, row, "UUID");
        if (uuid.empty()) continue;
        ItemTypeInfo info;
        info.name = metadata_detail::lookup_text(item_types.columns, row, "Name");
        info.parent_type_uuid = metadata_detail::lookup_text(item_types.columns, row, "ParentTypeID");
        item_types_by_uuid.emplace(metadata_detail::lower(uuid), std::move(info));
    }

    struct RelationshipTypeInfo {
        std::string name;
        std::string origin_item_type_uuid;
        std::string destination_item_type_uuid;
        std::string forward_label;
        std::string backward_label;
        bool is_containment = false;
    };
    std::unordered_map<std::string, RelationshipTypeInfo> relationship_types_by_uuid;
    for (const auto& row : relationship_types.rows) {
        const std::string uuid = metadata_detail::lookup_text(relationship_types.columns, row, "UUID");
        if (uuid.empty()) continue;
        RelationshipTypeInfo info;
        info.name = metadata_detail::lookup_text(relationship_types.columns, row, "Name");
        info.origin_item_type_uuid = metadata_detail::lookup_text(relationship_types.columns, row, "OrigItemTypeID");
        info.destination_item_type_uuid = metadata_detail::lookup_text(relationship_types.columns, row, "DestItemTypeID");
        info.forward_label = metadata_detail::lookup_text(relationship_types.columns, row, "ForwardLabel");
        info.backward_label = metadata_detail::lookup_text(relationship_types.columns, row, "BackwardLabel");
        info.is_containment =
            metadata_detail::as_int(row.field_values[relationship_types.columns["iscontainment"]]) != 0;
        relationship_types_by_uuid.emplace(metadata_detail::lower(uuid), std::move(info));
    }

    std::vector<RelationshipClassDefinition> definitions;
    definitions.reserve(relationships.rows.size());
    for (const auto& row : relationships.rows) {
        RelationshipClassDefinition def;
        def.relationship_uuid = metadata_detail::lookup_text(relationships.columns, row, "UUID");
        def.relationship_type_uuid = metadata_detail::lookup_text(relationships.columns, row, "Type");
        def.origin_item_uuid = metadata_detail::lookup_text(relationships.columns, row, "OriginID");
        def.destination_item_uuid = metadata_detail::lookup_text(relationships.columns, row, "DestID");
        def.attributes = metadata_detail::lookup_text(relationships.columns, row, "Attributes");
        if (!def.attributes.empty()) {
            const auto attrs = decode_relationship_class_attributes_xml(def.attributes);
            def.cardinality = attrs.cardinality;
            def.notification = attrs.notification;
            def.origin_primary_key = attrs.origin_primary_key;
            def.origin_foreign_key = attrs.origin_foreign_key;
            def.destination_primary_key = attrs.destination_primary_key;
            def.destination_foreign_key = attrs.destination_foreign_key;
        }
        const auto properties_it = relationships.columns.find("properties");
        if (properties_it != relationships.columns.end() &&
            properties_it->second < row.field_values.size()) {
            def.properties = metadata_detail::as_int(row.field_values[properties_it->second]);
        }

        const auto rel_type_it = relationship_types_by_uuid.find(metadata_detail::lower(def.relationship_type_uuid));
        if (rel_type_it != relationship_types_by_uuid.end()) {
            def.relationship_type_name = rel_type_it->second.name;
            def.origin_item_type_uuid = rel_type_it->second.origin_item_type_uuid;
            def.destination_item_type_uuid = rel_type_it->second.destination_item_type_uuid;
            def.forward_label = rel_type_it->second.forward_label;
            def.backward_label = rel_type_it->second.backward_label;
            def.is_containment = rel_type_it->second.is_containment;
        }

        const auto origin_type_it = item_types_by_uuid.find(metadata_detail::lower(def.origin_item_type_uuid));
        if (origin_type_it != item_types_by_uuid.end()) {
            def.origin_item_type_name = origin_type_it->second.name;
        }
        const auto dest_type_it = item_types_by_uuid.find(metadata_detail::lower(def.destination_item_type_uuid));
        if (dest_type_it != item_types_by_uuid.end()) {
            def.destination_item_type_name = dest_type_it->second.name;
        }

        const auto origin_item_it = items_by_uuid.find(metadata_detail::lower(def.origin_item_uuid));
        if (origin_item_it != items_by_uuid.end()) {
            def.origin_item_name = origin_item_it->second.name;
            def.origin_item_path = origin_item_it->second.catalog_path.empty()
                ? origin_item_it->second.path : origin_item_it->second.catalog_path;
        }
        const auto dest_item_it = items_by_uuid.find(metadata_detail::lower(def.destination_item_uuid));
        if (dest_item_it != items_by_uuid.end()) {
            def.destination_item_name = dest_item_it->second.name;
            def.destination_item_path = dest_item_it->second.catalog_path.empty()
                ? dest_item_it->second.path : dest_item_it->second.catalog_path;
        }
        definitions.push_back(std::move(def));
    }
    return definitions;
}

/** 对图层列表按目录路径分组，生成数据集组摘要。 */

}  // namespace explorgdb
