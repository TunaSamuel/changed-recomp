#include "audio.h"

#include <algorithm>
#include <cmath>

namespace platform {
namespace {

const int kDeviceRate = 44100;
const int kDeviceSamples = 512;
const float kMaxVolume = 1.0f;
const float kMinRate = 0.25f;
const float kMaxRate = 4.0f;

float clampVolume(float volume) { return std::max(0.0f, std::min(volume, kMaxVolume)); }
float clampRate(float rate) { return std::max(kMinRate, std::min(rate, kMaxRate)); }

} // namespace

const char *audioChannelName(AudioChannel channel) {
    switch (channel) {
    case AudioChannel::Bgm: return "BGM";
    case AudioChannel::Bgs: return "BGS";
    case AudioChannel::Me: return "ME";
    case AudioChannel::Se: return "SE";
    default: return "?";
    }
}

Audio::~Audio() { shutdown(); }

bool Audio::init(std::string &error) {
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        error = std::string("SDL_InitSubSystem(AUDIO) failed: ") + SDL_GetError();
        return false;
    }
    SDL_AudioSpec want{};
    want.freq = kDeviceRate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = kDeviceSamples;
    want.callback = &Audio::callback;
    want.userdata = this;

    device_ = SDL_OpenAudioDevice(nullptr, 0, &want, &spec_, 0);
    if (!device_) {
        error = std::string("cannot open audio device: ") + SDL_GetError();
        return false;
    }
    const char *driver = SDL_GetCurrentAudioDriver();
    driver_ = driver ? driver : "?";
    SDL_PauseAudioDevice(device_, 0);
    return true;
}

void Audio::shutdown() {
    if (!device_) return;
    SDL_CloseAudioDevice(device_);
    device_ = 0;
    for (Voice &voice : voices_) {
        voice.playing = false;
        voice.sound.reset();
    }
    (void)driver_;
}

bool Audio::playing(AudioChannel channel) const {
    return voices_[static_cast<int>(channel)].playing.load();
}

bool Audio::play(AudioChannel channel, std::shared_ptr<const asset::Sound> sound, bool loop,
                 float volume, float rate, std::string *error) {
    if (!device_) {
        if (error) *error = "no audio device";
        return false;
    }
    if (!sound || sound->samples.empty()) {
        if (error)
            *error = "cannot play " + (sound ? sound->format : std::string("sound")) +
                     "; no audio was decoded";
        return false;
    }
    if (sound->sampleRate <= 0 || sound->channels <= 0) {
        if (error) *error = "sound has no sample rate or channels";
        return false;
    }
    const size_t frames = sound->samples.size() / static_cast<size_t>(sound->channels);
    const int sampleRate = sound->sampleRate;
    const int channels = sound->channels;
    Voice &voice = voices_[static_cast<int>(channel)];
    // Swap the old clip out under the lock and free it after unlocking, so a
    // long track does not stall the audio callback.
    std::shared_ptr<const asset::Sound> old;
    SDL_LockAudioDevice(device_);
    old = std::move(voice.sound);
    voice.sound = std::move(sound);
    voice.frames = frames;
    voice.position = 0.0;
    voice.sampleRate = sampleRate;
    voice.channels = channels;
    voice.volume = clampVolume(volume);
    voice.rate = static_cast<double>(clampRate(rate));
    voice.paused = false;
    voice.loop = loop;
    voice.playing = true;
    SDL_UnlockAudioDevice(device_);
    return true;
}

bool Audio::playFile(AudioChannel channel, const std::string &path, bool loop, std::string &error) {
    std::vector<uint8_t> data;
    if (!asset::readFile(path, data, error)) return false;
    auto sound = std::make_shared<asset::Sound>();
    std::string decodeError;
    if (!asset::decodeSound(data, *sound, decodeError)) {
        error = path + ": " + decodeError;
        return false;
    }
    return play(channel, std::move(sound), loop, 1.0f, 1.0f, &error);
}

void Audio::stop(AudioChannel channel) {
    if (!device_) return;
    Voice &voice = voices_[static_cast<int>(channel)];
    std::shared_ptr<const asset::Sound> old;
    SDL_LockAudioDevice(device_);
    voice.playing = false;
    old = std::move(voice.sound);
    SDL_UnlockAudioDevice(device_);
    // `old` frees after the lock is released.
}

void Audio::stopAll() {
    for (int i = 0; i < static_cast<int>(AudioChannel::Count); ++i)
        stop(static_cast<AudioChannel>(i));
}

void Audio::setVolume(AudioChannel channel, float volume) {
    if (!device_) return;
    SDL_LockAudioDevice(device_);
    voices_[static_cast<int>(channel)].volume = clampVolume(volume);
    SDL_UnlockAudioDevice(device_);
}

float Audio::volume(AudioChannel channel) const {
    return voices_[static_cast<int>(channel)].volume.load();
}

void Audio::setRate(AudioChannel channel, float rate) {
    if (!device_) return;
    SDL_LockAudioDevice(device_);
    voices_[static_cast<int>(channel)].rate = static_cast<double>(clampRate(rate));
    SDL_UnlockAudioDevice(device_);
}

void Audio::setPaused(AudioChannel channel, bool paused) {
    voices_[static_cast<int>(channel)].paused = paused;
}

bool Audio::paused(AudioChannel channel) const {
    return voices_[static_cast<int>(channel)].paused.load();
}

void Audio::setMasterVolume(float volume) { master_ = clampVolume(volume); }

void Audio::callback(void *user, Uint8 *stream, int length) {
    Audio *audio = static_cast<Audio *>(user);
    if (!audio) return;
    int frames = length / static_cast<int>(sizeof(Sint16)) /
                 (audio->spec_.channels > 0 ? audio->spec_.channels : 2);
    SDL_memset(stream, 0, static_cast<size_t>(length));
    audio->mix(reinterpret_cast<Sint16 *>(stream), frames);
    audio->mixed_ += static_cast<unsigned long long>(frames > 0 ? frames : 0);
}

void Audio::mix(Sint16 *out, int frames) {
    const int outChannels = spec_.channels > 0 ? spec_.channels : 2;
    const double deviceRate = spec_.freq > 0 ? spec_.freq : kDeviceRate;
    for (int i = 0; i < frames; ++i) {
        float left = 0.0f, right = 0.0f;
        for (Voice &voice : voices_) {
            if (!voice.playing.load() || voice.paused.load() || !voice.sound ||
                voice.frames == 0)
                continue;
            if (voice.position >= static_cast<double>(voice.frames)) {
                if (voice.loop) {
                    voice.position = std::fmod(voice.position, static_cast<double>(voice.frames));
                } else {
                    voice.playing = false;
                    continue;
                }
            }
            const std::vector<int16_t> &samples = voice.sound->samples;
            size_t index = static_cast<size_t>(voice.position) * static_cast<size_t>(voice.channels);
            if (index >= samples.size()) {
                voice.playing = false;
                continue;
            }
            float sample0 = samples[index] / 32768.0f;
            float sample1 = voice.channels > 1 ? samples[index + 1] / 32768.0f : sample0;
            float volume = voice.volume.load();
            left += sample0 * volume;
            right += sample1 * volume;
            voice.position += static_cast<double>(voice.sampleRate) / deviceRate * voice.rate.load();
        }
        float master = master_.load();
        left *= master;
        right *= master;
        left = std::max(-1.0f, std::min(left, 1.0f));
        right = std::max(-1.0f, std::min(right, 1.0f));
        if (outChannels >= 2) {
            out[i * 2 + 0] = static_cast<Sint16>(left * 32767.0f);
            out[i * 2 + 1] = static_cast<Sint16>(right * 32767.0f);
        } else {
            out[i] = static_cast<Sint16>((left + right) * 0.5f * 32767.0f);
        }
    }
}

} // namespace platform
