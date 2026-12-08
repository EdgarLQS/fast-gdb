// src/fast_gdb/reader/format/metadata_reader.cpp
// 元数据读取器入口 TU（空 TU，仅供构建系统增量构建；实现见同目录
// metadata_reader_*.cpp）。
//
// 实现按职责拆分在同目录的 metadata_reader_{xml_helpers,spatial_layer,
// inspection,relationships,catalog}.cpp；各 TU 共用的 XML/系统表助手声明在
// metadata_reader_internal.h（私有，不安装）。本文件保留供 CMake 源清单与
// 增量构建历史兼容，不含实现。

#include "metadata_reader.h"
