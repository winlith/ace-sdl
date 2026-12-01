#include "res/resfile.h"

#include <algorithm>

#include "core/byte_reader.h"

namespace tg {

namespace {

constexpr uint16_t kMagic = 0x4C37;      // "7L"
constexpr uint16_t kSignature = 0x3631;  // "16"
constexpr uint16_t kVersion = 2;
constexpr size_t kNewerHeaderSize = 0x1A2;   // the newer engine's header
constexpr size_t kPrefixSize = 6;             // magic, header size, signature
constexpr size_t kKeyTable = 0xF2;
constexpr int kLoadedKeys[] = {3, 4, 5, 6, 10, 11, 12};

const std::vector<uint8_t>& empty_vec() {
  static const std::vector<uint8_t> e;
  return e;
}

bool range_ok(uint64_t off, uint64_t size, uint64_t total) {
  return off <= total && total - off >= size;
}

}  // namespace

Result<std::unique_ptr<ResFile>> ResFile::open(std::unique_ptr<IFile> file) {
  std::unique_ptr<ResFile> r(new ResFile());
  r->file_ = std::move(file);
  Status s = r->load();
  if (!s) return s.error();
  return Result<std::unique_ptr<ResFile>>::ok(std::move(r));
}

Result<std::unique_ptr<ResFile>> ResFile::open_path(const std::string& path) {
  auto f = open_file(path);
  if (!f) return f.error();
  auto r = open(f.take());
  if (!r) return Error{path + ": " + r.error().message};
  return r;
}

Status ResFile::load() {
  const uint64_t fsize = file_->size();
  // The magic, the signature and the header's size come first: the size says what follows.
  if (fsize < kPrefixSize) return Status::fail("header: file truncated");
  uint8_t prefix[kPrefixSize];
  if (Status s = file_->read(0, prefix, kPrefixSize); !s)
    return Status::fail("header: " + s.error().message);
  ByteReader pr(prefix, kPrefixSize);
  uint16_t magic = 0, hsize = 0, sig = 0;
  pr.u16(0, magic);
  pr.u16(2, hsize);
  pr.u16(4, sig);
  if (magic != kMagic) return Status::fail("header: bad magic");
  if (sig != kSignature) return Status::fail("header: bad signature");
  const size_t header_size = hsize;
  if (header_size != kHeaderSize && header_size != kNewerHeaderSize)
    return Status::fail("header: unsupported header size " + std::to_string(hsize));
  if (fsize < header_size) return Status::fail("header: file truncated");
  if (header_size == kNewerHeaderSize) return Status::fail(kUnsupportedReleaseError);

  std::vector<uint8_t> h(header_size);
  if (Status s = file_->read(0, h.data(), h.size()); !s) return Status::fail("header: " + s.error().message);
  ByteReader hr(h.data(), h.size());

  uint16_t ver = 0;
  hr.u16(0x56, ver);
  if (ver != kVersion) return Status::fail("header: unsupported version " + std::to_string(ver));
  unsigned sum = 0;
  for (uint8_t b : h) sum += b;  // the header's bytes sum to 0 mod 256
  if (sum & 0xFF) return Status::fail("header: bad checksum");
  hr.u16(0xE8, spare_slots_);
  hr.u16(0xEA, string_vars_);

  for (int k = 0; k < kNumKeys; k++) {
    hr.u32(kKeyTable + 8 * k, keys_[k].offset);
    hr.u32(kKeyTable + 8 * k + 4, keys_[k].size);
    if (keys_[k].size && !range_ok(keys_[k].offset, keys_[k].size, fsize))
      return Status::fail("key " + std::to_string(k) + ": past end of file");
  }

  // Index (key 0).
  if (keys_[0].size % 10) return Status::fail("index: size not a multiple of 10");
  std::vector<uint8_t> idx(keys_[0].size);
  if (Status s = file_->read(keys_[0].offset, idx.data(), idx.size()); !s)
    return Status::fail("index: " + s.error().message);
  ByteReader ir(idx.data(), idx.size());
  index_.resize(idx.size() / 10);
  for (size_t i = 0; i < index_.size(); i++) {
    ir.u16(10 * i, index_[i].type);
    ir.u32(10 * i + 2, index_[i].offset);
    ir.u32(10 * i + 6, index_[i].size);
  }

  for (int k : kLoadedKeys) {
    if (!keys_[k].size) continue;
    key_data_[k].resize(keys_[k].size);
    if (Status s = file_->read(keys_[k].offset, key_data_[k].data(), keys_[k].size); !s)
      return Status::fail("key " + std::to_string(k) + ": " + s.error().message);
  }

  const uint64_t blob_size = key_data_[5].size();
  for (size_t i = 0; i < index_.size(); i++) {
    const auto& e = index_[i];
    if (e.type == 0) continue;  // empty slot
    bool ok = is_blob_type(e.type) ? range_ok(e.offset, e.size, blob_size)
                                   : range_ok(e.offset, e.size, fsize);
    if (!ok)
      return Status::fail("resource " + std::to_string(i) + " (type " + std::to_string(e.type) +
                          "): past end of " + (is_blob_type(e.type) ? "blob" : "file"));
  }
  return Status::success();
}

const std::vector<uint8_t>& ResFile::key_data(int k) const {
  if (k < 0 || k >= kNumKeys) return empty_vec();
  return key_data_[k];
}

Result<std::vector<uint8_t>> ResFile::read_resource_prefix(uint16_t index, size_t n) {
  if (index >= index_.size()) return Error{"resource " + std::to_string(index) + ": no such index"};
  const auto& e = index_[index];
  const size_t len = std::min<size_t>(n, e.size);
  if (is_blob_type(e.type)) {
    const auto& b = key_data_[5];
    return Result<std::vector<uint8_t>>::ok(
        std::vector<uint8_t>(b.begin() + e.offset, b.begin() + e.offset + len));
  }
  std::vector<uint8_t> out(len);
  if (Status s = file_->read(e.offset, out.data(), len); !s)
    return Error{"resource " + std::to_string(index) + ": " + s.error().message};
  return Result<std::vector<uint8_t>>::ok(std::move(out));
}

Result<std::vector<uint8_t>> ResFile::read_resource(uint16_t index) {
  return read_resource_prefix(index, SIZE_MAX);
}

Result<std::pair<const uint8_t*, size_t>> ResFile::blob_slice(uint16_t index) const {
  using R = Result<std::pair<const uint8_t*, size_t>>;
  if (index >= index_.size()) return Error{"resource " + std::to_string(index) + ": no such index"};
  const auto& e = index_[index];
  if (!is_blob_type(e.type))
    return Error{"resource " + std::to_string(index) + ": type " + std::to_string(e.type) +
                 " is not stored in the blob"};
  return R::ok({key_data_[5].data() + e.offset, e.size});
}

std::vector<std::string> ResFile::plugin_names() const {
  std::vector<std::string> out;
  const auto& k = key_data_[10];
  size_t p = 0;
  while (p < k.size()) {
    size_t e = p;
    while (e < k.size() && k[e]) e++;
    if (e > p) out.emplace_back(k.begin() + p, k.begin() + e);
    p = e + 1;
  }
  return out;
}

std::map<uint16_t, std::string> ResFile::const_strings() const {
  std::map<uint16_t, std::string> out;
  const auto& k = key_data_[4];
  size_t p = 0;
  while (p < k.size()) {
    size_t e = p;
    while (e < k.size() && k[e]) e++;
    out[uint16_t(p)] = std::string(k.begin() + p, k.begin() + e);
    p = e + 1;
  }
  return out;
}

}  // namespace tg
