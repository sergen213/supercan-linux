#include "game/input.hpp"
#include "game/continuation.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace {
using namespace supercan;

void publication_and_projection() {
    KeyboardInputState input{}; // Authored supplied state, not recovered startup defaults.
    ContinuationInputQueue queue{};
    for (std::size_t i = 0; i < 128; ++i) {
        input.physical[i] = static_cast<std::byte>(i);
        input.pending[i] = static_cast<std::byte>(255 - i);
        queue.key_state[i] = std::byte{0x81};
        queue.key_edges[i] = std::byte{0x82};
        input.key_values[i] = -123;
    }
    queue.key_state[0x53] = std::byte{0};
    input.last_key = 0x4b;
    input.key_lastpressed = 17;
    input.key_any = 19;
    for (const GameValue mode : {GameValue{1}, GameValue{-1024}}) {
        input.pending.fill(std::byte{0xff});
        assert(!publish_keyboard_buffers(input, queue, mode));
        for (std::size_t i = 0; i < 128; ++i) {
            assert(queue.key_state[i] == (i == 0x53 ? std::byte{0} : std::byte{0x81}));
            assert(queue.key_edges[i] == std::byte{0x82});
            assert(input.pending[i] == std::byte{0});
            assert(input.physical[i] == static_cast<std::byte>(i));
            assert(input.key_values[i] == -123);
        }
        assert(input.last_key == 0x4b && input.key_lastpressed == 17 && input.key_any == 19);
    }

    // Physical chord causes early exit only AFTER all128 edges were published and lost pending.
    for (std::size_t i = 0; i < 128; ++i)
        input.pending[i] = static_cast<std::byte>(255 - i);
    assert(publish_keyboard_buffers(input, queue, 0));
    for (std::size_t i = 0; i < 128; ++i) {
        assert(queue.key_state[i] == static_cast<std::byte>(i));
        assert(queue.key_edges[i] == static_cast<std::byte>(255 - i));
        assert(input.pending[i] == std::byte{0});
        assert(input.key_values[i] == -123);
    }
    assert(input.last_key == 0x4b && input.key_lastpressed == 17 && input.key_any == 19);
    assert(publish_keyboard_buffers(input, queue, 1024)); // Preserved published-held chord.
    input.physical[0x38] = std::byte{0};
    assert(!publish_keyboard_buffers(input, queue, 0));
    for (const auto edge : queue.key_edges) assert(edge == std::byte{0});

    queue.key_state.fill(std::byte{0});
    queue.key_edges.fill(std::byte{0});
    queue.key_state[0] = std::byte{0xff};
    queue.key_edges[0] = std::byte{0x80};
    project_keyboard_values(input, queue);
    assert(input.key_values[0] == -123 && input.key_any == 0);
    assert(input.last_key == 0 && input.key_lastpressed == 0x4b * 1024);
    queue.key_state[1] = std::byte{0x80};
    queue.key_edges[127] = std::byte{0xff};
    project_keyboard_values(input, queue);
    assert(input.key_any == 1024 && input.key_lastpressed == 0x4b * 1024);
    for (std::size_t i = 1; i < 128; ++i)
        assert(input.key_values[i] == (i == 1 || i == 127 ? 1024 : 0));
    input.last_key = 0xffffffffu;
    project_keyboard_values(input, queue);
    assert(input.last_key == 0 && input.key_lastpressed == -1024);
    input.last_key = 0x00400000u; // Nonzero index wraps SHL10 to zero, then is consumed.
    project_keyboard_values(input, queue);
    assert(input.last_key == 0 && input.key_lastpressed == 0);
    project_keyboard_values(input, queue);
    assert(input.key_lastpressed == 0 && input.key_values[0] == -123);
}

void reset_boundaries() {
    KeyboardInputState input{};
    ContinuationInputQueue queue{};
    KeyboardMotionState motion{37, {41, 43, 47}, -53, 0xffffffffu, -59, 61};
    input.physical.fill(std::byte{0x80});
    input.pending.fill(std::byte{0xff});
    input.key_values.fill(-17);
    input.last_key = 0xffffffffu;
    input.key_lastpressed = -19;
    input.key_any = -23;
    queue.key_state.fill(std::byte{0x81});
    queue.key_edges.fill(std::byte{0x82});
    queue.read = 7;
    queue.write = 13;
    queue.availability_override = 0x80000000u;
    for (std::size_t i = 0; i < queue.words.size(); ++i)
        queue.words[i] = 0xa5000000u + static_cast<std::uint32_t>(i);

    clear_keyboard_values(input);
    for (std::size_t i = 0; i < 128; ++i) {
        assert(input.key_values[i] == 0);
        assert(input.physical[i] == std::byte{0x80} && input.pending[i] == std::byte{0xff});
        assert(queue.key_state[i] == std::byte{0x81} && queue.key_edges[i] == std::byte{0x82});
    }
    input.key_values.fill(-17);
    reset_keyboard_buffers(input, queue);
    for (std::size_t i = 0; i < 128; ++i) {
        assert(input.key_values[i] == -17);
        assert(input.physical[i] == std::byte{0} && input.pending[i] == std::byte{0});
        assert(queue.key_state[i] == std::byte{0} && queue.key_edges[i] == std::byte{0});
    }
    assert(input.last_key == 0xffffffffu && input.key_lastpressed == -19 && input.key_any == -23);
    assert(queue.read == 7 && queue.write == 13 && queue.availability_override == 0x80000000u);
    for (std::size_t i = 0; i < queue.words.size(); ++i)
        assert(queue.words[i] == 0xa5000000u + static_cast<std::uint32_t>(i));
    assert(motion.horizontal_accumulator == 37 && (motion.key_force == FixedVector{41, 43, 47}));
    assert(motion.key_shift == -53 && motion.shift_latch == 0xffffffffu);
    assert(motion.key_sense == -59 && motion.shift_sense == 61);
}

void raw_motion_arithmetic() {
    constexpr auto minimum = std::numeric_limits<GameValue>::min();
    constexpr auto maximum = std::numeric_limits<GameValue>::max();
    struct Case {
        GameValue current, positive, negative, sense, previous_shift, multiplier, expected;
    };
    constexpr std::array cases{
        Case{-700, -1, minimum, 1024, 0, 2048, 204}, // Nonzero raw keys; positive wins.
        Case{700, 0, -1, 1024, 0, 2048, -204},
        Case{0, 1, 0, 1024, 0, 2048, 204},
        Case{0, 0, 1, 1024, 0, 2048, -204},
        Case{1000, 1, 0, 1024, 0, 2048, 1024},
        Case{-1000, 0, 1, 1024, 0, 2048, -1024},
        Case{700, 0, 0, 1024, -1, maximum, 0},
        Case{0, 1, 0, -300, 0, 2048, -300}, // Signed cap, not magnitude saturation.
        Case{0, 0, 1, -300, 0, 2048, 300},
        Case{maximum, 1, 0, 1024, 0, 2048, -2147483445},
        Case{minimum, 0, 1, 1024, 0, 2048, 2147483444},
        Case{0, 1, 0, minimum, 0, 2048, minimum},
        Case{0, 0, 1, minimum, 0, 2048, -204}, // Wrapped NEG(INT_MIN) lower bound.
        Case{0, 1, 0, 1, -7, 512, 1}, // +0.5 rounds toward positive infinity.
        Case{0, 0, 1, 1, -7, 512, 0}, // -0.5 rounds to zero.
        Case{200, 1, 0, 300, 1024, 2048, 600}, // Multiply AFTER cap, no recapping.
        Case{maximum - 204, 1, 0, maximum, 1, 2048, -2},
    };
    for (const auto& c : cases) {
        KeyboardInputState input{};
        ContinuationInputQueue queue{};
        input.key_values[0x4b] = c.positive;
        input.key_values[0x4d] = c.negative;
        KeyboardMotionState motion{c.current, {99, 77, -55}, c.previous_shift,
                                   9, c.sense, c.multiplier};
        advance_keyboard_motion(motion, input, queue);
        assert(motion.horizontal_accumulator == c.expected);
        const auto negated = c.expected == minimum ? minimum : -c.expected;
        assert((motion.key_force == FixedVector{negated, 0, 0}));
        assert(motion.key_shift == 0 && motion.shift_latch == 0);
        assert(input.key_values[0x4b] == c.positive && input.key_values[0x4d] == c.negative);
    }

    KeyboardInputState input{};
    ContinuationInputQueue queue{};
    KeyboardMotionState motion{0, {1234, 0, 0}, 0, 0, 1024, 2048};
    for (const std::size_t key : {0x4bu, 0x48u, 0x51u}) input.key_values[key] = -1;
    advance_keyboard_motion(motion, input, queue);
    assert(motion.horizontal_accumulator == 204 && (motion.key_force == FixedVector{-204, 256, 204}));
    input.key_values.fill(0);
    for (const std::size_t key : {0x4du, 0x50u, 0x49u}) input.key_values[key] = 1;
    advance_keyboard_motion(motion, input, queue);
    assert(motion.horizontal_accumulator == -204 && (motion.key_force == FixedVector{204, -256, -204}));
}

void previous_modifier_and_domains() {
    KeyboardInputState input{};
    ContinuationInputQueue queue{};
    KeyboardMotionState motion{0, {0, 0, 0}, 0, 0, 1024, 2048};
    queue.key_state[0x36] = std::byte{0x80};
    project_keyboard_values(input, queue);
    advance_keyboard_motion(motion, input, queue);
    assert(motion.key_shift == 1024 && motion.shift_latch == 1);
    queue.key_state[0x36] = std::byte{0};
    queue.key_state[0x48] = std::byte{0xff};
    project_keyboard_values(input, queue);
    advance_keyboard_motion(motion, input, queue);
    assert(motion.key_force[1] == 512 && motion.key_shift == 1024 && motion.shift_latch == 1);
    queue.key_state[0x2a] = std::byte{1};
    project_keyboard_values(input, queue);
    advance_keyboard_motion(motion, input, queue);
    assert(motion.key_force[1] == 1536 && motion.key_shift == 1024 && motion.shift_latch == 0);
    queue.key_state[0x2a] = std::byte{0};
    project_keyboard_values(input, queue);
    advance_keyboard_motion(motion, input, queue);
    assert(motion.key_force[1] == 2048 && motion.key_shift == 0 && motion.shift_latch == 0);
    advance_keyboard_motion(motion, input, queue);
    assert(motion.key_force[1] == 1024);
    queue.key_state.fill(std::byte{0});
    project_keyboard_values(input, queue);
    advance_keyboard_motion(motion, input, queue);
    assert((motion.key_force == FixedVector{0, 0, 0}) && motion.key_shift == 0 && motion.shift_latch == 0);

    // Edge-only directional/shift keys drive raw motion, but are NOT held modifiers.
    queue.key_edges[0x48] = std::byte{1};
    queue.key_edges[0x2a] = std::byte{1};
    motion.key_shift = -1;
    motion.shift_latch = 0xffffffffu;
    project_keyboard_values(input, queue);
    advance_keyboard_motion(motion, input, queue);
    assert(motion.key_force[1] == 512 && motion.key_shift == 0 && motion.shift_latch == 0);

    // Conversely held-only bytes control modifiers even when raw projection is deliberately stale.
    input.key_values.fill(0);
    queue.key_edges.fill(std::byte{0});
    for (const std::size_t direction : {0x48u, 0x50u, 0x4du, 0x4bu}) {
        queue.key_state.fill(std::byte{0});
        queue.key_state[direction] = std::byte{0x80};
        motion.shift_latch = 0xffffffffu;
        advance_keyboard_motion(motion, input, queue);
        assert((motion.key_force == FixedVector{0, 0, 0}));
        assert(motion.key_shift == 1024 && motion.shift_latch == 0xffffffffu);
        queue.key_state[0x36] = std::byte{0xff};
        advance_keyboard_motion(motion, input, queue);
        assert(motion.key_shift == 1024 && motion.shift_latch == 0);
        queue.key_state[0x36] = std::byte{0};
        advance_keyboard_motion(motion, input, queue);
        assert(motion.key_shift == 0 && motion.shift_latch == 0);
    }
    for (const std::size_t page : {0x51u, 0x49u}) {
        queue.key_state.fill(std::byte{0});
        queue.key_state[page] = std::byte{1};
        queue.key_state[0x2a] = std::byte{1};
        input.key_values.fill(0);
        project_keyboard_values(input, queue);
        motion.key_shift = 0;
        motion.key_force[2] = 0;
        advance_keyboard_motion(motion, input, queue);
        assert(motion.key_force[2] == (page == 0x51 ? 204 : -204));
        assert(motion.key_shift == 1024 && motion.shift_latch == 1); // Page is NOT a direction.
    }
}
} // namespace

int main() {
    publication_and_projection();
    reset_boundaries();
    raw_motion_arithmetic();
    previous_modifier_and_domains();
}
