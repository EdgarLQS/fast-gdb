// 文件身份与新鲜度：文件系统身份 + 元数据的唯一表示与 stat 实现。
// 这是源码树中唯一直接读取 stat/fstat 身份字段的地方，供
// .gdbtable/.gdbtablx/.spx/.atx 解析器与 Reader 过期判定共用。

#ifndef FAST_GDB_STORAGE_FILE_STAMP_H
#define FAST_GDB_STORAGE_FILE_STAMP_H

#include <cstdint>
#include <string>

namespace explorgdb {

/** 文件系统身份 + 元数据；文件变更使其自动失效。 */
struct FileStamp {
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

}  // namespace explorgdb

#endif  // FAST_GDB_STORAGE_FILE_STAMP_H
