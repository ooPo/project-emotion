#pragma once

#include <format>
#include <functional>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace logging {

enum class Level { Trace, Debug, Info, Warn, Error, Off };

using Sink = std::function<void(Level, std::string_view tag, std::string_view message)>;

// The level can change at any time. Set the sink during startup, before other threads run.
void set_level(Level level);
void set_sink(Sink sink); // An empty sink restores the default, which writes to stderr

bool enabled(Level level);
void write(Level level, std::string_view tag, std::string_view message);

// What the default sink does, for a sink that adds to it.
void write_to_stderr(Level level, std::string_view tag, std::string_view message);

// Limits a repeating warning, such as a loop polling a missing register. It returns true the first
// time it sees each key.
class FirstSeen {
public:
    bool operator()(unsigned key) { return seen_.insert(key).second; }

private:
    std::unordered_set<unsigned> seen_;
};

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
