// src/fast_gdb/gdb_table.cpp
// .gdbtable binary parser implementation.

#include "gdb_table.h"
#include "binary_reader.h"
#include "field_layout.h"
#include "gdb_tablx.h"
#include "gdb_tablx_cache.h"
#include "explorgdb_constants.h"
#include "file_stamp.h"

#include <algorithm>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace explorgdb {
namespace {


bool set_fixed_field_ref(const uint8_t*& cursor,
                         const uint8_t* end,
                         FieldType type,
                         FieldRef& ref) {
    if (type == FieldType::ObjectId) {
        ref.data = nullptr;
        ref.byte_len = 0;
        return true;
    }

    const size_t width = fixed_physical_width(type);
    if (width == 0 || cursor + width > end) return false;

    ref.data = cursor;
    ref.byte_len = width;
    cursor += width;
    return true;
}

bool read_varuint_inline(const uint8_t*& cursor,
                         const uint8_t* end,
                         uint64_t& value) {
    value = 0;
    int shift = 0;
    while (cursor < end && shift <= 63) {
        const uint8_t byte = *cursor++;
        value |= static_cast<uint64_t>(byte & 0x7fU) << shift;
        if ((byte & 0x80U) == 0) return true;
        shift += 7;
    }
    return false;
}

size_t nullable_bitmap_bytes_for(int nullable_count) {
    return static_cast<size_t>((nullable_count + 7) / 8);
}

bool is_zero_padding(const uint8_t* cursor, const uint8_t* end) {
    while (cursor < end) {
        if (*cursor++ != 0) return false;
    }
    return true;
}

} // namespace

GdbTableParser::GdbTableParser(const std::string& file_path)
    : file_path_(file_path) {}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
GdbTableParser::~GdbTableParser() {
    close_file();
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
bool GdbTableParser::open() {
    if (fd_ >= 0 || mapped_data_) close_file();
    file_data_.clear();
    row_buffer_.clear();
    header_ = {};
    fields_.clear();
    records_.clear();
    feature_offsets_.reset();
    feature_block_bitmap_.clear();
    block_rank_prefix_.clear();
    active_feature_fids_.clear();
    compact_active_fids_.clear();
    active_feature_fids_dense_ = false;
    logical_row_count_ = 0;
    active_feature_count_ = 0;
    active_feature_count_known_ = false;
    geometry_field_index_ = -1;
    geometry_nullable_bit_index_ = -1;

    switch (source_.open(file_path_)) {
        case ByteSourceError::None:
            break;
        case ByteSourceError::OpenFailed:
            std::cerr << "Failed to open: " << file_path_ << "\n";
            return false;
        case ByteSourceError::StatFailed:
            std::cerr << "Failed to stat: " << file_path_ << "\n";
            return false;
        case ByteSourceError::TooLarge:
            return false;
    }
    fd_ = source_.fd();
    file_size_ = source_.size();
    source_identity_ = source_.stamp();
    mapped_data_ = const_cast<uint8_t*>(source_.mapped_data());

    uint8_t header_buffer[48];
    const size_t header_size = std::min(file_size_, sizeof(header_buffer));
    if (!read_at(0, header_buffer, header_size)) {
        close_file();
        return false;
    }

    try {
        BinaryReader reader(header_buffer, header_size);
        header_.version = reader.read_u32();
        if (header_.version == 3) {
            header_.nfeatures_v3 = reader.read_u32();
            header_.largest_size_record = reader.read_u32();
            header_.unknown_role = reader.read_u32();
            header_.unknown_16 = reader.read_u32();
            header_.unknown_20 = reader.read_u32();
            header_.file_size = reader.read_u64();
            header_.field_desc_offset = reader.read_u64();
        } else if (header_.version == 4) {
            header_.has_deleted_features = reader.read_u32();
            header_.largest_size_record = reader.read_u32();
            header_.unknown_role = reader.read_u32();
            header_.nfeatures_v4 = reader.read_u64();
            header_.file_size = reader.read_u64();
            header_.field_desc_offset = reader.read_u64();
            if (header_.has_deleted_features > 1 ||
                header_.nfeatures_v4 > static_cast<uint64_t>(
                    std::numeric_limits<int64_t>::max()) ||
                header_.file_size != file_size_ ||
                header_.field_desc_offset < 40 ||
                header_.field_desc_offset >= file_size_) {
                header_ = {};
                close_file();
                return false;
            }
        } else {
            std::cerr << "Unknown .gdbtable version: " << header_.version << "\n";
            close_file();
            return false;
        }
    } catch (const std::exception& error) {
        std::cerr << "Failed to parse table header: " << error.what() << "\n";
        close_file();
        return false;
    }

    if (!ensure_fields_loaded() || !source_is_current()) {
        close_file();
        return false;
    }
    return true;
}

bool GdbTableParser::source_is_current() const noexcept {
    return file_source_is_current(fd_, file_path_, source_identity_);
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
bool GdbTableParser::ensure_fields_loaded() {
    if (!fields_.empty()) return true;
    if (fd_ < 0 || header_.field_desc_offset >= file_size_) return false;

    uint8_t section_header[14];
    if (!read_at(header_.field_desc_offset, section_header, sizeof(section_header)))
        return false;

    try {
        BinaryReader section_reader(section_header, sizeof(section_header));
        const uint32_t section_length = section_reader.read_u32();
        (void)section_reader.read_u32();
        header_.geom_type_full = section_reader.read_u32();

        const bool layer_has_z = ((header_.geom_type_full >> 24U) & (1U << 7U)) != 0;
        const bool layer_has_m = ((header_.geom_type_full >> 24U) & (1U << 6U)) != 0;
        const size_t section_size = static_cast<size_t>(section_length) + 4;
        if (header_.field_desc_offset + section_size > file_size_) return false;

        std::vector<uint8_t> buffer(section_size);
        if (!read_at(header_.field_desc_offset, buffer.data(), buffer.size())) return false;

        BinaryReader reader(buffer);
        reader.skip(12);
        const uint16_t field_count = reader.read_u16();
        fields_.clear();
        fields_.reserve(field_count);
        for (uint16_t i = 0; i < field_count; ++i) {
            if (!reader.can_read(4)) return false;
            parse_field_descriptor(reader, layer_has_z, layer_has_m);
        }
    } catch (const std::exception& error) {
        std::cerr << "Failed to parse fields: " << error.what() << "\n";
        fields_.clear();
        return false;
    }

    geometry_field_index_ = -1;
    geometry_nullable_bit_index_ = -1;
    int nullable_bit = 0;
    for (size_t i = 0; i < fields_.size(); ++i) {
        if (fields_[i].type == FieldType::Geometry) {
            geometry_field_index_ = static_cast<int>(i);
            geometry_nullable_bit_index_ = nullable_bit;
            break;
        }
        if ((fields_[i].flag & 1U) != 0) ++nullable_bit;
    }
    return true;
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
void GdbTableParser::close_file() {
    source_.close();
    mapped_data_ = nullptr;
    fd_ = -1;
    file_size_ = 0;
    source_identity_ = {};
}

bool GdbTableParser::read_at(uint64_t offset, void* buffer, size_t size) const {
    // The mirror may point to an in-memory buffer (synthetic-test tables);
    // otherwise read through the owning byte source.
    if (mapped_data_ != nullptr && source_.mapped_data() == nullptr) {
        if (offset > file_size_ ||
            size > file_size_ - static_cast<std::size_t>(offset)) {
            return false;
        }
        std::memcpy(buffer, mapped_data_ + offset, size);
        return true;
    }
    return source_.read_at(offset, buffer, size);
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
bool GdbTableParser::load_file() {
    std::ifstream stream(std::filesystem::u8path(file_path_),
                         std::ios::binary | std::ios::ate);
    if (!stream.is_open()) return false;
    const auto end = stream.tellg();
    if (end < 0) return false;
    file_data_.resize(static_cast<size_t>(end));
    stream.seekg(0, std::ios::beg);
    return static_cast<bool>(stream.read(
        reinterpret_cast<char*>(file_data_.data()),
        static_cast<std::streamsize>(file_data_.size())));
}

bool GdbTableParser::install_tablx_data(
    std::shared_ptr<const std::vector<uint64_t>> offsets,
    uint64_t logical_row_count,
    std::vector<bool> block_bitmap,
    size_t expected_active_count) {
    if (!offsets) return false;
    if (logical_row_count >
        static_cast<RowSlot>(std::numeric_limits<int64_t>::max()))
        return false;

    std::vector<uint64_t> rank_prefix;
    if (!block_bitmap.empty()) {
        rank_prefix.resize(block_bitmap.size() + 1, 0);
        for (size_t block = 0; block < block_bitmap.size(); ++block) {
            rank_prefix[block + 1] = rank_prefix[block] +
                (block_bitmap[block] ? 1U : 0U);
        }
        if (rank_prefix.back() * 1024U != offsets->size()) return false;
        if (logical_row_count >
            static_cast<uint64_t>(block_bitmap.size()) * 1024U) {
            return false;
        }
    } else if (logical_row_count > offsets->size()) {
        return false;
    }

    const bool dense_active_fids =
        expected_active_count == logical_row_count;
    std::vector<RowSlot> active_fids;
    std::vector<uint32_t> compact;
    const bool narrow = logical_row_count <= (std::numeric_limits<uint32_t>::max)();
    if (!dense_active_fids && narrow && expected_active_count <= offsets->size())
        compact.reserve(expected_active_count);
    size_t observed_active_count = 0;
    const uint64_t logical_block_count =
        (logical_row_count + 1023U) / 1024U;
    for (uint64_t block = 0; block < logical_block_count; ++block) {
        uint64_t physical_block = block;
        if (!block_bitmap.empty()) {
            if (block >= block_bitmap.size() || !block_bitmap[block])
                continue;
            physical_block = rank_prefix[static_cast<size_t>(block)];
        }
        const uint64_t logical_start = block * 1024U;
        const uint64_t physical_start = physical_block * 1024U;
        const uint64_t row_count = std::min<uint64_t>(
            1024U, logical_row_count - logical_start);
        for (uint64_t local = 0; local < row_count; ++local) {
            const uint64_t physical_index = physical_start + local;
            if (physical_index < offsets->size() &&
                (*offsets)[static_cast<size_t>(physical_index)] != 0) {
                ++observed_active_count;
                if (!dense_active_fids) {
                    if (narrow) compact.push_back(static_cast<uint32_t>(logical_start + local));
                    else active_fids.push_back(logical_start + local);
                }
            }
        }
    }
    if (observed_active_count != expected_active_count) return false;

    feature_offsets_ = std::move(offsets);
    feature_block_bitmap_ = std::move(block_bitmap);
    block_rank_prefix_ = std::move(rank_prefix);
    logical_row_count_ = logical_row_count;
    compact_active_fids_ = std::move(compact);
    active_feature_fids_ = std::move(active_fids);
    active_feature_fids_dense_ = dense_active_fids;
    active_feature_count_ = expected_active_count;
    active_feature_count_known_ = true;
    return true;
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
bool GdbTableParser::load_tablx(const std::string& tablx_path) {
    feature_offsets_.reset();
    feature_block_bitmap_.clear();
    block_rank_prefix_.clear();
    active_feature_fids_.clear();
    compact_active_fids_.clear();
    active_feature_fids_dense_ = false;
    logical_row_count_ = 0;
    active_feature_count_ = 0;
    active_feature_count_known_ = false;
    if (header_.version == 0 && !parse_header()) return false;
    if (header_.version != 3 && header_.version != 4) {
        std::cerr << "Unsupported .gdbtable feature-offset loading for version "
                  << header_.version << "\n";
        return false;
    }
    GdbTablxParser parser(tablx_path);
    if (!parser.open_snapshot()) return false;
    const TablxCacheKey identity = parser.file_identity();
    const bool cache_enabled =
        header_.version == 3 && !TablxCache::is_bypassed();

    if (cache_enabled) {
        auto cached = TablxCache::instance().get(identity);
        if (cached && parser.source_is_current() &&
            cached->offsets &&
            cached->feature_count <= cached->offsets->size()) {
            std::vector<bool> block_bitmap = cached->block_bitmap;
            if (!parser.source_is_current()) return false;
            if (install_tablx_data(cached->offsets,
                                   cached->logical_row_count,
                                   std::move(block_bitmap),
                                   cached->feature_count)) {
                return parser.source_is_current();
            }
        }
    }

    if (!parser.parse_opened(false) ||
        parser.header().version != header_.version) return false;
    if (header_.version == 4 &&
        (header_.has_deleted_features != 0 ||
         parser.feature_count() != header_.nfeatures_v4)) {
        std::cerr << "Unsupported .gdbtable v4 deleted-record ObjectID mapping\n";
        return false;
    }
    auto offsets = parser.take_offsets();
    const size_t feature_count = parser.feature_count();
    if (!parser.source_is_current()) return false;

    // 只用解析同一句柄得到的身份键发布缓存，避免把旧内容挂到新文件键上。
    if (cache_enabled && parser.source_is_current()) {
        TablxCache::instance().put_shared(
            identity, offsets, feature_count, parser.logical_row_count(),
            parser.block_bitmap());
    }
    if (!parser.source_is_current()) return false;

    return install_tablx_data(std::move(offsets),
                              parser.logical_row_count(),
                              parser.block_bitmap(), feature_count);
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
bool GdbTableParser::parse_header() {
    if (file_data_.empty() && !load_file()) return false;
    try {
        BinaryReader reader(file_data_);
        header_.version = reader.read_u32();
        if (header_.version == 3) {
            header_.nfeatures_v3 = reader.read_u32();
            header_.largest_size_record = reader.read_u32();
            header_.unknown_role = reader.read_u32();
            header_.unknown_16 = reader.read_u32();
            header_.unknown_20 = reader.read_u32();
            header_.file_size = reader.read_u64();
            header_.field_desc_offset = reader.read_u64();
        } else if (header_.version == 4) {
            header_.has_deleted_features = reader.read_u32();
            header_.largest_size_record = reader.read_u32();
            header_.unknown_role = reader.read_u32();
            header_.nfeatures_v4 = reader.read_u64();
            header_.file_size = reader.read_u64();
            header_.field_desc_offset = reader.read_u64();
            if (header_.has_deleted_features > 1 ||
                header_.nfeatures_v4 > static_cast<uint64_t>(
                    std::numeric_limits<int64_t>::max()) ||
                header_.file_size != file_data_.size() ||
                header_.field_desc_offset < 40 ||
                header_.field_desc_offset >= file_data_.size()) {
                header_ = {};
                return false;
            }
        } else {
            return false;
        }
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

int GdbTableParser::nullable_field_count() const {
    return static_cast<int>(std::count_if(
        fields_.begin(), fields_.end(),
        [](const FieldDescriptor& field) { return (field.flag & 1U) != 0; }));
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
bool GdbTableParser::parse_fields() {
    if (header_.version == 0 && !parse_header()) return false;
    if (file_data_.empty() || header_.field_desc_offset >= file_data_.size()) return false;

    try {
        BinaryReader reader(file_data_);
        reader.seek(static_cast<size_t>(header_.field_desc_offset));
        (void)reader.read_u32();
        (void)reader.read_u32();
        header_.geom_type_full = reader.read_u32();
        const bool layer_has_z = ((header_.geom_type_full >> 24U) & (1U << 7U)) != 0;
        const bool layer_has_m = ((header_.geom_type_full >> 24U) & (1U << 6U)) != 0;
        const uint16_t count = reader.read_u16();

        fields_.clear();
        fields_.reserve(count);
        for (uint16_t i = 0; i < count; ++i)
            parse_field_descriptor(reader, layer_has_z, layer_has_m);
    } catch (const std::exception&) {
        fields_.clear();
        return false;
    }

    geometry_field_index_ = -1;
    geometry_nullable_bit_index_ = -1;
    int nullable_bit = 0;
    for (size_t i = 0; i < fields_.size(); ++i) {
        if (fields_[i].type == FieldType::Geometry) {
            geometry_field_index_ = static_cast<int>(i);
            geometry_nullable_bit_index_ = nullable_bit;
            break;
        }
        if ((fields_[i].flag & 1U) != 0) ++nullable_bit;
    }
    return true;
}

void GdbTableParser::parse_field_descriptor(BinaryReader& reader,
                                             bool layer_has_z,
                                             bool layer_has_m) {
    FieldDescriptor field;
    field.name = reader.read_utf16(reader.read_u8());
    field.alias = reader.read_utf16(reader.read_u8());
    field.type = static_cast<FieldType>(reader.read_u8());

    switch (field.type) {
        case FieldType::Int16:
        case FieldType::Int32:
        case FieldType::Float32:
        case FieldType::Float64:
        case FieldType::DateTime:
        case FieldType::Date:
        case FieldType::Time:
        case FieldType::DateTimeWithOffset:
        case FieldType::Int64: {
            field.width = reader.read_u8();
            field.flag = reader.read_u8();
            const uint8_t default_length = reader.read_u8();
            if (default_length > 0 && (field.flag & 4U) != 0) {
                field.default_value_raw = reader.read_bytes(default_length);
            }
            break;
        }
        case FieldType::String: {
            field.width = reader.read_u32();
            field.flag = reader.read_u8();
            const uint64_t default_length = reader.read_varuint();
            if (default_length > 0 && (field.flag & 4U) != 0) {
                field.default_value_raw = reader.read_bytes(
                    static_cast<size_t>(default_length));
            }
            break;
        }
        case FieldType::ObjectId:
            field.width = reader.read_u8();
            field.flag = reader.read_u8();
            break;
        case FieldType::Geometry: {
            (void)reader.read_u8();
            field.flag = reader.read_u8();
            const uint16_t wkt_bytes = reader.read_u16();
            field.wkt = reader.read_utf16(wkt_bytes / 2);
            const uint8_t flags = reader.read_u8();
            const bool has_m = (flags & 2U) != 0;
            const bool has_z = (flags & 4U) != 0;
            field.xorig = reader.read_f64();
            field.yorig = reader.read_f64();
            field.xyscale = reader.read_f64();
            if (has_m) {
                field.morig = reader.read_f64();
                field.mscale = reader.read_f64();
            }
            if (has_z) {
                field.zorig = reader.read_f64();
                field.zscale = reader.read_f64();
            }
            field.xytolerance = reader.read_f64();
            if (has_m) field.mtolerance = reader.read_f64();
            if (has_z) field.ztolerance = reader.read_f64();
            field.xmin = reader.read_f64();
            field.ymin = reader.read_f64();
            field.xmax = reader.read_f64();
            field.ymax = reader.read_f64();
            if (layer_has_z) {
                field.zmin = reader.read_f64();
                field.zmax = reader.read_f64();
            }
            if (layer_has_m) {
                field.mmin = reader.read_f64();
                field.mmax = reader.read_f64();
            }
            (void)reader.read_u8();
            const uint32_t grids = reader.read_u32();
            field.grid_sizes.resize(grids);
            for (double& grid : field.grid_sizes) grid = reader.read_f64();
            break;
        }
        case FieldType::Binary:
            // ArcGIS Pro emits the same width/flag prefix used by the
            // fixed-width scalar descriptors.  The width is currently zero,
            // but it is still part of the descriptor and must be consumed.
            field.width = reader.read_u8();
            field.flag = reader.read_u8();
            break;
        case FieldType::Raster:
            field.flag = reader.read_u8();
            if (field.type == FieldType::Raster) {
                (void)reader.read_utf16(reader.read_u8());
                const uint16_t wkt_bytes = reader.read_u16();
                (void)reader.read_utf16(wkt_bytes / 2);
                (void)reader.read_u8();
                (void)reader.read_u8();
            }
            break;
        case FieldType::UUID_1:
        case FieldType::UUID_2:
        case FieldType::XML:
            field.width = reader.read_u8();
            field.flag = reader.read_u8();
            break;
        default:
            {
                std::ostringstream message;
                message << "unknown FileGDB field type "
                        << static_cast<unsigned>(field.type)
                        << " for field " << field.name;
                throw std::runtime_error(message.str());
            }
    }

    fields_.push_back(std::move(field));
}

GdbGeomDecoder GdbTableParser::make_geom_decoder(const FieldDescriptor& field) const {
    const bool has_z = ((header_.geom_type_full >> 24U) & (1U << 7U)) != 0;
    const bool has_m = ((header_.geom_type_full >> 24U) & (1U << 6U)) != 0;
    return GdbGeomDecoder(
        field.xorig, field.yorig, field.xyscale,
        field.zorig, field.zscale,
        field.morig, field.mscale,
        has_z, has_m);
}

// 方法实现：用途、参数和返回值契约见对应头文件或本文件声明。
uint64_t GdbTableParser::sequential_scan(ScanCallback callback) {
    if (fields_.empty() || active_feature_count() == 0 || !callback)
        return 0;

    const int field_count = static_cast<int>(fields_.size());
    const int nullable_count = nullable_field_count();
    const size_t max_bitmap_bytes = nullable_bitmap_bytes_for(nullable_count);
    std::vector<FieldRef> refs(static_cast<size_t>(field_count));
    // A zero-padding match is final. Only ambiguous padded layouts need a
    // saved copy while the parser checks other nullable bitmap widths.
    std::vector<FieldRef> best_refs;
    // Keep read-ahead local to this scan. Never cache bytes across opens or
    // let an unrelated read error invalidate an otherwise readable record.
    constexpr size_t window_size = 256U * 1024U;
    std::vector<uint8_t> window;
    uint64_t window_begin = 0;
    size_t window_bytes = 0;
    uint64_t scanned = 0;

    for (size_t active_index = 0;
         active_index < active_feature_count(); ++active_index) {
        const RowSlot fid = active_feature_fid_at(active_index);
        const uint64_t offset = feature_offset(fid);
        if (offset == 0 || offset >= file_size_) continue;

        // Read blob length (4 bytes at offset)
        uint32_t blob_length = 0;
        const uint8_t* cursor = nullptr;
        const uint8_t* record_end = nullptr;

        if (mapped_data_ != nullptr) {
            // mmap path: direct pointer into mapped region
            cursor = mapped_data_ + offset;
            const uint8_t* file_end = mapped_data_ + file_size_;
            if (cursor + 4 > file_end) break;
            std::memcpy(&blob_length, cursor, sizeof(blob_length));
            cursor += 4;
            if (cursor + blob_length > file_end) break;
            record_end = cursor + blob_length;
        } else if (fd_ >= 0) {
            const size_t remaining = file_size_ - static_cast<size_t>(offset);
            if (remaining < 4) break;
            if (offset < window_begin || offset - window_begin + 4 > window_bytes) {
                window_bytes = 0;
                window_begin = offset;
                // Avoid reading a full block for an isolated or reordered row.
                if (active_index + 1 < active_feature_count()) {
                    const auto next = feature_offset(active_feature_fid_at(active_index + 1));
                    if (next > offset && next - offset < window_size) {
                        const size_t bytes = (std::min)(remaining, window_size);
                        if (window.size() < bytes) window.resize(bytes);
                        if (read_at(offset, window.data(), bytes)) window_bytes = bytes;
                    }
                }
            }
            const size_t pos = static_cast<size_t>(offset - window_begin);
            if (window_bytes) {
                std::memcpy(&blob_length, window.data() + pos, 4);
            } else if (!read_at(offset, &blob_length, 4)) {
                break;
            }
            if (blob_length > remaining - 4) break;
            if (window_bytes && blob_length <= window_bytes - pos - 4) {
                cursor = window.data() + pos + 4;
            } else {
                // A record can straddle the window or exceed it entirely.
                if (row_buffer_.empty() || row_buffer_.size() < blob_length)
                    row_buffer_.resize(blob_length ? blob_length : 1);
                if (!read_at(offset + 4, row_buffer_.data(), blob_length)) break;
                cursor = row_buffer_.data();
            }
            record_end = cursor + blob_length;
        } else {
            break;
        }

        if (blob_length == 0) {
            bool valid_zero_length_row = true;
            for (int i = 0; i < field_count; ++i) {
                const FieldDescriptor& field = fields_[static_cast<size_t>(i)];
                const bool is_object_id = field.type == FieldType::ObjectId;
                const bool is_nullable = (field.flag & 1U) != 0;
                if (!is_object_id && field.type != FieldType::Geometry &&
                    !is_nullable) {
                    valid_zero_length_row = false;
                    break;
                }
                refs[static_cast<size_t>(i)] = FieldRef{
                    field.type,
                    nullptr,
                    0,
                    !is_object_id,
                    static_cast<int64_t>(fid + 1U)};
            }
            if (!valid_zero_length_row) break;
            if (!callback(fid, refs.data(), field_count)) break;
            ++scanned;
            continue;
        }

        bool valid = true;
        bool accepted = false;
        size_t best_padding = static_cast<size_t>(record_end - cursor) + 1;
        for (size_t bitmap_bytes = max_bitmap_bytes;; --bitmap_bytes) {
            if (bitmap_bytes > static_cast<size_t>(record_end - cursor)) {
                if (bitmap_bytes == 0) break;
                continue;
            }

            const int max_present_bits =
                std::min(nullable_count, static_cast<int>(bitmap_bytes * 8));
            for (int present_bits = max_present_bits;
                 present_bits >= minimum_present_bits(bitmap_bytes); --present_bits) {
                const uint8_t* field_cursor = cursor + bitmap_bytes;
                const uint8_t* nullable_bitmap = bitmap_bytes > 0 ? cursor : nullptr;
                int nullable_bit = 0;
                valid = true;
                for (int i = 0; i < field_count; ++i) {
                    const auto& field = fields_[static_cast<size_t>(i)];
                    auto& ref = refs[static_cast<size_t>(i)];
                    ref = FieldRef{};
                    ref.type = field.type;
                    ref.implicit_value = static_cast<int64_t>(fid + 1U);

                    if ((field.flag & 1U) != 0) {
                        const int byte_index = nullable_bit / 8;
                        const int bit_index = nullable_bit % 8;
                        ref.is_null =
                            nullable_bit >= present_bits ||
                            (nullable_bitmap &&
                             ((nullable_bitmap[byte_index] >> bit_index) & 1U) != 0);
                        ++nullable_bit;
                    }
                    if (ref.is_null) continue;

                    if (field.type == FieldType::ObjectId ||
                        fixed_physical_width(field.type) != 0) {
                        valid = set_fixed_field_ref(field_cursor, record_end, field.type, ref);
                        if (!valid) break;
                        continue;
                    }

                    switch (field.type) {
                        case FieldType::String:
                        case FieldType::XML:
                        case FieldType::Binary:
                        case FieldType::Geometry:
                        case FieldType::Raster: {
                            uint64_t length = 0;
                            if (!read_varuint_inline(field_cursor, record_end, length) ||
                                length > static_cast<uint64_t>(record_end - field_cursor)) {
                                valid = false;
                                break;
                            }
                            if (field.type == FieldType::Raster) {
                                ref.is_null = true;
                                ref.data = nullptr;
                                ref.byte_len = 0;
                            } else {
                                ref.data = field_cursor;
                                ref.byte_len = static_cast<size_t>(length);
                            }
                            field_cursor += static_cast<size_t>(length);
                            break;
                        }
                        default:
                            valid = false;
                            break;
                    }
                    if (!valid) break;
                }
                if (valid) {
                    size_t padding = static_cast<size_t>(record_end - field_cursor);
                    if (!is_zero_padding(field_cursor, record_end)) {
                        if (!allow_managed_row_tail(header_.version, fields_, nullable_count,
                                present_bits, cursor, field_cursor - cursor, padding)) continue;
                        padding = blob_length;
                    }
                    if (padding < best_padding) {
                        best_padding = padding;
                        accepted = true;
                        if (padding == 0) break;
                        best_refs = refs;
                    }
                }
            }
            if (accepted && best_padding == 0) break;
            valid = false;
            if (bitmap_bytes == 0) break;
        }

        // A rejected layout cannot supply trustworthy NULLs or partial cells.
        // Stop before publishing that row; callers can distinguish a complete
        // scan from an early stop by its count and their callback stop signal.
        if (!accepted) break;
        if (best_padding != 0) refs.swap(best_refs);
        if (!callback(fid, refs.data(), field_count)) break;
        ++scanned;
    }

    return scanned;
}

} // namespace explorgdb
