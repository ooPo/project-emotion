#include "common/usage.h"

#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <utility>

namespace usage {

namespace detail {

std::atomic<bool> on = false;

namespace {

std::mutex threads_mutex;
std::deque<Counts> threads; // A deque, so that each thread's counts stay where they are

} // namespace

Counts& local_counts() {
    thread_local Counts* mine = [] {
        const std::scoped_lock lock{threads_mutex};
        return &threads.emplace_back();
    }();
    return *mine;
}

} // namespace detail

void enable() {
    detail::on.store(true, std::memory_order_relaxed);
}

bool enabled() {
    return detail::on.load(std::memory_order_relaxed);
}

namespace {
std::atomic<bool> waiting = false;
}

void await_program() {
    waiting.store(true, std::memory_order_relaxed);
}

void program_opened() {
    waiting.store(false, std::memory_order_relaxed);
}

bool before_program() {
    return waiting.load(std::memory_order_relaxed);
}

bool save(const std::filesystem::path& path) {
    std::map<std::pair<std::string, std::string>, u64> total;
    {
        const std::scoped_lock lock{detail::threads_mutex};
        for (const detail::Counts& counts : detail::threads) {
            for (const auto& [key, entry] : counts) {
                total[{key.family, entry.name}] += entry.count;
            }
        }
    }

    std::ofstream out{path};
    for (const auto& [name, count] : total) {
        out << name.first << '\t' << name.second << '\t' << count << '\n';
    }
    return static_cast<bool>(out);
}

} // namespace usage
