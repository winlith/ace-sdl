#include "core/file.h"

#include <cstdio>

namespace tg {

namespace {

class StdFile : public IFile {
 public:
  StdFile(std::FILE* f, uint64_t size) : f_(f), size_(size) {}
  ~StdFile() override { std::fclose(f_); }

  uint64_t size() const override { return size_; }

  Status read(uint64_t off, void* dst, size_t n) override {
    if (off > size_ || size_ - off < n) return Status::fail("read past end of file");
    if (n == 0) return Status::success();
    // Game files are < 16 MB, so a long offset is always sufficient.
    if (std::fseek(f_, long(off), SEEK_SET) != 0) return Status::fail("seek failed");
    if (std::fread(dst, 1, n, f_) != n) return Status::fail("read failed");
    return Status::success();
  }

 private:
  std::FILE* f_;
  uint64_t size_;
};

}  // namespace

Result<std::unique_ptr<IFile>> open_file(const std::string& path) {
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return Error{"cannot open '" + path + "'"};
  if (std::fseek(f, 0, SEEK_END) != 0) {
    std::fclose(f);
    return Error{"cannot seek '" + path + "'"};
  }
  long sz = std::ftell(f);
  if (sz < 0) {
    std::fclose(f);
    return Error{"cannot size '" + path + "'"};
  }
  return Result<std::unique_ptr<IFile>>::ok(std::make_unique<StdFile>(f, uint64_t(sz)));
}

}  // namespace tg
