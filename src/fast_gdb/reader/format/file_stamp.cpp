// 文件身份采集实现；唯一直接使用 fstat/stat 身份字段的位置。

#include "file_stamp.h"

#include <fcntl.h>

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
    stamp.mtime = static_cast<std::int64_t>(
        (static_cast<std::uint64_t>(info.ftLastWriteTime.dwHighDateTime)
         << 32U) |
        info.ftLastWriteTime.dwLowDateTime);
    stamp.mtime_nsec = 0;
    stamp.ctime = basic_info.ChangeTime.QuadPart;
    stamp.ctime_nsec = 0;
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

}  // namespace explorgdb
