#pragma once

#include "common/types.h"

#include <expected>
#include <string>
#include <vector>

struct SDL_AudioStream;

// Plays stereo samples on the host's default device. Everything that knows about SDL audio lives
// here.
class HostAudio {
public:
    static std::expected<HostAudio, std::string> open(u32 sample_rate);

    HostAudio(HostAudio&& other) noexcept;
    HostAudio& operator=(HostAudio&&) = delete;
    ~HostAudio();

    void play(s16 left, s16 right);

private:
    explicit HostAudio(SDL_AudioStream* stream, u32 sample_rate)
        : stream_{stream}, sample_rate_{sample_rate} {}

    SDL_AudioStream* stream_ = nullptr;
    u32 sample_rate_ = 0;
    std::vector<s16> pending_;
};
