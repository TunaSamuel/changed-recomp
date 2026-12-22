// SDL2 audio output with four channels: BGM, BGS, ME and SE.
//
// The port reads sound files from the player's game copy. WAV, OGG Vorbis and
// WAV and OGG files are decoded and played. Other formats fail with a clear
// that instead of staying silent.
#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include <SDL.h>

#include "asset/asset.h"

namespace platform {

enum class AudioChannel {
    Bgm = 0,   // background music, loops
    Bgs,       // background sound, loops
    Me,        // music effect, one shot
    Se,        // sound effect, one shot
    Count
};

const char *audioChannelName(AudioChannel channel);

class Audio {
public:
    ~Audio();

    // Opens the default audio device (16-bit stereo, 44.1 kHz). Returns false
    // and fills `error` when there is no usable device.
    bool init(std::string &error);
    void shutdown();

    // Starts a shared decoded clip on a channel without copying its samples.
    // BGM and BGS loop by default; ME and SE play once. A new sound replaces
    // the old one on that channel, and the voice keeps the clip alive until it
    // ends or another sound replaces it. `rate` is the playback speed: 1.0 is
    // normal, 0.5 is one octave down and 1.5 is the game's highest pitch.
    bool play(AudioChannel channel, std::shared_ptr<const asset::Sound> sound, bool loop = false,
              float volume = 1.0f, float rate = 1.0f, std::string *error = nullptr);

    // Reads and plays a WAV or OGG file. Other formats fail with a clear
    // message.
    bool playFile(AudioChannel channel, const std::string &path, bool loop,
                  std::string &error);

    void stop(AudioChannel channel);
    void stopAll();
    bool playing(AudioChannel channel) const;

    // Pauses a voice where it is, without losing the play position. A resume
    // continues from that point. A ME uses this to pause the BGM.
    void setPaused(AudioChannel channel, bool paused);
    bool paused(AudioChannel channel) const;

    void setVolume(AudioChannel channel, float volume);
    float volume(AudioChannel channel) const;
    // Changes the playback speed of a sound that is already playing.
    void setRate(AudioChannel channel, float rate);

    void setMasterVolume(float volume);
    float masterVolume() const { return master_.load(); }

    int sampleRate() const { return spec_.freq; }
    int deviceChannels() const { return spec_.channels; }
    const char *driver() const { return driver_; }

    // Total frames the mixer has produced. Proves that the device callback ran.
    unsigned long long mixedFrames() const { return mixed_.load(); }

private:
    static void callback(void *user, Uint8 *stream, int length);
    void mix(Sint16 *out, int frames);

    struct Voice {
        std::shared_ptr<const asset::Sound> sound;
        size_t frames = 0;         // sample frames in the clip
        double position = 0.0;     // play position in sample frames
        int sampleRate = 0;
        int channels = 0;
        std::atomic<float> volume{1.0f};
        std::atomic<double> rate{1.0};     // playback speed from the game's pitch
        std::atomic<bool> paused{false};
        bool loop = false;
        std::atomic<bool> playing{false};   // read by the UI thread
    };

    SDL_AudioDeviceID device_ = 0;
    SDL_AudioSpec spec_{};
    Voice voices_[static_cast<int>(AudioChannel::Count)];
    std::atomic<float> master_{1.0f};
    const char *driver_ = "";
    std::atomic<unsigned long long> mixed_{0};
};

} // namespace platform
