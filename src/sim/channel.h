#pragma once

#include "common/types.h"
#include "sim/process.h"
#include "sim/scheduler.h"

#include <cassert>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// A bounded FIFO between two parts of the machine, with one reader and one writer at a time. Each
// item carries the guest time it was sent, so a reader never sees data before it existed.
//
// push() and pop() block the running process. try_push() and try_pop() never block, so events can
// use them too.
template <class T> class Channel {
public:
    Channel(Scheduler& scheduler, std::string name, std::size_t capacity)
        : scheduler_{scheduler}, name_{std::move(name)}, items_(capacity) {
        assert(capacity > 0);
    }

    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    Scheduler& scheduler() const { return scheduler_; }
    std::size_t capacity() const { return items_.size(); }
    std::size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }
    bool full() const { return size_ == capacity(); }

    bool try_push(T value) {
        if (full()) {
            return false;
        }

        items_[(head_ + size_) % capacity()] = {std::move(value), scheduler_.now()};
        ++size_;

        if (reader_ != nullptr) {
            std::exchange(reader_, nullptr)->wake(scheduler_.now());
        }
        if (on_data_) {
            on_data_();
        }
        return true;
    }

    // Pushes as much as fits, and returns how many items went in.
    std::size_t try_push(std::span<const T> values) {
        std::size_t accepted = 0;
        while (accepted < values.size() && try_push(values[accepted])) {
            ++accepted;
        }
        return accepted;
    }

    void serialize(StateArchive& archive) {
        if (reader_ != nullptr || writer_ != nullptr) {
            throw StateError{"a process is blocked on channel " + name_};
        }
        archive(items_, head_, size_);
    }

    // Called after each push, for a reader that isn't a process.
    void set_on_data(std::function<void()> callback) { on_data_ = std::move(callback); }

    std::optional<T> try_pop() {
        if (empty()) {
            return std::nullopt;
        }

        Item& item = items_[head_];
        head_ = (head_ + 1) % capacity();
        --size_;

        if (scheduler_.has_current()) {
            scheduler_.current().advance_to(item.time);
        }
        if (writer_ != nullptr) {
            std::exchange(writer_, nullptr)->wake(scheduler_.now());
        }
        return std::move(item.value);
    }

    void push(T value) {
        Process& self = scheduler_.current();

        while (full()) {
            assert(writer_ == nullptr);
            writer_ = &self;
            self.block(name_);
        }

        try_push(std::move(value));
    }

    T pop() {
        Process& self = scheduler_.current();

        while (empty()) {
            assert(reader_ == nullptr);
            reader_ = &self;
            self.block(name_);
        }

        return *try_pop();
    }

private:
    struct Item {
        T value{};
        Tick time = 0;
    };

    Scheduler& scheduler_;
    std::string name_;
    std::vector<Item> items_;
    std::size_t head_ = 0;
    std::size_t size_ = 0;
    Process* reader_ = nullptr;
    Process* writer_ = nullptr;
    std::function<void()> on_data_;
};
