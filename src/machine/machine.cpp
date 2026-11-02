#include "machine/machine.h"

#include <string_view>

Machine::~Machine() {
    // A moved-from machine has nothing to stop.
    if (scheduler_) {
        scheduler_->stop();
    }
}

namespace {

// Part of what must match for a state to load, with the fields each device lists.
constexpr std::string_view state_format = "ps2emu state 1";

constexpr Tick settling_step = Scheduler::default_slice;
constexpr u32 settling_steps = 100000;

} // namespace

void Machine::serialize(StateArchive& archive) {
    archive.section(state_format);
    scheduler_->serialize(archive);
    for (const auto& serializer : serializers_) {
        serializer(archive);
    }
}

std::vector<u8> Machine::save_state() {
    for (u32 step = 0; !scheduler_->all_parked(); ++step) {
        if (step == settling_steps) {
            throw StateError{"the machine never reached a point where it could be saved"};
        }
        scheduler_->run_until(scheduler_->latest_time() + settling_step);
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
