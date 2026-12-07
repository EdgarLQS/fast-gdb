// 文件说明：fast-gdb 源码实现。
// 实现职责：承载数据集分组与目录对象读取（metadata_reader 拆分子 TU，不安装、不导出）。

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

std::vector<DatasetGroupSummary> MetadataReader::summarize_dataset_groups(
        const std::vector<LayerMetadata>& layers) {
    std::map<std::string, DatasetGroupSummary> grouped;
    for (const auto& layer : layers) {
        const std::string path = layer.catalog_path.empty() ? layer.path : layer.catalog_path;
        if (layer.dataset_type == "esriDTFeatureDataset") {
            auto& summary = grouped[path];
            summary.group_path = path;
            summary.raw_definition = layer.definition;
            continue;
        }
        const std::string parent = metadata_detail::parent_catalog_path(path);
        if (parent.empty()) continue;
        auto& summary = grouped[parent];
        summary.group_path = parent;
        summary.member_names.push_back(layer.name);
        summary.member_paths.push_back(path);
        summary.member_raw_definitions.push_back(layer.definition);
    }

    std::vector<DatasetGroupSummary> result;
    result.reserve(grouped.size());
    for (auto& entry : grouped) {
        if (entry.second.member_names.empty() &&
            entry.second.raw_definition.empty()) {
            continue;
        }
        result.push_back(std::move(entry.second));
    }
    return result;
}

/** 从 GDB_Items 表读取所有图层并按目录路径分组。 */
std::vector<DatasetGroupSummary> MetadataReader::read_dataset_group_summaries() const {
    return read_dataset_group_summaries_result().groups;
}

CatalogObjectInventory MetadataReader::read_catalog_object_inventory() const {
    CatalogObjectInventory inventory;
    auto table = metadata_detail::load_catalog_items(resolver_);
    inventory.physical_row_slots = table.physical_row_slots;
    inventory.active_rows = table.active_rows;
    inventory.decoded_rows = table.decoded_rows;
    inventory.issues = std::move(table.issues);
    if (!table.table_loaded) {
        inventory.status = CatalogInventoryStatus::Unavailable;
        inventory.diagnostic = std::move(table.diagnostic);
        return inventory;
    }

    const auto item_type_names = metadata_detail::load_item_type_names(resolver_);
    std::unordered_map<std::string, size_t> object_by_uuid;
    for (const auto& [row_slot, row] : table.rows) {
        auto summary = metadata_detail::summarize_catalog_object(row_slot, table.columns, row);
        metadata_detail::enrich_catalog_object_summary(
            summary,
            metadata_detail::lookup_optional_text(table.columns, row, "Definition"),
            item_type_names, resolver_);
        const auto uuid_key = metadata_detail::normalize_uuid(summary.uuid);
        if (uuid_key.empty()) {
            inventory.issues.push_back({
                row_slot, {}, CatalogIntegrityIssueCode::EmptyUuid,
                "active GDB_Items row has an empty or NULL UUID"});
        } else {
            const auto previous = object_by_uuid.find(uuid_key);
            if (previous != object_by_uuid.end()) {
                inventory.issues.push_back({
                    inventory.objects[previous->second].row_slot, summary.uuid,
                    CatalogIntegrityIssueCode::DuplicateUuid,
                    "UUID occurs in more than one active GDB_Items row"});
                inventory.issues.push_back({
                    row_slot, summary.uuid,
                    CatalogIntegrityIssueCode::DuplicateUuid,
                    "UUID occurs in more than one active GDB_Items row"});
            } else {
                object_by_uuid.emplace(uuid_key, inventory.objects.size());
            }
        }
        inventory.objects.push_back(std::move(summary));
    }

    if (!inventory.issues.empty()) {
        inventory.status = CatalogInventoryStatus::Partial;
        inventory.diagnostic = "GDB_Items inventory has " +
            std::to_string(inventory.issues.size()) +
            " integrity issue(s); inspect the issue list";
    } else if (inventory.active_rows == 0) {
        inventory.status = CatalogInventoryStatus::Empty;
    } else {
        inventory.status = CatalogInventoryStatus::Complete;
    }
    return inventory;
}

CatalogObjectReadResult MetadataReader::read_catalog_object_by_uuid(
        const std::string& uuid) const {
    CatalogObjectReadResult result;
    const std::string normalized_uuid = metadata_detail::normalize_uuid(uuid);
    if (normalized_uuid.empty()) {
        result.status = CatalogObjectReadStatus::InvalidArgument;
        result.diagnostic = "catalog object UUID must not be empty";
        return result;
    }

    auto table = metadata_detail::load_catalog_items(resolver_);
    result.integrity_issues = std::move(table.issues);
    if (!table.table_loaded) {
        result.status = CatalogObjectReadStatus::Unavailable;
        result.diagnostic = std::move(table.diagnostic);
        return result;
    }
    if (table.columns.find("uuid") == table.columns.end()) {
        result.status = CatalogObjectReadStatus::Unavailable;
        result.diagnostic =
            "GDB_Items schema has no UUID field; object lookup is unavailable";
        return result;
    }

    const std::pair<RowSlot, FeatureRecord>* match = nullptr;
    bool duplicate = false;
    std::unordered_map<std::string, uint32_t> seen_uuids;
    for (const auto& item : table.rows) {
        const auto row_uuid = metadata_detail::lookup_text(table.columns, item.second, "UUID");
        if (row_uuid.empty()) {
            result.integrity_issues.push_back({
                item.first, {}, CatalogIntegrityIssueCode::EmptyUuid,
                "active GDB_Items row has an empty or NULL UUID"});
            continue;
        }
        const auto key = metadata_detail::normalize_uuid(row_uuid);
        const auto [previous, inserted] = seen_uuids.emplace(key, item.first);
        if (!inserted) {
            result.integrity_issues.push_back({
                previous->second, row_uuid,
                CatalogIntegrityIssueCode::DuplicateUuid,
                "UUID occurs in more than one active GDB_Items row"});
            result.integrity_issues.push_back({
                item.first, row_uuid,
                CatalogIntegrityIssueCode::DuplicateUuid,
                "UUID occurs in more than one active GDB_Items row"});
            if (key == normalized_uuid) duplicate = true;
        }
        if (key == normalized_uuid) {
            if (match != nullptr) duplicate = true;
            else match = &item;
        }
    }

    if (duplicate) {
        result.status = CatalogObjectReadStatus::Ambiguous;
        result.diagnostic =
            "UUID matches multiple GDB_Items rows; no object was selected";
        return result;
    }
    if (match == nullptr) {
        if (!result.integrity_issues.empty()) {
            result.status = CatalogObjectReadStatus::Unavailable;
            result.diagnostic =
                "UUID was not found, but GDB_Items has unreadable or invalid rows";
        } else {
            result.status = CatalogObjectReadStatus::NotFound;
            result.diagnostic = "UUID does not occur in GDB_Items";
        }
        return result;
    }

    result.object = metadata_detail::materialize_catalog_object(
        match->first, table.fields, table.columns, match->second);
    metadata_detail::enrich_catalog_object_summary(
        result.object->summary,
        metadata_detail::lookup_optional_text(table.columns, match->second, "Definition"),
        metadata_detail::load_item_type_names(resolver_), resolver_);
    if (result.integrity_issues.empty()) {
        result.status = CatalogObjectReadStatus::Available;
    } else {
        result.status = CatalogObjectReadStatus::Partial;
        result.diagnostic =
            "object was read, but the GDB_Items inventory is incomplete";
    }
    return result;
}

WorkspaceDatasetGroupsReadResult
MetadataReader::read_dataset_group_summaries_result() const {
    WorkspaceDatasetGroupsReadResult result;
    if (!resolver_.resolve("GDB_Items")) {
        result.inspection = {MetadataXmlStatus::Missing,
                             "GDB_Items is missing from GDB_SystemCatalog"};
        return result;
    }

    metadata_detail::ParsedTableRows items;
    if (!metadata_detail::load_table_rows(resolver_, "GDB_Items", items)) {
        result.inspection = {MetadataXmlStatus::Unavailable,
                             "GDB_Items could not be read to inspect Feature Dataset definitions"};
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

    std::vector<LayerMetadata> layers;
    bool found_feature_dataset = false;
    bool found_valid_definition = false;
    MetadataXmlInspection issue;
    int issue_priority = 0;
    for (const auto& row : items.rows) {
        const auto uuid = metadata_detail::lookup_text(items.columns, row, "UUID");
        auto decoded = uuid.empty()
            ? std::optional<LayerMetadata>{}
            : metadata_detail::decode_layer_metadata_by_uuid(items.columns, row, uuid);
        LayerMetadata metadata = decoded.value_or(LayerMetadata{});
        if (!decoded) {
            metadata.name = metadata_detail::lookup_text(items.columns, row, "Name");
            metadata.path = metadata_detail::lookup_text(items.columns, row, "Path");
            metadata.physical_name = metadata_detail::lookup_text(items.columns, row, "PhysicalName");
            metadata.definition = metadata_detail::lookup_text(items.columns, row, "Definition");
            metadata.definition_present = metadata_detail::lookup_has_value(
                items.columns, row, "Definition");
            metadata.uuid = uuid;
            metadata.type = metadata_detail::lookup_text(items.columns, row, "Type");
        }
        metadata_detail::assign_definition_summary(metadata.definition, metadata);
        const auto type_uuid = metadata_detail::lower(metadata_detail::lookup_text(items.columns, row, "Type"));
        const auto item_type = item_type_names.find(type_uuid);
        const bool item_type_is_feature_dataset =
            item_type != item_type_names.end() &&
            metadata_detail::lower(item_type->second).find("feature dataset") != std::string::npos;
        const bool is_feature_dataset = item_type_is_feature_dataset ||
            metadata.dataset_type == "esriDTFeatureDataset";
        if (is_feature_dataset) {
            found_feature_dataset = true;
            const auto definition = metadata_detail::lookup_optional_text(
                items.columns, row, "Definition");
            const auto inspection = inspect_metadata_xml(
                definition ? std::optional<std::string_view>(*definition)
                           : std::nullopt,
                MetadataXmlKind::FeatureDataset);
            if (inspection.status == MetadataXmlStatus::Available) {
                found_valid_definition = true;
            } else {
                const auto priority = [](MetadataXmlStatus status) {
                    switch (status) {
                        case MetadataXmlStatus::Malformed: return 5;
                        case MetadataXmlStatus::UnknownStructure: return 4;
                        case MetadataXmlStatus::Missing: return 3;
                        case MetadataXmlStatus::Empty: return 2;
                        default: return 0;
                    }
                };
                if (priority(inspection.status) > issue_priority) {
                    issue = inspection;
                    issue_priority = priority(inspection.status);
                }
            }
        }
        if (metadata.catalog_path.empty() || metadata.catalog_path == "\\") continue;
        if (metadata.dataset_type.empty()) continue;
        layers.push_back(std::move(metadata));
    }

    result.groups = summarize_dataset_groups(layers);
    if (issue_priority > 0) {
        result.inspection = std::move(issue);
    } else if (found_valid_definition) {
        result.inspection = {MetadataXmlStatus::Available, {}};
    } else if (found_feature_dataset) {
        result.inspection = {MetadataXmlStatus::Missing,
                             "Feature Dataset items have no readable definitions"};
    } else {
        result.inspection = {MetadataXmlStatus::Empty,
                             "workspace contains no Feature Dataset definitions"};
    }
    return result;
}



}  // namespace explorgdb
