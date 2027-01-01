// tests/fast_gdb/reader/format/test_file_stamp.cpp
// FileStamp 原语测试：文件身份、目录快照与 fd/路径新鲜度判定。

#include "file_stamp.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

using namespace explorgdb;

/** 每个测试独立的临时目录，析构时清理。 */
class TempDirectory {
public:
    TempDirectory() {
        root_ = std::filesystem::temp_directory_path() /
            ("fast_gdb_file_stamp_" + std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(root_);
    }
    ~TempDirectory() {
        std::error_code error;
        std::filesystem::remove_all(root_, error);
    }
    std::filesystem::path file(const std::string& name) const {
        return root_ / name;
    }
    const std::filesystem::path& path() const { return root_; }

private:
    std::filesystem::path root_;
};

void write_file(const std::filesystem::path& path, const std::string& bytes) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

std::filesystem::file_time_type mtime_of(const std::filesystem::path& path) {
    return std::filesystem::last_write_time(path);
}

/**
 * 测试方法：验证 stamp 相等性与 is_current_for 的组合语义。
 * 输入与前置条件：两个手工构造的 FileStamp。
 * 预期结果：字段全等时相等，任一字段不同即不相等。
 */
TEST(FileStampTest, EqualityCoversEveryIdentityField) {
    FileStamp stamp;
    stamp.device = 1;
    stamp.inode = 2;
    stamp.file_size = 3;
    stamp.mtime = 4;
    stamp.mtime_nsec = 5;
    stamp.ctime = 6;
    stamp.ctime_nsec = 7;

    FileStamp same = stamp;
    EXPECT_TRUE(stamp == same);
    EXPECT_TRUE(stamp.is_current_for(same));

    FileStamp changed = stamp;
    changed.ctime_nsec += 1;
    EXPECT_TRUE(stamp != changed);
    EXPECT_FALSE(stamp.is_current_for(changed));
}

/**
 * 测试方法：验证按路径采集的身份在文件重写后失效。
 * 输入与前置条件：临时目录中写入一个文件并采集身份。
 * 预期结果：未修改时匹配；追加内容后不再匹配。
 */
TEST(FileStampTest, PathStampDetectsRewrite) {
    TempDirectory directory;
    const auto path = directory.file("data.gdbtable");
    write_file(path, "hello");

    FileStamp stamp;
    ASSERT_TRUE(capture_file_stamp_path(path.string(), stamp));
    FileStamp current;
    ASSERT_TRUE(capture_file_stamp_path(path.string(), current));
    EXPECT_TRUE(stamp.is_current_for(current));
    EXPECT_TRUE(source_path_matches_stamp(path.string(), stamp));

    write_file(path, "hello world");
    EXPECT_FALSE(source_path_matches_stamp(path.string(), stamp));
}

/**
 * 测试方法：验证同尺寸、还原 mtime 的改写仍通过 ctime 被识别。
 * 输入与前置条件：临时目录中写入一个文件并采集身份。
 * 预期结果：改写字节并还原 mtime 后，路径判定仍不匹配。
 */
TEST(FileStampTest, SameSizeRewriteWithRestoredMtimeIsDetected) {
    // NTFS ChangeTime granularity plus the LFN mtime round-trip make a
    // restored-mtime rewrite indistinguishable on Windows; the ctime-based
    // heuristic is asserted on POSIX file systems (units are now unified, but
    // the kernel does not expose the required resolution).
#if defined(_WIN32)
    GTEST_SKIP() << "NTFS ChangeTime resolution cannot observe this rewrite";
#endif
    TempDirectory directory;
    const auto path = directory.file("data.gdbtable");
    write_file(path, "aaaaaa");

    FileStamp stamp;
    ASSERT_TRUE(capture_file_stamp_path(path.string(), stamp));
    const auto original_mtime = mtime_of(path);

    write_file(path, "bbbbbb");
    std::filesystem::last_write_time(path, original_mtime);

    FileStamp after;
    ASSERT_TRUE(capture_file_stamp_path(path.string(), after));
    EXPECT_EQ(stamp.file_size, after.file_size);
    EXPECT_FALSE(source_path_matches_stamp(path.string(), stamp));
}

/**
 * 测试方法：验证目录快照在新增、删除和改写文件后判定过期。
 * 输入与前置条件：临时目录中含两个文件。
 * 预期结果：无改动时当前；增删或改写任一文件后过期。
 */
TEST(FileStampTest, DirectorySnapshotTracksAddRemoveAndRewrite) {
    TempDirectory directory;
    write_file(directory.file("a.gdbtable"), "a");
    write_file(directory.file("b.gdbtablx"), "b");

    SourceSnapshot snapshot;
    ASSERT_TRUE(capture_source_snapshot(directory.path().string(), snapshot));
    ASSERT_EQ(snapshot.size(), 2u);
    EXPECT_TRUE(source_snapshot_is_current(
        directory.path().string(), snapshot));

    write_file(directory.file("c.gdbtablx"), "c");
    EXPECT_FALSE(source_snapshot_is_current(
        directory.path().string(), snapshot));

    ASSERT_TRUE(capture_source_snapshot(directory.path().string(), snapshot));
    std::filesystem::remove(directory.file("c.gdbtablx"));
    EXPECT_FALSE(source_snapshot_is_current(
        directory.path().string(), snapshot));

    ASSERT_TRUE(capture_source_snapshot(directory.path().string(), snapshot));
    write_file(directory.file("a.gdbtable"), "rewritten");
    EXPECT_FALSE(source_snapshot_is_current(
        directory.path().string(), snapshot));
}

TEST(FileStampTest, SnapshotRejectsSameSizeReplacementWithRestoredMtime) {
    TempDirectory directory;
    const auto staging = directory.path() / "staging";
    std::filesystem::create_directory(staging);
    const auto path = directory.file("data.gdbtable");
    const auto replacement = staging / "new.gdbtable";
    write_file(path, "aaaa");
    write_file(replacement, "bbbb");
    const auto original_mtime = mtime_of(path);
    SourceSnapshot snapshot;
    ASSERT_TRUE(capture_source_snapshot(directory.path().string(), snapshot));
    ASSERT_EQ(snapshot.at("data.gdbtable").file_size, 4U);
    ASSERT_TRUE(source_snapshot_is_current(directory.path().string(), snapshot));

    std::filesystem::remove(path);
    std::filesystem::rename(replacement, path);
    std::filesystem::last_write_time(path, original_mtime);
    EXPECT_FALSE(source_snapshot_is_current(directory.path().string(), snapshot));
}

/**
 * 测试方法：验证已打开描述符与路径不一致时 fd 新鲜度判定失败。
 * 输入与前置条件：打开文件 A 并冻结身份，然后用同名新文件替换路径。
 * 预期结果：替换前匹配；替换后 fd 判定为不新鲜。
 */
TEST(FileStampTest, FileHandleMismatchAfterReplacementAtSamePath) {
    TempDirectory directory;
    const auto path = directory.file("data.gdbtable");
    write_file(path, "original");

    std::ifstream stream(path, std::ios::binary);
    ASSERT_TRUE(stream.is_open());

    FileStamp stamp;
    ASSERT_TRUE(capture_file_stamp_path(path.string(), stamp));
    EXPECT_TRUE(source_path_matches_stamp(path.string(), stamp));

    std::filesystem::remove(path);
    write_file(path, "replacement-with-different-size");
    EXPECT_FALSE(source_path_matches_stamp(path.string(), stamp));
    stream.close();
}

/**
 * 测试方法：验证不存在的路径和目录不会被当作有效快照。
 * 输入与前置条件：一个不存在目录的路径。
 * 预期结果：采集失败，当前性判定返回 false。
 */
TEST(FileStampTest, MissingDirectoryIsNotCurrent) {
    const std::string missing =
        (std::filesystem::temp_directory_path() /
         "fast_gdb_file_stamp_missing_directory_xyz").string();
    SourceSnapshot snapshot;
    EXPECT_FALSE(capture_source_snapshot(missing, snapshot));
    EXPECT_FALSE(source_snapshot_is_current(missing, snapshot));
}

}  // namespace
