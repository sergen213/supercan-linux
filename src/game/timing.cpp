#include "game/timing.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <stdexcept>

namespace supercan {
namespace {
std::int64_t counter_add(std::int64_t a, std::int64_t b) noexcept {
    return std::bit_cast<std::int64_t>(static_cast<std::uint64_t>(a) + static_cast<std::uint64_t>(b));
}
std::int64_t counter_subtract(std::int64_t a, std::int64_t b) noexcept {
    return std::bit_cast<std::int64_t>(static_cast<std::uint64_t>(a) - static_cast<std::uint64_t>(b));
}
double counter_seconds(std::int64_t ticks, std::int64_t frequency) noexcept {
    // Original FILD loads signed64 operands before x87 division, not binary64 integers.
    return static_cast<double>(static_cast<long double>(ticks) / static_cast<long double>(frequency));
}
}

CounterClock::CounterClock(std::int64_t provider_frequency) : frequency(provider_frequency) {
    if (frequency <= 0) throw std::invalid_argument("counter frequency must be positive");
}

double CounterClock::sample(int mode, std::int64_t live_counter) noexcept {
    const auto counter = (held == 0 || mode == 1 || mode == 4) ? live_counter : held;
    switch (mode) {
    case 0:
        base = last = counter;
        held = 0;
        paused = false;
        return 0.0;
    case 1:
        if (paused) base = counter_add(base, counter_subtract(counter, held));
        held = 0;
        paused = false;
        last = counter;
        return 0.0;
    case 2:
        if (!paused) {
            held = last = counter;
            paused = true;
        }
        return 0.0;
    case 3:
        held = counter_add(held, frequency / 10);
        return 0.0;
    case 4:
        return counter_seconds(counter, frequency);
    case 5:
        return counter_seconds(counter_subtract(counter, base), frequency);
    case 6: {
        const auto elapsed = counter_subtract(counter, last);
        last = counter;
        return counter_seconds(elapsed, frequency);
    }
    default:
        return -1.0;
    }
}

std::int64_t native_counter_nanoseconds() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

TimingState::TimingState(float timestamp) noexcept : previous_timestamp(timestamp) {}

void prepare_frame_timing(TimingState& state, double clock5_seconds, std::int32_t frame_index) {
    // 1001a27b: binary32 timestamps, binary64 subtraction storage, binary32 milliseconds.
    const float timestamp = static_cast<float>(clock5_seconds);
    state.elapsed_seconds = static_cast<double>(timestamp) - static_cast<double>(state.previous_timestamp);
    state.previous_timestamp = timestamp;
    const float milliseconds = static_cast<float>(state.elapsed_seconds * 1000.0);
    state.TIME_TOTAL = float_to_fixed(milliseconds);
    if (state.record_mode != 2048) {
        state.time_frame = fixed_divide(state.TIME_TOTAL, 64000);
        const auto old_step = state.time_step;
        auto candidate = state.fps_lock == 0
            ? state.time_frame : fixed_divide(16384, std::max(state.fps_max, GameValue{1024}));
        candidate = std::min(candidate, fixed_divide(16384, std::max(state.fps_min, GameValue{1024})));
        candidate = std::max(fixed_multiply(candidate, state.time_factor), GameValue{10});
        if (frame_index > 16) {
            candidate = fixed_add(candidate, fixed_multiply(fixed_subtract(old_step, candidate), state.time_smooth));
        }
        state.time_step = candidate;
    }
    state.total_ticks = fixed_add(state.total_ticks, state.time_frame);
    if (state.total_frames > 0) state.total_frames = fixed_add(state.total_frames, 1024);
    state.time_step_float = fixed_to_float(state.time_step);
    state.time_frame_raw_float = static_cast<float>(state.time_frame);
    state.TIME_FAC = fixed_divide(1024, std::max(state.time_step, GameValue{51}));
}

bool advance_timing_seconds(TimingState& state) noexcept {
    if (state.freeze_mode > 0) return false;
    state.seconds_accumulator = fixed_add(state.seconds_accumulator, state.time_frame);
    if (state.seconds_accumulator < 16384) return false;
    state.seconds_accumulator = fixed_subtract(state.seconds_accumulator, 16384);
    state.total_secs = fixed_add(state.total_secs, 1024);
    return true;
}

GameValue wait_delay(GameValue argument, GameValue time_step) noexcept {
    if (argument >= 0) return fixed_subtract(std::clamp(argument, GameValue{1024}, GameValue{0xfffff}), 1024);
    auto value = fixed_multiply(argument, -16384); // Exactly wrap32(-argument*16).
    if (value < time_step) value = time_step;
    else if (value > 0xfffff) value = 0xfffff;
    return fixed_subtract(0, fixed_subtract(value, time_step));
}

WaitAdvance advance_wait(GameValue delay, GameValue time_frame) noexcept {
    if (delay >= 1024) return {fixed_subtract(delay, 1024), false};
    if (delay > fixed_subtract(0, std::min(time_frame, GameValue{1024}))) return {delay, true};
    return {std::min(fixed_add(delay, time_frame), GameValue{0}), false};
}

bool wait_is_scheduled(GameValue debug_mode) noexcept {
    return debug_mode < 1;
}

bool wait_is_frozen(GameValue freeze_mode, bool saved_entity, std::uint32_t flags) noexcept {
    return (flags & 8u) == 0 && (freeze_mode > 2047 || (freeze_mode > 1023 && saved_entity));
}

} // namespace supercan
