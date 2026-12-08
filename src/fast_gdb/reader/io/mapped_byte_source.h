// 只读字节源：唯一持有 fd、mmap 映射与文件身份的位置。
// 解析器通过它读取字节，不再直接持有 fd / 映射指针语义。

#ifndef FAST_GDB_READER_IO_MAPPED_BYTE_SOURCE_H
#define FAST_GDB_READER_IO_MAPPED_BYTE_SOURCE_H

#include <cstddef>
#include <cstdint>
#include <string>

#include "file_stamp.h"

namespace explorgdb {

/** 打开失败原因；不直接打印到 stderr。 */
enum class ByteSourceError {
    None,
    OpenFailed,
    StatFailed,
    TooLarge,
};

/** 只读字节源：拥有 fd 与可选 mmap，提供位置读取。
 *
 * 生命周期：open() 成功后可反复 read_at()；close() 释放映射与句柄。
 * 析构自动 close。不可复制；可移动。
 */
class MappedByteSource {
public:
    MappedByteSource() = default;
    MappedByteSource(const MappedByteSource&) = delete;
    MappedByteSource& operator=(const MappedByteSource&) = delete;
    MappedByteSource(MappedByteSource&& other) noexcept;
    MappedByteSource& operator=(MappedByteSource&& other) noexcept;
    ~MappedByteSource();

    /** 打开文件、采集身份并尽力只读映射。
     * @param file_path UTF-8 路径。
     * @return 失败原因；成功时为 ByteSourceError::None。
     */
    ByteSourceError open(const std::string& file_path);

    /** 释放映射与句柄；可重复调用。 */
    void close() noexcept;

    /** 是否已打开。 */
    bool is_open() const noexcept { return fd_ >= 0; }

    /** 位置读取；越界或未打开时返回 false。 */
    bool read_at(std::uint64_t offset, void* buffer, std::size_t size) const;

    /** 文件大小（字节）。 */
    std::size_t size() const noexcept { return size_; }

    /** 文件身份。 */
    const FileStamp& stamp() const noexcept { return stamp_; }

    /** 底层 fd；未打开时为 -1（仅供同模块的滑动映射使用）。 */
    int fd() const noexcept { return fd_; }

    /** 映射基址；未映射时为 nullptr。 */
    const std::uint8_t* mapped_data() const noexcept { return mapped_data_; }

private:
    int fd_ = -1;
    std::size_t size_ = 0;
    std::uint8_t* mapped_data_ = nullptr;
    FileStamp stamp_;
};

}  // namespace explorgdb

#endif  // FAST_GDB_READER_IO_MAPPED_BYTE_SOURCE_H
