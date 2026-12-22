#include "asset.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "rgss/inflate.h"

// OGG uses stb_vorbis (compiled as C). WAV is decoded below.
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

namespace fs = std::filesystem;

namespace asset {
namespace {

uint32_t be32(const uint8_t *p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
uint32_t le32(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
uint16_t le16(const uint8_t *p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
uint16_t be16(const uint8_t *p) { return (uint16_t(p[0]) << 8) | p[1]; }
std::string toLower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

// ---------------------------------------------------------------------------
// PNG
// ---------------------------------------------------------------------------
bool decodePng(const std::vector<uint8_t> &data, Image &out, std::string &error) {
    static const uint8_t signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (data.size() < 8 || std::memcmp(data.data(), signature, 8) != 0) {
        error = "not a PNG file";
        return false;
    }

    int width = 0, height = 0, bitDepth = 0, colorType = -1, interlace = 0;
    std::vector<uint8_t> palette, transparency, idat;
    size_t pos = 8;
    while (pos + 8 <= data.size()) {
        uint32_t length = be32(&data[pos]);
        std::string type(reinterpret_cast<const char *>(&data[pos + 4]), 4);
        pos += 8;
        if (length > data.size() - pos) {
            error = "truncated PNG chunk";
            return false;
        }
        const uint8_t *chunk = &data[pos];
        if (type == "IHDR") {
            if (length < 13) {
                error = "short IHDR chunk";
                return false;
            }
            width = static_cast<int>(be32(chunk));
            height = static_cast<int>(be32(chunk + 4));
            bitDepth = chunk[8];
            colorType = chunk[9];
            if (chunk[10] != 0 || chunk[11] != 0) {
                error = "unsupported PNG compression or filter method";
                return false;
            }
            interlace = chunk[12];
        } else if (type == "PLTE") {
            palette.assign(chunk, chunk + length);
        } else if (type == "tRNS") {
            transparency.assign(chunk, chunk + length);
        } else if (type == "IDAT") {
            idat.insert(idat.end(), chunk, chunk + length);
        } else if (type == "IEND") {
            break;
        }
        pos += length + 4;   // skip CRC
    }

    if (width <= 0 || height <= 0) {
        error = "PNG has no valid header";
        return false;
    }
    // Reject corrupt or hostile headers before multiplying dimensions. The
    // game's art is far smaller than this; the limit leaves room for large mod
    // textures while preventing overflow and huge allocations.
    if (width > 32768 || height > 32768 ||
        static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > 64ull * 1024ull * 1024ull) {
        error = "PNG dimensions are too large";
        return false;
    }
    if (interlace != 0) {
        error = "interlaced PNG is not supported";
        return false;
    }
    if (!(bitDepth == 1 || bitDepth == 2 || bitDepth == 4 || bitDepth == 8 || bitDepth == 16)) {
        error = "unsupported PNG bit depth";
        return false;
    }
    int channels = 0;
    switch (colorType) {
    case 0: channels = 1; break;   // gray
    case 2: channels = 3; break;   // RGB
    case 3: channels = 1; break;   // palette
    case 4: channels = 2; break;   // gray + alpha
    case 6: channels = 4; break;   // RGBA
    default:
        error = "unsupported PNG color type";
        return false;
    }
    if (colorType == 3 && palette.empty()) {
        error = "palette PNG without PLTE chunk";
        return false;
    }
    if (idat.empty()) {
        error = "PNG has no image data";
        return false;
    }

    std::string inflated;
    try {
        inflated = rgss::zlibInflate(idat.data(), idat.size());
    } catch (const std::exception &e) {
        error = std::string("PNG zlib error: ") + e.what();
        return false;
    }
    const auto *raw = reinterpret_cast<const uint8_t *>(inflated.data());

    size_t rowBytes = (static_cast<size_t>(width) * channels * bitDepth + 7) / 8;
    size_t needed = (rowBytes + 1) * static_cast<size_t>(height);
    if (inflated.size() < needed) {
        error = "PNG image data is too short";
        return false;
    }

    size_t bpp = std::max<size_t>(1, (static_cast<size_t>(channels) * bitDepth + 7) / 8);
    std::vector<uint8_t> pixels(rowBytes * static_cast<size_t>(height));
    for (int y = 0; y < height; ++y) {
        const uint8_t *src = raw + (rowBytes + 1) * static_cast<size_t>(y);
        int filter = src[0];
        ++src;
        uint8_t *dst = &pixels[rowBytes * static_cast<size_t>(y)];
        const uint8_t *prev = y > 0 ? &pixels[rowBytes * static_cast<size_t>(y - 1)] : nullptr;
        for (size_t i = 0; i < rowBytes; ++i) {
            int a = i >= bpp ? dst[i - bpp] : 0;
            int b = prev ? prev[i] : 0;
            int c = (prev && i >= bpp) ? prev[i - bpp] : 0;
            int value = src[i];
            switch (filter) {
            case 0: break;
            case 1: value += a; break;
            case 2: value += b; break;
            case 3: value += (a + b) / 2; break;
            case 4: {
                int p = a + b - c;
                int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                value += (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
                break;
            }
            default:
                error = "unknown PNG filter type";
                return false;
            }
            dst[i] = static_cast<uint8_t>(value);
        }
    }

    const uint32_t maxValue = (1u << bitDepth) - 1;
    auto sample = [&](int y, int x, int channel) -> uint32_t {
        size_t index = static_cast<size_t>(x) * channels + channel;
        size_t offset = rowBytes * static_cast<size_t>(y);
        if (bitDepth == 8) return pixels[offset + index];
        if (bitDepth == 16) return (uint32_t(pixels[offset + index * 2]) << 8) | pixels[offset + index * 2 + 1];
        size_t bit = index * bitDepth;
        int shift = 8 - bitDepth - static_cast<int>(bit % 8);
        return (pixels[offset + bit / 8] >> shift) & maxValue;
    };
    auto to8 = [&](uint32_t value) -> uint8_t {
        if (bitDepth == 8) return static_cast<uint8_t>(value);
        if (bitDepth == 16) return static_cast<uint8_t>(value >> 8);
        return static_cast<uint8_t>(value * 255 / maxValue);
    };

    uint32_t trnsGray = 0, trnsR = 0, trnsG = 0, trnsB = 0;
    bool hasTrns = false;
    if (colorType == 0 && transparency.size() >= 2) {
        trnsGray = be16(transparency.data());
        hasTrns = true;
    } else if (colorType == 2 && transparency.size() >= 6) {
        trnsR = be16(&transparency[0]);
        trnsG = be16(&transparency[2]);
        trnsB = be16(&transparency[4]);
        hasTrns = true;
    }

    out.width = width;
    out.height = height;
    out.rgba.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4, 255);

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            uint8_t *dst = &out.rgba[(static_cast<size_t>(y) * width + x) * 4];
            uint8_t r = 0, g = 0, b = 0, a = 255;
            switch (colorType) {
            case 0: {
                uint32_t gray = sample(y, x, 0);
                r = g = b = to8(gray);
                if (hasTrns && gray == trnsGray) a = 0;
                break;
            }
            case 2: {
                uint32_t rr = sample(y, x, 0), gg = sample(y, x, 1), bb = sample(y, x, 2);
                r = to8(rr);
                g = to8(gg);
                b = to8(bb);
                if (hasTrns && rr == trnsR && gg == trnsG && bb == trnsB) a = 0;
                break;
            }
            case 3: {
                size_t index = sample(y, x, 0);
                if (index * 3 + 2 < palette.size()) {
                    r = palette[index * 3];
                    g = palette[index * 3 + 1];
                    b = palette[index * 3 + 2];
                }
                a = index < transparency.size() ? transparency[index] : 255;
                break;
            }
            case 4: {
                r = g = b = to8(sample(y, x, 0));
                a = to8(sample(y, x, 1));
                break;
            }
            case 6: {
                r = to8(sample(y, x, 0));
                g = to8(sample(y, x, 1));
                b = to8(sample(y, x, 2));
                a = to8(sample(y, x, 3));
                break;
            }
            }
            dst[0] = r;
            dst[1] = g;
            dst[2] = b;
            dst[3] = a;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Audio
// ---------------------------------------------------------------------------
namespace {

bool decodeWav(const std::vector<uint8_t> &data, Sound &out, std::string &error) {
    if (data.size() < 12 || std::memcmp(data.data(), "RIFF", 4) != 0 ||
        std::memcmp(data.data() + 8, "WAVE", 4) != 0) {
        error = "not a WAV file";
        return false;
    }
    int format = 0, channels = 0, bits = 0, sampleRate = 0, blockAlign = 0;
    size_t dataOffset = 0, dataSize = 0;
    size_t pos = 12;
    while (pos + 8 <= data.size()) {
        char id[5] = {0};
        std::memcpy(id, &data[pos], 4);
        uint32_t size = le32(&data[pos + 4]);
        size_t body = pos + 8;
        if (body + size > data.size()) size = static_cast<uint32_t>(data.size() - body);
        if (std::memcmp(id, "fmt ", 4) == 0 && size >= 16) {
            format = le16(&data[body]);
            channels = le16(&data[body + 2]);
            sampleRate = static_cast<int>(le32(&data[body + 4]));
            blockAlign = le16(&data[body + 12]);
            bits = le16(&data[body + 14]);
            if (format == 0xFFFE && size >= 26) format = le16(&data[body + 24]);
        } else if (std::memcmp(id, "data", 4) == 0) {
            dataOffset = body;
            dataSize = size;
        }
        pos = body + size + (size & 1);
    }
    if (channels <= 0 || sampleRate <= 0 || bits <= 0 || dataSize == 0) {
        error = "WAV file has no audio data";
        return false;
    }
    if (blockAlign <= 0) blockAlign = channels * bits / 8;
    if (blockAlign <= 0) blockAlign = 1;

    out = Sound{};
    out.format = "wav";
    out.channels = channels;
    out.sampleRate = sampleRate;
    out.bitsPerSample = bits;

    const uint8_t *src = &data[dataOffset];
    size_t frames = dataSize / static_cast<size_t>(blockAlign);
    out.seconds = static_cast<double>(frames) / sampleRate;

    if (format == 1) {   // integer PCM
        if (bits == 8) {
            out.samples.resize(dataSize);
            for (size_t i = 0; i < dataSize; ++i)
                out.samples[i] = static_cast<int16_t>((static_cast<int>(src[i]) - 128) * 256);
        } else if (bits == 16) {
            size_t count = dataSize / 2;
            out.samples.resize(count);
            for (size_t i = 0; i < count; ++i)
                out.samples[i] = static_cast<int16_t>(le16(src + i * 2));
        } else if (bits == 24) {
            size_t count = dataSize / 3;
            out.samples.resize(count);
            for (size_t i = 0; i < count; ++i) {
                int32_t v = int32_t(src[i * 3]) | (int32_t(src[i * 3 + 1]) << 8) |
                            (int32_t(src[i * 3 + 2]) << 16);
                if (v & 0x800000) v |= ~0xFFFFFF;
                out.samples[i] = static_cast<int16_t>(v >> 8);
            }
        } else if (bits == 32) {
            size_t count = dataSize / 4;
            out.samples.resize(count);
            for (size_t i = 0; i < count; ++i)
                out.samples[i] = static_cast<int16_t>(static_cast<int32_t>(le32(src + i * 4)) >> 16);
        } else {
            error = "unsupported WAV bit depth";
            return false;
        }
    } else if (format == 3 && bits == 32) {   // IEEE float
        size_t count = dataSize / 4;
        out.samples.resize(count);
        for (size_t i = 0; i < count; ++i) {
            uint32_t raw = le32(src + i * 4);
            float f;
            std::memcpy(&f, &raw, 4);
            if (!std::isfinite(f)) f = 0.0f;
            f = std::max(-1.0f, std::min(1.0f, f));
            out.samples[i] = static_cast<int16_t>(std::lround(f * 32767.0f));
        }
    } else {
        error = "unsupported WAV encoding (only PCM and float)";
        return false;
    }
    return true;
}

bool decodeOgg(const std::vector<uint8_t> &data, Sound &out, std::string &error) {
    if (data.size() > static_cast<size_t>(INT32_MAX)) {
        error = "OGG file is too large";
        return false;
    }
    int vorbisError = 0;
    stb_vorbis *vorbis =
        stb_vorbis_open_memory(data.data(), static_cast<int>(data.size()), &vorbisError, nullptr);
    if (!vorbis) {
        error = "cannot decode OGG Vorbis (error " + std::to_string(vorbisError) + ")";
        return false;
    }
    stb_vorbis_info info = stb_vorbis_get_info(vorbis);
    if (info.channels <= 0 || info.sample_rate <= 0) {
        stb_vorbis_close(vorbis);
        error = "OGG file has no audio";
        return false;
    }

    out = Sound{};
    out.format = "ogg";
    out.channels = info.channels;
    out.sampleRate = info.sample_rate;
    out.bitsPerSample = 16;

    unsigned int total = stb_vorbis_stream_length_in_samples(vorbis);
    if (total > 0) out.samples.reserve(static_cast<size_t>(total) * info.channels);
    const int chunkFrames = 4096;
    std::vector<short> chunk(static_cast<size_t>(chunkFrames) * info.channels);
    for (;;) {
        int frames = stb_vorbis_get_samples_short_interleaved(vorbis, info.channels, chunk.data(),
                                                              chunkFrames * info.channels);
        if (frames <= 0) break;
        out.samples.insert(out.samples.end(), chunk.begin(),
                           chunk.begin() + static_cast<size_t>(frames) * info.channels);
    }
    stb_vorbis_close(vorbis);
    if (out.samples.empty()) {
        error = "OGG file has no audio";
        return false;
    }
    out.seconds = static_cast<double>(out.samples.size() / info.channels) / info.sample_rate;
    return true;
}

} // namespace

bool decodeSound(const std::vector<uint8_t> &data, Sound &out, std::string &error) {
    if (data.size() >= 12 && std::memcmp(data.data(), "RIFF", 4) == 0)
        return decodeWav(data, out, error);
    if (data.size() >= 4 && std::memcmp(data.data(), "OggS", 4) == 0)
        return decodeOgg(data, out, error);
    error = "unknown audio format";
    return false;
}

bool readFile(const std::string &path, std::vector<uint8_t> &data, std::string &error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "cannot open " + path;
        return false;
    }
    file.seekg(0, std::ios::end);
    std::streamoff size = file.tellg();
    if (size < 0) {
        error = "cannot read " + path;
        return false;
    }
    file.seekg(0, std::ios::beg);
    data.resize(static_cast<size_t>(size));
    if (size > 0 && !file.read(reinterpret_cast<char *>(data.data()), size)) {
        error = "cannot read " + path;
        return false;
    }
    return true;
}

std::string describe(const Image &image) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%dx%d RGBA", image.width, image.height);
    return buf;
}

std::string describe(const Sound &sound) {
    char buf[128];
    if (sound.sampleRate > 0)
        std::snprintf(buf, sizeof buf, "%s %d Hz, %d ch, %.1f s", sound.format.c_str(),
                      sound.sampleRate, sound.channels, sound.seconds);
    else
        std::snprintf(buf, sizeof buf, "%s, %d ch", sound.format.c_str(), sound.channels);
    return buf;
}

// ---------------------------------------------------------------------------
// Path lookup
// ---------------------------------------------------------------------------
namespace {

bool regularFile(const fs::path &path) {
    std::error_code ec;
    return fs::is_regular_file(path, ec);
}

bool findFile(const fs::path &dir, const std::string &name, const std::vector<std::string> &exts,
              std::string &found) {
    if (name.empty()) return false;
    fs::path base = dir / name;
    for (const std::string &ext : exts) {
        fs::path candidate = base;
        candidate += ext;
        if (regularFile(candidate)) {
            found = candidate.string();
            return true;
        }
    }
    // Names without extension are the norm, but accept a full name too.
    if (regularFile(base)) {
        found = base.string();
        return true;
    }
    // Fall back to a case-insensitive match. Game copies often come from
    // Windows, where the file name case does not need to match.
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return false;
    std::string wanted = toLower(name);
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string file = it->path().filename().string();
        std::string lower = toLower(file);
        for (const std::string &ext : exts) {
            if (lower == wanted + ext) {
                found = it->path().string();
                return true;
            }
        }
        if (lower == wanted) {
            found = it->path().string();
            return true;
        }
    }
    return false;
}

} // namespace

void Loader::setDirs(const std::string &dataDir, const std::string &assetDir) {
    dataDir_ = dataDir;
    assetDir_ = assetDir.empty() ? dataDir : assetDir;
    images_.clear();
    sounds_.clear();
    imageErrors_.clear();
    soundErrors_.clear();
}

std::string Loader::findGraphic(const std::string &folder, const std::string &name) const {
    static const std::vector<std::string> exts = {".png", ".PNG", ".jpg", ".JPG", ".jpeg", ".bmp"};
    std::string found;
    if (findFile(assetDir_ + "/Graphics/" + folder, name, exts, found)) return found;
    return "";
}

std::string Loader::findAudio(const std::string &folder, const std::string &name) const {
    static const std::vector<std::string> exts = {".ogg", ".OGG", ".wav", ".WAV"};
    std::string found;
    if (findFile(assetDir_ + "/Audio/" + folder, name, exts, found)) return found;
    return "";
}

std::string Loader::relative(const std::string &path) const {
    if (!assetDir_.empty() && path.compare(0, assetDir_.size(), assetDir_) == 0) {
        size_t start = assetDir_.size();
        if (start < path.size() && (path[start] == '/' || path[start] == '\\')) ++start;
        return path.substr(start);
    }
    return path;
}

const Image *Loader::image(const std::string &folder, const std::string &name, std::string *error) {
    std::string key = folder + "/" + name;
    auto cached = images_.find(key);
    if (cached != images_.end()) return cached->second.get();
    auto failed = imageErrors_.find(key);
    if (failed != imageErrors_.end()) {
        if (error) *error = failed->second;
        return nullptr;
    }
    std::string path = findGraphic(folder, name);
    if (path.empty()) {
        imageErrors_[key] = "not found in " + assetDir_ + "/Graphics/" + folder;
        if (error) *error = imageErrors_[key];
        return nullptr;
    }
    std::vector<uint8_t> data;
    std::string err;
    auto image = std::make_unique<Image>();
    if (!readFile(path, data, err) || !decodePng(data, *image, err)) {
        imageErrors_[key] = path + ": " + err;
        if (error) *error = imageErrors_[key];
        return nullptr;
    }
    auto inserted = images_.emplace(key, std::move(image));
    return inserted.first->second.get();
}

const Sound *Loader::sound(const std::string &folder, const std::string &name, std::string *error) {
    auto sound = soundShared(folder, name, error);
    return sound.get();
}

std::shared_ptr<const Sound> Loader::soundShared(const std::string &folder, const std::string &name,
                                                 std::string *error) {
    std::string key = folder + "/" + name;
    auto cached = sounds_.find(key);
    if (cached != sounds_.end()) return cached->second;
    auto failed = soundErrors_.find(key);
    if (failed != soundErrors_.end()) {
        if (error) *error = failed->second;
        return nullptr;
    }
    std::string path = findAudio(folder, name);
    if (path.empty()) {
        soundErrors_[key] = "not found in " + assetDir_ + "/Audio/" + folder;
        if (error) *error = soundErrors_[key];
        return nullptr;
    }
    std::vector<uint8_t> data;
    std::string err;
    auto sound = std::make_shared<Sound>();
    if (!readFile(path, data, err) || !decodeSound(data, *sound, err)) {
        soundErrors_[key] = path + ": " + err;
        if (error) *error = soundErrors_[key];
        return nullptr;
    }
    auto inserted = sounds_.emplace(key, std::move(sound));
    return inserted.first->second;
}

void Loader::forgetImage(const std::string &folder, const std::string &name) {
    images_.erase(folder + "/" + name);
}

void Loader::forgetSound(const std::string &folder, const std::string &name) {
    sounds_.erase(folder + "/" + name);
}

AssetEntry Loader::probeGraphic(const std::string &folder, const std::string &name) {
    AssetEntry entry;
    entry.kind = "graphic";
    entry.folder = folder;
    entry.name = name;
    entry.path = findGraphic(folder, name);
    if (entry.path.empty()) {
        entry.display = "Graphics/" + folder + "/" + name;
        entry.error = "not found";
        return entry;
    }
    entry.display = relative(entry.path);
    std::string error;
    if (const Image *image = this->image(folder, name, &error)) {
        entry.okay = true;
        entry.info = describe(*image);
    } else {
        entry.error = error;
    }
    return entry;
}

AssetEntry Loader::probeAudio(const std::string &folder, const std::string &name) {
    AssetEntry entry;
    entry.kind = "audio";
    entry.folder = folder;
    entry.name = name;
    entry.path = findAudio(folder, name);
    if (entry.path.empty()) {
        entry.display = "Audio/" + folder + "/" + name;
        entry.error = "not found";
        return entry;
    }
    entry.display = relative(entry.path);
    std::string error;
    if (const Sound *sound = this->sound(folder, name, &error)) {
        entry.okay = true;
        entry.info = describe(*sound);
    } else {
        entry.error = error;
    }
    return entry;
}

} // namespace asset
