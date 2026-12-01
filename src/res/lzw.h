// Chunked LZW bitmap compression.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/result.h"

namespace tg {

// Decodes a chunk stream that must produce exactly expected_size bytes.
Result<std::vector<uint8_t>> lzw_decode(const uint8_t* src, size_t n, size_t expected_size);

}  // namespace tg
