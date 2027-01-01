// 文件说明：explorgdb 测试代码。
// 测试职责：验证对应模块的行为、边界条件或兼容性约束。

#include <gtest/gtest.h>
#include "attribute_index_binding.h"
#include "query_engine.h"
#include "point_window.h"
#include "query_cost.h"
#include "attribute_stats.h"
#include "block_filter.h"
#include <random>
#include "fid_intersection.h"
#include <algorithm>
#include <iterator>
#include "catalog_resolver.h"
#include "gdb_catalog.h"
#include <filesystem>
#include <limits>

using namespace explorgdb;
using namespace explorgdb::detail;

TEST(PointWindowTest, EqualWidthCoordinatesRespectEdgesAndRejectOnlyProvenMisses) {
    for (size_t n : {6U, 7U}) {
        std::vector<uint8_t> b(1 + 2 * n, 0x80);
        b[0] = 1;
        b[n] = b[2 * n] = 1;
        const double x = double((uint64_t{1} << (7 * (n - 1))) - 1) / 1000.0 - 400.0;
        EXPECT_FALSE(reject_point_x(b.data(), b.size(), -400, 1000, x, x));
        EXPECT_TRUE(reject_point_x(b.data(), b.size(), -400, 1000, x + 1, x + 2));
        EXPECT_TRUE(reject_point_x(b.data(), b.size(), -400, 1000, x - 2, x - 1));
        for (size_t j = 1; j < b.size(); ++j) {
            b[j] ^= 0x80;
            EXPECT_FALSE(reject_point_x(b.data(), b.size(), -400, 1000, 0, 1));
            b[j] ^= 0x80;
        }
        b.back() = 0;
        EXPECT_FALSE(reject_point_x(b.data(), b.size(), -400, 1000, 0, 1));
    }
}

namespace {
FieldDescriptor field(std::string name, FieldType type) {
    FieldDescriptor descriptor;
    descriptor.name = std::move(name);
    descriptor.type = type;
    return descriptor;
}

IndexEntry index_entry(std::string name, std::string column) {
    IndexEntry entry;
    entry.name = std::move(name);
    entry.column_name = std::move(column);
    return entry;
}
} // namespace

TEST(AttributeIndexBindingTest, BindsUniqueDirectFieldCaseInsensitively) {
    const std::vector<FieldDescriptor> fields{
        field("Value", FieldType::Int32), field("Name", FieldType::String)};
    const std::vector<IndexEntry> metadata{
        index_entry("VALUE_IDX", "value"), index_entry("name_idx", "NAME")};
    FieldType type = FieldType::Int32;
    size_t position = 99;
    // Index names select an exact .atx file name; column binding is
    // case-insensitive like the surrounding reader.
    EXPECT_EQ(resolve_direct_index_field(metadata, "VALUE_IDX", fields, type, position),
              DirectIndexBinding::Bound);
    EXPECT_EQ(type, FieldType::Int32);
    EXPECT_EQ(position, 0U);
    EXPECT_EQ(resolve_direct_index_field(metadata, "value_idx", fields, type, position),
              DirectIndexBinding::Missing);
}

TEST(AttributeIndexBindingTest, DuplicateNameAcrossDifferentFieldsIsAmbiguous) {
    const std::vector<FieldDescriptor> fields{
        field("A", FieldType::Int32), field("B", FieldType::String)};
    const std::vector<IndexEntry> metadata{
        index_entry("dup_idx", "A"), index_entry("dup_idx", "B")};
    FieldType type = FieldType::Int32;
    size_t position = 0;
    EXPECT_EQ(resolve_direct_index_field(metadata, "dup_idx", fields, type, position),
              DirectIndexBinding::Ambiguous);

    // Identical duplicate declarations bind the same field and stay usable.
    const std::vector<IndexEntry> same{
        index_entry("dup_idx", "A"), index_entry("dup_idx", "a")};
    EXPECT_EQ(resolve_direct_index_field(same, "dup_idx", fields, type, position),
              DirectIndexBinding::Bound);
    EXPECT_EQ(type, FieldType::Int32);
    EXPECT_EQ(position, 0U);
}

TEST(AttributeIndexBindingTest, MissingNameUnknownColumnAndFunctionalAreNotBound) {
    const std::vector<FieldDescriptor> fields{field("A", FieldType::Int32)};
    FieldType type = FieldType::Int32;
    size_t position = 0;
    EXPECT_EQ(resolve_direct_index_field({}, "idx", fields, type, position),
              DirectIndexBinding::Missing);
    EXPECT_EQ(resolve_direct_index_field(
                  {index_entry("other", "A")}, "idx", fields, type, position),
              DirectIndexBinding::Missing);
    EXPECT_EQ(resolve_direct_index_field(
                  {index_entry("idx", "UNKNOWN")}, "idx", fields, type, position),
              DirectIndexBinding::Missing);
    EXPECT_EQ(resolve_direct_index_field(
                  {index_entry("idx", "UPPER(A)")}, "idx", fields, type, position),
              DirectIndexBinding::Missing);
}

/**
 * 测试方法：验证测试套件和测试名称所表达的功能、边界或失败语义。
 * 输入与前置条件：由测试体构造；无显式方法参数。
 * 预期结果：断言全部通过；测试方法无返回值。
 */
TEST(QueryEngineTest, SequentialScanRequestIsDefault) {
    QueryRequest request;
    EXPECT_EQ(request.kind, QueryKind::SequentialScan);
    EXPECT_EQ(request.attr_op, AttrOp::Eq);
}

/**
 * 测试方法：验证测试套件和测试名称所表达的功能、边界或失败语义。
 * 输入与前置条件：由测试体构造；无显式方法参数。
 * 预期结果：断言全部通过；测试方法无返回值。
 */
TEST(QueryEngineTest, WhereClauseRequestCarriesText) {
    QueryRequest request;
    request.kind = QueryKind::WhereClause;
    request.where_clause = "value >= 3 AND name = 'abc'";
    EXPECT_EQ(request.kind, QueryKind::WhereClause);
    EXPECT_EQ(request.where_clause, "value >= 3 AND name = 'abc'");
}

/**
 * 测试方法：验证测试套件和测试名称所表达的功能、边界或失败语义。
 * 输入与前置条件：由测试体构造；无显式方法参数。
 * 预期结果：断言全部通过；测试方法无返回值。
 */
TEST(QueryEngineTest, MissingSpatialIndexFallsBack) {
    EXPECT_TRUE(QueryEngine::should_fallback_spatial_index(false, false));
}

/**
 * 测试方法：验证测试套件和测试名称所表达的功能、边界或失败语义。
 * 输入与前置条件：由测试体构造；无显式方法参数。
 * 预期结果：断言全部通过；测试方法无返回值。
 */
TEST(QueryEngineTest, UnparseableSpatialIndexFallsBack) {
    EXPECT_TRUE(QueryEngine::should_fallback_spatial_index(true, false));
}

/**
 * 测试方法：验证测试套件和测试名称所表达的功能、边界或失败语义。
 * 输入与前置条件：由测试体构造；无显式方法参数。
 * 预期结果：断言全部通过；测试方法无返回值。
 */
TEST(QueryEngineTest, ValidSpatialIndexDoesNotFallbackEvenForEmptyQuery) {
    EXPECT_FALSE(QueryEngine::should_fallback_spatial_index(true, true));
}

TEST(QueryEngineTest, SpatialWhereAtxPolicyKeepsExactResults) {
    auto root = std::filesystem::absolute(__FILE__).parent_path();
    for (int i = 0; i < 4; ++i) root = root.parent_path();
    const auto path = root / "test_data/gdb/acceptance_metadata.gdb";
    GdbCatalog catalog;
    ASSERT_TRUE(catalog.scan(path.string()));
    CatalogResolver resolver(catalog);
    ASSERT_TRUE(resolver.load());
    const auto roads = resolver.resolve("roads");
    ASSERT_TRUE(roads.has_value());
    QueryEngine engine(catalog, *roads);
    ASSERT_TRUE(engine.open());
    QueryRequest query;
    query.kind = QueryKind::SpatialWhere;
    query.xmin = -180;
    query.ymin = -90;
    query.xmax = 180;
    query.ymax = 90;
    for (const char* clause : {"road_id >= 2", "status = 'OPEN'", "road_id = 9999"}) {
        query.where_clause = clause;
        query.atx_policy = AtxPolicy::RecheckOnly;
        const auto reference = engine.query(query);
        ASSERT_EQ(reference.status, QueryStatus::Ok);
        ASSERT_FALSE(reference.combined_metrics.used_attribute_index);
        ASSERT_EQ(reference.combined_metrics.atx_trace.decision, AtxDecision::RequestedSkip);
        query.atx_policy = AtxPolicy::PreferIndex;
        const auto indexed = engine.query(query);
        ASSERT_EQ(indexed.status, QueryStatus::Ok);
        EXPECT_TRUE(indexed.combined_metrics.used_attribute_index);
        EXPECT_EQ(indexed.matched_fids, reference.matched_fids);
        query.atx_policy = AtxPolicy::Cost;
        query.atx_estimate = {0, 1, 0};
        const auto cheap = engine.query(query);
        ASSERT_EQ(cheap.status, QueryStatus::Ok);
        EXPECT_EQ(cheap.combined_metrics.atx_trace.decision, AtxDecision::CostProbe);
        EXPECT_TRUE(cheap.combined_metrics.used_attribute_index);
        EXPECT_EQ(cheap.matched_fids, reference.matched_fids);
        query.atx_estimate = {double(reference.combined_metrics.atx_trace.input_rows), 1, 0};
        const auto tie = engine.query(query);
        ASSERT_EQ(tie.status, QueryStatus::Ok);
        EXPECT_EQ(tie.combined_metrics.atx_trace.decision, AtxDecision::CostSkip);
        EXPECT_FALSE(tie.combined_metrics.used_attribute_index);
        EXPECT_EQ(tie.matched_fids, reference.matched_fids);
        EXPECT_NE(explain_spatial_where(tie).find("cost_skip"), std::string::npos);
        EXPECT_NE(explain_spatial_where(tie).find("cost_source=caller"), std::string::npos);
        query.atx_estimate.index_and_merge_us = std::numeric_limits<double>::infinity();
        const auto invalid = engine.query(query);
        ASSERT_EQ(invalid.status, QueryStatus::Ok);
        EXPECT_EQ(invalid.combined_metrics.atx_trace.decision, AtxDecision::InvalidEstimate);
        EXPECT_EQ(invalid.matched_fids, reference.matched_fids);
    }
}

TEST(QueryEngineTest, PointDensityIsOnlyAPlanningHint) {
    SpatialEstimate e;
    EXPECT_EQ(e.planning_ratio(0.7), 0.7);
    e.samples = 4096;
    e.ratio = 0.8;
    EXPECT_EQ(e.planning_ratio(0.1), 0.8);
    e.ratio = 0.05;
    EXPECT_EQ(e.planning_ratio(0.7), 0.7);
    e.index_warm = true;
    EXPECT_EQ(e.planning_ratio(0.7), 0.05);
    e.ratio = 0.28;
    EXPECT_EQ(e.planning_ratio(0.29), 0.29);
}

TEST(QueryEngineTest, SmallTablesKeepSpatialPlansWithoutSampling) {
    auto root = std::filesystem::absolute(__FILE__).parent_path();
    for (int i = 0; i < 4; ++i) root = root.parent_path();
    GdbCatalog catalog;
    ASSERT_TRUE(catalog.scan((root / "test_data/gdb/acceptance_metadata.gdb").string()));
    CatalogResolver resolver(catalog);
    ASSERT_TRUE(resolver.load());
    const auto layer = resolver.resolve("root_points");
    ASSERT_TRUE(layer.has_value());
    QueryEngine engine(catalog, *layer);
    ASSERT_TRUE(engine.open());
    for (const auto kind : {QueryKind::SpatialBbox, QueryKind::SpatialWhere}) {
        QueryRequest q;
        q.kind = kind;
        q.xmin = -180;
        q.ymin = -90;
        q.xmax = 180;
        q.ymax = 90;
        q.where_clause = "point_id >= 2";
        const auto base = engine.query(q);
        ASSERT_EQ(base.status, QueryStatus::Ok);
        q.sample_point_density = true;
        const auto r = engine.query(q);
        ASSERT_EQ(r.status, QueryStatus::Ok);
        EXPECT_EQ(r.spatial_metrics.point_estimate.samples, 0u);
        EXPECT_EQ(r.execution_path, base.execution_path);
        EXPECT_EQ(r.matched_fids, base.matched_fids);
    }
}

TEST(QueryEngineTest, AdaptiveAtxLearnsOnlySuccessfulRequests) {
    auto root = std::filesystem::absolute(__FILE__).parent_path();
    for (int i = 0; i < 4; ++i) root = root.parent_path();
    GdbCatalog catalog;
    ASSERT_TRUE(catalog.scan((root / "test_data/gdb/acceptance_metadata.gdb").string()));
    CatalogResolver resolver(catalog);
    ASSERT_TRUE(resolver.load());
    const auto roads = resolver.resolve("roads");
    ASSERT_TRUE(roads.has_value());
    QueryEngine engine(catalog, *roads);
    ASSERT_TRUE(engine.open());
    QueryRequest q;
    q.kind = QueryKind::SpatialWhere;
    q.xmin = -180;
    q.ymin = -90;
    q.xmax = 180;
    q.ymax = 90;
    q.where_clause = "road_id >= 2";
    q.limit = 1;
    q.offset = 1;
    const auto baseline = engine.query(q);
    ASSERT_EQ(baseline.status, QueryStatus::Ok);
    ASSERT_EQ(baseline.matched_fids.size(), 1u);
    q.atx_policy = AtxPolicy::Adaptive;
    q.cancel_requested = [] { return true; };
    ASSERT_EQ(engine.query(q).status, QueryStatus::Cancelled);
    q.cancel_requested = {};
    for (size_t i = 0; i < 34; ++i) {
        const auto r = engine.query(q);
        ASSERT_EQ(r.status, QueryStatus::Ok);
        EXPECT_EQ(r.matched_fids, baseline.matched_fids);
        const auto& t = r.combined_metrics.atx_trace;
        EXPECT_EQ(t.prior_samples, i);
        EXPECT_EQ(t.sampling, i < 4 || i == 32);
        if (i >= 4) {
            EXPECT_TRUE(t.direct_us >= 0 && t.indexed_us >= 0);
            EXPECT_EQ(t.estimated_candidate_ratio, 4.0 / 5.0);
            EXPECT_EQ(r.combined_metrics.used_attribute_index,
                      i == 32 ? t.indexed_us >= t.direct_us : t.indexed_us < t.direct_us);
        }
    }
    q.xmax = 179;
    EXPECT_EQ(engine.query(q).combined_metrics.atx_trace.prior_samples, 0u);
    q.xmax = 180;
    q.where_clause = "road_id = 9999";
    for (size_t i = 0; i < 5; ++i) {
        const auto r = engine.query(q);
        ASSERT_EQ(r.status, QueryStatus::Ok);
        EXPECT_TRUE(r.matched_fids.empty());
        EXPECT_EQ(r.combined_metrics.atx_trace.prior_samples, i);
        if (i == 4) EXPECT_EQ(r.combined_metrics.atx_trace.estimated_candidate_ratio, 0.0);
    }
    ASSERT_TRUE(engine.open());
    EXPECT_EQ(engine.query(q).combined_metrics.atx_trace.prior_samples, 0u);
}

TEST(QueryEngineTest, AutoOrderRechecksCandidatesAndResetsOnOpen) {
    auto root = std::filesystem::absolute(__FILE__).parent_path();
    for (int i = 0; i < 4; ++i) root = root.parent_path();
    GdbCatalog catalog;
    ASSERT_TRUE(catalog.scan((root / "test_data/gdb/acceptance_metadata.gdb").string()));
    CatalogResolver resolver(catalog);
    ASSERT_TRUE(resolver.load());
    const auto roads = resolver.resolve("roads");
    ASSERT_TRUE(roads.has_value());
    QueryEngine engine(catalog, *roads);
    ASSERT_TRUE(engine.open());
    QueryRequest q;
    q.kind = QueryKind::SpatialWhere;
    q.xmin = -180;
    q.ymin = -90;
    q.xmax = 180;
    q.ymax = 90;
    for (const char* clause : {"road_id >= 2", "status = 'OPEN'", "road_id = 9999",
                               "road_id = 2 OR road_id = 3"}) {
        q.where_clause = clause;
        q.atx_policy = AtxPolicy::RecheckOnly;
        const auto expected = engine.query(q);
        ASSERT_EQ(expected.status, QueryStatus::Ok);
        q.atx_policy = AtxPolicy::AttributeFirst;
        const auto r = engine.query(q);
        ASSERT_EQ(r.status, QueryStatus::Ok);
        EXPECT_EQ(r.matched_fids, expected.matched_fids);
        const bool eligible = q.where_clause.find(" OR ") == std::string::npos;
        EXPECT_EQ(r.combined_metrics.used_attribute_index, eligible);
        auto bounded = q;
        bounded.limit = 1;
        auto cursor = engine.open_forward_cursor(bounded);
        if (eligible) EXPECT_EQ(cursor.query_result().execution_path, "spatial-where:atx-page");
        QueryFeature row;
        ASSERT_EQ(cursor.next(row), !expected.matched_fids.empty());
        if (!expected.matched_fids.empty()) EXPECT_EQ(row.fid, expected.matched_fids.front());
        EXPECT_FALSE(cursor.next(row));
        EXPECT_TRUE(cursor.error().empty());
        EXPECT_EQ(r.combined_metrics.atx_trace.decision == AtxDecision::AttributeFirst, eligible);
    }
    q.atx_policy = AtxPolicy::AutoOrder;
    q.where_clause = "road_id >= 2";
    q.limit = 1;
    q.offset = 1;
    const auto first = engine.query(q);
    ASSERT_EQ(first.status, QueryStatus::Ok);
    ASSERT_TRUE(first.combined_metrics.used_attribute_index);
    const auto dense = engine.query(q);
    ASSERT_EQ(dense.status, QueryStatus::Ok);
    EXPECT_EQ(dense.matched_fids, first.matched_fids);
    EXPECT_EQ(dense.combined_metrics.atx_trace.decision, AtxDecision::DenseSkip);
    q.where_clause = "road_id = 9999";
    q.cancel_requested = [] { return true; };
    const auto cancelled = engine.query(q);
    EXPECT_EQ(cancelled.status, QueryStatus::Cancelled);
    EXPECT_FALSE(cancelled.combined_metrics.used_attribute_index);
    EXPECT_EQ(cancelled.combined_metrics.attribute_tested, 0u);
    q.cancel_requested = {};
    const auto cold = engine.query(q);
    ASSERT_EQ(cold.status, QueryStatus::Ok);
    EXPECT_NE(cold.combined_metrics.atx_trace.decision, AtxDecision::AttributeFirst);
    q.xmin = -179;
    const auto empty = engine.query(q);
    ASSERT_EQ(empty.status, QueryStatus::Ok);
    EXPECT_EQ(empty.combined_metrics.atx_trace.decision, AtxDecision::AttributeFirst);
    EXPECT_TRUE(empty.combined_metrics.used_attribute_index);
    EXPECT_EQ(empty.combined_metrics.order_plan.reason, OrderReason::AttributeCheaper);
    EXPECT_EQ(empty.combined_metrics.order_plan.attribute_rows, 0u);
    EXPECT_NE(explain_spatial_where(empty).find("planned_first=atx"), std::string::npos);
    EXPECT_TRUE(empty.matched_fids.empty());
    {
        auto page = engine.open_forward_cursor(q);
        EXPECT_EQ(page.query_result().execution_path, "spatial-where:atx-page");
        EXPECT_EQ(page.query_result().combined_metrics.order_plan.reason, OrderReason::AttributeCheaper);
        EXPECT_TRUE(page.query_result().matched_fids.empty());
    }
    ASSERT_TRUE(engine.open());
    EXPECT_NE(engine.query(q).combined_metrics.atx_trace.decision, AtxDecision::AttributeFirst);

    const auto points = resolver.resolve("root_points");
    ASSERT_TRUE(points.has_value());
    QueryEngine unindexed(catalog, *points);
    ASSERT_TRUE(unindexed.open());
    q.atx_policy = AtxPolicy::AttributeFirst;
    q.xmin = -180;
    q.offset = q.limit = 0;
    q.where_clause = "point_id >= 2";
    const auto fallback = unindexed.query(q);
    ASSERT_EQ(fallback.status, QueryStatus::Ok);
    EXPECT_FALSE(fallback.combined_metrics.used_attribute_index);
    EXPECT_EQ(fallback.matched_fids.size(), 2u);
}

TEST(QueryEngineTest, IntersectionReusesInputAndPreservesFullWidthIds) {
    const auto verify = [](FidList a, FidList b, const std::string& method) {
        FidList expected;
        std::set_intersection(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(expected));
        const auto* storage = a.size() > b.size() ? b.data() : a.data();
        const std::string used = intersect_unique_fids(a, b);
        EXPECT_EQ(used, method);
        EXPECT_EQ(a, expected);
        if (!a.empty()) EXPECT_EQ(a.data(), storage);
    };
    const auto max = std::numeric_limits<RowSlot>::max();
    verify({}, {1, 2}, "empty");
    verify({1, 2}, {3, 4}, "empty");
    verify({max - 4, max - 2, max}, {max - 2, max - 1, max}, "range");
    verify({1, 3, 4, 5, 7}, {3, 4, 5}, "range");
    verify({1, 3, max}, {3, 6, max}, "merge");
    FidList a, b;
    for (RowSlot i = 0; i < 70000; ++i) {
        if (i % 2 == 0) a.push_back(max - 69999 + i);
        if (i % 3 == 0) b.push_back(max - 69999 + i);
    }
    verify(a, b, "bitmap");
    verify(a, {max - 69999, max - 32769, max - 1}, "gallop");
    for (auto& id : a) id = (id - (max - 69999)) << 32;
    for (auto& id : b) id = (id - (max - 69999)) << 32;
    verify(b, a, "merge");
}

TEST(BlockFilter, VisitsAllLaneCombinationsInOrderAndStopsImmediately) {
    const GdbBbox q{-2, -1, 2, 1};
    const GdbBbox touch[] = {{-3,-2,-2,-1}, {2,1,3,2}, {0,-1,0,-1}, {-2,0,-2,0}};
    const GdbBbox miss[] = {{-4,0,-3,0}, {3,0,4,0}, {0,-3,0,-2}, {0,2,0,3}};
    for (unsigned mask = 0; mask < 16; ++mask) {
        std::vector<GdbBbox> boxes;
        std::vector<size_t> expected;
        for (size_t i = 0; i < 11; ++i) {
            const bool hit = mask & (1u << (i % 4));
            boxes.push_back(hit ? touch[i % 4] : miss[i % 4]);
            if (hit) expected.push_back(i);
            for (size_t limit = 1; limit <= expected.size() + 1; ++limit) {
                std::vector<size_t> seen;
                const bool complete = visit_blocks(boxes, q, [&](size_t index) {
                    seen.push_back(index);
                    return seen.size() < limit;
                });
                EXPECT_EQ(complete, expected.size() < limit);
                EXPECT_EQ(seen, std::vector<size_t>(expected.begin(),
                          expected.begin() + std::min(limit, expected.size())));
            }
        }
    }
}

TEST(BlockFilter, MatchesScalarAcrossRandomWindowsAndTails) {
    std::mt19937 rng(12345);
    const auto box = [&]() {
        const double x = int(rng() % 1000) - 500;
        const double y = int(rng() % 1000) - 500;
        return GdbBbox{x, y, x + rng() % 300, y + rng() % 300};
    };
    std::vector<GdbBbox> boxes;
    for (size_t count = 0; count <= 129; ++count) {
        for (int n = 0; n < 100; ++n) {
            const auto q = box();
            std::vector<size_t> expected, seen;
            for (size_t i = 0; i < boxes.size(); ++i) {
                const auto& b = boxes[i];
                if (b.xmin <= q.xmax && b.xmax >= q.xmin &&
                    b.ymin <= q.ymax && b.ymax >= q.ymin) expected.push_back(i);
            }
            EXPECT_TRUE(visit_blocks(boxes, q, [&](size_t i) {
                seen.push_back(i);
                return true;
            }));
            EXPECT_EQ(seen, expected);
        }
        boxes.push_back(box());
    }
}

TEST(QueryEngineTest, MappedRangesRespectGapsBoundsAndCallbackStop) {
    auto root = std::filesystem::absolute(__FILE__).parent_path();
    for (int i = 0; i < 4; ++i) root = root.parent_path();
    GdbCatalog catalog;
    ASSERT_TRUE(catalog.scan((root / "test_data/gdb/acceptance_metadata.gdb").string()));
    CatalogResolver resolver(catalog);
    ASSERT_TRUE(resolver.load());
    const auto roads = resolver.resolve("roads");
    ASSERT_TRUE(roads.has_value());
    GdbTableParser table(roads->table_path);
    ASSERT_TRUE(table.open() && table.load_tablx(roads->tablx_path));
    const auto end = table.feature_count();
    ASSERT_TRUE(end >= 3);
    std::vector<RowSlot> seen;
    const auto visit = [&](RowSlot fid, const FieldRef* fields, int n) {
        EXPECT_EQ(static_cast<size_t>(n), table.fields().size());
        EXPECT_TRUE(fields != nullptr);
        seen.push_back(fid);
        return true;
    };
    const auto count = table.try_scan_mapped_ranges({{0, 1}, {end - 1, end}}, visit);
    if (!count) {
        EXPECT_TRUE(seen.empty());
        GTEST_SKIP() << "Table has no dense linear mapping";
    }
    EXPECT_EQ(*count, 2u);
    EXPECT_EQ(seen, (std::vector<RowSlot>{0, end - 1}));
    seen.clear();
    EXPECT_EQ(table.try_scan_mapped_ranges({{0, 1}, {1, end + 1}}, visit), 0u);
    EXPECT_EQ(table.try_scan_mapped_ranges({{0, 2}, {1, end}}, visit), 0u);
    EXPECT_EQ(table.try_scan_mapped_ranges({{2, 1}}, visit), 0u);
    EXPECT_TRUE(seen.empty());
    const auto stopped = table.try_scan_mapped_ranges({{0, end}},
        [&](RowSlot fid, const FieldRef*, int) {
            seen.push_back(fid);
            return fid != 1;
        });
    EXPECT_EQ(stopped, 1u);
    EXPECT_EQ(seen, (std::vector<RowSlot>{0, 1}));
}

TEST(QueryEngineTest, WideCandidateProjectionMatchesFullFieldBytes) {
    auto root = std::filesystem::absolute(__FILE__).parent_path();
    for (int i = 0; i < 4; ++i) root = root.parent_path();
    const auto stem = (root / "test_data/benchmark/wide_50_gdal.gdb/a00000009").string();
    GdbTableParser table(stem + ".gdbtable");
    ASSERT_TRUE(table.open() && table.load_tablx(stem + ".gdbtablx"));
    const size_t width = table.fields().size();
    ASSERT_TRUE(width > 16);
    const std::vector<RowSlot> slots{9, 0, 2, 2, 10, 99};
    for (size_t start = 0; start < 9; ++start) {
        std::vector<size_t> selected;
        for (size_t i = start; i < width; i += 9) selected.push_back(i);
        std::vector<std::string> values;
        const auto collect = [&](RowSlot fid, const FieldRef* fields, int count) {
            EXPECT_EQ(static_cast<size_t>(count), width);
            for (size_t i : selected) {
                const auto& f = fields[i];
                std::string value = std::to_string(fid) + "/" + std::to_string(int(f.type)) +
                    "/" + std::to_string(f.implicit_value) + (f.is_null ? "/null/" : "/value/");
                if (f.byte_len) value.append(reinterpret_cast<const char*>(f.data), f.byte_len);
                values.push_back(std::move(value));
            }
            return true;
        };
        ASSERT_EQ(table.scan_field_candidates(slots, collect), slots.size());
        const auto expected = std::move(values);
        values.clear();
        ASSERT_EQ(table.scan_projected_candidates(slots, selected, collect), slots.size());
        EXPECT_EQ(values, expected);
    }
    size_t calls = 0;
    const auto stop = [&](RowSlot, const FieldRef*, int) { ++calls; return false; };
    EXPECT_EQ(table.scan_projected_candidates(slots, {width}, stop), 0u);
    EXPECT_EQ(calls, 0u);
    EXPECT_EQ(table.scan_projected_candidates(slots, {width - 1}, stop), 0u);
    EXPECT_EQ(calls, 1u);
}

TEST(BlockFilter, SparseMaskKeepsBoundariesAndLimitsFragmentation) {
    const GdbBbox block{0, 0, 64, 8};
    const GdbBbox partial{0, 0, 63, 8};
    const uint64_t ends = (uint64_t{1} << 63) | 1;
    size_t budget = 2;
    std::vector<size_t> slots;
    const auto append = [&](size_t begin, size_t end) {
        EXPECT_EQ(end, begin + 1);
        slots.push_back(begin);
    };
    // An empty mask cannot suppress exact geometry errors at a window edge.
    EXPECT_FALSE(append_sparse_block(block, partial, 0, 64, 128, budget, append));
    EXPECT_FALSE(append_sparse_block(block, block, 7, 64, 128, budget, append));
    EXPECT_EQ(budget, 2u);
    EXPECT_TRUE(slots.empty());
    EXPECT_TRUE(append_sparse_block(block, block, ends, 64, 128, budget, append));
    EXPECT_EQ(slots, (std::vector<size_t>{64, 127}));
    EXPECT_EQ(budget, 0u);
    EXPECT_FALSE(append_sparse_block(block, block, 1, 128, 192, budget, append));
    EXPECT_TRUE(append_sparse_block(block, block, 0, 128, 192, budget, append));
    EXPECT_EQ(slots.size(), 2u);
}

TEST(BlockFilter, SparseMaskTrimsTailAndRejectsDenseBlocks) {
    const GdbBbox box{-5, -5, 5, 5};
    size_t budget = 64;
    std::vector<size_t> slots;
    const auto append = [&](size_t first, size_t) { slots.push_back(first); };
    EXPECT_FALSE(append_sparse_block(box, box, 0x1ff, 0, 64, budget, append));
    EXPECT_EQ(budget, 64u);
    EXPECT_TRUE(slots.empty());
    EXPECT_TRUE(append_sparse_block(box, box, 0xff80, 64, 72, budget, append));
    EXPECT_EQ(slots, (std::vector<size_t>{71}));
    EXPECT_EQ(budget, 63u);
}

TEST(QueryCost, OrderUsesValidatedCountsAndConservativeTies) {
    const auto automatic = AtxPolicy::AutoOrder;
    EXPECT_EQ(plan_candidate_order(automatic, 1000, 1, false, std::nullopt).reason,
              OrderReason::NoHistory);
    EXPECT_EQ(plan_candidate_order(automatic, 1000, 0.03, false, 10).reason,
              OrderReason::SpatialCheaper);
    const auto rare = plan_candidate_order(automatic, 1000, 0.04, false, 10);
    EXPECT_TRUE(rare.attribute_first());
    EXPECT_EQ(rare.attribute_work_rows, 30.0);
    EXPECT_EQ(rare.spatial_rows, 40.0);
    EXPECT_EQ(plan_candidate_order(automatic, 1000, 1, false, 21).reason,
              OrderReason::AttributeDensity);
    EXPECT_EQ(plan_candidate_order(automatic, 10000000, 0.9, false, 100000).reason,
              OrderReason::CandidateCap);
    EXPECT_TRUE(plan_candidate_order(automatic, 10000000, 0.9, true, 100000).attribute_first());
    EXPECT_FALSE(plan_candidate_order(automatic, 10000000, 0.89, true, 100000).attribute_first());
    EXPECT_EQ(plan_candidate_order(automatic, 1, 1, false, 2).reason, OrderReason::InvalidEstimate);
    EXPECT_EQ(plan_candidate_order(automatic, 0, 1, false, 0).reason, OrderReason::InvalidEstimate);
    EXPECT_EQ(plan_candidate_order(automatic, 100, std::numeric_limits<double>::quiet_NaN(),
                                   false, 0).reason, OrderReason::InvalidEstimate);
}

TEST(QueryCost, RecheckHandlesOverflowAndIndexAvailability) {
    const CandidateOrderPlan order;
    RecheckContext ctx{10, 1000, true, order, false, false};
    const auto unused = [](bool) { ADD_FAILURE(); return AtxTrace{}; };
    const auto cost = [&](AtxEstimate e) {
        return plan_recheck(AtxPolicy::Cost, e, ctx, unused);
    };
    const auto tie = cost({5, 1, 5});
    EXPECT_FALSE(tie.probe);
    EXPECT_EQ(tie.trace.decision, AtxDecision::CostSkip);
    EXPECT_TRUE(cost({4, 1, 5}).probe);
    const auto overflow = cost({0, std::numeric_limits<double>::max(), 1});
    EXPECT_EQ(overflow.trace.decision, AtxDecision::InvalidEstimate);
    EXPECT_FALSE(overflow.probe);
    EXPECT_EQ(overflow.trace.direct_us, -1);
    EXPECT_FALSE(cost({0, 1, 11}).probe);
    ctx.rows = 500;
    EXPECT_TRUE(cost({-1, 1, 0}).probe);
    ctx.available = false;
    const auto missing = plan_recheck(AtxPolicy::Adaptive, {}, ctx, unused);
    EXPECT_FALSE(missing.probe);
    EXPECT_EQ(missing.trace.decision, AtxDecision::Unavailable);
    ctx.available = true;
    ctx.early_read_failed = true;
    EXPECT_FALSE(plan_recheck(AtxPolicy::PreferIndex, {}, ctx, unused).probe);
}

TEST(AttributeStats, IntegerLiteralsAndBoundedListsOnly) {
    const std::vector<FieldDescriptor> fields{field("v", FieldType::Int32)};
    const auto list = compile_where("v IN (7, 3, 7, -1)", fields).integer_predicate();
    ASSERT_TRUE(list.has_value());
    EXPECT_EQ(list->op, AttrOp::Eq);
    EXPECT_EQ(list->literals, (std::vector<int64_t>{-1, 3, 7}));
    for (const auto* text : {"v < 1.5", "v = 1 OR v = 2", "v = 9223372036854775808"})
        EXPECT_FALSE(compile_where(text, fields).integer_predicate());
    std::string long_list = "v IN (0";
    for (int i = 1; i <= 256; ++i) long_list += ",1";
    EXPECT_FALSE(compile_where(long_list + ")", fields).integer_predicate());
}

TEST(AttributeStats, RankCountsMatchDirectScanAcrossTiesHotValuesAndNulls) {
    std::vector<int64_t> values(400, -9);
    for (int i = 0; i < 4000; ++i) values.push_back(i / 7);
    values.push_back(std::numeric_limits<int64_t>::min());
    values.push_back(std::numeric_limits<int64_t>::max());
    const IntegerStats stats(0, 5000, 5000, values);
    EXPECT_EQ(stats.frequent.size(), 1u);
    EXPECT_EQ(stats.ndv, 575.0);
    for (int64_t key = -10; key < 580; ++key) {
        const size_t eq = std::count(values.begin(), values.end(), key);
        const size_t lt = std::count_if(values.begin(), values.end(),
                                        [key](int64_t x) { return x < key; });
        EXPECT_EQ(stats.matches(AttrOp::Eq, key), eq);
        EXPECT_EQ(stats.matches(AttrOp::Ne, key), values.size() - eq);
        EXPECT_EQ(stats.matches(AttrOp::Lt, key), lt);
        EXPECT_EQ(stats.matches(AttrOp::Le, key), lt + eq);
        EXPECT_EQ(stats.matches(AttrOp::Gt, key), values.size() - lt - eq);
        EXPECT_EQ(stats.matches(AttrOp::Ge, key), values.size() - lt);
    }
    EXPECT_EQ(stats.matches(AttrOp::Ge, std::numeric_limits<int64_t>::max()), 1u);
    const IntegerStats empty(1, 10000, 8192, {});
    EXPECT_EQ(empty.matches(AttrOp::Ne, 0), 0u);
    EXPECT_EQ(empty.ndv, 0.0);
}

TEST(AttributeStats, MissesDoNotProveZeroAndValidatedCardinalityWins) {
    AttributeEstimate stats;
    stats.samples = 8192;
    const auto plan = [&](std::optional<size_t> prior) {
        return plan_candidate_order(AtxPolicy::AutoOrder, 1000000, 1, false, prior, stats);
    };
    const auto miss = plan(std::nullopt);
    EXPECT_TRUE(miss.from_sample);
    EXPECT_TRUE(miss.attribute_rows > 0);
    EXPECT_TRUE(miss.attribute_first());
    EXPECT_FALSE(plan(0).from_sample);
    EXPECT_EQ(plan(0).attribute_rows, 0u);
    EXPECT_FALSE(plan(800000).attribute_first());
    stats.estimated_rows = 900000;
    EXPECT_FALSE(plan(std::nullopt).attribute_first());
    EXPECT_TRUE(plan(10).attribute_first());
    stats.estimated_rows = std::numeric_limits<double>::quiet_NaN();
    EXPECT_EQ(plan(std::nullopt).reason, OrderReason::NoHistory);
}

TEST(AttributeStats, SmallTableCacheIsOptionalAndClearedOnOpen) {
    auto root = std::filesystem::absolute(__FILE__).parent_path();
    for (int i = 0; i < 4; ++i) root = root.parent_path();
    GdbCatalog catalog;
    ASSERT_TRUE(catalog.scan((root / "test_data/gdb/acceptance_metadata.gdb").string()));
    CatalogResolver resolver(catalog);
    ASSERT_TRUE(resolver.load());
    const auto roads = resolver.resolve("roads");
    ASSERT_TRUE(roads.has_value());
    QueryEngine engine(catalog, *roads);
    ASSERT_TRUE(engine.open());
    QueryRequest q;
    q.kind = QueryKind::SpatialWhere;
    q.xmin = -180; q.ymin = -90; q.xmax = 180; q.ymax = 90;
    q.where_clause = "road_id >= 2";
    const auto baseline = engine.query(q);
    EXPECT_EQ(baseline.combined_metrics.attribute_estimate.samples, 0u);
    q.sample_attribute_density = true;
    const auto sampled = engine.query(q);
    ASSERT_EQ(sampled.status, QueryStatus::Ok);
    EXPECT_EQ(sampled.matched_fids, baseline.matched_fids);
    // All six active rows contribute, including road 4 with NULL geometry.
    EXPECT_EQ(sampled.combined_metrics.attribute_estimate.samples, 6u);
    EXPECT_EQ(sampled.combined_metrics.attribute_estimate.estimated_rows, 5.0);
    EXPECT_EQ(sampled.matched_fids.size(), 4u);
    const auto snapshot = engine.export_attribute_stats();
    ASSERT_FALSE(snapshot.empty());
    engine.clear_attribute_stats();
    EXPECT_FALSE(engine.import_attribute_stats(snapshot.substr(0, snapshot.size() - 1)));
    EXPECT_TRUE(engine.export_attribute_stats().empty());
    EXPECT_TRUE(engine.import_attribute_stats(snapshot));
    auto edited = snapshot;
    const auto end = edited.rfind('#');
    ASSERT_NE(end, std::string::npos);
    edited[end - 1] = '9';
    EXPECT_FALSE(engine.import_attribute_stats(edited));
    EXPECT_EQ(engine.export_attribute_stats(), snapshot);
    q.where_clause = "road_id IN (1, 2, 2)";
    const auto list = engine.query(q);
    EXPECT_TRUE(list.combined_metrics.attribute_estimate.cache_hit);
    EXPECT_EQ(list.combined_metrics.attribute_estimate.estimated_rows, 2.0);
    ASSERT_TRUE(engine.open());
    EXPECT_FALSE(engine.query(q).combined_metrics.attribute_estimate.cache_hit);
    q.where_clause = "status = 'OPEN'";
    EXPECT_EQ(engine.query(q).combined_metrics.attribute_estimate.samples, 0u);
}

TEST(QueryCost, CalibratedReadWeightPreservesSafetyCaps) {
    auto plan = [](double weight) {
        return plan_candidate_order(AtxPolicy::AutoOrder, 1000000, 0.002, false, 1000, {}, weight);
    };
    EXPECT_FALSE(plan(3).attribute_first());
    EXPECT_TRUE(plan(1).attribute_first());
    EXPECT_EQ(plan(100).read_weight, 16.0);
    EXPECT_EQ(plan(-1).read_weight, 3.0);
    EXPECT_EQ(plan(std::numeric_limits<double>::quiet_NaN()).read_weight, 3.0);
    EXPECT_FALSE(plan_candidate_order(AtxPolicy::AutoOrder, 10000000, 1, false,
                                       100000, {}, 1).attribute_first());
}

TEST(QueryEngineTest, SamplingSkipsDisjointButKeepsInclusiveBoundaries) {
    FieldDescriptor f;
    f.xmin = f.ymin = 10;
    f.xmax = f.ymax = 20;
    QueryRequest q;
    q.xmin = q.ymin = 0;
    q.xmax = q.ymax = 9;
    EXPECT_FALSE(window_may_benefit_from_sampling(&f, q));
    q.xmax = q.ymax = 10;
    EXPECT_TRUE(window_may_benefit_from_sampling(&f, q));
    f.xmin = std::numeric_limits<double>::quiet_NaN();
    EXPECT_TRUE(window_may_benefit_from_sampling(&f, q));
    EXPECT_TRUE(window_may_benefit_from_sampling(nullptr, q));
}

TEST(QueryCost, FusedScanPricesAllRowsWithoutChangingSpatialEstimate) {
    const auto plan = [](size_t candidates, double weight = 3.0) {
        return plan_candidate_order(AtxPolicy::AutoOrder, 100000, 0.01, false,
            candidates, {}, weight, SpatialAccess::FusedScan);
    };
    const auto selective = plan(5300);
    EXPECT_TRUE(selective.attribute_first());
    EXPECT_DOUBLE_EQ(selective.spatial_rows, 1000.0);
    EXPECT_TRUE(plan(12500).attribute_first());
    EXPECT_EQ(plan(12501).reason, OrderReason::AttributeDensity);
    EXPECT_EQ(plan(12500, 8.0).reason, OrderReason::SpatialCheaper);
    EXPECT_EQ(plan(70000).reason, OrderReason::CandidateCap);
}

TEST(QueryCost, ColdPolygonBudgetDoesNotChangeCountsOrOverrideCaps) {
    const auto plan = [](size_t rows, double ratio, bool cold, double weight = 3) {
        return plan_candidate_order(AtxPolicy::AutoOrder, 1000000, ratio,
                                    false, rows, {}, weight, cold ? SpatialAccess::ColdPolygon
                                                                  : SpatialAccess::Candidates);
    };
    EXPECT_FALSE(plan(4000, 0.0025, false).attribute_first());
    const auto cold = plan(4000, 0.0025, true);
    EXPECT_TRUE(cold.attribute_first());
    EXPECT_DOUBLE_EQ(cold.spatial_rows, 2500.0);
    EXPECT_FALSE(plan(4000, 0, true).attribute_first());
    EXPECT_FALSE(plan(4000, 0.0025, true, 5).attribute_first());
    EXPECT_FALSE(plan(11000, 0.0025, true, 1).attribute_first());
    EXPECT_EQ(plan(70000, 0.0025, true).reason, OrderReason::CandidateCap);
}
