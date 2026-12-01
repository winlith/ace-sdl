// Plain file calls with bool results: making directories, deleting and copying. Calls that need
// no wrapper (reads, directory_iterator, is_regular_file with an error_code) use std::filesystem
// directly. Under _WIN32 these use std::filesystem; elsewhere POSIX stat/mkdir/rmdir/remove and
// stdio.
#pragma once

#include <string>

namespace tg::fsx {

bool is_file(const std::string& path);  // a regular file; never throws, false for a missing path
bool is_dir(const std::string& path);   // a directory; never throws

// Creates `path` and every missing parent, one single-level mkdir at a time. True when `path`
// is a directory afterwards (also when it already was).
bool make_dirs(const std::string& path);

// Deletes a regular file. Outside Windows, success is decided by looking afterwards whether the
// file is gone, not by remove()'s result. False for a missing path or a directory.
bool remove_file(const std::string& path);

// Removes an empty directory; success is decided by looking afterwards, as for remove_file.
bool remove_dir(const std::string& path);

// Copies the bytes of `from` to `to` (created or truncated) with fopen/fread/fwrite. No
// rename or temp file: a failure part way leaves a partial `to`, which is removed.
bool copy_file(const std::string& from, const std::string& to);

}  // namespace tg::fsx
