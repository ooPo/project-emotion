#include "machine/machine.h"

#include <algorithm>
#include <cassert>
#include <limits>
#include <stdexcept>
#include <string_view>

Machine::~Machine() {
    // A moved-from machine has nothing to stop.
    clock_.reset();
    for (const auto& scheduler : schedulers_) {
        if (scheduler) {
            scheduler->stop();
        }
    }

    // Devices go in the reverse of the order they were added, so each outlives those that may
    // refer to it, as the bus outlives the CPU on it.
    while (!devices_.empty()) {
        devices_.pop_back();
    }
}

namespace {

// Part of what must match for a state to load, with the fields each device lists.
constexpr std::string_view state_format = "ps2emu state 7";

constexpr u32 settling_steps = 100000;

} // namespace

void Machine::run_until(Tick target) {
    if (clock_) {
        clock_->run_until(target);
    } else {
        schedulers_.front()->run_until(target);
    }
}

Tick Machine::latest_time() const {
    Tick latest = clock_ ? clock_->time() : 0;
    for (const auto& scheduler : schedulers_) {
        latest = std::max(latest, scheduler->latest_time());
    }
    return latest;
}

bool Machine::all_parked() const {
    return std::ranges::all_of(schedulers_,
                               [](const auto& scheduler) { return scheduler->all_parked(); });
}

void Machine::serialize(StateArchive& archive) {
    archive.section(state_format);

    u64 domains = schedulers_.size();
    archive(domains);
    if (domains != schedulers_.size()) {
        throw StateError{"this state has a different number of domains"};
    }
    if (clock_) {
        Tick time = clock_->time();
        archive(time);
        if (archive.loading()) {
            clock_->set_time(time);
        }
        clock_->serialize(archive);
    }
    for (const auto& scheduler : schedulers_) {
        scheduler->serialize(archive);
    }
    for (const auto& serializer : serializers_) {
        serializer(archive);
    }
}

// A state is taken with every process parked, and with a clock, every domain at one time and
// the messages in flight saved with it.
std::vector<u8> Machine::save_state() {
    const Tick step = clock_ ? clock_->lookahead() : slice_;

    for (u32 settled = 0; !all_parked(); ++settled) {
        if (settled == settling_steps) {
            throw StateError{"the machine never reached a point where it could be saved"};
        }
        run_until((clock_ ? clock_->time() : latest_time()) + step);
    }

    StateArchive archive = StateArchive::for_saving();
    serialize(archive);
    return archive.take_bytes();
}

void Machine::load_state(std::span<const u8> bytes) {
    StateArchive archive = StateArchive::for_loading(bytes);
    serialize(archive);
    if (!archive.at_end()) {
        throw StateError{"this state is too long for this build"};
    }
}

u128 RemoteDevice::read_now(u32 address, unsigned bytes) {
    u128 value{};
    clock_->synchronize(from_, to_, [&] { value = device_.read(address, bytes); });
    return value;
}

u128 RemoteDevice::read(u32 address, unsigned bytes) {
    for (Polled& polled : polled_) {
        if (polled.address != address || polled.bytes != bytes) {
            continue;
        }
        const Tick now = from_.now();
        from_.note_remote_read(now); // A loop polling it must look again, as for any read
        if (!polled.valid || now >= polled.read_at + polled_age) {
            polled.value = read_now(address, bytes);
            polled.read_at = now;
            polled.valid = true;
        }
        return polled.value;
    }
    return read_now(address, bytes);
}

void RemoteDevice::write(u32 address, unsigned bytes, u128 value) {
    for (Polled& polled : polled_) {
        polled.valid = false; // A write may change what the registers read
    }
    clock_->synchronize(from_, to_, [&] { device_.write(address, bytes, value); });
}

void MachineBuilder::use_domain(std::size_t domain) {
    while (machine_.schedulers_.size() <= domain) {
        machine_.schedulers_.push_back(std::make_unique<Scheduler>(machine_.slice_));
    }
    if (!machine_.clock_ && machine_.schedulers_.size() > 1) {
        machine_.clock_ = std::make_unique<Clock>(machine_.window_);
        for (const auto& scheduler : machine_.schedulers_) {
            machine_.clock_->add_domain(*scheduler);
        }
    } else if (machine_.clock_) {
        while (machine_.clock_->domains() < machine_.schedulers_.size()) {
            machine_.clock_->add_domain(*machine_.schedulers_[machine_.clock_->domains()]);
        }
    }
    current_ = domain;
}

Machine MachineBuilder::build() {
    if (Clock* clock = machine_.clock_.get()) {
        const std::size_t count = machine_.schedulers_.size();
        for (std::size_t from = 1; from < count; ++from) {
            for (std::size_t to = 0; to < count; ++to) {
                if (from != to && std::ranges::find(routes_, std::pair{from, to}) == routes_.end()) {
                    clock->set_latency(*machine_.schedulers_[from], *machine_.schedulers_[to],
                                       std::numeric_limits<Tick>::max());
                }
            }
        }
    }
    return std::move(machine_);
}

std::function<void(bool)> MachineBuilder::quieter(const void* follower) {
    Clock* clock = machine_.clock_.get();
    if (clock == nullptr) {
        return [](bool) {};
    }
    Scheduler* scheduler = machine_.schedulers_[domain_of(follower)].get();
    assert(scheduler != machine_.schedulers_.front().get());
    return [clock, scheduler](bool quiet) { clock->set_quiet(*scheduler, quiet); };
}

std::size_t MachineBuilder::domain_of(const void* part) const {
    const auto* address = static_cast<const char*>(part);
    for (const Place& place : places_) {
        if (address >= place.start && address < place.start + place.size) {
            return place.domain;
        }
    }
    throw std::logic_error{"that isn't part of any device in this machine"};
}

std::function<void(const std::function<void()>&)> MachineBuilder::synchronizer(const void* from,
                                                                               const void* to) {
    const std::size_t accessor = domain_of(from);
    const std::size_t owner = domain_of(to);
    if (accessor == owner) {
        return [](const std::function<void()>& action) { action(); };
    }
    Clock* clock = machine_.clock_.get();
    Scheduler* leader = machine_.schedulers_[accessor].get();
    Scheduler* follower = machine_.schedulers_[owner].get();
    return [clock, leader, follower](const std::function<void()>& action) {
        clock->synchronize(*leader, *follower, action);
    };
}

IoDevice& MachineBuilder::reach(const void* from, IoDevice& device,
                                std::initializer_list<std::pair<u32, unsigned>> polled) {
    const std::size_t accessor = domain_of(from);
    if (accessor == domain_of(&device)) {
        return device;
    }

    auto remote =
        std::make_shared<RemoteDevice>(machine_.clock_.get(), *machine_.schedulers_[accessor],
                                       *machine_.schedulers_[domain_of(&device)], device);
    RemoteDevice& reference = *remote;
    for (const auto& [address, bytes] : polled) {
        reference.poll(address, bytes);
    }
    if (polled.size() != 0) {
        machine_.serializers_.push_back([&reference](StateArchive& archive) {
            archive.section("RemoteDevice");
            reference.serialize(archive);
        });
    }
    machine_.devices_.push_back(std::move(remote));
    return reference;
}
