// 文件说明：fast-gdb 源码实现。
// 实现职责：GDB 几何模型解码共享的字节游标与标量读取助手
// （gdb_geometry_model.cpp 拆分出的私有 TU 之间共用；不安装、不导出）。

#ifndef EXPLORGDB_GDB_GEOMETRY_INTERNAL_H
#define EXPLORGDB_GDB_GEOMETRY_INTERNAL_H

#include "explorgdb_constants.h"
#include "gdb_geometry.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace explorgdb {
namespace geometry_detail {

constexpr uint64_t kGeneralZFlag = 0x80000000ULL;
constexpr uint64_t kGeneralMFlag = 0x40000000ULL;
constexpr uint64_t kGeneralCurveFlag = 0x20000000ULL;
constexpr uint8_t kMissingMArrayMarker = 0x42;

/** 几何 blob 的边界安全读取游标。 */
class Cursor {
public:
    Cursor(const uint8_t* data, size_t size)
        : current_(data), end_(data == nullptr ? nullptr : data + size) {}

    bool read_varuint(uint64_t& value) {
        value = 0;
        unsigned shift = 0;
        for (unsigned count = 0; count < kMaxVarintLen; ++count) {
            if (current_ == nullptr || current_ >= end_) return false;
            const uint8_t byte = *current_++;
            const uint64_t payload = byte & 0x7f;
            if (shift >= 64 || payload >
                (std::numeric_limits<uint64_t>::max() >> shift))
                return false;
            value |= payload << shift;
            if ((byte & 0x80) == 0) return true;
            shift += 7;
        }
        return false;
    }

    bool read_varint(int64_t& value) {
        if (current_ == nullptr || current_ >= end_) return false;
        uint8_t byte = *current_++;
        const bool negative = (byte & 0x40) != 0;
        uint64_t magnitude = byte & 0x3f;
        unsigned shift = 6;
        for (unsigned count = 1; byte & 0x80; ++count) {
            if (count >= 10 || current_ >= end_) return false;
            byte = *current_++;
            const uint64_t payload = byte & 0x7f;
            if (shift >= 63 || payload >
                (static_cast<uint64_t>(
                    std::numeric_limits<int64_t>::max()) >> shift))
                return false;
            magnitude |= payload << shift;
            shift += 7;
        }
        if (magnitude > static_cast<uint64_t>(
                std::numeric_limits<int64_t>::max()))
            return false;
        value = negative ? -static_cast<int64_t>(magnitude)
                         : static_cast<int64_t>(magnitude);
        return true;
    }

    bool read_le_u32(uint32_t& value) {
        if (remaining() < kReadU32Bytes) return false;
        value = static_cast<uint32_t>(current_[0]) |
                (static_cast<uint32_t>(current_[1]) << 8) |
                (static_cast<uint32_t>(current_[2]) << 16) |
                (static_cast<uint32_t>(current_[3]) << 24);
        current_ += 4;
        return true;
    }

    bool read_le_double(double& value) {
        if (remaining() < kReadDoubleBytes) return false;
        uint64_t bits = 0;
        for (unsigned index = 0; index < 8; ++index)
            bits |= static_cast<uint64_t>(current_[index]) <<
                    (8 * index);
        current_ += 8;
        std::memcpy(&value, &bits, sizeof(value));
        return std::isfinite(value);
    }

    bool consume_byte(uint8_t expected) {
        if (remaining() == 0 || *current_ != expected) return false;
        ++current_;
        return true;
    }

    size_t consumed(const uint8_t* begin) const {
        return current_ != nullptr && begin != nullptr
            ? static_cast<size_t>(current_ - begin) : 0;
    }

    size_t remaining() const {
        return current_ != nullptr && end_ != nullptr && current_ <= end_
            ? static_cast<size_t>(end_ - current_) : 0;
    }

private:
    const uint8_t* current_;
    const uint8_t* end_;
};

GeometryStatus topology_geometry_status(TopologyStatus status);
bool type_has_z(uint8_t base_type, uint64_t geom_type, bool layer_has_z);
bool type_has_m(uint8_t base_type, uint64_t geom_type, bool layer_has_m);
bool curve_header(uint8_t base_type, uint64_t geom_type);
bool add_checked(int64_t& value, int64_t delta);
bool read_bbox(Cursor& cursor);
bool read_part_sizes(Cursor& cursor, uint64_t point_count,
                     uint64_t part_count, std::vector<size_t>& part_sizes);
bool read_xy(Cursor& cursor, size_t count, std::vector<GridPoint>& points);
bool read_z_ordinates(Cursor& cursor, std::vector<GridPoint>& points,
                      bool has_z, double z_origin, double z_scale);
bool read_m_ordinates(Cursor& cursor, std::vector<GridPoint>& points,
                      bool has_m, double m_origin, double m_scale);
bool read_ordinates(Cursor& cursor, std::vector<GridPoint>& points,
                    bool has_z, bool has_m, double z_origin, double z_scale,
                    double m_origin, double m_scale);
bool read_curve_descriptors(Cursor& cursor, uint64_t count,
                            uint64_t point_count,
                            std::vector<CurveDescriptor>& curves);
bool read_curve_tail(Cursor& cursor, uint64_t curve_count,
                     uint64_t point_count, std::vector<GridPoint>& points,
                     bool has_m, double m_origin, double m_scale,
                     std::vector<CurveDescriptor>& curves);

}  // namespace geometry_detail
}  // namespace explorgdb

#endif  // EXPLORGDB_GDB_GEOMETRY_INTERNAL_H
