#pragma once

#include "common/types.h"

#include <array>
#include <cstddef>
#include <cstring>
#include <deque>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// Thrown when a saved state can't be used, such as one from a build with different fields.
class StateError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Reads or writes a machine's state. Each device has one serialize() that lists its fields, and
// the same function runs in both directions, so that saving and loading can't disagree.
class StateArchive {
public:
    static StateArchive for_saving() { return StateArchive{}; }
    static StateArchive for_loading(std::span<const u8> bytes) { return StateArchive{bytes}; }

    bool loading() const { return loading_; }
    std::vector<u8> take_bytes() { return std::move(written_); }
    bool at_end() const { return position_ == source_.size(); }

    template <class... T> void operator()(T&... values) { (field(values), ...); }

    // Marks where a part of the state begins, so that a mismatch names the part that moved.
    void section(std::string_view name) {
        std::string found{name};
        field(found);
        if (found != name) {
            throw StateError{"this state doesn't match this build: expected " + std::string{name} +
                             ", found " + found};
        }
    }

private:
    StateArchive() = default;
    explicit StateArchive(std::span<const u8> bytes) : loading_{true}, source_{bytes} {}

    void raw(void* data, std::size_t size) {
        if (!loading_) {
            const auto* bytes = static_cast<const u8*>(data);
            written_.insert(written_.end(), bytes, bytes + size);
            return;
        }
        if (size > source_.size() - position_) {
            throw StateError{"this state is too short for this build"};
        }
        if (size != 0) {
            std::memcpy(data, source_.data() + position_, size);
        }
        position_ += size;
    }

    std::size_t length_of(std::size_t size) {
        u64 length = size;
        raw(&length, sizeof(length));
        // Every item takes at least a byte, so a mismatched state can't ask for more than is left.
        if (loading_ && length > source_.size() - position_) {
            throw StateError{"this state doesn't match this build: a list is too long"};
        }
        return length;
    }

    template <class T> void field(T& value) {
        if constexpr (std::is_trivially_copyable_v<T>) {
            static_assert(!std::is_pointer_v<T>, "a pointer means nothing in another run");
            raw(&value, sizeof(T));
        } else {
            value.serialize(*this);
        }
    }

    template <class T> void field(std::vector<T>& values) {
        values.resize(length_of(values.size()));
        if constexpr (std::is_trivially_copyable_v<T>) {
            raw(values.data(), values.size() * sizeof(T));
        } else {
            for (T& value : values) {
                field(value);
            }
        }
    }

    template <class T> void field(std::deque<T>& values) {
        values.resize(length_of(values.size()));
        for (T& value : values) {
            field(value);
        }
    }

    void field(std::string& text) {
        text.resize(length_of(text.size()));
        raw(text.data(), text.size());
    }

    bool loading_ = false;
    std::vector<u8> written_;
    std::span<const u8> source_;
    std::size_t position_ = 0;
};
