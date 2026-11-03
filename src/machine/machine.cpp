#include "machine/machine.h"

#include <algorithm>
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
constexpr std::string_view state_format = "ps2emu state 4";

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

// With a clock, a state is taken at a boundary, where nothing is in flight between domains.
std::vector<u8> Machine::save_state() {
    const Tick step = clock_ ? clock_->window() : slice_;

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
    if (clock_) {
        clock_->finish_boundary(); // Views of other domains follow the loaded state.
    }
}

u128 RemoteDevice::read(u32 address, unsigned bytes) {
    for (const View& view : views_) {
        if (view.address == address && view.bytes == bytes) {
            return view.value;
        }
    }

    u128 value{};
    clock_->stall_until_boundary(from_, [&] { value = device_.read(address, bytes); });
    return value;
}

void RemoteDevice::write(u32 address, unsigned bytes, u128 value) {
    clock_->stall_until_boundary(from_, [&] { device_.write(address, bytes, value); });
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

std::size_t MachineBuilder::domain_of(const void* part) const {
    const auto* address = static_cast<const char*>(part);
    for (const Place& place : places_) {
        if (address >= place.start && address < place.start + place.size) {
            return place.domain;
        }
    }
    throw std::logic_error{"that isn't part of any device in this machine"};
}

void RemoteDevice::update_views() {
    for (View& view : views_) {
        view.value = device_.read(view.address, view.bytes);
    }
}

IoDevice& MachineBuilder::reach(const void* from, IoDevice& device,
                                std::initializer_list<std::pair<u32, unsigned>> views) {
    IoDevice& reached = reach(from, device);
    if (auto* remote = dynamic_cast<RemoteDevice*>(&reached)) {
        for (const auto& [address, bytes] : views) {
            remote->view(address, bytes);
        }
        machine_.clock_->after_boundary([remote] { remote->update_views(); });
        remote->update_views();
    }
    return reached;
}

IoDevice& MachineBuilder::reach(const void* from, IoDevice& device) {
    const std::size_t accessor = domain_of(from);
    if (accessor == domain_of(&device)) {
        return device;
    }

    auto remote = std::make_shared<RemoteDevice>(machine_.clock_.get(),
                                                 *machine_.schedulers_[accessor], device);
    RemoteDevice& reference = *remote;
    machine_.devices_.push_back(std::move(remote));
    return reference;
}
