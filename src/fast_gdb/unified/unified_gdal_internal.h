// 仅 OpenFileGDB 适配器的两个翻译单元使用。公共接口和其他后端不依赖 GDAL 类型。
#ifndef FAST_GDB_UNIFIED_GDAL_INTERNAL_H
#define FAST_GDB_UNIFIED_GDAL_INTERNAL_H

#include "unified_internal.h"

#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
#include <cpl_error.h>
#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <memory>
#include <string>
#include <string_view>

namespace fast_gdb {
namespace unified {
namespace unified_detail_impl {

using GdalDatasetPtr = std::unique_ptr<GDALDataset, decltype(&GDALClose)>;
GdalDatasetPtr open_openfilegdb(const std::string& uri,
                                bool include_system_tables);
Error gdal_error(ErrorCode code, std::string prefix);
OGRLayer* open_gdal_layer_by_path(GDALDataset& dataset, std::string_view path,
                                  std::string_view fallback_name);
LayerSchema freeze_gdal_schema(OGRLayer& layer);
bool schemas_compatible(const LayerSchema& frozen, const LayerSchema& current);
WorkspaceMetadataSnapshot public_gdal_workspace_metadata(
    GDALDataset& dataset, const detail::DatasetState& state);

}  // namespace unified_detail_impl
}  // namespace unified
}  // namespace fast_gdb

#endif
#endif
