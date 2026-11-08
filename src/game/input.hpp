#pragma once

#include "game/numeric.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace supercan {
struct ContinuationInputQueue;

// Persistent caller-supplied storage; no inferred startup values or event acquisition.
// Physical/pending bytes are separate from the queue's published held/edge bytes.
struct KeyboardInputState {
    std::array<std::byte, 128> physical;
    std::array<std::byte, 128> pending;
    std::array<GameValue, 128> key_values;
    std::uint32_t last_key; // Private source index, not the published Q10 output.
    GameValue key_lastpressed;
    GameValue key_any;
};

struct KeyboardMotionState {
    GameValue horizontal_accumulator;
    FixedVector key_force;
    GameValue key_shift;
    std::uint32_t shift_latch;
    GameValue key_sense;
    GameValue shift_sense;
};

// Isolated128-DWORD clear from10028480, not the remaining device/global bootstrap.
void clear_keyboard_values(KeyboardInputState& input) noexcept;
// 1002d1f0: four byte arrays only; ring, private values and motion remain untouched.
void reset_keyboard_buffers(KeyboardInputState& input, ContinuationInputQueue& queue) noexcept;
// 1002e640 prefix: mode0 publishes both arrays; pending always clears before the
// published-held chord result (true means the source early-exit chord is active).
bool publish_keyboard_buffers(KeyboardInputState& input, ContinuationInputQueue& queue,
                              GameValue input_mode) noexcept;
// Keyboard-only1002d8c0 slice; no foreground/window coordinates or other devices.
void project_keyboard_values(KeyboardInputState& input,
                             const ContinuationInputQueue& queue) noexcept;
// Standalone1002d2a0 motions +1002e640 modifier tail, using prior key_shift.
// The genuine interposed1002dd20 is outside these stages, not replaced by a no-op;
// composing these APIs alone does not implement the full device/window/frame path.
void advance_keyboard_motion(KeyboardMotionState& motion, const KeyboardInputState& input,
                             const ContinuationInputQueue& queue) noexcept;
} // namespace supercan
