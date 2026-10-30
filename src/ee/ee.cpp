#include "ee/ee.h"

#include <cassert>
#include <utility>

Ee::Ee(Scheduler& scheduler, std::unique_ptr<EeEngine> engine)
    : Process{scheduler, "ee", ticks_per_ee_cycle}, engine_{std::move(engine)} {}

void Ee::main() {
    for (;;) {
        const u64 cycles = engine_->run(state_, cycles_until_limit());
        assert(cycles > 0);
        wait(cycles);
    }
}
