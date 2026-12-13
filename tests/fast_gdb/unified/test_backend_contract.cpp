// Unified 后端分派、首条预取与游标生命周期契约。

#include "unified.h"

#include "adaptive_reader.h"
#include "test_paths.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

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
    if (!names) return names.error();
    if (names.value().empty()) {
        return Error{ErrorCode::LayerNotFound, "fixture has no layers"};
    }
    return dataset.open_layer(names.value().front());
}

/** 已知 fast 后端能力缺口（IS NOT NULL 谓词）的查询。 */
Query capability_gap_query() {
    Query query;
    query.attribute_filter = "OBJECTID IS NOT NULL";
    return query;
}

TEST(UnifiedBackendContractTest, PlanMatchesKnownRoutingDecisions) {
    for (auto mode : {BackendPreference::Auto, BackendPreference::FastOnly}) {
        OpenOptions options;
        options.backend = mode;
        auto ds = Dataset::open(fixture_path(), options);
        ASSERT_TRUE(ds);
        auto layer = first_layer(ds.value());
        ASSERT_TRUE(layer);
        const auto query = capability_gap_query();
        auto plan = layer.value().explain(query);
        auto opened = layer.value().open_cursor(query);
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
        if (mode == BackendPreference::Auto) {
            ASSERT_TRUE(plan);
            ASSERT_TRUE(opened);
            EXPECT_EQ(plan.value().backend, Backend::GdalOpenFileGDB);
            EXPECT_EQ(plan.value().execution_path, opened.value().query_report().execution_path);
            continue;
        }
#else
        auto simple = layer.value().explain({});
        ASSERT_TRUE(simple);
        EXPECT_FALSE(simple.value().fallback_possible_before_publication);
#endif
        ASSERT_FALSE(plan);
        ASSERT_FALSE(opened);
        EXPECT_EQ(plan.error().code, opened.error().code);
    }
}

TEST(UnifiedBackendContractTest, BatchHonorsExactByteLimit) {
    auto ds = Dataset::open(fixture_path());
    ASSERT_TRUE(ds);
    auto layer = first_layer(ds.value());
    ASSERT_TRUE(layer);
    Query query;
    query.limit = 3;
    auto batch = layer.value().read_all(query);
    ASSERT_TRUE(batch);
    ReadAllOptions limits;
    limits.max_materialized_bytes = batch.value().materialized_bytes;
    ASSERT_GT(limits.max_materialized_bytes, 0U);
    EXPECT_TRUE(layer.value().read_all(query, limits));
    --limits.max_materialized_bytes;
    EXPECT_EQ(layer.value().read_all(query, limits).error().code, ErrorCode::ResultLimitExceeded);
}

TEST(UnifiedBackendContractTest, CountsOnlyPublishedFeaturesAndClosesOnce) {
    constexpr BackendPreference backends[] = {
        BackendPreference::FastOnly,
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
        BackendPreference::GdalOnly,
#endif
    };
    for (auto backend : backends) {
        SCOPED_TRACE(static_cast<int>(backend));
        OpenOptions options;
        options.backend = backend;
        auto dataset = Dataset::open(fixture_path(), options);
        ASSERT_TRUE(dataset) << dataset.error().message;
        auto layer = first_layer(dataset.value());
        ASSERT_TRUE(layer) << layer.error().message;
        Query query;
        query.offset = 1;
        query.limit = 2;
        query.include_geometry = false;
        auto opened = layer.value().open_cursor(query);
        ASSERT_TRUE(opened) << opened.error().message;
        auto cursor = std::move(opened).value();
        EXPECT_EQ(cursor.query_report().feature_count, 0U);
        EXPECT_EQ(cursor.query_report().materialized_bytes, 0U);
        for (Fid fid : {2, 3}) {
            auto row = cursor.next();
            ASSERT_TRUE(row) << row.error().message;
            ASSERT_TRUE(row.value());
            EXPECT_EQ(row.value()->fid, fid);
            EXPECT_EQ(row.value()->geometry.state, GeometryState::NotRequested);
            EXPECT_EQ(cursor.query_report().feature_count,
                      static_cast<std::uint64_t>(fid - 1));
        }
        auto end = cursor.next();
        ASSERT_TRUE(end);
        EXPECT_FALSE(end.value());
        EXPECT_EQ(cursor.query_report().feature_count, 2U);
        EXPECT_GT(cursor.query_report().materialized_bytes, 0U);
        EXPECT_EQ(dataset.value().refresh().error().code, ErrorCode::SourceBusy);
        cursor.close();
        cursor.close();
        EXPECT_TRUE(dataset.value().refresh());
    }
}

TEST(UnifiedBackendContractTest, NameAndPathShareOnlyTheCurrentSnapshot) {
    const auto source = explorgdb_test_paths::test_data_path(
        "test_data/gdb/acceptance_metadata.gdb").string();
    auto dataset = Dataset::open(source);
    ASSERT_TRUE(dataset) << dataset.error().message;
    auto by_path = dataset.value().open_layer_by_path("/transportfd/ROADS");
    ASSERT_TRUE(by_path) << by_path.error().message;
    auto by_name = dataset.value().open_layer("roads");
    ASSERT_TRUE(by_name) << by_name.error().message;
    EXPECT_EQ(&by_path.value().schema(), &by_name.value().schema());
    EXPECT_EQ(dataset.value().open_layer_by_path("roads").error().code,
              ErrorCode::InvalidUri);
    EXPECT_EQ(dataset.value().open_layer_by_path("/missing/roads").error().code,
              ErrorCode::LayerNotFound);

    auto cursor = by_path.value().open_cursor();
    ASSERT_TRUE(cursor) << cursor.error().message;
    EXPECT_EQ(dataset.value().refresh().error().code, ErrorCode::SourceBusy);
    cursor.value().close();
    auto fresh = dataset.value().refresh();
    ASSERT_TRUE(fresh) << fresh.error().message;
    EXPECT_EQ(by_name.value().open_cursor().error().code, ErrorCode::ReaderExpired);
    EXPECT_EQ(by_path.value().metadata().error().code, ErrorCode::ReaderExpired);
    auto current = fresh.value().open_layer_by_path("/TransportFD/roads");
    ASSERT_TRUE(current) << current.error().message;
    EXPECT_NE(&by_name.value().schema(), &current.value().schema());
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
#if defined(FAST_GDB_UNIFIED_WITH_GDAL)
    EXPECT_EQ(cursor.error().code, ErrorCode::Unsupported);
#else
    // Without the GDAL adapter there is no fallback to reject the gap against;
    // the backend reports that it is unavailable instead.
    EXPECT_EQ(cursor.error().code, ErrorCode::BackendUnavailable);
#endif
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
    EXPECT_EQ(layer.value().backend_report().selected, Backend::FastGdb);
    EXPECT_EQ(dataset.value().backend_report().selected, Backend::FastGdb);
}

TEST(UnifiedBackendContractTest, FallbackHoldsReadLeaseUntilClose) {
    auto dataset = Dataset::open(fixture_path());
    ASSERT_TRUE(dataset) << dataset.error().message;
    auto layer = first_layer(dataset.value());
    ASSERT_TRUE(layer) << layer.error().message;
    auto opened = layer.value().open_cursor(capability_gap_query());
    ASSERT_TRUE(opened) << opened.error().message;
    auto cursor = std::move(opened).value();
    ASSERT_EQ(cursor.backend_report().selected, Backend::GdalOpenFileGDB);

    explorgdb::InProcessGdbCoordinator coordinator;
    auto update = coordinator.prepare_external_update(
        fixture_path(), std::chrono::milliseconds(0));
    EXPECT_EQ(update.status, explorgdb::CoordinationStatus::ReadersActive);
    EXPECT_EQ(update.active_readers, 1U);
    EXPECT_EQ(dataset.value().refresh().error().code, ErrorCode::SourceBusy);
    cursor.close();
    EXPECT_EQ(coordinator.state(fixture_path()).fast_reader_count, 0U);
    EXPECT_TRUE(dataset.value().refresh());
}

TEST(UnifiedBackendContractTest, FailedFallbackReleasesRegistrationAndLease) {
    auto dataset = Dataset::open(fixture_path());
    ASSERT_TRUE(dataset) << dataset.error().message;
    auto layer = first_layer(dataset.value());
    ASSERT_TRUE(layer) << layer.error().message;
    auto query = capability_gap_query();
    query.cancel_requested = [] { return true; };
    auto cursor = layer.value().open_cursor(query);
    ASSERT_FALSE(cursor);
    EXPECT_EQ(cursor.error().code, ErrorCode::Cancelled);
    explorgdb::InProcessGdbCoordinator coordinator;
    EXPECT_EQ(coordinator.state(fixture_path()).fast_reader_count, 0U);
    EXPECT_TRUE(dataset.value().refresh());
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
    EXPECT_EQ(layer.value().consistency_report().consistency,
              Consistency::LocalSnapshot);
    EXPECT_EQ(coordinator.state(fixture_path()).fast_reader_count, 0U);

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

#ifndef FAST_GDB_SOURCE_DIR
// 需要源目录夹具的测试在未配置时跳过。
#else
/**
 * 测试方法：验证 unified Dataset 在同尺寸、还原 mtime 的改写后过期。
 * 输入与前置条件：把夹具复制到临时目录并打开 Dataset/Layer。
 * 预期结果：原地翻转首字节并还原 mtime 后，读取返回 SourceChanged。
 */
TEST(UnifiedBackendContractTest, DatasetExpiresOnSameSizeRewrite) {
#if defined(_WIN32)
    // NTFS ChangeTime resolution cannot observe a same-size rewrite whose mtime
    // was restored (POSIX ctime-based heuristic).
    GTEST_SKIP() << "NTFS ChangeTime resolution cannot observe this rewrite";
#endif
    namespace fs = std::filesystem;
    const auto source = fs::path(FAST_GDB_SOURCE_DIR) /
        "test_data/gdb/acceptance_metadata.gdb";
    const auto target = fs::temp_directory_path() /
        ("fast_gdb_unified_snapshot_" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".gdb");
    struct RemoveDirectory {
        fs::path path;
        ~RemoveDirectory() {
            std::error_code error;
            fs::remove_all(path, error);
        }
    } cleanup{target};
    fs::copy(source, target, fs::copy_options::recursive);

    auto dataset = Dataset::open(target.string());
    ASSERT_TRUE(dataset) << dataset.error().message;
    auto layer = first_layer(dataset.value());
    ASSERT_TRUE(layer) << layer.error().message;

    // 固定修改系统目录，覆盖复核时不能再打开 Reader 的情况，避免依赖目录遍历顺序。
    const auto table_path = target / "a00000001.gdbtable";
    ASSERT_TRUE(fs::is_regular_file(table_path));
    const auto original_mtime = fs::last_write_time(table_path);
    {
        std::fstream file(table_path,
                          std::ios::binary | std::ios::in | std::ios::out);
        ASSERT_TRUE(file.is_open());
        char byte = 0;
        file.read(&byte, 1);
        ASSERT_TRUE(file.good());
        byte = static_cast<char>(byte ^ 0x01);
        file.seekp(0);
        file.write(&byte, 1);
        ASSERT_TRUE(file.good());
    }
    fs::last_write_time(table_path, original_mtime);

    auto feature = layer.value().read_by_fid(1);
    ASSERT_FALSE(feature);
    EXPECT_EQ(feature.error().code, ErrorCode::SourceChanged);

    auto names = dataset.value().layer_names();
    ASSERT_FALSE(names);
    EXPECT_EQ(names.error().code, ErrorCode::SourceChanged);
}
#endif

}  // namespace
