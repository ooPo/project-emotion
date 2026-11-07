#pragma once

#include "common/types.h"
#include "sim/process.h"
#include "sim/scheduler.h"

#include <algorithm>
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

    // Moves as much as fits into `to`, as a pop here and a push there would for each item, but
    // waking each side once. Every waiting reader and writer only waits for some change, so
    // once is the same as for each item.
    std::size_t move_into(Channel& to) {
        const std::size_t count = std::min(size_, to.capacity() - to.size_);
        if (count == 0) {
            return 0;
        }

        const Tick arrived = to.scheduler_.now();
        for (std::size_t i = 0; i < count; ++i) {
            Item& item = items_[head_];
            head_ = (head_ + 1) % capacity();
            to.items_[(to.head_ + to.size_) % to.capacity()] = {std::move(item.value), arrived};
            ++to.size_;
        }
        size_ -= count;

        if (writer_ != nullptr) {
            std::exchange(writer_, nullptr)->wake(scheduler_.now());
        }
        if (on_room_) {
            on_room_();
        }
        if (to.reader_ != nullptr) {
            std::exchange(to.reader_, nullptr)->wake(arrived);
        }
        if (to.on_data_) {
            to.on_data_();
        }
        return count;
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

    // Called after anything is taken out, for a writer that isn't a process.
    void set_on_room(std::function<void()> callback) { on_room_ = std::move(callback); }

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
        if (on_room_) {
            on_room_();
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
    std::function<void()> on_room_;
};
