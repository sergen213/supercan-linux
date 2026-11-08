#pragma once

#include "engine/engine_state.hpp"
#include "engine/script_image.hpp"

namespace supercan::engine {
// 100ff2b0: deserialize DataChecker/VarInfo metadata and perform all three
// priority passes, including typed allocation, initializers and object links.
void initialize_compiled_metadata(EngineCore& core, EngineState& state, ScriptImage& image,
                                  ScriptRegistry& registry, FileLoader& loader);
} // namespace supercan::engine
