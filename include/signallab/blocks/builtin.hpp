#pragma once

#include "signallab/sdk/registry.hpp"

namespace signallab {
namespace blocks {

// Registers every block shipped with SignalLab. Adding a block = write the class in
// src/blocks/, then add one line to register_builtin_blocks() in src/blocks/builtin.cpp.
void register_builtin_blocks(sdk::Registry& registry);

// Convenience: a registry that already contains the built-in blocks.
const sdk::Registry& builtin_registry();

}  // namespace blocks
}  // namespace signallab
