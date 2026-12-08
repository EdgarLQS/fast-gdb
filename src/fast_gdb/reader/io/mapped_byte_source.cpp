// 只读字节源实现：集中 fd / mmap / 身份采集的所有权。

#include "mapped_byte_source.h"

#include <cstring>
#include <limits>
#include <utility>

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#ifdef _WIN32
#include "windows_posix_compat.h"
#endif

namespace explorgdb {

MappedByteSource::MappedByteSource(MappedByteSource&& other) noexcept
    : fd_(other.fd_),
      size_(other.size_),
      mapped_data_(other.mapped_data_),
      stamp_(other.stamp_) {
    other.fd_ = -1;
    other.size_ = 0;
    other.mapped_data_ = nullptr;
    other.stamp_ = {};
}

MappedByteSource& MappedByteSource::operator=(
        MappedByteSource&& other) noexcept {
    if (this != &other) {
        close();
        fd_ = other.fd_;
        size_ = other.size_;
        mapped_data_ = other.mapped_data_;
        stamp_ = other.stamp_;
        other.fd_ = -1;
        other.size_ = 0;
        other.mapped_data_ = nullptr;
        other.stamp_ = {};
    }
    return *this;
}

MappedByteSource::~MappedByteSource() { close(); }

ByteSourceError MappedByteSource::open(const std::string& file_path) {
    close();
#ifdef _WIN32
    fd_ = fast_gdb_open_utf8(file_path.c_str(), O_RDONLY);
#else
    fd_ = ::open(file_path.c_str(), O_RDONLY);
#endif
    if (fd_ < 0) return ByteSourceError::OpenFailed;

    if (!capture_file_stamp(fd_, stamp_)) {
        close();
        return ByteSourceError::StatFailed;
    }
    if (stamp_.file_size > std::numeric_limits<std::size_t>::max()) {
        close();
        return ByteSourceError::TooLarge;
    }
    size_ = static_cast<std::size_t>(stamp_.file_size);

    if (size_ > 0) {
        void* ptr = mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd_, 0);
        if (ptr != MAP_FAILED) {
            mapped_data_ = static_cast<std::uint8_t*>(ptr);
            madvise(mapped_data_, size_, MADV_SEQUENTIAL);
        }
    }
    return ByteSourceError::None;
}

void MappedByteSource::close() noexcept {
    if (mapped_data_) {
        munmap(mapped_data_, size_);
        mapped_data_ = nullptr;
    }
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    size_ = 0;
    stamp_ = {};
}

bool MappedByteSource::read_at(std::uint64_t offset, void* buffer,
                               std::size_t size) const {
    if (!buffer) return size == 0;
    if (offset > size_ || size > size_ - static_cast<std::size_t>(offset)) {
        return false;
    }
    if (mapped_data_) {
        std::memcpy(buffer, mapped_data_ + offset, size);
        return true;
    }
    if (fd_ < 0) return false;
    return pread(fd_, buffer, size, static_cast<off_t>(offset)) ==
           static_cast<ssize_t>(size);
}

}  // namespace explorgdb
