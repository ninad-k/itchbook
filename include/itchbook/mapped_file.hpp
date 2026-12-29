// Read-only memory-mapped file.
//
// A full-day ITCH capture is several gigabytes. Mapping it lets the decoder
// walk the bytes in place with the kernel paging them in, instead of copying
// the file through a read buffer.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>

namespace itchbook {

class MappedFile {
 public:
  MappedFile() = default;

  /// Maps the whole file. Throws std::system_error on failure.
  explicit MappedFile(const std::filesystem::path& path);

  ~MappedFile();

  MappedFile(MappedFile&& other) noexcept;
  MappedFile& operator=(MappedFile&& other) noexcept;
  MappedFile(const MappedFile&) = delete;
  MappedFile& operator=(const MappedFile&) = delete;

  [[nodiscard]] std::span<const std::uint8_t> bytes() const noexcept { return {data_, size_}; }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

 private:
  void reset() noexcept;

  const std::uint8_t* data_ = nullptr;
  std::size_t size_ = 0;
#if defined(_WIN32)
  void* file_ = nullptr;     // HANDLE
  void* mapping_ = nullptr;  // HANDLE
#else
  int fd_ = -1;
#endif
};

}  // namespace itchbook
