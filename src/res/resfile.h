// TopGun ".bin" resource container.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/file.h"
#include "core/result.h"

namespace tg {

struct IndexEntry {
  uint16_t type;
  uint32_t offset;  // absolute file offset (types 1..10) or key-5 blob offset (11..20)
  uint32_t size;
};

struct KeyRes {
  uint32_t offset, size;
};

constexpr int kNumKeys = 14;
constexpr size_t kHeaderSize = 0x162;
// ResFile's error for a file of a release built on the newer engine (a longer header). Callers
// recognise it as the end of the error message (open_path puts the path in front).
constexpr const char* kUnsupportedReleaseError = "header: unsupported release";

inline bool is_blob_type(uint16_t t) { return t > 10 && t < 21; }

class ResFile {
 public:
  static Result<std::unique_ptr<ResFile>> open(std::unique_ptr<IFile> file);
  static Result<std::unique_ptr<ResFile>> open_path(const std::string& path);

  const std::array<KeyRes, kNumKeys>& keys() const { return keys_; }
  const std::vector<IndexEntry>& index() const { return index_; }
  const std::vector<uint8_t>& blob() const { return key_data_[5]; }
  const std::vector<uint8_t>& palette_entries() const { return key_data_[6]; }
  // Keys 3, 4, 5, 6, 10, 11, 12 are loaded at open; other keys return an empty vector.
  const std::vector<uint8_t>& key_data(int k) const;

  uint16_t string_var_count() const { return string_vars_; }
  uint16_t spare_slots() const { return spare_slots_; }

  // Whole resource: types 1..10 read from the file, 11..20 copied from the blob.
  Result<std::vector<uint8_t>> read_resource(uint16_t index);
  // First min(n, size) bytes of a resource.
  Result<std::vector<uint8_t>> read_resource_prefix(uint16_t index, size_t n);
  // Zero-copy view of a type 11..20 resource.
  Result<std::pair<const uint8_t*, size_t>> blob_slice(uint16_t index) const;

  std::vector<std::string> plugin_names() const;              // key 10
  std::map<uint16_t, std::string> const_strings() const;      // key 4, by byte offset

 private:
  ResFile() = default;
  Status load();

  std::unique_ptr<IFile> file_;
  std::array<KeyRes, kNumKeys> keys_{};
  std::vector<IndexEntry> index_;
  std::array<std::vector<uint8_t>, kNumKeys> key_data_;
  uint16_t string_vars_ = 0;
  uint16_t spare_slots_ = 0;
};

}  // namespace tg
