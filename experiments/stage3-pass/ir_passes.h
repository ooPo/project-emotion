#pragma once

#include "jit/ir.h"

// Passes over a block's IR, between the front end and a back end (docs/jit-ir.md).
namespace ir {

// Keeps the state's values in values within a block, as guest registers kept in host registers:
// a load the state already has a value for uses it, until something that may change the state
// on any way through, and a store that a later one overwrites before anything may read the state
// goes. Stores are never moved, so the state is as the block left it wherever anything can see it.
Block keep_state_in_values(const Block& block);

} // namespace ir
