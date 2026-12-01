#include "core/fsutil.h"

#include <cstdio>

#ifdef _WIN32
#include <filesystem>
#include <system_error>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace tg::fsx {

#ifdef _WIN32

bool is_file(const std::string& path) {
  std::error_code ec;
  return !path.empty() && std::filesystem::is_regular_file(path, ec);
}

bool is_dir(const std::string& path) {
  std::error_code ec;
  return !path.empty() && std::filesystem::is_directory(path, ec);
}

bool make_dirs(const std::string& path) {
  if (path.empty()) return false;
  std::error_code ec;
  std::filesystem::create_directories(path, ec);
  return is_dir(path);
}

bool remove_file(const std::string& path) {
  std::error_code ec;
  return is_file(path) && std::filesystem::remove(path, ec);
}

bool remove_dir(const std::string& path) {
  std::error_code ec;
  return is_dir(path) && std::filesystem::remove(path, ec);
}

bool copy_file(const std::string& from, const std::string& to) {
  std::error_code ec;
  return std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, ec);
}

#else

namespace {
bool stat_mode(const std::string& path, bool want_dir) {
  struct stat st;
  if (path.empty() || ::stat(path.c_str(), &st) != 0) return false;
  return want_dir ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode);
}
bool gone(const std::string& path) {
  struct stat st;
  return ::stat(path.c_str(), &st) != 0;
}
}  // namespace

bool is_file(const std::string& path) { return stat_mode(path, false); }
bool is_dir(const std::string& path) { return stat_mode(path, true); }

bool make_dirs(const std::string& path) {
  if (path.empty()) return false;
  // Each prefix ending before a '/', then the whole path; a prefix that exists, ends in '/' or is
  // a device name (ends in ':') is skipped.
  for (size_t i = 0; i <= path.size(); i++) {
    if (i != path.size() && path[i] != '/') continue;
    if (i == 0) continue;
    const std::string prefix = path.substr(0, i);
    if (prefix.back() == '/' || prefix.back() == ':' || is_dir(prefix)) continue;
    if (::mkdir(prefix.c_str(), 0777) != 0 && !is_dir(prefix)) return false;
  }
  return is_dir(path);
}

bool remove_file(const std::string& path) {
  if (!is_file(path)) return false;
  std::remove(path.c_str());  // success is judged below, see the header
  return gone(path);
}

bool remove_dir(const std::string& path) {
  if (!is_dir(path)) return false;
  ::rmdir(path.c_str());  // as above
  return gone(path);
}

bool copy_file(const std::string& from, const std::string& to) {
  std::FILE* in = std::fopen(from.c_str(), "rb");
  if (!in) return false;
  std::FILE* out = std::fopen(to.c_str(), "wb");
  if (!out) {
    std::fclose(in);
    return false;
  }
  bool ok = true;
  char buf[16384];
  for (;;) {
    const size_t n = std::fread(buf, 1, sizeof buf, in);
    if (n > 0 && std::fwrite(buf, 1, n, out) != n) {
      ok = false;
      break;
    }
    if (n < sizeof buf) {
      ok = ok && !std::ferror(in);
      break;
    }
  }
  std::fclose(in);
  if (std::fclose(out) != 0) ok = false;
  if (!ok) remove_file(to);
  return ok;
}

#endif

}  // namespace tg::fsx
