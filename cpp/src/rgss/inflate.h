// Small zlib/deflate decompressor (RFC 1950/1951), no external libraries.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rgss {

// Decompresses a zlib stream. Throws std::runtime_error on corrupt data.
std::string zlibInflate(const uint8_t *data, size_t size);

} // namespace rgss
