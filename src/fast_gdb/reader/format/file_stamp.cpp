// 文件身份采集实现；唯一直接使用 fstat/stat 身份字段的位置。

#include "file_stamp.h"

#include <fcntl.h>

#include <filesystem>

#ifdef _WIN32
#include "windows_posix_compat.h"  // NOMINMAX, Windows.h, CreateFileW
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace explorgdb {

bool capture_file_stamp(int file_descriptor, FileStamp& stamp) noexcept {
    struct stat st;
    if (fstat(file_descriptor, &st) != 0) return false;
#ifdef _WIN32
    const intptr_t raw_handle = _get_osfhandle(file_descriptor);
    if (raw_handle == -1) return false;
    const HANDLE handle = reinterpret_cast<HANDLE>(raw_handle);
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_BASIC_INFO basic_info{};
    if (!GetFileInformationByHandle(handle, &info) ||
        !GetFileInformationByHandleEx(
            handle, FileBasicInfo, &basic_info, sizeof(basic_info))) {
        return false;
    }
    stamp.device = info.dwVolumeSerialNumber;
    stamp.inode = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32U) |
                  info.nFileIndexLow;
    stamp.file_size = static_cast<std::uint64_t>(st.st_size);
    // 与 POSIX 字段同单位：mtime/ctime 为 Unix 纪元秒，*_nsec 为纳秒余数。
    // FILETIME 为 1601 纪元的 100ns 计数；ChangeTime 也是 100ns 计数。
    constexpr std::int64_t kFileTimeEpochOffsetSeconds = 11644473600LL;
    constexpr std::int64_t kFileTimeTicksPerSecond = 10000000LL;
    const auto to_unix_seconds = [](std::int64_t ticks) {
        return ticks / kFileTimeTicksPerSecond -
               kFileTimeEpochOffsetSeconds;
    };
    const auto to_nanoseconds = [](std::int64_t ticks) {
        return (ticks % kFileTimeTicksPerSecond) * 100LL;
    };
    const auto last_write = static_cast<std::int64_t>(
        (static_cast<std::uint64_t>(info.ftLastWriteTime.dwHighDateTime)
         << 32U) |
        info.ftLastWriteTime.dwLowDateTime);
    stamp.mtime = to_unix_seconds(last_write);
    stamp.mtime_nsec = to_nanoseconds(last_write);
    const std::int64_t change_ticks = basic_info.ChangeTime.QuadPart;
    stamp.ctime = to_unix_seconds(change_ticks);
    stamp.ctime_nsec = to_nanoseconds(change_ticks);
#else
    stamp.device = static_cast<std::uint64_t>(st.st_dev);
    stamp.inode = static_cast<std::uint64_t>(st.st_ino);
    stamp.file_size = static_cast<std::uint64_t>(st.st_size);
    stamp.mtime = static_cast<std::int64_t>(st.st_mtime);
    stamp.ctime = static_cast<std::int64_t>(st.st_ctime);
#if defined(__APPLE__)
    stamp.mtime_nsec = static_cast<std::int64_t>(st.st_mtimespec.tv_nsec);
    stamp.ctime_nsec = static_cast<std::int64_t>(st.st_ctimespec.tv_nsec);
#else
    stamp.mtime_nsec = static_cast<std::int64_t>(st.st_mtim.tv_nsec);
    stamp.ctime_nsec = static_cast<std::int64_t>(st.st_ctim.tv_nsec);
#endif
#endif
    return true;
}

bool capture_file_stamp_path(const std::string& file_path,
                             FileStamp& stamp) noexcept {
#ifdef _WIN32
    const int fd = fast_gdb_open_utf8(file_path.c_str(), O_RDONLY);
#else
    const int fd = ::open(file_path.c_str(), O_RDONLY);
#endif
    if (fd < 0) return false;
    const bool success = capture_file_stamp(fd, stamp);
#ifdef _WIN32
    _close(fd);
#else
    ::close(fd);
#endif
    return success;
}

bool capture_source_snapshot(const std::string& directory_path,
                             SourceSnapshot& snapshot) noexcept {
    try {
        snapshot.clear();
        std::error_code error;
        std::filesystem::directory_iterator iterator(
            std::filesystem::u8path(directory_path), error);
        if (error) return false;
        for (const auto& entry : iterator) {
            if (!entry.is_regular_file(error)) {
                if (error) return false;
                continue;
            }
            FileStamp identity;
            if (!capture_file_stamp_path(entry.path().u8string(), identity)) {
                return false;
            }
            snapshot.emplace(entry.path().filename().u8string(), identity);
        }
        return !error;
    } catch (...) {
        return false;
    }
}

bool source_snapshot_is_current(const std::string& directory_path,
                                const SourceSnapshot& snapshot) noexcept {
    try {
        SourceSnapshot current;
        return capture_source_snapshot(directory_path, current) &&
               current == snapshot;
    } catch (...) {
        return false;
    }
}

bool file_handle_matches_stamp(int file_descriptor,
                               const std::string& file_path,
                               const FileStamp& frozen) noexcept {
    if (file_descriptor < 0) return false;
    FileStamp handle_identity;
    FileStamp path_identity;
    return capture_file_stamp(file_descriptor, handle_identity) &&
           capture_file_stamp_path(file_path, path_identity) &&
           handle_identity.is_current_for(frozen) &&
           path_identity.is_current_for(frozen);
}

bool file_source_is_current(int file_descriptor,
                            const std::string& file_path,
                            const FileStamp& frozen) noexcept {
    try {
        return file_handle_matches_stamp(file_descriptor, file_path, frozen);
    } catch (...) {
        return false;
    }
}

bool source_path_matches_stamp(const std::string& file_path,
                               const FileStamp& frozen) noexcept {
    try {
        FileStamp path_identity;
        return capture_file_stamp_path(file_path, path_identity) &&
               path_identity.is_current_for(frozen);
    } catch (...) {
        return false;
    }
}

}  // namespace explorgdb
