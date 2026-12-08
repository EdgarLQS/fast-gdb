// 文件身份与新鲜度：文件系统身份 + 元数据的唯一表示与 stat 实现。
// 这是源码树中唯一直接读取 stat/fstat 身份字段的地方，供
// .gdbtable/.gdbtablx/.spx/.atx 解析器与 Reader 过期判定共用。

#ifndef FAST_GDB_STORAGE_FILE_STAMP_H
#define FAST_GDB_STORAGE_FILE_STAMP_H

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace explorgdb {

/** 文件系统身份 + 元数据；文件变更使其自动失效。 */
struct FileStamp {
    // 各平台统一单位：秒为 Unix 纪元秒，*_nsec 为 [0, 1e9) 纳秒余数。
    // Windows 的 FILETIME/ChangeTime（1601 纪元 100ns 计数）在采集时换算。
    std::uint64_t device = 0;     // st_dev
    std::uint64_t inode = 0;      // st_ino
    std::uint64_t file_size = 0;  // st_size
    std::int64_t mtime = 0;       // st_mtime.tv_sec
    std::int64_t mtime_nsec = 0;  // st_mtime.tv_nsec
    std::int64_t ctime = 0;       // st_ctime.tv_sec / Windows ChangeTime
    std::int64_t ctime_nsec = 0;  // st_ctime.tv_nsec

    bool operator==(const FileStamp& other) const noexcept {
        return device == other.device && inode == other.inode &&
               file_size == other.file_size && mtime == other.mtime &&
               mtime_nsec == other.mtime_nsec && ctime == other.ctime &&
               ctime_nsec == other.ctime_nsec;
    }
    bool operator!=(const FileStamp& other) const noexcept {
        return !(*this == other);
    }

    /** 将同一文件的新 stamp 与此比较。
     * @param current 重新采集的身份。
     * @return 文件未被替换或修改时返回 true。
     */
    bool is_current_for(const FileStamp& current) const noexcept {
        return *this == current;
    }
};

/** 从已打开的文件描述符采集身份。
 * @param file_descriptor 只读文件描述符。
 * @param stamp 接收身份字段。
 * @return 采集成功时返回 true。
 */
bool capture_file_stamp(int file_descriptor, FileStamp& stamp) noexcept;

/** 按路径采集身份（内部短暂打开文件）。
 * @param file_path UTF-8 路径。
 * @param stamp 接收身份字段。
 * @return 采集成功时返回 true。
 */
bool capture_file_stamp_path(const std::string& file_path,
                             FileStamp& stamp) noexcept;

/** GDB 目录的过期判定快照：文件名 → 身份。
 *
 * 这是 `Reader::source_is_current()`、unified `Dataset` 过期判定与解析器
 * `source_is_current()` 共用的唯一目录枚举实现。
 */
using SourceSnapshot = std::unordered_map<std::string, FileStamp>;

/** 枚举目录下全部普通文件并记录各自身份。 */
bool capture_source_snapshot(const std::string& directory_path,
                             SourceSnapshot& snapshot) noexcept;

/** 重新枚举目录并与快照比较。 */
bool source_snapshot_is_current(const std::string& directory_path,
                                const SourceSnapshot& snapshot) noexcept;

/** 判断已打开描述符与路径指向的文件是否仍与冻结身份一致。
 * @param file_descriptor 已打开的只读描述符（<0 视为已失效）。
 * @param file_path 打开时使用的路径。
 * @param frozen 打开时记录的身份。
 */
bool file_handle_matches_stamp(int file_descriptor,
                               const std::string& file_path,
                               const FileStamp& frozen) noexcept;

/** 解析器共用的源文件新鲜度判定：fd 与路径都必须匹配冻结身份。 */
bool file_source_is_current(int file_descriptor,
                            const std::string& file_path,
                            const FileStamp& frozen) noexcept;

/** 仅按路径判定文件是否仍匹配冻结身份（无 fd 持有者使用）。 */
bool source_path_matches_stamp(const std::string& file_path,
                               const FileStamp& frozen) noexcept;

}  // namespace explorgdb

#endif  // FAST_GDB_STORAGE_FILE_STAMP_H
