// Reading of the original game's Graphics/ and Audio/ folders.
//
// The port ships no art or sound. It loads them from a user's own copy of the
// game, from the usual RGSS2 folders:
//
//   Graphics/{Animations,Battlers,Characters,Faces,Parallaxes,Pictures,System}
//   Audio/{BGM,BGS,ME,SE}
//
// PNG images are decoded to RGBA8. WAV and OGG Vorbis audio are decoded
// to 16-bit PCM. MIDI files are opened and their headers are read (sample
// rate, channels, length); their audio is not decoded.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace asset {

struct Image {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;   // width * height * 4 bytes, R G B A
    bool valid() const {
        return width > 0 && height > 0 &&
               rgba.size() == static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    }
};

struct Sound {
    std::string format;          // "wav", "ogg"
    int channels = 0;
    int sampleRate = 0;
    int bitsPerSample = 0;
    double seconds = 0.0;
    std::vector<int16_t> samples;   // interleaved PCM; WAV and OGG
};

// Low-level decoders. Return false and fill `error` on bad data.
bool decodePng(const std::vector<uint8_t> &data, Image &out, std::string &error);
bool decodeSound(const std::vector<uint8_t> &data, Sound &out, std::string &error);

// Reads a whole file into memory.
bool readFile(const std::string &path, std::vector<uint8_t> &data, std::string &error);

std::string describe(const Image &image);
std::string describe(const Sound &sound);

struct AssetEntry {
    std::string kind;        // "graphic" or "audio"
    std::string folder;      // e.g. "Characters", "BGM"
    std::string name;        // RGSS file name, without extension
    std::string path;        // resolved absolute path, empty if not found
    std::string display;     // path relative to the asset folder
    bool okay = false;
    std::string info;        // "128x256 RGBA" / "ogg 44100 Hz, 2 ch, 60.2 s"
    std::string error;
};

// Finds, reads and caches assets in a game copy.
class Loader {
public:
    // `dataDir` holds the .rvdata files. `assetDir` holds Graphics/ and Audio/;
    // when empty it is the same folder as `dataDir`.
    void setDirs(const std::string &dataDir, const std::string &assetDir);

    const std::string &dataDir() const { return dataDir_; }
    const std::string &assetDir() const { return assetDir_; }

    // Full path of an asset, or "" when it is not in the copy.
    std::string findGraphic(const std::string &folder, const std::string &name) const;
    std::string findAudio(const std::string &folder, const std::string &name) const;

    // Cached load. Returns nullptr and fills `error` when the file is missing
    // or cannot be decoded.
    const Image *image(const std::string &folder, const std::string &name,
                       std::string *error = nullptr);
    const Sound *sound(const std::string &folder, const std::string &name,
                       std::string *error = nullptr);
    // Like sound(), but shares ownership of the decoded clip. The mixer keeps
    // it alive while it plays, so forgetSound can drop the loader's reference
    // without copying or freeing a track that is still playing.
    std::shared_ptr<const Sound> soundShared(const std::string &folder, const std::string &name,
                                             std::string *error = nullptr);

    // Frees a decoded image or sound that the caller no longer needs. The
    // renderer copies pixels into textures; the mixer shares the sound's
    // buffer until the channel is replaced or stopped. This keeps memory low
    // while a game uses many large character sheets or long music tracks.
    void forgetImage(const std::string &folder, const std::string &name);
    void forgetSound(const std::string &folder, const std::string &name);

    AssetEntry probeGraphic(const std::string &folder, const std::string &name);
    AssetEntry probeAudio(const std::string &folder, const std::string &name);

    // Failed image/sound loads since setDirs, keyed by "Folder/Name".
    const std::map<std::string, std::string> &imageErrors() const { return imageErrors_; }
    const std::map<std::string, std::string> &soundErrors() const { return soundErrors_; }

private:
    std::string relative(const std::string &path) const;

    std::string dataDir_, assetDir_;
    std::map<std::string, std::unique_ptr<Image>> images_;
    std::map<std::string, std::shared_ptr<Sound>> sounds_;
    std::map<std::string, std::string> imageErrors_, soundErrors_;
};

} // namespace asset
