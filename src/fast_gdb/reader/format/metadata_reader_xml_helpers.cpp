// 文件说明：fast-gdb 源码实现。
// 实现职责：承载 XML 解析与系统表读取助手（metadata_reader 拆分子 TU，私有助手，不安装、不导出）。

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
// ========== 字段值辅助 ==========

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

int as_int(const FieldValue& value) {
    if (const auto* v = std::get_if<int32_t>(&value)) return *v;
    if (const auto* v = std::get_if<int64_t>(&value)) return static_cast<int>(*v);
    return 0;
}

std::string as_string(const FieldValue& value) {
    if (const auto* v = std::get_if<std::string>(&value)) return *v;
    return {};
}

std::string as_text(const FieldValue& value) {
    if (const auto* v = std::get_if<std::string>(&value)) return *v;
    if (const auto* v = std::get_if<int32_t>(&value)) return std::to_string(*v);
    if (const auto* v = std::get_if<int64_t>(&value)) return std::to_string(*v);
    if (const auto* v = std::get_if<double>(&value)) return std::to_string(*v);
    return {};
}

std::string digest_rows(const ParsedTableRows& table) {
    uint64_t hash = 1469598103934665603ULL;
    const auto mix = [&](uint8_t byte) { hash = (hash ^ byte) * 1099511628211ULL; };
    std::vector<std::string> column_names;
    column_names.reserve(table.columns.size());
    for (const auto& column : table.columns) column_names.push_back(column.first);
    std::sort(column_names.begin(), column_names.end());
    for (const auto& column : column_names) {
        for (const auto byte : column) mix(static_cast<uint8_t>(byte));
    }
    for (const auto& row : table.rows) {
        for (const auto& value : row.field_values) {
            const auto text = as_text(value);
            for (const auto byte : text) mix(static_cast<uint8_t>(byte));
            if (const auto* bytes = std::get_if<std::vector<uint8_t>>(&value)) {
                for (const auto byte : *bytes) mix(byte);
            }
            mix(0xffU);
        }
    }
    std::ostringstream result;
    result << std::hex << hash;
    return result.str();
}

/** 从行记录的指定列名查询文本值。 */
std::string lookup_text(const std::unordered_map<std::string, size_t>& columns,
                        const FeatureRecord& row,
                        const char* name) {
    const auto it = columns.find(lower(name));
    if (it == columns.end() || it->second >= row.field_values.size()) return {};
    return as_text(row.field_values[it->second]);
}

bool lookup_has_value(const std::unordered_map<std::string, size_t>& columns,
                      const FeatureRecord& row,
                      const char* name) {
    const auto it = columns.find(lower(name));
    return it != columns.end() && it->second < row.field_values.size() &&
           !std::holds_alternative<std::nullptr_t>(row.field_values[it->second]);
}

std::optional<std::string> lookup_optional_text(
        const std::unordered_map<std::string, size_t>& columns,
        const FeatureRecord& row,
        const char* name) {
    if (!lookup_has_value(columns, row, name)) return std::nullopt;
    const auto it = columns.find(lower(name));
    return as_text(row.field_values[it->second]);
}

bool matches_name(const std::string& candidate, const std::string& requested) {
    return !candidate.empty() && lower(candidate) == lower(requested);
}

// ========== XML 解析辅助 ==========

std::string_view local_name(std::string_view qualified_name) {
    const auto separator = qualified_name.find_last_of(':');
    return separator == std::string_view::npos
        ? qualified_name : qualified_name.substr(separator + 1);
}

bool is_element_named(pugi::xml_node node, std::string_view name) {
    return node.type() == pugi::node_element &&
           (name.empty() || local_name(node.name()) == local_name(name));
}

void find_elements(pugi::xml_node parent, std::string_view name,
                   std::vector<pugi::xml_node>& result) {
    for (auto child : parent.children()) {
        if (child.type() != pugi::node_element) continue;
        if (is_element_named(child, name)) result.push_back(child);
        find_elements(child, name, result);
    }
}

pugi::xml_node find_element(pugi::xml_node parent, std::string_view name) {
    for (auto child : parent.children()) {
        if (child.type() != pugi::node_element) continue;
        if (is_element_named(child, name)) return child;
        const auto nested = find_element(child, name);
        if (nested) return nested;
    }
    return {};
}

void append_text(pugi::xml_node node, std::string& result) {
    for (auto child : node.children()) {
        if (child.type() == pugi::node_pcdata ||
            child.type() == pugi::node_cdata) {
            result += child.value();
        } else if (child.type() == pugi::node_element) {
            append_text(child, result);
        }
    }
}

std::string trim(std::string value);

std::string node_text(pugi::xml_node node) {
    std::string result;
    append_text(node, result);
    return trim(std::move(result));
}

std::string node_attribute(pugi::xml_node node, std::string_view wanted) {
    for (const auto attribute : node.attributes()) {
        const std::string_view actual(attribute.name());
        if (actual == wanted || local_name(actual) == local_name(wanted)) {
            return attribute.value();
        }
    }
    return {};
}

struct XmlStringWriter final : pugi::xml_writer {
    std::string value;
    void write(const void* data, std::size_t size) override {
        value.append(static_cast<const char*>(data), size);
    }
};

std::string serialize_node(pugi::xml_node node) {
    XmlStringWriter writer;
    node.print(writer, "", pugi::format_raw, pugi::encoding_utf8);
    return std::move(writer.value);
}

bool parse_xml(const std::string& xml, pugi::xml_document& document) {
    return document.load_buffer(xml.data(), xml.size(), pugi::parse_default,
                                pugi::encoding_auto).status == pugi::status_ok;
}

std::string trim(std::string value) {
    const auto begin = value.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return {};
    const auto end = value.find_last_not_of(" \t\r\n");
    return value.substr(begin, end - begin + 1);
}

std::string normalize_uuid(std::string value) {
    value = lower(trim(std::move(value)));
    std::string normalized;
    normalized.reserve(value.size());
    for (const unsigned char byte : value) {
        if (byte == '{' || byte == '}' || byte == '-') continue;
        normalized.push_back(static_cast<char>(byte));
    }
    return normalized;
}

bool xml_boolean(const std::string& value) {
    const auto normalized = lower(trim(value));
    return normalized == "true" || normalized == "1" ||
           normalized == "yes";
}

std::optional<bool> optional_xml_boolean(const std::string& value) {
    const auto normalized = lower(trim(value));
    if (normalized == "true" || normalized == "1" ||
        normalized == "yes") {
        return true;
    }
    if (normalized == "false" || normalized == "0" ||
        normalized == "no") {
        return false;
    }
    return std::nullopt;
}

void assign_definition_summary(const std::string& xml, LayerMetadata& metadata) {
    pugi::xml_document document;
    if (!parse_xml(xml, document)) return;
    metadata.catalog_path = node_text(find_element(document, "CatalogPath"));
    metadata.dataset_type = node_text(find_element(document, "DatasetType"));
    const auto spatial_index = find_element(document, "HasSpatialIndex");
    if (spatial_index) {
        metadata.has_spatial_index =
            optional_xml_boolean(node_text(spatial_index));
    }
}

// ========== 域名查找 ==========

const DomainInfo* find_domain_by_name(const std::vector<DomainInfo>& domains,
                                      const std::string& domain_name) {
    for (const auto& domain : domains) {
        if (lower(domain.name) == lower(domain_name)) return &domain;
    }
    return nullptr;
}

// ========== 系统表读取 ==========

/** 加载指定系统表的所有记录并建立列名索引。 */
bool load_table_rows(const CatalogResolver& resolver,
                     const std::string& table_name,
                     ParsedTableRows& out) {
    const auto resolved = resolver.resolve(table_name);
    if (!resolved || resolved->tablx_path.empty()) return false;

    GdbTableParser parser(resolved->table_path);
    if (!parser.open() || !parser.load_tablx(resolved->tablx_path)) return false;

    out.columns.clear();
    out.rows.clear();
    for (size_t i = 0; i < parser.fields().size(); ++i) {
        out.columns[lower(parser.fields()[i].name)] = i;
    }
    out.rows.reserve(parser.active_feature_count());
    for (RowSlot fid : parser.active_feature_fids()) {
        FeatureRecord row;
        if (parser.read_record_by_fid(fid, row)) out.rows.push_back(std::move(row));
    }
    return true;
}

CatalogItemsRead load_catalog_items(const CatalogResolver& resolver) {
    CatalogItemsRead result;
    const auto resolved = resolver.resolve("GDB_Items");
    if (!resolved || resolved->tablx_path.empty()) {
        result.diagnostic =
            "GDB_Items is missing from GDB_SystemCatalog or has no tablx";
        return result;
    }

    GdbTableParser parser(resolved->table_path);
    if (!parser.open() || !parser.load_tablx(resolved->tablx_path)) {
        result.diagnostic = "GDB_Items table or tablx could not be parsed";
        return result;
    }
    result.table_loaded = true;
    result.fields = parser.fields();
    for (size_t index = 0; index < result.fields.size(); ++index) {
        result.columns[lower(result.fields[index].name)] = index;
    }
    if (result.columns.find("uuid") == result.columns.end()) {
        result.issues.push_back({
            std::nullopt, {}, CatalogIntegrityIssueCode::MissingRequiredField,
            "GDB_Items schema does not contain the required UUID field"});
    }

    result.physical_row_slots = parser.feature_count();
    for (RowSlot fid : parser.active_feature_fids()) {
        const RowSlot slot = fid;
        ++result.active_rows;

        FeatureRecord row;
        if (!parser.read_record_by_fid(fid, row)) {
            result.issues.push_back({
                slot, {},
                CatalogIntegrityIssueCode::RowReadFailed,
                "active GDB_Items row could not be decoded"});
            continue;
        }
        if (row.field_values.size() != result.fields.size()) {
            result.issues.push_back({
                slot, lookup_text(
                    result.columns, row, "UUID"),
                CatalogIntegrityIssueCode::RowShapeMismatch,
                "decoded field count does not match the GDB_Items schema"});
            continue;
        }
        ++result.decoded_rows;
        result.rows.emplace_back(fid, std::move(row));
    }
    return result;
}

CatalogObjectSummary summarize_catalog_object(
        uint64_t row_slot,
        const std::unordered_map<std::string, size_t>& columns,
        const FeatureRecord& row) {
    CatalogObjectSummary summary;
    summary.row_slot = row_slot;
    summary.uuid = lookup_text(columns, row, "UUID");
    summary.name = lookup_text(columns, row, "Name");
    summary.physical_name = lookup_text(columns, row, "PhysicalName");
    summary.path = lookup_text(columns, row, "Path");
    summary.type = lookup_text(columns, row, "Type");
    summary.definition_present = lookup_has_value(columns, row, "Definition");
    if (summary.definition_present) {
        summary.definition_size =
            lookup_text(columns, row, "Definition").size();
    }
    return summary;
}

CatalogObject materialize_catalog_object(
        RowSlot row_slot,
        const std::vector<FieldDescriptor>& fields,
        const std::unordered_map<std::string, size_t>& columns,
        const FeatureRecord& row) {
    CatalogObject object;
    object.summary = summarize_catalog_object(row_slot, columns, row);
    object.definition_present = object.summary.definition_present;
    object.raw_definition = lookup_text(columns, row, "Definition");
    object.attributes.reserve(fields.size());
    for (size_t index = 0; index < fields.size(); ++index) {
        object.attributes.push_back({fields[index].name, fields[index].type,
                                     row.field_values[index]});
    }
    return object;
}

/** 按 UUID 从 GDB_Items 表解码单行 LayerMetadata。 */
std::optional<LayerMetadata> decode_layer_metadata_by_uuid(
        const std::unordered_map<std::string, size_t>& columns,
        const FeatureRecord& row,
        const std::string& requested_uuid) {
    const std::string uuid = lookup_text(columns, row, "UUID");
    if (uuid.empty() || lower(uuid) != lower(requested_uuid)) return std::nullopt;

    LayerMetadata metadata;
    metadata.name = lookup_text(columns, row, "Name");
    metadata.path = lookup_text(columns, row, "Path");
    metadata.physical_name = lookup_text(columns, row, "PhysicalName");
    metadata.definition = lookup_text(columns, row, "Definition");
    metadata.definition_present = lookup_has_value(columns, row, "Definition");
    metadata.documentation = lookup_text(columns, row, "Documentation");
    metadata.uuid = uuid;
    metadata.type = lookup_text(columns, row, "Type");
    assign_definition_summary(metadata.definition, metadata);
    for (const auto& entry : columns) {
        if (entry.second >= row.field_values.size()) continue;
        metadata.items.emplace(entry.first, as_text(row.field_values[entry.second]));
        if (const auto* bytes = std::get_if<std::vector<uint8_t>>(
                &row.field_values[entry.second])) {
            metadata.raw_items.emplace(entry.first, *bytes);
        }
    }
    return metadata;
}

/** 获取目录路径的父路径（\ 分隔）。 */
std::string parent_catalog_path(const std::string& path) {
    if (path.empty() || path == "\\") return {};
    const auto pos = path.find_last_of('\\');
    if (pos == std::string::npos || pos == 0) return {};
    return path.substr(0, pos);
}

std::unordered_map<std::string, std::string> load_item_type_names(
        const CatalogResolver& resolver) {
    ParsedTableRows rows;
    std::unordered_map<std::string, std::string> result;
    if (!load_table_rows(resolver, "GDB_ItemTypes", rows)) return result;
    for (const auto& row : rows.rows) {
        const auto uuid = lookup_text(rows.columns, row, "UUID");
        const auto name = lookup_text(rows.columns, row, "Name");
        if (!uuid.empty() && !name.empty()) {
            result.emplace(lower(uuid), name);
        }
    }
    return result;
}

void enrich_catalog_object_summary(
        CatalogObjectSummary& summary,
        const std::optional<std::string>& definition,
        const std::unordered_map<std::string, std::string>& item_type_names,
        const CatalogResolver& resolver) {
    const auto item_type = item_type_names.find(lower(summary.type));
    if (item_type != item_type_names.end()) summary.type_name = item_type->second;

    if (definition.has_value()) {
        pugi::xml_document document;
        if (parse_xml(*definition, document)) {
            summary.dataset_type =
                node_text(find_element(document, "DatasetType"));
            summary.geometry_type =
                node_text(find_element(document, "ShapeType"));
            if (summary.geometry_type.empty()) {
                summary.geometry_type =
                    node_text(find_element(document, "GeometryType"));
            }
        }
    }

    summary.advanced_kind = MetadataReader::classify_advanced_object(
        summary.type_name, summary.dataset_type, summary.geometry_type);
    summary.physical_table_resolves =
        resolver.resolve(summary.name).has_value() ||
        (!summary.physical_name.empty() &&
         resolver.resolve(summary.physical_name).has_value());
    if (summary.advanced_kind == AdvancedObjectKind::None) return;
    summary.semantic_status = definition.has_value()
        ? AdvancedObjectSemanticStatus::RawDefinitionOnly
        : AdvancedObjectSemanticStatus::Unsupported;
}


}  // namespace metadata_detail
}  // namespace explorgdb
