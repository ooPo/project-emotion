#pragma once

#include "gs/display.h"

#include <expected>
#include <functional>
#include <string>
#include <string_view>

struct SDL_Window;
struct SDL_Renderer;
struct SDL_Texture;

// A window showing frames. Everything that knows about SDL lives here.
class HostWindow {
public:
    static std::expected<HostWindow, std::string> open(const std::string& title);

    HostWindow(HostWindow&& other) noexcept;
    HostWindow& operator=(HostWindow&&) = delete;
    ~HostWindow();

    // Called for each key press and release, with the key's name.
    using KeyHandler = std::function<void(std::string_view key, bool pressed)>;

    // Handles window events, and returns false once the window should close.
    bool poll_events(const KeyHandler& on_key = {});

    void present(const GsFrame& frame);

private:
    HostWindow(SDL_Window* window, SDL_Renderer* renderer) : window_{window}, renderer_{renderer} {}

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* texture_ = nullptr;
    u32 texture_width_ = 0;
    u32 texture_height_ = 0;
};
