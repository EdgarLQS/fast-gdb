// 文件说明：fast-gdb 源码实现。
// 实现职责：公开的值类型（fast_gdb::unified）。

#ifndef FAST_GDB_UNIFIED_TYPES_H
#define FAST_GDB_UNIFIED_TYPES_H

#include "routing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace fast_gdb {
namespace unified {

using Fid = std::int64_t;

template <typename T>
class Result {
public:
    Result(T value) : value_(std::move(value)) {}
    Result(Error error) : error_(std::move(error)) {}

    explicit operator bool() const noexcept { return value_.has_value(); }
    T& value() & { return *value_; }
    const T& value() const& { return *value_; }
    T&& value() && { return std::move(*value_); }
    const Error& error() const noexcept { return error_; }

private:
    std::optional<T> value_;
    Error error_;
};

enum class ResultOrder {
    Native,
    FidAscending,
};

enum class RemoteSourcePolicy {
    ImmutablePrefixRequired,
    AllowMutableUnverified,
};

enum class ConcurrentReadPolicy {
    SourceBusy,
    GdalUnverified,
};

enum class Consistency {
    LocalSnapshot,
    UnverifiedConcurrentRead,
    ImmutablePrefixAssumed,
    RemoteUnverified,
};

enum class FieldType {
    Integer,
    Integer64,
    Real,
    String,
    Binary,
    Date,
    Time,
    DateTime,
};

enum class ValueState {
    Unset,
    Null,
    Value,
};

enum class GeometryState {
    Unset,
    Null,
    Empty,
    Value,
    Unsupported,
    NotRequested,
};

enum class GeometryBackend {
    FastGdb,
    BuiltinCurve,
    Gdal,
    Reject,
};

enum class GeometrySourcePayloadState {
    NotPresent,
    Preserved,
    LimitExceeded,
};

enum class CurveReadPolicy {
    PreserveSource,
    Linearize,
    Reject,
};

struct GeometryReadOptions {
    CurveReadPolicy curve_policy = CurveReadPolicy::PreserveSource;
    double max_chord_error = 0.0;
    double max_angle_step_degrees = 5.0;
    std::uint32_t max_segments_per_curve = 0;
    std::uint64_t max_source_payload_bytes = 64ULL * 1024 * 1024;
    bool preserve_source_payload = true;
};

struct DateValue {
    std::string iso8601;
};

struct TimeValue {
    std::string iso8601;
};

struct DateTimeValue {
    // Local wall time in ISO form, retaining millisecond precision when present.
    // The offset is separate and is not a named time zone.
    std::string iso8601;
    std::optional<std::int16_t> utc_offset_minutes;
};

using Value = std::variant<std::int32_t, std::int64_t, double, std::string,
                           std::vector<std::uint8_t>, DateValue, TimeValue,
                           DateTimeValue>;

struct Field {
    ValueState state = ValueState::Unset;
    std::optional<Value> value;
};

/** Binary payload read without materializing unrelated fields. */
struct BoundedBinaryValue {
    bool is_null = false;
    std::uint64_t byte_size = 0;
    std::vector<std::uint8_t> bytes;
};

struct FieldDefinition {
    std::string name;
    std::string alias;
    FieldType type = FieldType::String;
    bool nullable = false;
    std::optional<std::string> default_value;
    std::optional<std::string> domain_name;
};

/** ArcGIS MultiPatch part type stored in the FileGDB geometry payload. */
enum class MultiPatchPartType : std::uint8_t {
    TriangleStrip = 0,
    TriangleFan = 1,
    OuterRing = 2,
    InnerRing = 3,
    FirstRing = 4,
    Ring = 5,
    Triangles = 6,
    Unknown = 255,
};

/** How consecutive ring parts are grouped into polygons. */
enum class MultiPatchRingEncoding : std::uint8_t {
    OuterAndInner = 0,
    FirstAndFollowing = 1,
};

/** Decoded real-world MultiPatch vertex coordinates. */
struct MultiPatchVertex {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    double m = 0.0;
    std::int64_t grid_x = 0;
    std::int64_t grid_y = 0;
};

/** One typed patch over a contiguous vertex range in MultiPatch::vertices. */
struct MultiPatchPart {
    MultiPatchPartType type = MultiPatchPartType::Unknown;
    std::uint64_t raw_type = 0;
    std::size_t vertex_offset = 0;
    std::size_t vertex_count = 0;
    std::size_t triangle_count = 0;
};

/** Consecutive ring parts belonging to one source polygon group. */
struct MultiPatchRingGroup {
    MultiPatchRingEncoding encoding = MultiPatchRingEncoding::OuterAndInner;
    std::vector<std::size_t> part_indices;
};

/** Owned structured view of a FileGDB MultiPatch payload. */
struct MultiPatch {
    bool present = false;
    bool structure_complete = false;
    std::uint64_t format_marker = 0;
    std::array<std::uint64_t, 4> bbox_header{};
    std::vector<MultiPatchVertex> vertices;
    std::vector<MultiPatchPart> parts;
    std::vector<MultiPatchRingGroup> ring_groups;
    std::size_t opaque_tail_bytes = 0;
};

struct Geometry {
    GeometryState state = GeometryState::Unset;
    std::vector<std::uint8_t> wkb;
    std::vector<std::uint8_t> source_payload;
    std::optional<MultiPatch> multipatch;
    GeometrySourcePayloadState source_payload_state =
        GeometrySourcePayloadState::NotPresent;
    std::uint32_t type = 0;
    std::int32_t srid = 0;
    std::string srs_wkt;
    bool has_z = false;
    bool has_m = false;
    bool source_was_curve = false;
    bool linearized = false;
    double linearization_max_chord_error = 0.0;
    double linearization_max_angle_step_degrees = 0.0;
    std::uint64_t linearization_max_segments_per_curve = 0;
    GeometryBackend backend = GeometryBackend::FastGdb;
    std::string diagnostic;
};

struct Feature {
    Fid fid = -1;
    std::vector<Field> fields;
    Geometry geometry;
};

struct LayerSchema {
    std::string name;
    std::vector<FieldDefinition> fields;
    std::optional<std::size_t> geometry_field;
    std::uint32_t geometry_type = 0;
    std::string srs_wkt;
};

struct Envelope {
    double xmin = 0;
    double ymin = 0;
    double xmax = 0;
    double ymax = 0;
};

}  // namespace unified
}  // namespace fast_gdb

#endif  // FAST_GDB_UNIFIED_TYPES_H
