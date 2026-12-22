// Minimal PNG writer for screenshots and thumbnails.
//
// The port needs to write images, not only read them: screenshots, save-slot
// thumbnails and bug reports. This writer stores RGBA8 pixels without
// compression, so it needs no zlib. Files are larger than a normal encoder's,
// but they open in every viewer.
#pragma once

#include <string>

#include "asset/asset.h"

namespace asset {

// Writes `image` (RGBA8) to `path` as a PNG file. Returns false and fills
// `error` on a bad image or an I/O problem.
bool writePng(const std::string &path, const Image &image, std::string &error);

} // namespace asset
