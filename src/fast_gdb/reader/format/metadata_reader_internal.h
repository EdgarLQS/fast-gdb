// 文件说明：fast-gdb 源码实现。
// 实现职责：metadata_reader 拆分后各 TU 共用的私有 XML/系统表助手
// （定义在 metadata_reader_xml_helpers.cpp，不安装、不导出）。

#ifndef EXPLORGDB_METADATA_READER_INTERNAL_H
#define EXPLORGDB_METADATA_READER_INTERNAL_H

#include "catalog_resolver.h"
#include "explorgdb_types.h"
#include "metadata_reader.h"
#include "pugixml.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace explorgdb {
namespace metadata_detail {

// 既有实现签名使用值传参的 XML 节点；与实现保持一致。
using XmlNode = pugi::xml_node;
using XmlStringView = std::string_view;

// ========== 内部记录表抽象 ==========

struct ParsedTableRows {
    std::unordered_map<std::string, size_t> columns;  // 小写列名 → 索引
    std::vector<FeatureRecord> rows;
};

// ========== 字段值辅助 ==========

using FieldValue = explorgdb::FieldValue;

std::string lower(std::string value);
int as_int(const FieldValue& value);
std::string as_string(const FieldValue& value);
std::string as_text(const FieldValue& value);
std::string digest_rows(const ParsedTableRows& table);
std::string lookup_text(const std::unordered_map<std::string, size_t>& columns,
                        const FeatureRecord& row, const char* name);
bool lookup_has_value(const std::unordered_map<std::string, size_t>& columns,
                      const FeatureRecord& row, const char* name);
std::optional<std::string> lookup_optional_text(
        const std::unordered_map<std::string, size_t>& columns,
        const FeatureRecord& row, const char* name);
bool matches_name(const std::string& candidate, const std::string& requested);

// ========== XML 辅助 ==========

std::string_view local_name(std::string_view qualified_name);
bool is_element_named(XmlNode node, std::string_view name);
void find_elements(XmlNode parent, std::string_view name,
                   std::vector<XmlNode>& out);
XmlNode find_element(XmlNode parent, std::string_view name);
void append_text(XmlNode node, std::string& out);
std::string trim(std::string value);
std::string node_text(XmlNode node);
std::string node_attribute(XmlNode node, std::string_view wanted);
std::string serialize_node(XmlNode node);
bool parse_xml(const std::string& text, pugi::xml_document& document);
std::string normalize_uuid(std::string value);
bool xml_boolean(const std::string& value);
std::optional<bool> optional_xml_boolean(const std::string& value);
void assign_definition_summary(const std::string& definition,
                               LayerMetadata& metadata);

// ========== 系统表读取 ==========

const DomainInfo* find_domain_by_name(
        const std::vector<DomainInfo>& domains,
        const std::string& domain_name);
bool load_table_rows(const CatalogResolver& resolver,
                     const std::string& table_name, ParsedTableRows& out);

struct CatalogItemsRead {
    bool table_loaded = false;
    std::string diagnostic;
    std::vector<FieldDescriptor> fields;
    std::unordered_map<std::string, size_t> columns;
    std::vector<std::pair<RowSlot, FeatureRecord>> rows;
    RowSlot physical_row_slots = 0;
    size_t active_rows = 0;
    size_t decoded_rows = 0;
    std::vector<CatalogIntegrityIssue> issues;
};

CatalogItemsRead load_catalog_items(const CatalogResolver& resolver);
CatalogObjectSummary summarize_catalog_object(
        std::uint64_t row_slot,
        const std::unordered_map<std::string, size_t>& columns,
        const FeatureRecord& row);
CatalogObject materialize_catalog_object(
        RowSlot row_slot, const std::vector<FieldDescriptor>& fields,
        const std::unordered_map<std::string, size_t>& columns,
        const FeatureRecord& row);
std::optional<LayerMetadata> decode_layer_metadata_by_uuid(
        const std::unordered_map<std::string, size_t>& columns,
        const FeatureRecord& row, const std::string& requested_uuid);
std::string parent_catalog_path(const std::string& path);
std::unordered_map<std::string, std::string> load_item_type_names(
        const CatalogResolver& resolver);
void enrich_catalog_object_summary(
        CatalogObjectSummary& summary,
        const std::optional<std::string>& definition,
        const std::unordered_map<std::string, std::string>& item_type_names,
        const CatalogResolver& resolver);

}  // namespace metadata_detail
}  // namespace explorgdb

#endif  // EXPLORGDB_METADATA_READER_INTERNAL_H
