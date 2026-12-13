// 规范化图层路径，为原生 Reader 和 OpenFileGDB 构建分组索引。

#include "unified_internal.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace fast_gdb {
namespace unified {
namespace unified_detail_impl {

std::string canonical_path(std::string value) {
    std::replace(value.begin(), value.end(), '\\', '/');
    if (value.empty() || value.front() != '/') value.insert(value.begin(), '/');
    while (value.size() > 1 && value.back() == '/') value.pop_back();
    return value;
}

std::string parent_path(std::string_view path) {
    const auto separator = path.find_last_of('/');
    if (separator == std::string_view::npos || separator == 0) return "/";
    return std::string(path.substr(0, separator));
}

std::string path_name(std::string_view path) {
    const auto separator = path.find_last_of('/');
    return std::string(path.substr(separator + 1));
}

bool ascii_equal(std::string_view lhs, std::string_view rhs) {
    return lhs.size() == rhs.size() &&
           std::equal(lhs.begin(), lhs.end(), rhs.begin(),
                      [](unsigned char left, unsigned char right) {
                          return std::tolower(left) == std::tolower(right);
                      });
}

bool valid_canonical_path(std::string_view path) {
    if (path.empty() || path.front() != '/' ||
        path.find('\0') != std::string_view::npos ||
        path.find('\\') != std::string_view::npos ||
        path.find("//") != std::string_view::npos) {
        return false;
    }
    std::size_t offset = 1;
    while (offset <= path.size()) {
        const auto next = path.find('/', offset);
        const auto segment = path.substr(
            offset, next == std::string_view::npos
                        ? path.size() - offset : next - offset);
        if (segment.empty() || segment == "." || segment == "..") {
            return false;
        }
        if (next == std::string_view::npos) break;
        offset = next + 1;
    }
    return true;
}

Result<LayerInfo> resolve_layer_name(const detail::DatasetState& state,
                                     std::string_view name) {
    auto found = state.paths_by_name.find(std::string(name));
    if (found == state.paths_by_name.end()) {
        for (auto it = state.paths_by_name.begin();
             it != state.paths_by_name.end(); ++it) {
            if (!ascii_equal(it->first, name)) continue;
            if (found != state.paths_by_name.end()) {
                return make_error(ErrorCode::AmbiguousLayer,
                                  "Layer name is ambiguous");
            }
            found = it;
        }
    }
    if (found == state.paths_by_name.end() || found->second.empty()) {
        return make_error(ErrorCode::LayerNotFound, "Layer does not exist");
    }
    if (found->second.size() > 1) {
        return make_error(ErrorCode::AmbiguousLayer, "Layer name is ambiguous");
    }
    return LayerInfo{found->first, found->second.front()};
}

static std::string fold_path(std::string_view path) {
    std::string key(path);
    for (auto& c : key) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return key;
}

Result<LayerInfo> resolve_layer_path(const detail::DatasetState& state,
                                     std::string_view path) {
    if (!valid_canonical_path(path)) {
        return make_error(ErrorCode::InvalidUri, "invalid canonical layer path");
    }
    auto found = state.layers_by_folded_path.find(fold_path(path));
    if (found != state.layers_by_folded_path.end()) {
        const auto& candidates = found->second;
        if (candidates.size() == 1) return candidates.front();
        const LayerInfo* exact = nullptr;
        for (const auto& candidate : candidates) {
            if (candidate.path != path) continue;
            if (exact) return make_error(ErrorCode::AmbiguousLayer, "duplicate layer path");
            exact = &candidate;
        }
        if (exact) return *exact;
        return make_error(ErrorCode::AmbiguousLayer, "ambiguous layer path: " + std::string(path));
    }
    return make_error(ErrorCode::LayerNotFound, "Layer path does not exist");
}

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
    state.layers_by_folded_path[fold_path(path)].push_back({name, path});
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

Error populate_fast_groups(detail::DatasetState& state,
                           explorgdb::Reader& reader) {
    std::set<std::string> grouped_names;
    const auto metadata = reader.read_workspace_metadata();
    if (!metadata.ok()) return reader_error(metadata.error);
    state.metadata = public_workspace_metadata(metadata.snapshot);
    for (const auto& group : metadata.snapshot.dataset_groups) {
        const auto group_path = canonical_path(group.group_path);
        index_group(state, group_path);
        for (std::size_t i = 0; i < group.member_names.size(); ++i) {
            if (std::find(state.layer_names.begin(),
                          state.layer_names.end(),
                          group.member_names[i]) == state.layer_names.end()) {
                continue;
            }
            const auto path = i < group.member_paths.size()
                ? group.member_paths[i]
                : group_path + "/" + group.member_names[i];
            index_group_layer(state, group.member_names[i], path);
            grouped_names.insert(group.member_names[i]);
        }
    }
    for (const auto& name : state.layer_names) {
        if (grouped_names.find(name) == grouped_names.end()) {
            index_group_layer(state, name, "/" + name);
        }
    }
    return {};
}

}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb
