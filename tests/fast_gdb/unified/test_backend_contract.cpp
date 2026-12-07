// 文件说明：explorgdb 测试代码。
// 测试职责：锁定 unified 后端选择契约（unified_backend.cpp 是唯一分派点）。
//
// 覆盖四条路径：
//  1. FastOnly：已知能力缺口被拒绝为 Unsupported，不路由；
//  2. Auto：能力缺口回退到 OpenFileGDB，报告显式标记回退原因；
//  3. 协调 Writer 活动：默认 SourceBusy 策略拒绝打开游标与 FID 读取；
//  4. GdalUnverified：SourceBusy 时回退到未验证的 OpenFileGDB 读取。

#include "unified.h"

#include "adaptive_reader.h"
#include "test_paths.h"

#include <gtest/gtest.h>

#include <chrono>
#include <string>

namespace {

using namespace fast_gdb::unified;

std::string fixture_path() {
    return explorgdb_test_paths::test_data_path(
        "test_data/benchmark/wide_50_gdal.gdb").string();
}

/**
 * 测试方法：打开夹具数据集的首个图层。
 * 输入与前置条件：夹具存在且至少包含一个图层。
 * 预期结果：返回已打开的 Layer。
 */
Result<Layer> first_layer(const Dataset& dataset) {
    auto names = dataset.layer_names();
    EXPECT_TRUE(names) << names.error().message;
    EXPECT_FALSE(names.value().empty());
    return dataset.open_layer(names.value().front());
}

/** 已知 fast 后端能力缺口（IS NOT NULL 谓词）的查询。 */
Query capability_gap_query() {
    Query query;
    query.attribute_filter = "OBJECTID IS NOT NULL";
    return query;
}

/**
 * 测试方法：验证 FastOnly 对能力缺口返回 Unsupported 而不是回退。
 * 输入与前置条件：BackendPreference::FastOnly 打开的夹具数据集。
 * 预期结果：游标打开失败且错误码为 Unsupported，无 GDAL 回退。
 */
TEST(UnifiedBackendContractTest, FastOnlyRejectsCapabilityGap) {
    OpenOptions options;
    options.backend = BackendPreference::FastOnly;
    auto dataset = Dataset::open(fixture_path(), options);
    ASSERT_TRUE(dataset) << dataset.error().message;
    ASSERT_EQ(dataset.value().backend_report().selected, Backend::FastGdb);

    auto layer = first_layer(dataset.value());
    ASSERT_TRUE(layer) << layer.error().message;
    auto cursor = layer.value().open_cursor(capability_gap_query());
    ASSERT_FALSE(cursor);
    EXPECT_EQ(cursor.error().code, ErrorCode::Unsupported);
}

#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
/**
 * 测试方法：验证 Auto 在能力缺口时回退到 OpenFileGDB 并报告回退原因。
 * 输入与前置条件：默认 Auto 打开的夹具数据集。
 * 预期结果：游标成功，后端为 GdalOpenFileGDB，原因 FastCapabilityGap。
 */
TEST(UnifiedBackendContractTest, AutoFallsBackOnCapabilityGap) {
    auto dataset = Dataset::open(fixture_path());
    ASSERT_TRUE(dataset) << dataset.error().message;
    ASSERT_EQ(dataset.value().backend_report().selected, Backend::FastGdb);

    auto layer = first_layer(dataset.value());
    ASSERT_TRUE(layer) << layer.error().message;
    ASSERT_EQ(layer.value().backend_report().selected, Backend::FastGdb);
    auto cursor = layer.value().open_cursor(capability_gap_query());
    ASSERT_TRUE(cursor) << cursor.error().message;
    const auto report = cursor.value().backend_report();
    EXPECT_EQ(report.selected, Backend::GdalOpenFileGDB);
    EXPECT_EQ(report.reason, RouteReason::FastCapabilityGap);
    EXPECT_EQ(report.fallback_reason, FailureKind::UnsupportedQuery);
}

/**
 * 测试方法：验证 GdalUnverified 策略在协调 Writer 活动时回退读取。
 * 输入与前置条件：外部更新令牌处于 Active，选项为 Auto + GdalUnverified。
 * 预期结果：游标后端为 GdalOpenFileGDB，一致性为 UnverifiedConcurrentRead。
 */
TEST(UnifiedBackendContractTest, GdalUnverifiedFallsBackWhileWriterActive) {
    OpenOptions options;
    options.concurrent_read = ConcurrentReadPolicy::GdalUnverified;
    auto dataset = Dataset::open(fixture_path(), options);
    ASSERT_TRUE(dataset) << dataset.error().message;
    auto layer = first_layer(dataset.value());
    ASSERT_TRUE(layer) << layer.error().message;

    explorgdb::InProcessGdbCoordinator coordinator;
    auto update = coordinator.prepare_external_update(
        fixture_path(), std::chrono::milliseconds(0));
    ASSERT_TRUE(update);
    ASSERT_EQ(update.token.notify_update_opened(),
              explorgdb::CoordinationStatus::Ok);

    auto cursor = layer.value().open_cursor();
    ASSERT_TRUE(cursor) << cursor.error().message;
    EXPECT_EQ(cursor.value().backend_report().selected,
              Backend::GdalOpenFileGDB);
    EXPECT_EQ(cursor.value().consistency_report().consistency,
              Consistency::UnverifiedConcurrentRead);

    EXPECT_EQ(update.token.notify_update_closed(true),
              explorgdb::CoordinationStatus::Ok);
}
#endif

/**
 * 测试方法：验证默认 SourceBusy 策略在协调 Writer 活动时拒绝读取。
 * 输入与前置条件：外部更新令牌处于 Active，默认打开选项。
 * 预期结果：打开游标与按 FID 读取均返回 SourceBusy。
 */
TEST(UnifiedBackendContractTest, CoordinateWriterActiveReturnsSourceBusy) {
    auto dataset = Dataset::open(fixture_path());
    ASSERT_TRUE(dataset) << dataset.error().message;
    auto layer = first_layer(dataset.value());
    ASSERT_TRUE(layer) << layer.error().message;

    explorgdb::InProcessGdbCoordinator coordinator;
    auto update = coordinator.prepare_external_update(
        fixture_path(), std::chrono::milliseconds(0));
    ASSERT_TRUE(update);
    ASSERT_EQ(update.token.notify_update_opened(),
              explorgdb::CoordinationStatus::Ok);

    auto cursor = layer.value().open_cursor();
    ASSERT_FALSE(cursor);
    EXPECT_EQ(cursor.error().code, ErrorCode::SourceBusy);

    auto feature = layer.value().read_by_fid(1);
    ASSERT_FALSE(feature);
    EXPECT_EQ(feature.error().code, ErrorCode::SourceBusy);

    EXPECT_EQ(update.token.notify_update_closed(true),
              explorgdb::CoordinationStatus::Ok);
}

}  // namespace
