// 文件说明：explorgdb 测试代码。
// 测试职责：验证对应模块的行为、边界条件或兼容性约束。

#include <gtest/gtest.h>
#include "attribute_index_binding.h"
#include "query_engine.h"
#include "catalog_resolver.h"
#include "gdb_catalog.h"
#include <filesystem>
#include <limits>

using namespace explorgdb;
using namespace explorgdb::detail;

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
        query.atx_estimate.index_and_merge_us = std::numeric_limits<double>::infinity();
        const auto invalid = engine.query(query);
        ASSERT_EQ(invalid.status, QueryStatus::Ok);
        EXPECT_EQ(invalid.combined_metrics.atx_trace.decision, AtxDecision::InvalidEstimate);
        EXPECT_EQ(invalid.matched_fids, reference.matched_fids);
    }
}
