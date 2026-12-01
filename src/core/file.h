// Read-only random-access file. The default implementation uses <cstdio>, which is
// available on every target we care about, so it lives in core.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "core/result.h"

namespace tg {

class IFile {
 public:
  virtual ~IFile() = default;
  virtual uint64_t size() const = 0;
  // Reads exactly n bytes at off; fails if the range is outside the file.
  virtual Status read(uint64_t off, void* dst, size_t n) = 0;
};

Result<std::unique_ptr<IFile>> open_file(const std::string& path);

}  // namespace tg
