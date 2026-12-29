#include "itchbook/mapped_file.hpp"

#include <system_error>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#endif

namespace itchbook {

#if defined(_WIN32)

namespace {
[[noreturn]] void fail(const char* what) {
  throw std::system_error(static_cast<int>(::GetLastError()), std::system_category(), what);
}
}  // namespace

MappedFile::MappedFile(const std::filesystem::path& path) {
  HANDLE file = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    fail("cannot open file");
  }
  file_ = file;

  LARGE_INTEGER size;
  if (!::GetFileSizeEx(file, &size)) {
    const DWORD error = ::GetLastError();
    reset();
    throw std::system_error(static_cast<int>(error), std::system_category(), "cannot stat file");
  }
  size_ = static_cast<std::size_t>(size.QuadPart);
  if (size_ == 0) {
    return;  // An empty file cannot be mapped; an empty span is the right view.
  }

  HANDLE mapping = ::CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
  if (mapping == nullptr) {
    const DWORD error = ::GetLastError();
    reset();
    throw std::system_error(static_cast<int>(error), std::system_category(), "cannot map file");
  }
  mapping_ = mapping;

  void* view = ::MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
  if (view == nullptr) {
    const DWORD error = ::GetLastError();
    reset();
    throw std::system_error(static_cast<int>(error), std::system_category(), "cannot map file");
  }
  data_ = static_cast<const std::uint8_t*>(view);
}

void MappedFile::reset() noexcept {
  if (data_ != nullptr) {
    ::UnmapViewOfFile(data_);
  }
  if (mapping_ != nullptr) {
    ::CloseHandle(static_cast<HANDLE>(mapping_));
  }
  if (file_ != nullptr) {
    ::CloseHandle(static_cast<HANDLE>(file_));
  }
  data_ = nullptr;
  size_ = 0;
  mapping_ = nullptr;
  file_ = nullptr;
}

MappedFile::MappedFile(MappedFile&& other) noexcept
    : data_(std::exchange(other.data_, nullptr)),
      size_(std::exchange(other.size_, 0)),
      file_(std::exchange(other.file_, nullptr)),
      mapping_(std::exchange(other.mapping_, nullptr)) {}

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept {
  if (this != &other) {
    reset();
    data_ = std::exchange(other.data_, nullptr);
    size_ = std::exchange(other.size_, 0);
    file_ = std::exchange(other.file_, nullptr);
    mapping_ = std::exchange(other.mapping_, nullptr);
  }
  return *this;
}

#else  // POSIX

MappedFile::MappedFile(const std::filesystem::path& path) {
  fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd_ < 0) {
    throw std::system_error(errno, std::generic_category(), "cannot open file");
  }

  struct stat info{};
  if (::fstat(fd_, &info) != 0) {
    const int error = errno;
    reset();
    throw std::system_error(error, std::generic_category(), "cannot stat file");
  }
  size_ = static_cast<std::size_t>(info.st_size);
  if (size_ == 0) {
    return;  // mmap rejects zero-length mappings; an empty span is the right view.
  }

  void* view = ::mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd_, 0);
  if (view == MAP_FAILED) {
    const int error = errno;
    reset();
    throw std::system_error(error, std::generic_category(), "cannot map file");
  }
  data_ = static_cast<const std::uint8_t*>(view);
  ::madvise(view, size_, MADV_SEQUENTIAL);
}

void MappedFile::reset() noexcept {
  if (data_ != nullptr) {
    ::munmap(const_cast<std::uint8_t*>(data_), size_);
  }
  if (fd_ >= 0) {
    ::close(fd_);
  }
  data_ = nullptr;
  size_ = 0;
  fd_ = -1;
}

MappedFile::MappedFile(MappedFile&& other) noexcept
    : data_(std::exchange(other.data_, nullptr)),
      size_(std::exchange(other.size_, 0)),
      fd_(std::exchange(other.fd_, -1)) {}

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept {
  if (this != &other) {
    reset();
    data_ = std::exchange(other.data_, nullptr);
    size_ = std::exchange(other.size_, 0);
    fd_ = std::exchange(other.fd_, -1);
  }
  return *this;
}

#endif

MappedFile::~MappedFile() { reset(); }

}  // namespace itchbook
