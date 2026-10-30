#pragma once

#include "ee/ee_engine.h"
#include "ee/ee_state.h"
#include "sim/process.h"

#include <memory>

class Ee : public Process {
public:
    Ee(Scheduler& scheduler, std::unique_ptr<EeEngine> engine);

    EeState& state() { return state_; }

    // Takes effect at the next run. The new engine continues from the same state.
    void set_engine(std::unique_ptr<EeEngine> engine) { engine_ = std::move(engine); }

private:
    void main() override;

    EeState state_;
    std::unique_ptr<EeEngine> engine_;
};
