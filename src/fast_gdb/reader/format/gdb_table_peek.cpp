// 文件说明：fast-gdb 源码实现。
// 实现职责：承载对应模块的内部逻辑，具体接口和边界以头文件及项目文档为准。

#include "gdb_table.h"
#include "gdb_table_geometry_scan_internal.h"
#include <algorithm>
#include <cstring>

namespace explorgdb {

bool GdbTableParser::read_raw_record_by_fid(
        RowSlot fid, std::vector<uint8_t>& raw_record,
        std::size_t max_bytes, bool* limit_exceeded) {
    raw_record.clear();
    if (limit_exceeded != nullptr) *limit_exceeded = false;
    if (fd_ < 0 && file_data_.empty() && !open()) return false;
    if (fid >= logical_row_count_) return false;
    const uint64_t offset = feature_offset(fid);
    if (offset == 0) return false;

    uint32_t blob_len = 0;
    const uint8_t* source = nullptr;
    if (mapped_data_ != nullptr) {
        if (offset > file_size_ ||
            file_size_ - static_cast<size_t>(offset) < sizeof(blob_len)) {
            return false;
        }
        std::memcpy(&blob_len, mapped_data_ + offset, sizeof(blob_len));
        if (blob_len > file_size_ -
                           static_cast<size_t>(offset + sizeof(blob_len))) {
            return false;
        }
        source = mapped_data_ + offset + sizeof(blob_len);
    } else if (fd_ >= 0) {
        if (offset > file_size_ ||
            file_size_ - static_cast<size_t>(offset) < sizeof(blob_len) ||
            !read_at(offset, &blob_len, sizeof(blob_len)) ||
            blob_len > file_size_ - static_cast<size_t>(offset) -
                           sizeof(blob_len)) {
            return false;
        }
        if (blob_len > max_bytes) {
            if (limit_exceeded != nullptr) *limit_exceeded = true;
            return false;
        }
        try {
            raw_record.resize(blob_len);
        } catch (...) {
            return false;
        }
        return blob_len == 0 ||
               read_at(offset + sizeof(blob_len),
                       raw_record.data(), blob_len);
    } else {
        if (offset > file_data_.size() ||
            file_data_.size() - static_cast<size_t>(offset) <
                sizeof(blob_len)) {
            return false;
        }
        std::memcpy(&blob_len, file_data_.data() + offset, sizeof(blob_len));
        if (blob_len > file_data_.size() -
                           static_cast<size_t>(offset + sizeof(blob_len))) {
            return false;
        }
        source = file_data_.data() + offset + sizeof(blob_len);
    }
    if (blob_len > max_bytes) {
        if (limit_exceeded != nullptr) *limit_exceeded = true;
        return false;
    }
    try {
        raw_record.assign(source, source + blob_len);
    } catch (...) {
        raw_record.clear();
        return false;
    }
    return true;
}

bool GdbTableParser::peek_geometry_blob(RowSlot fid,
                                        const uint8_t*& blob_data,
                                        size_t& blob_size,
                                        bool* geometry_is_null) {
    blob_data = nullptr;
    blob_size = 0;
    if (geometry_is_null != nullptr) *geometry_is_null = false;

    if (fd_ < 0 && file_data_.empty()) {
        if (!open()) return false;
    }
    if (!ensure_fields_loaded()) return false;
    if (fid >= logical_row_count_) return false;

    const uint64_t offset = feature_offset(fid);
    if (offset == 0) return false;

    const uint8_t* row_data = nullptr;
    size_t row_size = 0;

    // The table is normally mmap-backed. Return a stable view into that mapping
    // instead of copying every candidate row into row_buffer_.
    if (mapped_data_ != nullptr) {
        if (offset > file_size_ - std::min<size_t>(file_size_, 4U)) return false;
        uint32_t blob_len = 0;
        std::memcpy(&blob_len, mapped_data_ + offset, sizeof(blob_len));
        if (blob_len == 0) {
            if (geometry_is_null != nullptr) *geometry_is_null = true;
            return true;
        }
        if (blob_len > file_size_ - static_cast<size_t>(offset + 4)) {
            return false;
        }
        row_data = mapped_data_ + offset + 4;
        row_size = blob_len;
    } else if (fd_ >= 0) {
        if (offset > file_size_ - std::min<size_t>(file_size_, 4U)) return false;

        // Bulk spatial queries use scan_geometry_candidates(), which performs
        // bounded physical range merging. This canonical per-FID fallback uses
        // exact positional reads so no cached data can survive descriptor reuse.
        uint32_t blob_len = 0;
        if (!read_at(offset, &blob_len, sizeof(blob_len))) return false;
        if (blob_len == 0) {
            if (geometry_is_null != nullptr) *geometry_is_null = true;
            return true;
        }
        if (blob_len > file_size_ - static_cast<size_t>(offset + 4)) {
            return false;
        }
        try {
            row_buffer_.resize(blob_len);
        } catch (...) {
            return false;
        }
        if (!read_at(offset + 4, row_buffer_.data(), blob_len)) return false;
        row_data = row_buffer_.data();
        row_size = blob_len;
    } else {
        if (offset > file_data_.size() -
                         std::min<size_t>(file_data_.size(), 4U)) {
            return false;
        }
        BinaryReader len_reader(file_data_.data() + offset,
                                file_data_.size() - offset);
        const uint32_t blob_len = len_reader.read_u32();
        if (blob_len == 0) {
            if (geometry_is_null != nullptr) *geometry_is_null = true;
            return true;
        }
        if (blob_len > file_data_.size() - static_cast<size_t>(offset + 4)) {
            return false;
        }
        row_data = file_data_.data() + offset + 4;
        row_size = blob_len;
    }

    // Match the field and batch decoders: a shorter bitmap must not
    // displace an exact full-bitmap interpretation with a longer blob.
    if (geometry_field_index_ < 0 ||
        static_cast<size_t>(geometry_field_index_) >= fields_.size()) return false;
    const auto location = geometry_scan_detail::locate_geometry(
        fields_, geometry_field_index_, header_.version, nullable_field_count(), row_data, row_data + row_size);
    if (!location.accepted) return false;
    if (location.geometry_null) {
        if (!geometry_is_null) return false;
        *geometry_is_null = true;
        return true;
    }
    blob_data = location.geometry;
    blob_size = location.geometry_size;
    return true;
}

} // namespace explorgdb
