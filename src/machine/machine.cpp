#include "machine/machine.h"

Machine::~Machine() {
    // A moved-from machine has nothing to stop.
    if (scheduler_) {
        scheduler_->stop();
    }
}
