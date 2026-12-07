// 文件说明：fast-gdb 源码实现。
// 实现职责：承载空间参考、图层元数据与域解码（metadata_reader 拆分子 TU，不安装、不导出）。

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

std::optional<SpatialReferenceInfo> MetadataReader::decode_spatial_reference_row(
        const std::unordered_map<std::string, size_t>& columns,
        const FeatureRecord& row,
        int requested_wkid) {
    const auto wkid_it = columns.find("wkid");
    if (wkid_it == columns.end() || wkid_it->second >= row.field_values.size()) return std::nullopt;
    if (metadata_detail::as_int(row.field_values[wkid_it->second]) != requested_wkid) return std::nullopt;

    SpatialReferenceInfo info;
    info.wkid = requested_wkid;
    const auto assign_int = [&](const char* name, int& target) {
        const auto it = columns.find(metadata_detail::lower(name));
        if (it != columns.end() && it->second < row.field_values.size())
            target = metadata_detail::as_int(row.field_values[it->second]);
    };
    const auto assign_string = [&](const char* name, std::string& target) {
        const auto it = columns.find(metadata_detail::lower(name));
        if (it != columns.end() && it->second < row.field_values.size())
            target = metadata_detail::as_string(row.field_values[it->second]);
    };
    assign_int("LatestWKID", info.latest_wkid);
    assign_string("SRSName", info.name);
    assign_string("WKT", info.wkt);
    if (info.wkt.empty()) assign_string("Definition", info.wkt);
    return info;
}

std::optional<LayerMetadata> MetadataReader::decode_layer_metadata_row(
        const std::unordered_map<std::string, size_t>& columns,
        const FeatureRecord& row,
        const std::string& requested_name) {
    const std::string name = metadata_detail::lookup_text(columns, row, "Name");
    const std::string physical_name = metadata_detail::lookup_text(columns, row, "PhysicalName");
    if (!metadata_detail::matches_name(name, requested_name) && !metadata_detail::matches_name(physical_name, requested_name)) {
        return std::nullopt;
    }

    LayerMetadata metadata;
    metadata.name = name;
    metadata.path = metadata_detail::lookup_text(columns, row, "Path");
    metadata.physical_name = physical_name;
    metadata.definition = metadata_detail::lookup_text(columns, row, "Definition");
    metadata.definition_present = metadata_detail::lookup_has_value(columns, row, "Definition");
    metadata.documentation = metadata_detail::lookup_text(columns, row, "Documentation");
    metadata.uuid = metadata_detail::lookup_text(columns, row, "UUID");
    metadata.type = metadata_detail::lookup_text(columns, row, "Type");
    metadata_detail::assign_definition_summary(metadata.definition, metadata);

    for (const auto& entry : columns) {
        if (entry.second >= row.field_values.size()) continue;
        metadata.items.emplace(entry.first, metadata_detail::as_text(row.field_values[entry.second]));
        if (const auto* bytes = std::get_if<std::vector<uint8_t>>(
                &row.field_values[entry.second])) {
            metadata.raw_items.emplace(entry.first, *bytes);
        }
    }
    return metadata;
}

/**
 * 从 GDB_SpatialRefs 表按 WKID 查询空间参考定义。
 *
 * 返回 WKT + LatestWKID（用于 WKB SRID 到最新 EPSG 编码的映射）。
 */
std::optional<SpatialReferenceInfo> MetadataReader::read_spatial_reference(int requested_wkid) const {
    const auto resolved = resolver_.resolve("GDB_SpatialRefs");
    if (!resolved || resolved->tablx_path.empty()) return std::nullopt;

    GdbTableParser parser(resolved->table_path);
    if (!parser.open() || !parser.load_tablx(resolved->tablx_path)) return std::nullopt;

    std::unordered_map<std::string, size_t> columns;
    for (size_t i = 0; i < parser.fields().size(); ++i)
        columns[metadata_detail::lower(parser.fields()[i].name)] = i;

    for (RowSlot fid : parser.active_feature_fids()) {
        FeatureRecord row;
        if (!parser.read_record_by_fid(fid, row)) continue;
        const auto decoded = decode_spatial_reference_row(columns, row, requested_wkid);
        if (decoded) return decoded;
    }
    return std::nullopt;
}

/** 从 GDB_Items 表按图层名查找 LayerMetadata。 */
std::optional<LayerMetadata> MetadataReader::read_layer_metadata(const std::string& layer_name) const {
    metadata_detail::ParsedTableRows items;
    if (!metadata_detail::load_table_rows(resolver_, "GDB_Items", items)) return std::nullopt;

    for (const auto& row : items.rows) {
        const auto decoded = decode_layer_metadata_row(items.columns, row, layer_name);
        if (decoded) return decoded;
    }
    return std::nullopt;
}

/** 从 GDB_Items 表查询指定图层的指定元数据项。 */
std::optional<std::string> MetadataReader::read_metadata_item(const std::string& layer_name,
                                                              const std::string& key) const {
    const auto metadata = read_layer_metadata(layer_name);
    if (!metadata) return std::nullopt;

    const auto it = metadata->items.find(metadata_detail::lower(key));
    if (it == metadata->items.end()) return std::nullopt;
    return it->second;
}

/** 从工作空间 XML Definition 中解析域（Domain）定义。 */
// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
std::vector<DomainInfo> MetadataReader::decode_workspace_domains_xml(const std::string& xml) {
    std::vector<DomainInfo> domains;
    pugi::xml_document document;
    if (!metadata_detail::parse_xml(xml, document)) return domains;
    std::vector<pugi::xml_node> domain_elements;
    metadata_detail::find_elements(document, "Domain", domain_elements);
    if (domain_elements.empty()) {
        const auto root = document.document_element();
        const std::string_view root_name = metadata_detail::local_name(root.name());
        if (root_name == "Domain2" || root_name == "GPCodedValueDomain2" ||
            root_name == "GPRangeDomain2" || root_name == "GPBooleanDomain2") {
            domain_elements.push_back(root);
        }
    }
    for (const auto element : domain_elements) {
        DomainInfo domain;
        domain.type = metadata_detail::node_attribute(element, "xsi:type");
        if (domain.type.empty()) {
            domain.type = metadata_detail::local_name(element.name());
        }
        domain.name = metadata_detail::node_text(metadata_detail::find_element(element, "DomainName"));
        if (domain.name.empty()) {
            domain.name = metadata_detail::node_text(metadata_detail::find_element(element, "Name"));
        }
        domain.field_type = metadata_detail::node_text(metadata_detail::find_element(element, "FieldType"));
        domain.description = metadata_detail::node_text(metadata_detail::find_element(element, "Description"));
        domain.merge_policy = metadata_detail::node_text(metadata_detail::find_element(element, "MergePolicy"));
        domain.split_policy = metadata_detail::node_text(metadata_detail::find_element(element, "SplitPolicy"));
        domain.min_value = metadata_detail::node_text(metadata_detail::find_element(element, "MinValue"));
        domain.max_value = metadata_detail::node_text(metadata_detail::find_element(element, "MaxValue"));
        domain.raw_xml = xml;
        std::vector<pugi::xml_node> coded_values;
        metadata_detail::find_elements(element, "CodedValue", coded_values);
        for (const auto coded_value : coded_values) {
            DomainCodedValue value;
            value.code = metadata_detail::node_text(metadata_detail::find_element(coded_value, "Code"));
            value.name = metadata_detail::node_text(metadata_detail::find_element(coded_value, "Name"));
            if (!value.code.empty() || !value.name.empty()) {
                domain.coded_values.push_back(std::move(value));
            }
        }
        if (!domain.name.empty() || !domain.coded_values.empty() ||
            !domain.min_value.empty() || !domain.max_value.empty()) {
            domains.push_back(std::move(domain));
        }
    }
    return domains;
}

/** 读取工作空间层级的域定义。 */
std::vector<DomainInfo> MetadataReader::read_workspace_domains() const {
    return read_workspace_domains_result().domains;
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
std::vector<SubtypeInfo> MetadataReader::decode_subtypes_xml(
        const std::string& xml,
        const std::vector<DomainInfo>& workspace_domains) {
    std::vector<SubtypeInfo> subtypes;
    pugi::xml_document document;
    if (!metadata_detail::parse_xml(xml, document)) return subtypes;
    std::vector<pugi::xml_node> subtype_elements;
    metadata_detail::find_elements(document, "Subtype", subtype_elements);
    for (const auto element : subtype_elements) {
        SubtypeInfo subtype;
        subtype.raw_xml = metadata_detail::serialize_node(element);
        subtype.code = static_cast<int>(std::strtol(
            metadata_detail::node_text(metadata_detail::find_element(element, "SubtypeCode")).c_str(), nullptr, 10));
        subtype.name = metadata_detail::node_text(metadata_detail::find_element(element, "SubtypeName"));
        if (subtype.name.empty()) {
            subtype.name = metadata_detail::node_text(metadata_detail::find_element(element, "Name"));
        }
        subtype.default_value = metadata_detail::node_text(metadata_detail::find_element(element, "DefaultValue"));
        std::vector<pugi::xml_node> field_elements;
        metadata_detail::find_elements(element, "SubtypeFieldInfo", field_elements);
        if (field_elements.empty()) {
            metadata_detail::find_elements(element, "FieldInfo", field_elements);
        }
        for (const auto field_element : field_elements) {
            SubtypeFieldOverride field;
            field.field_name = metadata_detail::node_text(metadata_detail::find_element(field_element, "FieldName"));
            if (field.field_name.empty()) {
                field.field_name = metadata_detail::node_text(metadata_detail::find_element(field_element, "Name"));
            }
            const auto default_value =
                metadata_detail::node_text(metadata_detail::find_element(field_element, "DefaultValue"));
            if (!default_value.empty()) field.default_value = default_value;
            field.domain_name = metadata_detail::node_text(metadata_detail::find_element(field_element, "DomainName"));
            if (!field.domain_name.empty()) {
                const auto domain = metadata_detail::find_domain_by_name(
                    workspace_domains, field.domain_name);
                if (domain != nullptr) field.domain = *domain;
            }
            if (!field.field_name.empty()) {
                if (!field.domain_name.empty()) {
                    FieldDomainBinding binding;
                    binding.field_name = field.field_name;
                    binding.domain_name = field.domain_name;
                    binding.domain = field.domain;
                    subtype.field_domains.push_back(std::move(binding));
                }
                subtype.field_overrides.push_back(std::move(field));
            }
        }
        if (subtype.code != 0 || !subtype.name.empty()) {
            subtypes.push_back(std::move(subtype));
        }
    }
    return subtypes;
}

std::vector<SubtypeInfo> MetadataReader::read_subtypes(
        const std::string& layer_name) const {
    const auto metadata = read_layer_metadata(layer_name);
    return metadata ? decode_subtypes_xml(
                          metadata->definition, read_workspace_domains())
                    : std::vector<SubtypeInfo>{};
}


}  // namespace explorgdb
