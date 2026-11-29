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

    bool try_push(T value) { return push_item(std::move(value), false, false); }

    // A push of an item the reader should treat differently, as VIF1 does a DMA tag.
    bool try_push_marked(T value) { return push_item(std::move(value), false, true); }

    // A push from another domain's writer, which hears through on_taken when it's taken out.
    bool try_push_remote(T value, bool marked) { return push_item(std::move(value), true, marked); }
    // The same, but telling nobody: the reader and on_data hear once, from tell_pushed(), after
    // a run of them at one time, as they would have from each, since each only waits or schedules
    // for some change.
    bool try_push_remote_quietly(T value, bool marked) {
        if (full()) {
            return false;
        }
        std::size_t at = head_ + size_;
        if (at >= capacity()) {
            at -= capacity();
        }
        items_[at] = {std::move(value), scheduler_.now(), true, marked};
        ++size_;
        return true;
    }
    // As many of a run from another domain's writer as fit, in order, as that would take each
    // in turn. Returns how many.
    std::size_t push_remote_run_quietly(std::span<const T> values, bool marked) {
        const std::size_t count = std::min(values.size(), room());
        const Tick now = scheduler_.now();
        std::size_t at = head_ + size_;
        for (std::size_t i = 0; i < count; ++i, ++at) {
            if (at >= capacity()) {
                at -= capacity();
            }
            items_[at] = {values[i], now, true, marked};
        }
        size_ += count;
        return count;
    }
    void tell_pushed() {
        if (reader_ != nullptr) {
            std::exchange(reader_, nullptr)->wake(scheduler_.now());
        }
        if (on_data_) {
            on_data_();
        }
    }

    // The item pushed last, and whether it was marked.
    const T& newest() const {
        assert(!empty());
        return items_[(head_ + size_ - 1) % capacity()].value;
    }
    bool newest_marked() const {
        assert(!empty());
        return items_[(head_ + size_ - 1) % capacity()].marked;
    }

    // Whether the next item to be taken was marked.
    bool front_marked() const { return !empty() && items_[head_].marked; }
    // The item `ahead` of the front, which must be there, without taking it, and whether it was
    // marked.
    const T& peek(std::size_t ahead) const {
        assert(ahead < size_);
        return items_[(head_ + ahead) % capacity()].value;
    }
    bool peek_marked(std::size_t ahead) const {
        assert(ahead < size_);
        return items_[(head_ + ahead) % capacity()].marked;
    }

    // Takes `count` items off the front unread, as a writer's own record of what it sent does
    // once the reader has taken them.
    void discard(std::size_t count) {
        count = std::min(count, size_);
        if (count == 0) {
            return;
        }
        head_ = (head_ + count) % capacity();
        size_ -= count;

        if (writer_ != nullptr) {
            std::exchange(writer_, nullptr)->wake(scheduler_.now());
        }
        if (on_room_) {
            on_room_();
        }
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
        std::size_t remote = 0;
        for (std::size_t i = 0; i < count; ++i) {
            Item& item = items_[head_];
            head_ = (head_ + 1) % capacity();
            remote += item.remote ? 1 : 0;
            to.items_[(to.head_ + to.size_) % to.capacity()] = {std::move(item.value), arrived,
                                                                false, item.marked};
            ++to.size_;
        }
        size_ -= count;

        if (writer_ != nullptr) {
            std::exchange(writer_, nullptr)->wake(scheduler_.now());
        }
        if (on_room_) {
            on_room_();
        }
        note_taken(remote);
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

    std::size_t room() const { return capacity() - size_; }

    // A run of items at one time, all of which must fit, as try_push() of each in turn: with
    // set_on_run(), whoever listens hears of them once, together.
    void push_run(std::span<const T> values) {
        assert(values.size() <= room());
        const Tick now = scheduler_.now();
        for (const T& value : values) {
            items_[(head_ + size_) % capacity()] = {value, now, false, false};
            ++size_;
        }
        if (values.empty()) {
            return;
        }
        if (reader_ != nullptr) {
            std::exchange(reader_, nullptr)->wake(now);
        }
        if (on_run_) {
            on_run_(values);
        } else if (on_data_) {
            for (std::size_t i = 0; i < values.size(); ++i) {
                on_data_();
            }
        }
    }
    // Called after push_run(), in place of on_data's call for each item, where that only needs
    // the items themselves.
    void set_on_run(std::function<void(std::span<const T>)> callback) {
        on_run_ = std::move(callback);
    }

    // Everything, exactly, for a state that loads into the same layout of domains.
    void serialize(StateArchive& archive) {
        check_unblocked();
        archive(items_, head_, size_, untold_);
    }

    // Its items, oldest first, which is what a state that may load into another layout keeps
    // (Machine::serialize): a channel between domains is a writer's and a reader's there, and
    // one channel in a single domain.
    struct SavedItem {
        T value{};
        Tick time = 0;
        bool marked = false;
    };
    std::vector<SavedItem> saved_items() const {
        check_unblocked();
        std::vector<SavedItem> saved;
        for (std::size_t i = 0; i < size_; ++i) {
            const Item& item = items_[(head_ + i) % capacity()];
            saved.push_back({item.value, item.time, item.marked});
        }
        return saved;
    }
    // Holds `saved` in place of what it held, as if sent from another domain if `remote`.
    void load_items(const std::vector<SavedItem>& saved, bool remote) {
        if (saved.size() > capacity()) {
            throw StateError{"channel " + name_ + " holds more than it can in this layout"};
        }
        head_ = 0;
        size_ = saved.size();
        untold_ = 0;
        for (std::size_t i = 0; i < saved.size(); ++i) {
            items_[i] = {saved[i].value, saved[i].time, remote, saved[i].marked};
        }
    }

    // Called after each push, for a reader that isn't a process.
    void set_on_data(std::function<void()> callback) { on_data_ = std::move(callback); }

    // Called after anything is taken out, for a writer that isn't a process.
    void set_on_room(std::function<void()> callback) { on_room_ = std::move(callback); }

    // Called with how many items from try_push_remote() have been taken out, after on_room, each
    // time an eighth of the channel's worth have. A writer that holds every item it sent until
    // told can't wait for ever: the items it holds that are untold here can't be all of them.
    void set_on_taken(std::function<void(std::size_t)> callback) {
        on_taken_ = std::move(callback);
    }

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
        note_taken(item.remote ? 1 : 0);
        return std::move(item.value);
    }

    // Up to `most` items off the front at once, into `out`, as try_pop() of each in turn would
    // take them: what's told of them is told at the same counts. Not for a reader that's a
    // process. Returns how many.
    std::size_t pop_run(T* out, std::size_t most) {
        assert(!scheduler_.has_current());
        const std::size_t count = std::min(most, size_);
        if (count == 0) {
            return 0;
        }
        std::size_t remote = 0;
        std::size_t local_after = 0; // Local items after the last remote one need no telling
        for (std::size_t i = 0; i < count; ++i) {
            Item& item = items_[head_];
            head_ = (head_ + 1) % capacity();
            out[i] = std::move(item.value);
            remote += item.remote ? 1 : 0;
            local_after = item.remote ? 0 : local_after + 1;
        }
        size_ -= count;
        if (writer_ != nullptr) {
            std::exchange(writer_, nullptr)->wake(scheduler_.now());
        }
        if (on_room_) {
            on_room_();
        }
        // What's been taken is told of at each threshold it reaches, as one item at a time would.
        const std::size_t threshold = std::max<std::size_t>(capacity() / 8, 1);
        while (remote > 0) {
            const std::size_t step = std::min(remote, threshold - std::min(untold_, threshold - 1));
            note_taken(step);
            remote -= step;
        }
        return count;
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
    void check_unblocked() const {
        if (reader_ != nullptr || writer_ != nullptr) {
            throw StateError{"a process is blocked on channel " + name_};
        }
    }

    void note_taken(std::size_t remote) {
        untold_ += remote;
        if (untold_ >= std::max<std::size_t>(capacity() / 8, 1)) {
            if (on_taken_) {
                on_taken_(untold_);
            }
            untold_ = 0;
        }
    }

    bool push_item(T value, bool remote, bool marked) {
        if (full()) {
            return false;
        }

        items_[(head_ + size_) % capacity()] = {std::move(value), scheduler_.now(), remote, marked};
        ++size_;

        if (reader_ != nullptr) {
            std::exchange(reader_, nullptr)->wake(scheduler_.now());
        }
        if (on_data_) {
            on_data_();
        }
        return true;
    }

    struct Item {
        T value{};
        Tick time = 0;
        bool remote = false; // From try_push_remote()
        bool marked = false; // From try_push_marked(), or marked when sent from another domain
    };

    Scheduler& scheduler_;
    std::string name_;
    std::vector<Item> items_;
    std::size_t head_ = 0;
    std::size_t size_ = 0;
    std::size_t untold_ = 0; // Items from try_push_remote() taken out, not yet told of
    Process* reader_ = nullptr;
    Process* writer_ = nullptr;
    std::function<void()> on_data_;
    std::function<void()> on_room_;
    std::function<void(std::span<const T>)> on_run_;
    std::function<void(std::size_t)> on_taken_;
};
