// 文件说明：explorgdb 测试代码。
// 测试职责：验证对应模块的行为、边界条件或兼容性约束。

#include <gtest/gtest.h>

#include "query_engine.h"
#include "projected_scan.h"
#include "reader.h"
#include "catalog_resolver.h"
#include "gdb_catalog.h"
#include <filesystem>
#include <algorithm>
#include <stdexcept>
#include "cursor_fids.h"
#include "query_engine_internal.h"

#include <cstdint>
#include <type_traits>
#include <utility>

using namespace explorgdb;

static_assert(!std::is_copy_constructible<FeatureCursor>::value,
              "FeatureCursor must not be copy constructible");
static_assert(!std::is_copy_assignable<FeatureCursor>::value,
              "FeatureCursor must not be copy assignable");
static_assert(std::is_nothrow_move_constructible<FeatureCursor>::value,
              "FeatureCursor move construction must be noexcept");
static_assert(std::is_nothrow_move_assignable<FeatureCursor>::value,
              "FeatureCursor move assignment must be noexcept");
static_assert(!std::is_copy_constructible<QueryEngine>::value,
              "QueryEngine must not be copied while cursors reference it");
static_assert(std::is_nothrow_move_constructible<QueryEngine>::value,
              "QueryEngine move construction must be noexcept");
static_assert(!std::is_move_assignable<QueryEngine>::value,
              "QueryEngine move assignment prevented by reference member");
static_assert(std::is_same<
                  decltype(std::declval<FeatureCursor&>().next(
                      std::declval<QueryFeature&>())),
                  bool>::value,
              "next() must return bool");
static_assert(std::is_same<
                  decltype(std::declval<FeatureCursor&>().move_to(uint32_t{})),
                  bool>::value,
              "move_to() must return bool");
static_assert(std::is_same<
                  decltype(std::declval<const FeatureCursor&>().done()),
                  bool>::value,
              "done() must return bool");

/**
 * 测试方法：验证测试套件和测试名称所表达的功能、边界或失败语义。
 * 输入与前置条件：由测试体构造；无显式方法参数。
 * 预期结果：断言全部通过；测试方法无返回值。
 */
TEST(FeatureCursorApiTest, QueryFeatureDefaultsAreStable) {
    QueryFeature feature;
    EXPECT_EQ(feature.fid, 0U);
    EXPECT_EQ(feature.record.fid, 0U);
    EXPECT_TRUE(feature.record.field_values.empty());
    EXPECT_TRUE(feature.geometry.wkb.empty());
    EXPECT_EQ(feature.geometry.status, GeometryStatus::Valid);
}

TEST(FeatureCursorApiTest, NormalizationPreservesNativeOrderAndWideFids) {
    const RowSlot high = RowSlot{1} << 34;
    std::vector<RowSlot> ids{high, 4, high, 1, 4};
    EXPECT_FALSE(explorgdb::detail::normalize_cursor_fids(ids, false));
    EXPECT_EQ(ids, (std::vector<RowSlot>{high, 4, 1}));
    EXPECT_TRUE(explorgdb::detail::normalize_cursor_fids(ids, true));
    EXPECT_EQ(ids, (std::vector<RowSlot>{1, 4, high}));
    ids.push_back(high);
    EXPECT_TRUE(explorgdb::detail::normalize_cursor_fids(ids, false));
    EXPECT_EQ(ids, (std::vector<RowSlot>{1, 4, high}));
}

TEST(FeatureCursorApiTest, SmallResultWindowReleasesOversizedBackingArray) {
    QueryRequest q;
    q.sort_fids = true;
    q.limit = 3;
    q.offset = 6000;
    QueryResult result;
    for (RowSlot id = 10000; id; --id) result.matched_fids.push_back(id);
    apply_result_window(result, q);
    EXPECT_EQ(result.matched_fids, (std::vector<RowSlot>{6001, 6002, 6003}));
    EXPECT_LT(result.matched_fids.capacity(), 100U);
    q.offset = static_cast<size_t>(-1);
    apply_result_window(result, q);
    EXPECT_TRUE(result.matched_fids.empty());
    EXPECT_EQ(result.matched_fids.capacity(), 0U);
}

namespace {
class ForwardCursorRegression : public ::testing::Test {
protected:
    void SetUp() override {
#ifdef FAST_GDB_SOURCE_DIR
        const auto path = std::filesystem::path(FAST_GDB_SOURCE_DIR) /
            "test_data/benchmark/wide_50_gdal.gdb";
        reader = Reader::open(path.string());
        ASSERT_TRUE(reader);
        auto opened = reader->open_layer("features");
        ASSERT_TRUE(opened);
        layer.emplace(std::move(*opened));
        ASSERT_TRUE(layer);
#else
        GTEST_SKIP();
#endif
    }
    std::optional<Reader> reader;
    std::optional<Layer> layer;
};
} // namespace

TEST_F(ForwardCursorRegression, ThrowInsideBlockDiscardsMatchesAndReleasesLease) {
    for (auto sql : {"OBJECTID >= 1 AND OBJECTID <= 10000", "OBJECTID != 0"}) {
        QueryRequest q;
        q.kind = QueryKind::WhereClause;
        q.where_clause = sql;
        q.limit = 8;
        int calls = 0;
        q.cancel_requested = [&] {
            if (++calls == 8) throw std::runtime_error("cancel callback");
            return false;
        };
        auto cursor = layer->open_forward_cursor(q);
        QueryFeature row;
        row.fid = 999;
        EXPECT_THROW(cursor.next(row), std::runtime_error);
        EXPECT_TRUE(cursor.done());
        EXPECT_EQ(row.fid, 999U);
        EXPECT_NE(cursor.query_result().status, QueryStatus::Ok);
        EXPECT_FALSE(cursor.error().empty());
        EXPECT_FALSE(cursor.next(row));
        EXPECT_FALSE(cursor.move_to(0));
        q.cancel_requested = {};
        auto fresh = layer->open_forward_cursor(q);
        for (RowSlot id = 0; id < 8; ++id) {
            ASSERT_TRUE(fresh.next(row));
            EXPECT_EQ(row.fid, id);
        }
    }
}

TEST_F(ForwardCursorRegression, FinishedPageWinsOverLateCancel) {
    for (auto kind : {QueryKind::SequentialScan, QueryKind::WhereClause,
                      QueryKind::SpatialBbox, QueryKind::SpatialWhere}) {
        QueryRequest q;
        q.kind = kind;
        q.where_clause = "OBJECTID >= 1";
        q.xmin = -180; q.xmax = 180;
        q.ymin = -90; q.ymax = 90;
        q.limit = 1;
        q.include_geometry = false;
        bool cancel = false;
        q.cancel_requested = [&] { return cancel; };
        auto cursor = layer->open_forward_cursor(q);
        QueryFeature row;
        ASSERT_TRUE(cursor.next(row)) << cursor.error();
        cancel = true;
        EXPECT_FALSE(cursor.next(row));
        EXPECT_TRUE(cursor.done());
        EXPECT_TRUE(cursor.error().empty());
        EXPECT_EQ(cursor.query_result().status, QueryStatus::Ok);
    }
}

TEST_F(ForwardCursorRegression, InvalidAndCancelledCursorsAreTerminal) {
    QueryRequest q;
    q.kind = QueryKind::WhereClause;
    q.where_clause = "bad SQL";
    auto invalid = layer->open_forward_cursor(q);
    EXPECT_TRUE(invalid.done());
    EXPECT_EQ(invalid.query_result().status, QueryStatus::InvalidRequest);
    bool cancel = false;
    q.where_clause = "OBJECTID > 1";
    q.cancel_requested = [&] { return cancel; };
    auto cursor = layer->open_forward_cursor(q);
    QueryFeature row;
    ASSERT_TRUE(cursor.next(row));
    cancel = true;
    EXPECT_FALSE(cursor.next(row));
    EXPECT_TRUE(cursor.done());
    EXPECT_EQ(cursor.query_result().status, QueryStatus::Cancelled);
    EXPECT_EQ(cursor.query_result().error, cursor.error());
    EXPECT_FALSE(cursor.next(row));
}

TEST_F(ForwardCursorRegression, LayerDestructionInvalidatesAllCursorModes) {
    for (int mode = 0; mode < 4; ++mode) {
        auto owner = reader->open_layer("features");
        ASSERT_TRUE(owner);
        QueryRequest q;
        if (mode == 1) q.limit = 4;
        if (mode == 3) {
            q.kind = QueryKind::WhereClause;
            q.where_clause = "OBJECTID >= 1";
        }
        auto cursor = mode < 2 ? owner->open_cursor(q) : owner->open_forward_cursor(q);
        QueryFeature row;
        ASSERT_TRUE(cursor.next(row));
        owner.reset();
        EXPECT_TRUE(cursor.done());
        EXPECT_FALSE(cursor.next(row));
        EXPECT_EQ(cursor.query_result().status, QueryStatus::EngineNotOpen);
        EXPECT_FALSE(cursor.move_to(0));
        EXPECT_FALSE(cursor.error().empty());
    }
    auto orphan = reader->open_layer("features")->open_cursor(QueryRequest{});
    EXPECT_FALSE(orphan.move_to(0));
    auto destroy_only = reader->open_layer("features")->open_forward_cursor(QueryRequest{});
    EXPECT_TRUE(destroy_only.done());
}

#ifdef FAST_GDB_SOURCE_DIR
TEST_F(ForwardCursorRegression, EngineMovePreservesLeaseAndReopenInvalidatesOldCursor) {
    GdbCatalog catalog;
    ASSERT_TRUE(catalog.scan((std::filesystem::path(FAST_GDB_SOURCE_DIR) /
        "test_data/benchmark/wide_50_gdal.gdb").string()));
    CatalogResolver resolver(catalog);
    ASSERT_TRUE(resolver.load());
    auto resolved = resolver.resolve("features");
    ASSERT_TRUE(resolved);
    QueryEngine original(catalog, *resolved);
    ASSERT_TRUE(original.open());
    QueryRequest q;
    q.limit = 1;
    auto cursor = original.open_cursor(q);
    QueryEngine moved(std::move(original));
    EXPECT_FALSE(moved.open());
    QueryFeature row;
    ASSERT_TRUE(cursor.next(row));
    EXPECT_FALSE(cursor.next(row));
    EXPECT_TRUE(moved.open());
    EXPECT_FALSE(cursor.move_to(0));
    EXPECT_EQ(cursor.query_result().status, QueryStatus::EngineNotOpen);
}
#endif

#ifdef FAST_GDB_SOURCE_DIR
TEST_F(ForwardCursorRegression, ProjectionBuffersSurviveInterruptedAndAlternatingBlocks) {
    GdbCatalog catalog;
    ASSERT_TRUE(catalog.scan((std::filesystem::path(FAST_GDB_SOURCE_DIR) /
        "test_data/benchmark/wide_50_gdal.gdb").string()));
    CatalogResolver resolver(catalog);
    ASSERT_TRUE(resolver.load());
    auto resolved = resolver.resolve("features");
    ASSERT_TRUE(resolved);
    QueryEngine engine(catalog, *resolved);
    ASSERT_TRUE(engine.open());
    detail::ProjectedScan scan(*engine.table(), {0, 1});
    EXPECT_EQ(scan.scan({0, 1}, [](RowSlot, const FieldRef*, int) { return false; }), 0U);
    for (const std::vector<RowSlot>& ids : std::vector<std::vector<RowSlot>>{{8, 2, 0}, {3}, {4, 5, 6}}) {
        std::vector<RowSlot> actual;
        EXPECT_EQ(scan.scan(ids, [&](RowSlot fid, const FieldRef* fields, int count) {
            EXPECT_GT(count, 1);
            EXPECT_NE(fields, nullptr);
            actual.push_back(fid);
            return true;
        }), ids.size());
        auto expected = ids;
        std::sort(expected.begin(), expected.end());
        EXPECT_EQ(actual, expected);
    }
}
#endif

TEST_F(ForwardCursorRegression, ObjectIdRangeIsOneBasedAndBounded) {
    for (auto sql : {"OBJECTID >= 2147483648", "OBJECTID <= 0", "OBJECTID > -1",
                     "OBJECTID = 10000", "OBJECTID >= 9997", "OBJECTID < 4"}) {
        QueryRequest q;
        q.kind = QueryKind::WhereClause;
        q.where_clause = sql;
        q.limit = 5;
        for (size_t offset : {0U, 2U}) {
            q.offset = offset;
            auto expected = layer->query(q);
            auto cursor = layer->open_forward_cursor(q);
            EXPECT_EQ(cursor.query_result().execution_path, "where:oid-range") << sql;
            QueryFeature row;
            for (auto id : expected.matched_fids) {
                ASSERT_TRUE(cursor.next(row));
                EXPECT_EQ(row.fid, id);
            }
            EXPECT_FALSE(cursor.next(row));
            EXPECT_TRUE(cursor.error().empty());
        }
    }
}

TEST_F(ForwardCursorRegression, ResumeStartsStrictlyAfterLogicalSlot) {
    for (auto sql : {"", "OBJECTID > 2", "OBJECTID != 5"}) {
        QueryRequest q;
        q.kind = *sql ? QueryKind::WhereClause : QueryKind::SequentialScan;
        q.where_clause = sql;
        q.limit = 3;
        QueryFeature row;
        auto first = layer->open_forward_cursor(q);
        while (first.next(row)) {}
        auto last = row.fid;
        auto next = layer->open_forward_after(q, last);
        ASSERT_TRUE(next.next(row));
        EXPECT_EQ(row.fid, last + 1);
        ASSERT_TRUE(next.next(row));
        EXPECT_EQ(row.fid, last + (q.where_clause == "OBJECTID != 5" ? 3 : 2));
        while (next.next(row)) {}
        auto end = layer->open_forward_after(q, ~RowSlot{0});
        EXPECT_FALSE(end.next(row));
        q.offset = 1;
        EXPECT_EQ(layer->open_forward_after(q, last).query_result().status, QueryStatus::InvalidRequest);
    }
}

TEST_F(ForwardCursorRegression, NumericProjectionPreservesOwnedValuesAcrossBlocks) {
    QueryRequest q;
    q.kind = QueryKind::WhereClause;
    q.where_clause = "value_000 >= 0";
    q.include_geometry = false;
    q.limit = 320;
    const auto& fields = layer->fields();
    auto it = std::find_if(fields.begin(), fields.end(), [](const auto& f) { return f.name == "value_000"; });
    ASSERT_NE(it, fields.end());
    const auto col = static_cast<size_t>(it - fields.begin());
    q.field_projection = std::vector<size_t>{col};
    auto cursor = layer->open_forward_cursor(q);
    std::vector<QueryFeature> rows;
    QueryFeature row;
    while (cursor.next(row)) rows.push_back(std::move(row));
    ASSERT_EQ(rows.size(), q.limit);
    q.profile_feature_reads = true;
    auto reference = layer->open_forward_cursor(q);
    for (const auto& saved : rows) {
        ASSERT_TRUE(reference.next(row));
        EXPECT_EQ(saved.fid, row.fid);
        EXPECT_EQ(saved.record.blob_len, row.record.blob_len);
        EXPECT_EQ(saved.record.nullable_flags, row.record.nullable_flags);
        EXPECT_EQ(saved.record.materialized_fields, row.record.materialized_fields);
        EXPECT_EQ(std::get<double>(saved.record.field_values[col]), std::get<double>(row.record.field_values[col]));
    }
}
