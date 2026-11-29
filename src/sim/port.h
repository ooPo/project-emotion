#pragma once

#include "sim/channel.h"

#include <cassert>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <utility>

class MachineBuilder;

// A chip's ends of a channel. Chips hold ports and never learn what is on the other side, so a
// machine can rewire them freely.
template <class T> class Output {
public:
    void push(T value) { channel().push(std::move(value)); }
    bool try_push(T value) { return channel().try_push(std::move(value)); }
    bool try_push_marked(T value) { return channel().try_push_marked(std::move(value)); }
    std::size_t room() const { return channel().room(); }
    void push_run(std::span<const T> values) { channel().push_run(values); }
    std::size_t try_push(std::span<const T> values) { return channel().try_push(values); }
    bool full() const { return channel().full(); }
    bool connected() const { return channel_ != nullptr; }
    void set_on_room(std::function<void()> callback) { channel().set_on_room(std::move(callback)); }

private:
    friend class MachineBuilder;

    Channel<T>& channel() const {
        assert(channel_ != nullptr && "output port isn't connected");
        return *channel_;
    }

    Channel<T>* channel_ = nullptr;
};

template <class T> class Input {
public:
    T pop() { return channel().pop(); }
    std::optional<T> try_pop() { return channel().try_pop(); }
    std::size_t pop_run(T* out, std::size_t most) { return channel().pop_run(out, most); }
    bool empty() const { return channel().empty(); }
    bool front_marked() const { return channel().front_marked(); }
    const T& peek(std::size_t ahead) const { return channel().peek(ahead); }
    bool peek_marked(std::size_t ahead) const { return channel().peek_marked(ahead); }
    std::size_t size() const { return channel().size(); }
    bool connected() const { return channel_ != nullptr; }
    void set_on_data(std::function<void()> callback) { channel().set_on_data(std::move(callback)); }

private:
    friend class MachineBuilder;

    Channel<T>& channel() const {
        assert(channel_ != nullptr && "input port isn't connected");
        return *channel_;
    }

    Channel<T>* channel_ = nullptr;
};
