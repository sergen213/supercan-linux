#include "input.hpp"
#include "game/continuation.hpp"

#include <bit>

namespace supercan {
namespace {
// 1002d2a0: raw DWORD keys, positive precedence, signed caps after wrapping.
GameValue keyboard_axis(const KeyboardMotionState& motion, const KeyboardInputState& input,
                        GameValue current, GameValue step,
                        std::size_t positive, std::size_t negative) noexcept {
    if (input.key_values[positive] != 0) {
        if (current < 0) current = 0;
        current = fixed_add(current, step);
        if (current > motion.key_sense) current = motion.key_sense;
    } else if (input.key_values[negative] != 0) {
        if (current > 0) current = 0;
        current = fixed_subtract(current, step);
        const auto lower = fixed_subtract(0, motion.key_sense);
        if (current < lower) current = lower;
    } else {
        current = 0;
    }
    return motion.key_shift != 0 ? fixed_multiply(current, motion.shift_sense) : current;
}
} // namespace

void clear_keyboard_values(KeyboardInputState& input) noexcept {
    input.key_values.fill(0);
}

void reset_keyboard_buffers(KeyboardInputState& input, ContinuationInputQueue& queue) noexcept {
    queue.key_edges.fill(std::byte{0});
    queue.key_state.fill(std::byte{0});
    input.pending.fill(std::byte{0});
    input.physical.fill(std::byte{0});
}

bool publish_keyboard_buffers(KeyboardInputState& input, ContinuationInputQueue& queue,
                              GameValue input_mode) noexcept {
    if (input_mode == 0) {
        queue.key_state = input.physical;
        queue.key_edges = input.pending;
    }
    input.pending.fill(std::byte{0});
    return queue.key_state[0x1d] != std::byte{0} &&
           queue.key_state[0x38] != std::byte{0} &&
           queue.key_state[0x53] != std::byte{0};
}

void project_keyboard_values(KeyboardInputState& input,
                             const ContinuationInputQueue& queue) noexcept {
    input.key_any = 0;
    if (input.last_key != 0) {
        input.key_lastpressed = std::bit_cast<GameValue>(input.last_key << 10);
        input.last_key = 0;
    }
    for (std::size_t i = 1; i < input.key_values.size(); ++i) {
        if (queue.key_state[i] != std::byte{0} || queue.key_edges[i] != std::byte{0}) {
            input.key_values[i] = 1024;
            input.key_any = 1024;
        } else {
            input.key_values[i] = 0;
        }
    }
}

void advance_keyboard_motion(KeyboardMotionState& motion, const KeyboardInputState& input,
                             const ContinuationInputQueue& queue) noexcept {
    motion.horizontal_accumulator = keyboard_axis(motion, input, motion.horizontal_accumulator,
                                                  204, 0x4b, 0x4d);
    motion.key_force[0] = fixed_subtract(0, motion.horizontal_accumulator);
    motion.key_force[1] = keyboard_axis(motion, input, motion.key_force[1], 256, 0x48, 0x50);
    motion.key_force[2] = keyboard_axis(motion, input, motion.key_force[2], 204, 0x51, 0x49);

    // Unlike motion's raw projection, modifiers read only published-held BYTES.
    const auto& held = queue.key_state;
    const bool directional = held[0x48] != std::byte{0} || held[0x50] != std::byte{0} ||
                             held[0x4d] != std::byte{0} || held[0x4b] != std::byte{0};
    const bool shift = held[0x2a] != std::byte{0} || held[0x36] != std::byte{0};
    if (!directional) {
        motion.key_shift = shift ? 1024 : 0;
        motion.shift_latch = shift ? 1u : 0u;
    } else {
        motion.key_shift = motion.shift_latch != 0 ? 1024 : 0;
        if (shift) {
            motion.key_shift = 1024;
            motion.shift_latch = 0;
        }
    }
}
} // namespace supercan
