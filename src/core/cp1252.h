// Windows-1252 <-> UTF-8 conversion. Game text is stored as cp1252 bytes.
#pragma once

#include <string>
#include <string_view>

namespace tg {

std::string cp1252_to_utf8(std::string_view s);
// Code points with no cp1252 byte (and malformed UTF-8) are dropped.
std::string utf8_to_cp1252(std::string_view s);

}  // namespace tg
