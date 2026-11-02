#pragma once

#include "common/state_archive.h"
#include "common/types.h"
#include "sim/channel.h"
#include "sim/port.h"
#include "sim/scheduler.h"

#include <cassert>
#include <concepts>
#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <typeinfo>
#include <utility>
#include <vector>

// A set of connected devices and the scheduler that runs them. A machine description is a function
// that uses MachineBuilder, so a different machine is a different function.
class Machine {
public:
    Machine(Machine&&) noexcept = default;
    Machine& operator=(Machine&&) = delete;
    ~Machine();

    void run_until(Tick target) { scheduler_->run_until(target); }
    Scheduler& scheduler() { return *scheduler_; }

    // The whole machine as bytes. Saving first runs a little further, to a point where nothing is
    // midway through an instruction, so that it can change the time slightly.
    std::vector<u8> save_state();

    // Restores a state into a machine that hasn't run yet.
    void load_state(std::span<const u8> bytes);

private:
    friend class MachineBuilder;

    void serialize(StateArchive& archive);

    explicit Machine(Tick slice) : scheduler_{std::make_unique<Scheduler>(slice)} {}

    // Destroyed in reverse order: devices use channels, and both use the scheduler. The pointers
    // are type-erased because a machine only owns these objects, and never uses them.
    std::unique_ptr<Scheduler> scheduler_;
    std::vector<std::shared_ptr<void>> channels_;
    std::vector<std::function<void(StateArchive&)>> serializers_;
    std::vector<std::shared_ptr<void>> devices_;
};

class MachineBuilder {
public:
    explicit MachineBuilder(Tick slice = Scheduler::default_slice) : machine_{slice} {}

    // Creates a device, passing the scheduler as its first constructor argument if it takes one.
    // The reference stays valid for the life of the machine.
    template <class T, class... Args> T& add(Args&&... args) {
        std::shared_ptr<T> device;
        if constexpr (std::constructible_from<T, Scheduler&, Args...>) {
            device = std::make_shared<T>(machine_.scheduler(), std::forward<Args>(args)...);
        } else {
            device = std::make_shared<T>(std::forward<Args>(args)...);
        }
        T& reference = *device;
        if constexpr (requires(StateArchive& archive) { reference.serialize(archive); }) {
            machine_.serializers_.push_back([&reference](StateArchive& archive) {
                archive.section(typeid(T).name());
                reference.serialize(archive);
            });
        }
        machine_.devices_.push_back(std::move(device));
        return reference;
    }

    template <class T>
    void connect(Output<T>& from, Input<T>& to, std::string name, std::size_t capacity) {
        assert(from.channel_ == nullptr && to.channel_ == nullptr);

        auto channel =
            std::make_shared<Channel<T>>(machine_.scheduler(), std::move(name), capacity);
        from.channel_ = channel.get();
        to.channel_ = channel.get();
        machine_.serializers_.push_back(
            [&channel = *channel](StateArchive& archive) { channel.serialize(archive); });
        machine_.channels_.push_back(std::move(channel));
    }

    // Connects a second writer to a channel that already exists, such as a FIFO that both a DMA
    // channel and registers feed.
    template <class T> void share_input(Output<T>& extra, const Input<T>& to) {
        assert(extra.channel_ == nullptr && to.channel_ != nullptr);
        extra.channel_ = to.channel_;
    }

    Machine build() { return std::move(machine_); }

private:
    Machine machine_;
};
