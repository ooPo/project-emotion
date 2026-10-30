#pragma once

#include <format>
#include <functional>
#include <string_view>
#include <utility>

namespace logging {

enum class Level { Trace, Debug, Info, Warn, Error, Off };

using Sink = std::function<void(Level, std::string_view tag, std::string_view message)>;

// The level can change at any time. Set the sink during startup, before other threads run.
void set_level(Level level);
void set_sink(Sink sink); // An empty sink restores the default, which writes to stderr

bool enabled(Level level);
void write(Level level, std::string_view tag, std::string_view message);

template <class... Args>
void log(Level level, std::string_view tag, std::format_string<Args...> format, Args&&... args) {
    if (enabled(level)) {
        write(level, tag, std::format(format, std::forward<Args>(args)...));
    }
}

template <class... Args>
void trace(std::string_view tag, std::format_string<Args...> format, Args&&... args) {
    log(Level::Trace, tag, format, std::forward<Args>(args)...);
}

template <class... Args>
void debug(std::string_view tag, std::format_string<Args...> format, Args&&... args) {
    log(Level::Debug, tag, format, std::forward<Args>(args)...);
}

template <class... Args>
void info(std::string_view tag, std::format_string<Args...> format, Args&&... args) {
    log(Level::Info, tag, format, std::forward<Args>(args)...);
}

template <class... Args>
void warn(std::string_view tag, std::format_string<Args...> format, Args&&... args) {
    log(Level::Warn, tag, format, std::forward<Args>(args)...);
}

template <class... Args>
void error(std::string_view tag, std::format_string<Args...> format, Args&&... args) {
    log(Level::Error, tag, format, std::forward<Args>(args)...);
}

} // namespace logging
