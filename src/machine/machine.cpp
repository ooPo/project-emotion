#include "machine/machine.h"

#include "sim/det_log.h"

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
constexpr std::string_view state_format = "ps2emu state 12";

constexpr u32 settling_steps = 100000;
// How long saving looks for a point where nothing is in flight, in quarters of a lookahead: in
// games, one came within a hundred of 2,048 cycles (2026-11-18).
constexpr u32 portable_steps = 4096;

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

// A state's portable part comes first: the time, every process and event by name, and each device
// and channel. Any layout of domains can load it. Its native part follows, as bytes that only a
// machine of the same layout reads: each scheduler's own record, the clock's, and the parts of
// devices and channels that only this layout has. From another layout, the machine starts at the
// state's time with the rest as a new machine has it.
void Machine::serialize(StateArchive& archive) {
    archive.section(state_format);

    u64 domains = schedulers_.size();
    bool portable = portable_;
    archive(domains, portable);
    const bool same_layout = domains == schedulers_.size();
    if (!same_layout && !portable) {
        throw StateError{"this state was saved with messages in flight between domains, so only "
                         "a machine with the same domains can load it"};
    }

    Tick time = clock_ ? clock_->time() : schedulers_.front()->event_time();
    std::vector<Scheduler::SavedEvent> events;
    std::vector<Scheduler::SavedProcess> processes;
    if (!archive.loading()) {
        for (const auto& scheduler : schedulers_) {
            scheduler->save_portable(events, processes);
        }
    }
    archive(time, events, processes);
    if (archive.loading()) {
        std::size_t taken = 0;
        for (const auto& scheduler : schedulers_) {
            taken += scheduler->load_portable(events, processes, time, same_layout);
        }
        if (taken != events.size() + processes.size()) {
            throw StateError{"this state's events or processes don't match this build"};
        }
    }
    for (const Serializer& serializer : serializers_) {
        if (serializer.portable) {
            serializer.portable(archive);
        }
    }

    std::vector<u8> native;
    if (!archive.loading()) {
        StateArchive inner = StateArchive::for_saving();
        serialize_native(inner);
        native = inner.take_bytes();
    }
    archive(native);
    if (archive.loading()) {
        if (same_layout) {
            StateArchive inner = StateArchive::for_loading(native);
            serialize_native(inner);
            if (!inner.at_end()) {
                throw StateError{"this state is too long for this build"};
            }
        } else if (clock_) {
            clock_->set_time(time);
        }
    }
}

void Machine::serialize_native(StateArchive& archive) {
    if (clock_) {
        Tick time = clock_->time();
        archive(time);
        if (archive.loading()) {
            clock_->set_time(time);
        }
        clock_->serialize(archive);
    }
    for (const auto& scheduler : schedulers_) {
        scheduler->serialize_native(archive);
    }
    for (const Serializer& serializer : serializers_) {
        if (serializer.native) {
            serializer.native(archive);
        }
    }
}

bool Machine::portable_now() {
    return !clock_ || (clock_->in_flight() == 0 &&
                       std::ranges::all_of(channels_fit_, [](const auto& fits) { return fits(); }));
}

// A state is taken with every process parked, and with a clock, every domain at one time. If
// a point where nothing is in flight between domains comes soon, it's taken there, so that any
// layout can load it; otherwise only this one can.
std::vector<u8> Machine::save_state() {
    const Tick step = clock_ ? clock_->lookahead() / 4 : slice_;
    const auto step_on = [&] { run_until((clock_ ? clock_->time() : latest_time()) + step); };

    const auto settle = [&] {
        for (u32 settled = 0; !all_parked(); ++settled) {
            if (settled == settling_steps) {
                throw StateError{"the machine never reached a point where it could be saved"};
            }
            step_on();
        }
    };
    settle();
    portable_ = portable_now();
    for (u32 tried = 0; tried < portable_steps && !portable_; ++tried) {
        step_on();
        portable_ = all_parked() && portable_now();
    }
    settle();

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
    const u128 value = read_polled(address, bytes);
    det_log::note(det_log::remote_read, from_.now(), address, bytes, value.dwords[0],
                  value.dwords[1]);
    return value;
}

u128 RemoteDevice::read_polled(u32 address, unsigned bytes) {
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
    det_log::note(det_log::remote_write, from_.now(), address, bytes, value.dwords[0],
                  value.dwords[1]);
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
                if (from != to &&
                    std::ranges::find(routes_, std::pair{from, to}) == routes_.end()) {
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
    Scheduler* scheduler = machine_.schedulers_[domain_of(follower)].get();
    // In the leading domain, as the GS is in the reference, there's no one to hold back.
    if (clock == nullptr || scheduler == machine_.schedulers_.front().get()) {
        return [](bool) {};
    }
    return [clock, scheduler](bool quiet) { clock->set_quiet(*scheduler, quiet); };
}

MachineBuilder::RuleQuiet MachineBuilder::quieter_by_rule(const void* follower) {
    Clock* clock = machine_.clock_.get();
    Scheduler* scheduler = machine_.schedulers_[domain_of(follower)].get();
    if (clock == nullptr || scheduler == machine_.schedulers_.front().get()) {
        return {};
    }
    return {[clock, scheduler](bool quiet) { clock->set_quiet_by_rule(*scheduler, quiet); },
            [clock, scheduler] { return clock->sent_to_leader(*scheduler); },
            [clock, scheduler] { return clock->late_messages(*scheduler); }};
}

std::function<void(bool)> MachineBuilder::quieter_but_for(const void* follower, const void* cause,
                                                          const std::atomic<Tick>& last_cause,
                                                          const std::atomic<Tick>& settled_after) {
    Clock* clock = machine_.clock_.get();
    const std::size_t from = domain_of(follower);
    const std::size_t by = domain_of(cause);
    if (clock == nullptr || from == 0 || by == 0 || from == by) {
        return [](bool) {};
    }
    Scheduler* scheduler = machine_.schedulers_[from].get();
    clock->quiet_but_for(*scheduler, *machine_.schedulers_[by], last_cause, settled_after);
    return [clock, scheduler](bool quiet) { clock->set_quiet_but_for_cause(*scheduler, quiet); };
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
        machine_.serializers_.push_back({{}, [&reference](StateArchive& archive) {
                                             archive.section("RemoteDevice");
                                             reference.serialize(archive);
                                         }});
    }
    machine_.devices_.push_back(std::move(remote));
    return reference;
}
