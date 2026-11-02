#include "host/audio.h"

#include <SDL3/SDL.h>
#include <format>
#include <utility>

namespace {

constexpr int channels = 2;
constexpr std::size_t samples_per_push = 256 * channels;

// If the guest outruns the host, samples beyond this much waiting are dropped, which keeps the
// sound from falling further and further behind the picture.
constexpr int maximum_queued_divisor = 5;

} // namespace

std::expected<HostAudio, std::string> HostAudio::open(u32 sample_rate) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        return std::unexpected{std::format("can't start SDL audio: {}", SDL_GetError())};
    }

    const SDL_AudioSpec spec{SDL_AUDIO_S16, channels, static_cast<int>(sample_rate)};
    SDL_AudioStream* stream =
        SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);

    if (stream == nullptr) {
        return std::unexpected{std::format("can't open audio: {}", SDL_GetError())};
    }

    SDL_ResumeAudioStreamDevice(stream);
    return HostAudio{stream, sample_rate};
}

HostAudio::HostAudio(HostAudio&& other) noexcept
    : stream_{std::exchange(other.stream_, nullptr)}, sample_rate_{other.sample_rate_},
      pending_{std::move(other.pending_)} {}

HostAudio::~HostAudio() {
    if (stream_ != nullptr) {
        SDL_DestroyAudioStream(stream_);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
}

void HostAudio::play(s16 left, s16 right) {
    pending_.push_back(left);
    pending_.push_back(right);

    if (pending_.size() < samples_per_push) {
        return;
    }

    const int bytes = static_cast<int>(pending_.size() * sizeof(s16));
    const int bytes_per_second = static_cast<int>(sample_rate_) * channels * sizeof(s16);

    if (SDL_GetAudioStreamQueued(stream_) < bytes_per_second / maximum_queued_divisor) {
        SDL_PutAudioStreamData(stream_, pending_.data(), bytes);
    }
    pending_.clear();
}
