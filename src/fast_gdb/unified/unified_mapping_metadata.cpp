// 文件说明：fast-gdb 源码实现。
// 实现职责：承载分组/路径视图、目录视图与 schema 冻结（fast 后端）。

#include "unified_internal.h"

namespace fast_gdb {
namespace unified {
namespace unified_detail_impl {

bool is_system_layer(std::string_view name) {
    return name.size() >= 4 &&
           (name[0] == 'G' || name[0] == 'g') &&
           (name[1] == 'D' || name[1] == 'd') &&
           (name[2] == 'B' || name[2] == 'b') &&
           name[3] == '_';
}

void index_group_layer(detail::DatasetState& state,
                       std::string name,
                       std::string path) {
    path = canonical_path(std::move(path));
    state.layers_by_group[parent_path(path)].push_back({name, path});
    state.paths_by_name[std::move(name)].push_back(std::move(path));
}

void index_group(detail::DatasetState& state, std::string group_path) {
    group_path = canonical_path(std::move(group_path));
    if (group_path == "/") return;
    std::string current;
    std::size_t offset = 1;
    while (offset < group_path.size()) {
        const auto next = group_path.find('/', offset);
        const auto length = next == std::string::npos
            ? group_path.size() : next;
        current = group_path.substr(0, length);
        const auto found = std::find_if(
            state.groups.begin(), state.groups.end(),
            [&current](const GroupInfo& group) {
                return group.path == current;
            });
        if (found == state.groups.end()) {
            state.groups.push_back({path_name(current), current});
        }
        if (next == std::string::npos) break;
        offset = next + 1;
    }
}

Error reader_error(const explorgdb::ReaderError& error) {
    switch (error.status) {
        case explorgdb::ReaderStatus::SourceNotFound:
            return make_error(ErrorCode::SourceNotFound, error.message);
        case explorgdb::ReaderStatus::LayerNotFound:
            return make_error(ErrorCode::LayerNotFound, error.message);
        case explorgdb::ReaderStatus::SourceChanged:
            return make_error(ErrorCode::SourceChanged, error.message);
        case explorgdb::ReaderStatus::FidRangeUnsupported:
            return make_error(ErrorCode::Unsupported, error.message);
        default:
            return make_error(ErrorCode::OpenFailed, error.message);
    }
}

bool same_fast_field_schema(
        const std::vector<explorgdb::FieldDescriptor>& frozen,
        const std::vector<explorgdb::FieldDescriptor>& current) {
    if (frozen.size() != current.size()) return false;
    for (std::size_t index = 0; index < frozen.size(); ++index) {
        const auto& lhs = frozen[index];
        const auto& rhs = current[index];
        if (lhs.name != rhs.name || lhs.alias != rhs.alias ||
            lhs.type != rhs.type || lhs.width != rhs.width ||
            lhs.flag != rhs.flag || lhs.default_value != rhs.default_value ||
            lhs.default_value_raw != rhs.default_value_raw ||
            lhs.wkt != rhs.wkt || lhs.xorig != rhs.xorig ||
            lhs.yorig != rhs.yorig || lhs.xyscale != rhs.xyscale ||
            lhs.xytolerance != rhs.xytolerance ||
            lhs.zorig != rhs.zorig || lhs.zscale != rhs.zscale ||
            lhs.ztolerance != rhs.ztolerance ||
            lhs.morig != rhs.morig || lhs.mscale != rhs.mscale ||
            lhs.mtolerance != rhs.mtolerance ||
            lhs.grid_sizes != rhs.grid_sizes) {
            return false;
        }
    }
    return true;
}

Error changed_layer_error(
        const std::shared_ptr<detail::LayerState>& state) {
    if (!state || state->report.selected != Backend::FastGdb) {
        return changed_source_error();
    }
    explorgdb::ReaderError status;
    auto reader = explorgdb::Reader::open(
        state->dataset->source.normalized_uri, {}, &status);
    if (!reader) return reader_error(status);
    auto layer = reader->open_layer(state->name, &status);
    if (!layer) return reader_error(status);
    if (!same_fast_field_schema(state->source_fields, layer->fields())) {
        return make_error(
            ErrorCode::SchemaMismatch,
            "Reader field schema differs from the frozen Layer schema");
    }
    return changed_source_error();
}

}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb
