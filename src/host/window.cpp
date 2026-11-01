#include "host/window.h"

#include <SDL3/SDL.h>
#include <format>
#include <utility>

namespace {

constexpr int initial_width = 960;
constexpr int initial_height = 720;

} // namespace

std::expected<HostWindow, std::string> HostWindow::open(const std::string& title) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        return std::unexpected{std::format("can't start SDL: {}", SDL_GetError())};
    }

    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;

    if (!SDL_CreateWindowAndRenderer(title.c_str(), initial_width, initial_height,
                                     SDL_WINDOW_RESIZABLE, &window, &renderer)) {
        std::string error = std::format("can't open a window: {}", SDL_GetError());
        SDL_Quit();
        return std::unexpected{std::move(error)};
    }

    return HostWindow{window, renderer};
}

HostWindow::HostWindow(HostWindow&& other) noexcept
    : window_{std::exchange(other.window_, nullptr)},
      renderer_{std::exchange(other.renderer_, nullptr)},
      texture_{std::exchange(other.texture_, nullptr)}, texture_width_{other.texture_width_},
      texture_height_{other.texture_height_} {}

HostWindow::~HostWindow() {
    if (window_ == nullptr) {
        return;
    }
    if (texture_ != nullptr) {
        SDL_DestroyTexture(texture_);
    }
    SDL_DestroyRenderer(renderer_);
    SDL_DestroyWindow(window_);
    SDL_Quit();
}

bool HostWindow::poll_events(const KeyHandler& on_key) {
    SDL_Event event;

    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_QUIT) {
            return false;
        }

        const bool is_key = event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP;
        if (is_key && !event.key.repeat && on_key) {
            on_key(SDL_GetKeyName(event.key.key), event.type == SDL_EVENT_KEY_DOWN);
        }
    }
    return true;
}

void HostWindow::present(const GsFrame& frame) {
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);

    if (frame.width != 0 && frame.height != 0) {
        if (texture_ == nullptr || frame.width != texture_width_ ||
            frame.height != texture_height_) {
            if (texture_ != nullptr) {
                SDL_DestroyTexture(texture_);
            }
            texture_ =
                SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING,
                                  static_cast<int>(frame.width), static_cast<int>(frame.height));
            texture_width_ = frame.width;
            texture_height_ = frame.height;
        }

        SDL_UpdateTexture(texture_, nullptr, frame.pixels.data(),
                          static_cast<int>(frame.width * sizeof(u32)));
        SDL_RenderTexture(renderer_, texture_, nullptr, nullptr);
    }

    SDL_RenderPresent(renderer_);
}
