#include "common/log.h"

#include <atomic>
#include <cstdio>
#include <print>

namespace logging {
namespace {

std::atomic<Level> current_level{Level::Info};
Sink current_sink;

std::string_view level_name(Level level) {
    switch (level) {
    case Level::Trace: return "trace";
    case Level::Debug: return "debug";
    case Level::Info: return "info";
    case Level::Warn: return "warn";
    case Level::Error: return "error";
    case Level::Off: break;
    }
    return "off";
}

} // namespace

void set_level(Level level) {
    current_level.store(level, std::memory_order_relaxed);
}

void set_sink(Sink sink) {
    current_sink = std::move(sink);
}

bool enabled(Level level) {
    return level != Level::Off && level >= current_level.load(std::memory_order_relaxed);
}

void write(Level level, std::string_view tag, std::string_view message) {
    if (current_sink) {
        current_sink(level, tag, message);
    } else {
        write_to_stderr(level, tag, message);
    }
}

void write_to_stderr(Level level, std::string_view tag, std::string_view message) {
    std::println(stderr, "[{}] {}: {}", level_name(level), tag, message);
}

} // namespace logging
