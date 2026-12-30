// 文件说明：explorgdb 测试代码。
// 测试职责：验证对应模块的行为、边界条件或兼容性约束。

#include "gdb_geometry.h"
#include "polygon_topology.h"
#include "spatial_predicate.h"
#include "test_fixture_explorgdb.h"
#include "wkb_writer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cmath>
#include <limits>
#include <cstring>
#include <vector>

using namespace explorgdb;

namespace {

PointSequence square(int64_t xmin, int64_t ymin,
                     int64_t xmax, int64_t ymax,
                     bool reverse = false) {
    PointSequence ring{{xmin, ymin}, {xmax, ymin},
                       {xmax, ymax}, {xmin, ymax},
                       {xmin, ymin}};
    if (reverse) std::reverse(ring.begin(), ring.end());
    return ring;
}

uint32_t read_u32_le(const std::vector<uint8_t>& bytes,
                     size_t offset) {
    return static_cast<uint32_t>(bytes.at(offset)) |
           (static_cast<uint32_t>(bytes.at(offset + 1)) << 8) |
           (static_cast<uint32_t>(bytes.at(offset + 2)) << 16) |
           (static_cast<uint32_t>(bytes.at(offset + 3)) << 24);
}

void write_varuint(std::vector<uint8_t>& out, uint64_t value) {
    do {
        uint8_t byte = static_cast<uint8_t>(value & 0x7f);
        value >>= 7;
        if (value) byte |= 0x80;
        out.push_back(byte);
    } while (value);
}

void write_varint(std::vector<uint8_t>& out, int64_t value) {
    uint64_t magnitude = value < 0
        ? static_cast<uint64_t>(-value)
        : static_cast<uint64_t>(value);
    uint8_t first = static_cast<uint8_t>(magnitude & 0x3f);
    magnitude >>= 6;
    if (value < 0) first |= 0x40;
    if (magnitude) first |= 0x80;
    out.push_back(first);
    while (magnitude) {
        uint8_t byte = static_cast<uint8_t>(magnitude & 0x7f);
        magnitude >>= 7;
        if (magnitude) byte |= 0x80;
        out.push_back(byte);
    }
}

void write_u32_le(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xff));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xff));
    out.push_back(static_cast<uint8_t>((value >> 16) & 0xff));
    out.push_back(static_cast<uint8_t>((value >> 24) & 0xff));
}

void write_double_le(std::vector<uint8_t>& out, double value) {
    uint64_t raw = 0;
    std::memcpy(&raw, &value, sizeof(value));
    for (unsigned i = 0; i < 8; ++i)
        out.push_back(static_cast<uint8_t>((raw >> (8 * i)) & 0xff));
}

void write_bbox(std::vector<uint8_t>& out,
                uint64_t xmin, uint64_t ymin,
                uint64_t dx, uint64_t dy) {
    write_varuint(out, xmin);
    write_varuint(out, ymin);
    write_varuint(out, dx);
    write_varuint(out, dy);
}

std::vector<uint8_t> build_point() {
    std::vector<uint8_t> out;
    write_varuint(out, 1);
    write_varuint(out, 1001);
    write_varuint(out, 2001);
    return out;
}

std::vector<uint8_t> build_polygon_with_hole_and_island() {
    std::vector<uint8_t> out;
    write_varuint(out, 5);
    write_varuint(out, 12);
    write_varuint(out, 3);
    write_bbox(out, 0, 0, 10000, 10000);
    write_varuint(out, 4);
    write_varuint(out, 4);

    // Deliberately shuffled: hole, outer, island. Directions are mixed.
    const std::vector<std::pair<int64_t, int64_t>> points{
        {3000, 3000}, {7000, 3000},
        {7000, 7000}, {3000, 7000},
        {0, 0}, {10000, 0},
        {10000, 10000}, {0, 10000},
        {4000, 4000}, {6000, 4000},
        {6000, 6000}, {4000, 6000}};
    int64_t x = 0, y = 0;
    for (const auto& point : points) {
        write_varint(out, point.first - x);
        write_varint(out, point.second - y);
        x = point.first;
        y = point.second;
    }
    return out;
}

std::vector<uint8_t> build_general_arc() {
    std::vector<uint8_t> out;
    write_varuint(out, 50 | 0x20000000ULL);
    write_varuint(out, 2); // nPoints
    write_varuint(out, 1); // nParts
    write_varuint(out, 1); // nCurves
    write_bbox(out, 0, 0, 2000, 1000);
    write_varint(out, 1000);
    write_varint(out, 0);
    write_varint(out, -2000);
    write_varint(out, 0);
    write_varuint(out, 0); // start vertex
    write_varuint(out, 1); // circular arc
    write_double_le(out, 0.0); // intermediate X
    write_double_le(out, 1.0); // intermediate Y
    write_u32_le(out, 0x80);   // intermediate-point form
    return out;
}

GdbGeomDecoder make_decoder() {
    return GdbGeomDecoder(0.0, 0.0, 1000.0,
                          0.0, 1000.0,
                          0.0, 1000.0,
                          false, false);
}

} // namespace

/**
 * 测试方法：验证测试套件和测试名称所表达的功能、边界或失败语义。
 * 输入与前置条件：由测试体构造；无显式方法参数。
 * 预期结果：断言全部通过；测试方法无返回值。
 */
TEST(PolygonTopologyContract,
     OrganizesHoleAndIslandIndependentOfOrderAndDirection) {
    PolygonTopologyBuilder builder;
    auto result = builder.build({
        square(3000, 3000, 7000, 7000, true),
        square(0, 0, 10000, 10000, true),
        square(4000, 4000, 6000, 6000)});
    ASSERT_TRUE(result.valid()) << result.diagnostic;
    EXPECT_EQ(result.model.polygons.size(), 2u);
    size_t holes = 0;
    for (const auto& polygon : result.model.polygons)
        holes += polygon.interior_rings.size();
    EXPECT_EQ(holes, 1u);

    for (const auto& polygon : result.model.polygons) {
        EXPECT_GT(result.model.rings[
            polygon.exterior_ring].signed_area2, 0.0L);
        for (size_t hole : polygon.interior_rings)
            EXPECT_LT(result.model.rings[hole].signed_area2, 0.0L);
    }
}

/**
 * 测试方法：验证测试套件和测试名称所表达的功能、边界或失败语义。
 * 输入与前置条件：由测试体构造；无显式方法参数。
 * 预期结果：断言全部通过；测试方法无返回值。
 */
TEST(PolygonTopologyContract,
     RejectsSelfIntersectionDuplicateAndDegenerateRings) {
    PolygonTopologyBuilder builder;
    auto bow_tie = builder.build(
        {{{0, 0}, {10, 10}, {0, 10}, {10, 0}}});
    EXPECT_FALSE(bow_tie.valid());
    EXPECT_EQ(bow_tie.status, TopologyStatus::SelfIntersection);

    auto duplicate = builder.build({
        square(0, 0, 10, 10),
        square(0, 0, 10, 10, true)});
    EXPECT_FALSE(duplicate.valid());
    EXPECT_EQ(duplicate.status, TopologyStatus::DuplicateRing);

    auto line = builder.build(
        {{{0, 0}, {1, 0}, {2, 0}}});
    EXPECT_FALSE(line.valid());
    EXPECT_EQ(line.status, TopologyStatus::DegenerateRing);
}

/**
 * 测试方法：验证测试套件和测试名称所表达的功能、边界或失败语义。
 * 输入与前置条件：由测试体构造；无显式方法参数。
 * 预期结果：断言全部通过；测试方法无返回值。
 */
TEST(PolygonTopologyContract,
     KeepsZAndMAttachedWhenOrientationIsReversed) {
    PointSequence clockwise{{0, 0, 10.0, 100.0},
                            {0, 10, 20.0, 200.0},
                            {10, 10, 30.0, 300.0},
                            {10, 0, 40.0, 400.0}};
    auto result = PolygonTopologyBuilder().build({clockwise});
    ASSERT_TRUE(result.valid());
    const auto& points = result.model.rings.front().points;
    for (const auto& point : points) {
        if (point.x == 0 && point.y == 0) {
            EXPECT_DOUBLE_EQ(point.z, 10.0);
            EXPECT_DOUBLE_EQ(point.m, 100.0);
        }
        if (point.x == 0 && point.y == 10) {
            EXPECT_DOUBLE_EQ(point.z, 20.0);
            EXPECT_DOUBLE_EQ(point.m, 200.0);
        }
        if (point.x == 10 && point.y == 10) {
            EXPECT_DOUBLE_EQ(point.z, 30.0);
            EXPECT_DOUBLE_EQ(point.m, 300.0);
        }
        if (point.x == 10 && point.y == 0) {
            EXPECT_DOUBLE_EQ(point.z, 40.0);
            EXPECT_DOUBLE_EQ(point.m, 400.0);
        }
    }
}

/**
 * 测试方法：验证测试套件和测试名称所表达的功能、边界或失败语义。
 * 输入与前置条件：由测试体构造；无显式方法参数。
 * 预期结果：断言全部通过；测试方法无返回值。
 */
TEST(WkbContract, WritesValidStableMultiPolygonStructure) {
    auto topology = PolygonTopologyBuilder().build({
        square(3000, 3000, 7000, 7000),
        square(0, 0, 10000, 10000, true),
        square(4000, 4000, 6000, 6000)});
    ASSERT_TRUE(topology.valid());
    GeometryModel model;
    model.kind = GeometryKind::MultiPolygon;
    model.multipolygon = std::move(topology.model);
    auto value = WkbWriter::write(model);
    ASSERT_TRUE(value.valid()) << value.diagnostic;
    ASSERT_GE(value.wkb.size(), 9u);
    EXPECT_EQ(value.wkb[0], 1u);
    EXPECT_EQ(read_u32_le(value.wkb, 1), 6u);
    EXPECT_EQ(read_u32_le(value.wkb, 5), 2u);
}

/**
 * 测试方法：验证测试套件和测试名称所表达的功能、边界或失败语义。
 * 输入与前置条件：由测试体构造；无显式方法参数。
 * 预期结果：断言全部通过；测试方法无返回值。
 */
TEST(GeometryModelDecoder,
     DecodesPointAndProducesWkbWithoutWktRoundTrip) {
    auto blob = build_point();
    auto decoder = make_decoder();
    auto model = decoder.decode_model(blob.data(), blob.size());
    ASSERT_TRUE(model.valid()) << model.diagnostic;
    EXPECT_EQ(model.kind, GeometryKind::Point);
    EXPECT_EQ(model.point.x, 1000);
    EXPECT_EQ(model.point.y, 2000);

    auto value = decoder.decode_value(blob.data(), blob.size());
    ASSERT_TRUE(value.valid()) << value.diagnostic;
    EXPECT_EQ(value.geometry_type, 1u);
    EXPECT_EQ(value.wkb.size(), 21u);
}

/**
 * 测试方法：验证测试套件和测试名称所表达的功能、边界或失败语义。
 * 输入与前置条件：由测试体构造；无显式方法参数。
 * 预期结果：断言全部通过；测试方法无返回值。
 */
TEST(GeometryModelDecoder,
     PolygonWkbAndSpatialFilterShareTopology) {
    auto blob = build_polygon_with_hole_and_island();
    auto decoder = make_decoder();
    auto model = decoder.decode_model(blob.data(), blob.size());
    ASSERT_TRUE(model.valid()) << model.diagnostic;
    ASSERT_EQ(model.multipolygon.polygons.size(), 2u);

    EXPECT_TRUE(decoder.model_intersects_bbox(
        blob.data(), blob.size(), 1.0, 1.0, 2.0, 2.0));
    EXPECT_FALSE(decoder.model_intersects_bbox(
        blob.data(), blob.size(), 3.5, 3.5, 3.6, 3.6));
    EXPECT_TRUE(decoder.model_intersects_bbox(
        blob.data(), blob.size(), 4.5, 4.5, 4.6, 4.6));

    auto value = decoder.decode_value(blob.data(), blob.size());
    ASSERT_TRUE(value.valid()) << value.diagnostic;
    EXPECT_EQ(value.geometry_type, 6u);
    EXPECT_EQ(read_u32_le(value.wkb, 5), 2u);
}

/**
 * 测试方法：验证测试套件和测试名称所表达的功能、边界或失败语义。
 * 输入与前置条件：由测试体构造；无显式方法参数。
 * 预期结果：断言全部通过；测试方法无返回值。
 */
TEST(GeometryModelDecoder,
     ReportsTruncationAndSupportsExplicitCurveModes) {
    auto polygon = build_polygon_with_hole_and_island();
    auto decoder = make_decoder();
    auto truncated = decoder.decode_model(
        polygon.data(), polygon.size() - 1);
    EXPECT_FALSE(truncated.valid());
    EXPECT_EQ(truncated.status, GeometryStatus::InvalidEncoding);

    auto curve = build_general_arc();
    auto builtin = decoder.decode_model(curve.data(), curve.size());
    ASSERT_TRUE(builtin.valid()) << builtin.diagnostic;
    EXPECT_TRUE(builtin.source_was_curve);
    EXPECT_TRUE(builtin.linearized);
    EXPECT_EQ(builtin.backend, GeometryBackend::BuiltinCurve);
    ASSERT_EQ(builtin.lines.size(), 1u);
    EXPECT_GT(builtin.lines.front().size(), 3u);
    ASSERT_TRUE(builtin.conservative_source_bounds.has_value());
    const GeometryBounds& bounds = *builtin.conservative_source_bounds;
    EXPECT_LE(bounds.xmin, -1.0);
    EXPECT_GE(bounds.xmax, 1.0);
    EXPECT_LE(bounds.ymin, 0.0);
    EXPECT_GE(bounds.ymax, 1.0);
    for (const auto& point : builtin.lines.front()) {
        const double x = builtin.transform.decode_x(point.x);
        const double y = builtin.transform.decode_y(point.y);
        EXPECT_GE(x, bounds.xmin - 1e-9);
        EXPECT_LE(x, bounds.xmax + 1e-9);
        EXPECT_GE(y, bounds.ymin - 1e-9);
        EXPECT_LE(y, bounds.ymax + 1e-9);
    }
    EXPECT_TRUE(decoder.model_intersects_bbox(
        curve.data(), curve.size(), -0.1, 0.9, 0.1, 1.1));

    decoder.set_curve_backend(CurveBackendMode::Reject);
    auto rejected = decoder.decode_model(curve.data(), curve.size());
    EXPECT_FALSE(rejected.valid());
    EXPECT_TRUE(rejected.source_was_curve);
    EXPECT_EQ(rejected.backend, GeometryBackend::Reject);
    EXPECT_EQ(rejected.status, GeometryStatus::UnsupportedCurve);
}

TEST(GeometryModelDecoder,
     GeometryReadOptionsPreserveOrExplicitlyLinearizeCurvePayload) {
    const auto curve = build_general_arc();
    const auto decoder = make_decoder();

    GeometryReadOptions preserve = GeometryReadOptions::preserve_source();
    const GeometryValue preserved = decoder.decode_value_with_options(
        curve.data(), curve.size(), preserve);
    EXPECT_EQ(preserved.status, GeometryStatus::UnsupportedCurve);
    EXPECT_TRUE(preserved.source_was_curve);
    EXPECT_FALSE(preserved.linearized);
    EXPECT_EQ(preserved.source_payload_state,
              GeometrySourcePayloadState::Preserved);
    EXPECT_EQ(preserved.source_payload, curve);
    EXPECT_TRUE(preserved.wkb.empty());

    GeometryReadOptions linearize;
    linearize.curve_policy = CurveReadPolicy::Linearize;
    const GeometryValue linearized = decoder.decode_value_with_options(
        curve.data(), curve.size(), linearize);
    ASSERT_TRUE(linearized.valid()) << linearized.diagnostic;
    EXPECT_TRUE(linearized.source_was_curve);
    EXPECT_TRUE(linearized.linearized);
    EXPECT_EQ(linearized.source_payload_state,
              GeometrySourcePayloadState::Preserved);
    EXPECT_EQ(linearized.source_payload, curve);

    preserve.max_source_payload_bytes = 1;
    const GeometryValue limited = decoder.decode_value_with_options(
        curve.data(), curve.size(), preserve);
    EXPECT_EQ(limited.status, GeometryStatus::UnsupportedCurve);
    EXPECT_TRUE(limited.source_payload.empty());
    EXPECT_EQ(limited.source_payload_state,
              GeometrySourcePayloadState::LimitExceeded);
    EXPECT_NE(limited.diagnostic.find("preservation limit"),
              std::string::npos);
}

TEST(GeometryModelDecoder,
     MultipatchPreservesStructureDimensionsAndRawPayload) {
    const auto multipatch = explorgdb_test::build_geom_multipatch();
    const auto multipatch_m = explorgdb_test::build_geom_multipatch_m();
    const auto decoder = make_decoder();
    const auto options = GeometryReadOptions::preserve_source();

    const GeometryValue value = decoder.decode_value_with_options(
        multipatch.data(), multipatch.size(), options);
    EXPECT_EQ(value.status, GeometryStatus::Valid);
    EXPECT_TRUE(value.has_z);
    EXPECT_FALSE(value.has_m);
    EXPECT_EQ(value.geometry_type, 1016U);
    ASSERT_FALSE(value.wkb.empty());
    EXPECT_EQ(read_u32_le(value.wkb, 1U), 1016U);
    ASSERT_TRUE(value.to_wkt().has_value());
    EXPECT_EQ(*value.to_wkt(), "TIN Z (((0.001 0.001 1.001, "
                              "1.001 0.001 2.001, "
                              "1.001 1.001 3.001, "
                              "0.001 0.001 1.001)))");
    EXPECT_EQ(value.source_payload_state,
              GeometrySourcePayloadState::Preserved);
    EXPECT_EQ(value.source_payload, multipatch);
    ASSERT_TRUE(value.multipatch);
    ASSERT_TRUE(value.multipatch->structure_complete);
    ASSERT_EQ(value.multipatch->parts.size(), 1U);
    EXPECT_EQ(value.multipatch->parts[0].type,
              MultiPatchPartType::TriangleStrip);
    EXPECT_EQ(value.multipatch->parts[0].triangle_count, 1U);

    const GeometryValue value_m = decoder.decode_value_with_options(
        multipatch_m.data(), multipatch_m.size(), options);
    EXPECT_EQ(value_m.status, GeometryStatus::Valid);
    EXPECT_TRUE(value_m.has_z);
    EXPECT_TRUE(value_m.has_m);
    EXPECT_EQ(value_m.geometry_type, 3006U);
    ASSERT_FALSE(value_m.wkb.empty());
    ASSERT_TRUE(value_m.to_wkt().has_value());
    EXPECT_NE(value_m.to_wkt()->find("MULTIPOLYGON ZM"),
              std::string::npos);
    EXPECT_EQ(value_m.source_payload_state,
              GeometrySourcePayloadState::Preserved);
    EXPECT_EQ(value_m.source_payload, multipatch_m);
    ASSERT_TRUE(value_m.multipatch);
    ASSERT_TRUE(value_m.multipatch->structure_complete);
    ASSERT_EQ(value_m.multipatch->parts.size(), 1U);
    EXPECT_EQ(value_m.multipatch->parts[0].type,
              MultiPatchPartType::OuterRing);
}

TEST(GeometryModelDecoder,
     MultipatchParsesAllPartTypesFacesAndRingGroups) {
    const auto multipatch = explorgdb_test::build_geom_multipatch_parts(
        {0, 1, 0x12, 3, 4, 5, 6}, {5, 5, 4, 4, 4, 4, 6});
    auto decoder = make_decoder();
    const GeometryModel model = decoder.decode_model(
        multipatch.data(), multipatch.size());

    EXPECT_EQ(model.status, GeometryStatus::Valid);
    EXPECT_FALSE(model.is_empty());
    ASSERT_TRUE(model.multipatch);
    ASSERT_TRUE(model.multipatch->structure_complete);
    ASSERT_EQ(model.multipatch->parts.size(), 7U);
    ASSERT_EQ(model.multipatch->vertices.size(), 32U);
    EXPECT_EQ(model.multipatch->parts[0].type,
              MultiPatchPartType::TriangleStrip);
    EXPECT_EQ(model.multipatch->parts[1].type,
              MultiPatchPartType::TriangleFan);
    EXPECT_EQ(model.multipatch->parts[6].type,
              MultiPatchPartType::Triangles);
    EXPECT_EQ(model.multipatch->parts[2].type,
              MultiPatchPartType::OuterRing);
    EXPECT_EQ(model.multipatch->parts[2].raw_type, 0x12U);
    EXPECT_EQ(model.multipatch->parts[0].triangle_count, 3U);
    EXPECT_EQ(model.multipatch->parts[1].triangle_count, 3U);
    EXPECT_EQ(model.multipatch->parts[6].triangle_count, 2U);
    EXPECT_DOUBLE_EQ(model.multipatch->vertices[0].x, 0.001);
    EXPECT_DOUBLE_EQ(model.multipatch->vertices[0].z, 1.001);

    std::array<size_t, 3> triangle{};
    ASSERT_TRUE(model.multipatch->parts[0].triangle_vertices(1, triangle));
    EXPECT_EQ(triangle, (std::array<size_t, 3>{2, 1, 3}));
    ASSERT_TRUE(model.multipatch->parts[1].triangle_vertices(1, triangle));
    EXPECT_EQ(triangle, (std::array<size_t, 3>{5, 7, 8}));
    ASSERT_TRUE(model.multipatch->parts[6].triangle_vertices(1, triangle));
    EXPECT_EQ(triangle, (std::array<size_t, 3>{29, 30, 31}));
    EXPECT_FALSE(model.multipatch->parts[0].triangle_vertices(3, triangle));

    ASSERT_EQ(model.multipatch->ring_groups.size(), 2U);
    EXPECT_EQ(model.multipatch->ring_groups[0].encoding,
              MultiPatchRingEncoding::OuterAndInner);
    EXPECT_EQ(model.multipatch->ring_groups[0].part_indices,
              (std::vector<size_t>{2, 3}));
    EXPECT_EQ(model.multipatch->ring_groups[1].encoding,
              MultiPatchRingEncoding::FirstAndFollowing);
    EXPECT_EQ(model.multipatch->ring_groups[1].part_indices,
              (std::vector<size_t>{4, 5}));

    const GeometryValue value = WkbWriter::write(model);
    EXPECT_EQ(value.status, GeometryStatus::Valid);
    EXPECT_EQ(value.geometry_type, 1007U);
    ASSERT_FALSE(value.wkb.empty());
    ASSERT_TRUE(value.to_wkt().has_value());
    EXPECT_EQ(value.to_wkt()->rfind("GEOMETRYCOLLECTION Z (", 0), 0U);
    EXPECT_NE(value.to_wkt()->find("TIN Z"), std::string::npos);
    EXPECT_NE(value.to_wkt()->find("MULTIPOLYGON Z"), std::string::npos);
}

TEST(GeometryModelDecoder,
     MultipatchMapsRingGroupsAndMixedPartsToStandardWkb) {
    auto decoder = make_decoder();
    const auto ring_parts = explorgdb_test::build_geom_multipatch_parts(
        {2, 3, 4, 5}, {4, 4, 4, 4}, true);
    const GeometryValue rings = decoder.decode_value(
        ring_parts.data(), ring_parts.size());
    ASSERT_EQ(rings.status, GeometryStatus::Valid) << rings.diagnostic;
    EXPECT_EQ(rings.geometry_type, 3006U);
    ASSERT_TRUE(rings.to_wkt().has_value());
    EXPECT_EQ(rings.to_wkt()->rfind("MULTIPOLYGON ZM", 0), 0U);
    EXPECT_NE(rings.to_wkt()->find(")), (("), std::string::npos);

    const auto mixed_parts = explorgdb_test::build_geom_multipatch_parts(
        {0, 2}, {4, 4});
    const GeometryValue mixed = decoder.decode_value(
        mixed_parts.data(), mixed_parts.size());
    ASSERT_EQ(mixed.status, GeometryStatus::Valid) << mixed.diagnostic;
    EXPECT_EQ(mixed.geometry_type, 1007U);
    ASSERT_TRUE(mixed.to_wkt().has_value());
    EXPECT_EQ(mixed.to_wkt()->rfind("GEOMETRYCOLLECTION Z", 0), 0U);
    EXPECT_NE(mixed.to_wkt()->find("TIN Z"), std::string::npos);
    EXPECT_NE(mixed.to_wkt()->find("MULTIPOLYGON Z"), std::string::npos);
}

TEST(GeometryModelDecoder,
     MultipatchConnectedOuterRingsMatchGdalTinHeuristic) {
    auto decoder = make_decoder();
    const auto blob =
        explorgdb_test::build_geom_multipatch_outer_ring_tin();
    const GeometryValue value = decoder.decode_value(blob.data(), blob.size());
    ASSERT_EQ(value.status, GeometryStatus::Valid) << value.diagnostic;
    EXPECT_EQ(value.geometry_type, 1016U);
    ASSERT_TRUE(value.to_wkt().has_value());
    EXPECT_EQ(value.to_wkt()->rfind("TIN Z (", 0), 0U);
    EXPECT_NE(value.to_wkt()->find(")), (("), std::string::npos);
    EXPECT_EQ(read_u32_le(value.wkb, 5U), 2U);
}

TEST(GeometryModelDecoder, MultipatchSpatialFilterChecksProjectedSurfaces) {
    auto decoder = make_decoder();
    const auto triangle_blob = explorgdb_test::build_geom_multipatch();
    const GeometryModel triangle = decoder.decode_model(
        triangle_blob.data(), triangle_blob.size());
    ASSERT_EQ(triangle.status, GeometryStatus::Valid);
    EXPECT_TRUE(SpatialPredicate::intersects_bbox(
        triangle, QueryGridBbox{0.0L, 0.0L, 2000.0L, 2000.0L}));
    EXPECT_TRUE(SpatialPredicate::intersects_bbox(
        triangle, QueryGridBbox{800.0L, 100.0L, 900.0L, 200.0L}));
    EXPECT_FALSE(SpatialPredicate::intersects_bbox(
        triangle, QueryGridBbox{100.0L, 900.0L, 200.0L, 950.0L}));

    const auto ring_blob = explorgdb_test::build_geom_multipatch_m();
    const GeometryModel ring = decoder.decode_model(
        ring_blob.data(), ring_blob.size());
    ASSERT_EQ(ring.status, GeometryStatus::Valid);
    EXPECT_TRUE(SpatialPredicate::intersects_bbox(
        ring, QueryGridBbox{800.0L, 100.0L, 900.0L, 200.0L}));
    EXPECT_FALSE(SpatialPredicate::intersects_bbox(
        ring, QueryGridBbox{100.0L, 900.0L, 200.0L, 950.0L}));
}

TEST(GeometryModelDecoder,
     MultipatchRetainsUnknownTypesAndRejectsInvalidTriangleGroups) {
    const auto unknown = explorgdb_test::build_geom_multipatch_parts(
        {7}, {3});
    const auto invalid_triangles =
        explorgdb_test::build_geom_multipatch_parts({6}, {4});
    auto decoder = make_decoder();

    const GeometryModel unknown_model = decoder.decode_model(
        unknown.data(), unknown.size());
    EXPECT_EQ(unknown_model.status, GeometryStatus::UnsupportedType);
    ASSERT_TRUE(unknown_model.multipatch);
    ASSERT_TRUE(unknown_model.multipatch->structure_complete);
    ASSERT_EQ(unknown_model.multipatch->parts.size(), 1U);
    EXPECT_EQ(unknown_model.multipatch->parts[0].type,
              MultiPatchPartType::Unknown);
    EXPECT_EQ(unknown_model.multipatch->parts[0].raw_type, 7U);
    EXPECT_NE(unknown_model.diagnostic.find("unknown part type"),
              std::string::npos);
    const GeometryValue unknown_value = WkbWriter::write(unknown_model);
    EXPECT_EQ(unknown_value.status, GeometryStatus::UnsupportedType);
    EXPECT_TRUE(unknown_value.wkb.empty());

    auto opaque_tail = explorgdb_test::build_geom_multipatch();
    opaque_tail.push_back(0x7fU);
    const GeometryValue opaque = decoder.decode_value_with_options(
        opaque_tail.data(), opaque_tail.size(),
        GeometryReadOptions::preserve_source());
    EXPECT_EQ(opaque.status, GeometryStatus::UnsupportedType);
    EXPECT_TRUE(opaque.wkb.empty());
    EXPECT_EQ(opaque.source_payload, opaque_tail);
    ASSERT_TRUE(opaque.multipatch);
    EXPECT_EQ(opaque.multipatch->opaque_tail_bytes, 1U);

    const GeometryValue invalid = decoder.decode_value_with_options(
        invalid_triangles.data(), invalid_triangles.size(),
        GeometryReadOptions::preserve_source());
    EXPECT_EQ(invalid.status, GeometryStatus::InvalidTopology);
    EXPECT_TRUE(invalid.wkb.empty());
    ASSERT_TRUE(invalid.multipatch);
    EXPECT_TRUE(invalid.multipatch->structure_complete);
    EXPECT_EQ(invalid.source_payload, invalid_triangles);
    EXPECT_EQ(invalid.source_payload_state,
              GeometrySourcePayloadState::Preserved);
}

TEST(GeometryModelDecoder, EmptyMultipatchKeepsEmptyStatusWithoutWkb) {
    std::vector<uint8_t> empty;
    explorgdb_test::write_varuint(empty, 32U);
    explorgdb_test::write_varuint(empty, 0U);
    auto decoder = make_decoder();
    const GeometryValue value = decoder.decode_value(
        empty.data(), empty.size());
    EXPECT_EQ(value.status, GeometryStatus::Empty);
    EXPECT_TRUE(value.wkb.empty());
}

TEST(GeometryModelDecoder, GeneralMultipatchUsesZAndMTypeFlags) {
    constexpr uint64_t kGeneralZFlag = 0x80000000ULL;
    constexpr uint64_t kGeneralMFlag = 0x40000000ULL;
    const auto general = explorgdb_test::build_geom_multipatch_parts(
        {0}, {3}, true,
        54ULL | kGeneralZFlag | kGeneralMFlag);
    auto decoder = make_decoder();

    const GeometryModel model = decoder.decode_model(
        general.data(), general.size());
    EXPECT_TRUE(model.has_z);
    EXPECT_TRUE(model.has_m);
    EXPECT_EQ(model.status, GeometryStatus::Valid);
    ASSERT_TRUE(model.multipatch);
    EXPECT_TRUE(model.multipatch->structure_complete);
    ASSERT_EQ(model.multipatch->vertices.size(), 3U);
    EXPECT_DOUBLE_EQ(model.multipatch->vertices[0].z, 1.001);
    EXPECT_DOUBLE_EQ(model.multipatch->vertices[0].m, 5.001);
}

TEST(QueryGridBboxTest, IncludesDecodedVertexAtExactWorldBoundary) {
    GeometryModel model;
    model.kind = GeometryKind::Point;
    model.point = {401000000000LL, 402000000000LL};
    model.transform.x_origin = -400;
    model.transform.y_origin = -400;
    model.transform.xy_scale = std::nextafter(1000000000.0, 0.0);
    const double x = model.transform.decode_x(model.point.x);
    const double y = model.transform.decode_y(model.point.y);
    const auto boundary = QueryGridBbox::from_world(model.transform, x, y, x, y);
    EXPECT_TRUE(SpatialPredicate::intersects_bbox(model, boundary));
    const auto beyond = QueryGridBbox::from_world(model.transform,
        std::nextafter(x, std::numeric_limits<double>::infinity()), y,
        x + 1, y + 1);
    EXPECT_FALSE(SpatialPredicate::intersects_bbox(model, beyond));
    const auto before = QueryGridBbox::from_world(model.transform,
        x - 1, y - 1,
        std::nextafter(x, -std::numeric_limits<double>::infinity()), y);
    EXPECT_FALSE(SpatialPredicate::intersects_bbox(model, before));
}

TEST(QueryGridBboxTest, KeepsSubGridWindowsContinuous) {
    CoordinateTransform transform;
    const auto query = QueryGridBbox::from_world(transform, .25, .25, .75, .75);
    EXPECT_EQ(query.xmin, .25L);
    EXPECT_EQ(query.xmax, .75L);
    GeometryModel line;
    line.kind = GeometryKind::LineString;
    line.lines = {{{0, 0}, {1, 1}}};
    EXPECT_TRUE(SpatialPredicate::intersects_bbox(line, query));
}

TEST(QueryGridBboxTest, IncludesAllIntegersSharingAnOutputDouble) {
    CoordinateTransform transform;
    const int64_t grid = int64_t{1} << 54;
    const double value = transform.decode_x(grid);
    const auto query = QueryGridBbox::from_world(transform, value, 0, value, 0);
    EXPECT_LE(query.xmin, static_cast<long double>(grid - 1));
    EXPECT_GE(query.xmax, static_cast<long double>(grid + 1));
    const double endpoint = transform.decode_x(std::numeric_limits<int64_t>::max());
    const auto edge = QueryGridBbox::from_world(transform, endpoint, 0, endpoint, 0);
    EXPECT_GE(edge.xmax, static_cast<long double>(std::numeric_limits<int64_t>::max()));
}

TEST(QueryGridBboxTest, RoundTripsDecodedVerticesAcrossCoordinateScales) {
    for (double origin : {-400.0, 0.0, 1e15, -1e15}) {
        for (double scale : {1e-9, 1.0, std::nextafter(1e9, 0.0), 1e15}) {
            for (int64_t grid : {std::numeric_limits<int64_t>::min(),
                    int64_t{-401000000000LL}, int64_t{-1}, int64_t{0},
                    int64_t{1}, int64_t{401000000000LL},
                    std::numeric_limits<int64_t>::max()}) {
                CoordinateTransform transform;
                transform.x_origin = origin;
                transform.xy_scale = scale;
                const double world = transform.decode_x(grid);
                SCOPED_TRACE(testing::Message() << origin << '/' << scale << '/' << grid);
                const auto equal = QueryGridBbox::from_world(transform, world, 0, world, 0);
                EXPECT_LE(equal.xmin, static_cast<long double>(grid));
                EXPECT_GE(equal.xmax, static_cast<long double>(grid));
            }
        }
    }
}

TEST(GeometryModelDecoder, WindowParityHandlesTouchesHolesAndIslands) {
    const auto outer = square(0, 0, 20, 20);
    const auto hole = square(3, 3, 12, 12);
    const auto island = square(5, 5, 7, 7);
    const auto adjacent = square(20, 20, 25, 25);
    const std::vector<PointSequence> rings{hole, adjacent, outer, island};
    EXPECT_TRUE(SpatialPredicate::rings_intersect_bbox(rings, {20,20,20,20}));
    EXPECT_TRUE(SpatialPredicate::rings_intersect_bbox(rings, {21,21,22,22}));
    EXPECT_TRUE(SpatialPredicate::rings_intersect_bbox(rings, {6,6,6,6}));
    EXPECT_FALSE(SpatialPredicate::rings_intersect_bbox(rings, {8,8,9,9}));
    EXPECT_FALSE(SpatialPredicate::rings_intersect_bbox(rings, {26,26,27,27}));
    EXPECT_FALSE(PolygonTopologyBuilder().build(rings).valid());
    auto decoder = make_decoder();
    const auto blob = build_polygon_with_hole_and_island();
    bool hit = true;
    EXPECT_EQ(decoder.intersects_window(blob.data(), blob.size()-1, 1,1,2,2,hit),
              GeometryStatus::InvalidEncoding);
    EXPECT_FALSE(hit);
}

TEST(PolygonTopologyContract, IsolatedVertexContactsPreserveHoleOwnership) {
    const auto outer = square(0, 0, 20, 20);
    const auto adjacent = square(20, 20, 25, 25);
    EXPECT_FALSE(PolygonTopologyBuilder().build({outer, adjacent}).valid());
    PolygonTopologyOptions options;
    options.reject_touching_rings = false;
    PolygonTopologyBuilder reader(options);
    auto parts = reader.build({outer, adjacent});
    ASSERT_TRUE(parts.valid());
    EXPECT_EQ(parts.model.polygons.size(), 2u);
    auto holes = reader.build({square(2, 2, 5, 5), outer, square(5, 5, 8, 8)});
    ASSERT_TRUE(holes.valid());
    ASSERT_EQ(holes.model.polygons.size(), 1u);
    EXPECT_EQ(holes.model.polygons[0].interior_rings.size(), 2u);

    // The shared vertex comes first, followed by an overlap or crossing.
    EXPECT_FALSE(reader.build({outer, square(20, 0, 25, 20)}).valid());
    EXPECT_FALSE(reader.build({outer, {{0, 0}, {5, 5}, {25, 6}}}).valid());
    EXPECT_FALSE(reader.build({outer, {{0, 0}, {5, 5}, {20, 0}}}).valid());
    ASSERT_TRUE(reader.build({outer, adjacent, square(25, 25, 30, 30)}).valid());
    ASSERT_TRUE(reader.build({outer, {{0, 0}, {10, -2}, {20, 0}, {10, -5}}}).valid());
    EXPECT_FALSE(reader.build({outer, {{0, 0}, {10, 2}, {20, 0}, {10, 5}}}).valid());
    EXPECT_FALSE(reader.build({outer, {{0, 0}, {10, 2}, {20, 0}, {10, -5}}}).valid());
    EXPECT_FALSE(reader.build({outer, {{0, 0}, {4, 6}, {10, 10}},
                                      {{10, 10}, {14, 16}, {20, 20}}}).valid());
    EXPECT_FALSE(reader.build({outer, {{0, 5}, {2, 4}, {2, 6}}}).valid());
}

TEST(GeometryModelDecoder, PlainPolygonInMixedDimensionLayer) {
    auto blob = build_polygon_with_hole_and_island();
    GdbGeomDecoder decoder(0, 0, 1000, 0, 1000, 0, 1000, true, false);
    auto model = decoder.decode_model(blob.data(), blob.size());
    ASSERT_TRUE(model.valid());
    EXPECT_FALSE(model.has_z);
    EXPECT_EQ(decoder.decode_value(blob.data(), blob.size()).geometry_type, 6u);
    blob.push_back(0);
    EXPECT_FALSE(decoder.decode_model(blob.data(), blob.size()).valid());
    blob.pop_back();
    blob[0] = 19;
    EXPECT_FALSE(decoder.decode_model(blob.data(), blob.size()).valid());
}

TEST(GeometryModelDecoder, TranslatedArcKeepsLocalShape) {
    CurveRequest r;
    r.transform.x_origin = 1e8;
    r.transform.y_origin = 1e8;
    r.transform.xy_scale = 1000;
    r.points = {{0, 0}, {2000, 0}};
    r.part_sizes = {2};
    CurveDescriptor arc;
    arc.flags = 0x80;
    arc.values = {1e8 + 1, 1e8 + 1};
    r.curves = {arc};
    auto sampled = linearize_curves(r);
    ASSERT_TRUE(sampled.valid());
    int64_t peak = 0;
    for (const auto& p : sampled.parts.front()) peak = std::max(peak, p.y);
    EXPECT_EQ(peak, 1000);
}

TEST(GeometryModelDecoder, BezierRespectsBothBudgets) {
    CurveRequest r;
    r.points = {{0, 0}, {100, 0}};
    r.part_sizes = {2};
    CurveDescriptor curve;
    curve.kind = CurveSegmentKind::CubicBezier;
    curve.values = {0, 100, 100, 100};
    r.curves = {curve};
    auto result = linearize_curves(r);
    ASSERT_TRUE(result.valid());
    r.options.max_segments_per_curve = result.parts[0].size() - 1;
    r.options.max_chord_error = 0.01;
    EXPECT_FALSE(linearize_curves(r).valid());
    r.options.max_segments_per_curve = 4096;
    r.options.max_extra_points = 0;
    EXPECT_FALSE(linearize_curves(r).valid());
}

TEST(GeometryModelDecoder, HalfGridSeparatesRoundedArcFromOppositeEdge) {
    auto polygon = [](int height) {
        std::vector<uint8_t> blob;
        write_varuint(blob, 51 | 0x20000000ULL);
        for (int n : {5, 1, 1}) write_varuint(blob, n);
        write_bbox(blob, 0, 0, 8, 2);
        for (int d : {0, 0, 8, 0, 0, height, -8, 0, 0, -height})
            write_varint(blob, d);
        write_varuint(blob, 0);
        write_varuint(blob, 1);
        write_double_le(blob, 4.0);
        write_double_le(blob, -4.0);
        write_u32_le(blob, 0);
        return blob;
    };
    GdbGeomDecoder decoder(0, 0, 1, 0, 1, 0, 1, false, false);
    auto blob = polygon(2);
    auto model = decoder.decode_model(blob.data(), blob.size());
    ASSERT_TRUE(model.valid());
    EXPECT_EQ(model.transform.xy_scale, 2.0);
    size_t differences = 0;
    for (int i = 0; i < 79; ++i) {
        for (int j = 0; j < 20; ++j) {
            const double x = i / 10.0, y = j / 10.0;
            bool hit = false;
            const auto status = decoder.intersects_window(
                blob.data(), blob.size(), x, y, x + .05, y + .05, hit);
            ASSERT_EQ(status, GeometryStatus::Valid);
            const auto box = QueryGridBbox::from_world(
                model.transform, x, y, x + .05, y + .05);
            if (hit != SpatialPredicate::intersects_bbox(model, box)) ++differences;
        }
    }
    EXPECT_EQ(differences, 0u);
    blob = polygon(1);
    EXPECT_FALSE(decoder.decode_model(blob.data(), blob.size()).valid());
}

TEST(GeometryModelDecoder, CurvePolygonRejectsOppositeDetachedShell) {
    CurveRequest r;
    r.polygon = true;
    r.points = square(0, 0, 10, 10);
    auto detached = square(20, 20, 25, 25, true);
    r.part_sizes = {r.points.size(), detached.size()};
    r.points.insert(r.points.end(), detached.begin(), detached.end());
    CurveDescriptor line;
    line.flags = 0x20;
    r.curves = {line};
    BuiltinLinearizingCurveBackend backend;
    EXPECT_EQ(backend.read_geometry(r).status, GeometryStatus::InvalidTopology);
    std::reverse(r.points.begin() + 5, r.points.end());
    ASSERT_TRUE(backend.read_geometry(r).valid());
}

TEST(GeometryModelDecoder, StationaryBezierEndpointsUseFirstNonzeroTangent) {
    CurveRequest r;
    r.points = {{0, 0}, {0, 100}};
    r.part_sizes = {2};
    r.options.max_segments_per_curve = 1;
    CurveDescriptor b;
    b.kind = CurveSegmentKind::CubicBezier;
    for (double first : {0.0, 50.0}) {
        for (double last : {50.0, 100.0}) {
            b.values = {0, first, 0, last};
            r.curves = {b};
            auto result = linearize_curves(r);
            ASSERT_TRUE(result.valid());
            EXPECT_EQ(result.parts.front().size(), 2u);
        }
    }
    b.values = {0, 0, 50, 100};
    r.curves = {b};
    EXPECT_FALSE(linearize_curves(r).valid());
    r.options.max_segments_per_curve = 4096;
    ASSERT_TRUE(linearize_curves(r).valid());
}

TEST(GeometryModelDecoder, CurveBudgetsIncludeQuadrantsAndAllParts) {
    CurveRequest r;
    r.points = {{100, 0}, {-100, 0}};
    r.part_sizes = {2};
    CurveDescriptor arc;
    arc.flags = 8;
    r.curves = {arc};
    r.options.max_chord_error = 200;
    r.options.max_angle_step_degrees = 180;
    r.options.max_segments_per_curve = 1;
    EXPECT_FALSE(linearize_curves(r).valid());
    r.options.max_segments_per_curve = 2;
    ASSERT_TRUE(linearize_curves(r).valid());
    r.points.push_back({100, 0});
    r.part_sizes = {3};
    arc.start_vertex = 1;
    r.curves.push_back(arc);
    r.options.max_extra_points = 1;
    EXPECT_FALSE(linearize_curves(r).valid());
    r.options.max_extra_points = 2;
    ASSERT_TRUE(linearize_curves(r).valid());
    r.curves.front().kind = CurveSegmentKind::EllipticArc;
    r.curves.front().values = {0, 0, 0, 100, 0.5};
    r.options.max_angle_step_degrees = 5;
    EXPECT_FALSE(linearize_curves(r).valid());
}

TEST(GeometryModelDecoder, HoleStartingOnSharedVertexStillProducesWkb) {
    // Triangle hole before shell. Both start at (0, 0).
    std::vector<uint8_t> blob{5, 7, 2};
    write_bbox(blob, 0, 0, 20, 20);
    write_varuint(blob, 3);
    for (int delta : {0, 0, 2, 5, 3, -3, -5, -2, 20, 0, 0, 20, -20, 0})
        write_varint(blob, delta);
    auto decoder = make_decoder();
    auto model = decoder.decode_model(blob.data(), blob.size());
    ASSERT_TRUE(model.valid());
    ASSERT_EQ(model.multipolygon.polygons.size(), 1u);
    EXPECT_EQ(model.multipolygon.polygons[0].interior_rings.size(), 1u);
    auto value = decoder.decode_value(blob.data(), blob.size());
    ASSERT_TRUE(value.valid());
    EXPECT_FALSE(value.wkb.empty());
}

TEST(PolygonTopologyContract, LargeEdgeRangesKeepClosingEdgeAndContacts) {
    PointSequence ring;
    for (int i = 0; i < 256; ++i) ring.push_back({i, 0});
    ring.push_back({255, 100});
    ring.push_back({0, 100});
    PolygonTopologyBuilder builder;
    EXPECT_TRUE(builder.build({ring, square(2,2,4,4)}).valid());
    EXPECT_EQ(builder.build({square(-1,25,1,27), ring}).status,
              TopologyStatus::SelfIntersection);
    EXPECT_EQ(builder.build({square(-1,25,0,27), ring}).status,
              TopologyStatus::TouchingRings);
    ring.push_back({128, -1});
    EXPECT_EQ(builder.build({ring}).status, TopologyStatus::SelfIntersection);
}

TEST(QueryGridBboxTest, MultipartPeekIncludesPreciselyDecodedUpperVertex) {
    // A two-vertex polyline. 1/1000 + 9/1000 rounds below 10/1000.
    std::vector<uint8_t> line{3, 2, 1};
    write_bbox(line, 1, 1, 9, 9);
    for (const auto delta : {1, 1, 9, 9}) write_varint(line, delta);
    auto decoder = make_decoder();
    const auto box = decoder.peek_bbox(line.data(), line.size());
    ASSERT_TRUE(box);
    const double end = 10.0 / 1000.0;
    EXPECT_EQ(box->xmax, end);
    EXPECT_EQ(box->ymax, end);
    EXPECT_TRUE(decoder.model_intersects_bbox(line.data(), line.size(), end, end, end, end));
    EXPECT_TRUE(decoder.intersects_with_peek(line.data(), line.size(), end, end, end, end));
    const auto outside = std::nextafter(end, 1.0);
    EXPECT_FALSE(decoder.intersects_with_peek(line.data(), line.size(),
                                             outside, end, outside, end));
}

TEST(QueryGridBboxTest, PeekRejectsOverflowingGridEndpoints) {
    auto decoder = make_decoder();
    for (bool horizontal : {true, false}) {
        std::vector<uint8_t> line{3, 2, 1};
        const auto maximum = std::numeric_limits<uint64_t>::max();
        write_bbox(line, 1, 1, horizontal ? maximum : 0, horizontal ? 0 : maximum);
        EXPECT_FALSE(decoder.peek_bbox(line.data(), line.size()));
    }
}
