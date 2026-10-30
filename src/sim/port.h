#pragma once

#include "sim/channel.h"

#include <cassert>
#include <optional>
#include <utility>

class MachineBuilder;

// A chip's ends of a channel. Chips hold ports and never learn what is on the other side, so a
// machine can rewire them freely.
template <class T> class Output {
public:
    void push(T value) { channel().push(std::move(value)); }
    bool try_push(T value) { return channel().try_push(std::move(value)); }
    bool full() const { return channel().full(); }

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
    bool empty() const { return channel().empty(); }

private:
    friend class MachineBuilder;

    Channel<T>& channel() const {
        assert(channel_ != nullptr && "input port isn't connected");
        return *channel_;
    }

    Channel<T>* channel_ = nullptr;
};
