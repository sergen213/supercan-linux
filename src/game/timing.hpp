#pragma once

#include "game/numeric.hpp"

#include <cstdint>

namespace supercan {

// QPC-style state; ticks and provider frequency are explicit, not wall-clock seconds.
struct CounterClock {
    explicit CounterClock(std::int64_t frequency);
    double sample(int mode, std::int64_t live_counter) noexcept;

    const std::int64_t frequency;
    std::int64_t base = 0;
    std::int64_t last = 0;
    std::int64_t held = 0;
    bool paused = false;
};

inline constexpr std::int64_t native_counter_frequency = 1'000'000'000;
std::int64_t native_counter_nanoseconds() noexcept;

struct TimingState {
    // Caller supplies the float32 clock5 sample taken before application frames.
    explicit TimingState(float previous_timestamp) noexcept;

    GameValue time_step = 1024;
    GameValue time_factor = 1024;
    GameValue time_smooth = 0;
    GameValue time_frame = 0;
    GameValue total_ticks = 0;
    GameValue total_secs = 0;
    GameValue total_frames = 0;
    GameValue fps_max = 512000;
    GameValue fps_min = 4096;
    GameValue fps_lock = 0;
    GameValue TIME_TOTAL = 0;
    GameValue TIME_FAC = 1024;
    GameValue record_mode = 0;
    GameValue freeze_mode = 0;
    GameValue debug_mode = 0;

    float previous_timestamp;
    double elapsed_seconds = 0.0;
    GameValue seconds_accumulator = 0;
    float time_step_float = 1.0f;
    float time_frame_raw_float = 0.0f;
};

// frame_index is the engine's preincrement index, not total_frames. No pacing here.
void prepare_frame_timing(TimingState& state, double clock5_seconds, std::int32_t frame_index);
// Separate post-preparation dispatch; true means exactly one seconds increment.
bool advance_timing_seconds(TimingState& state) noexcept;

struct WaitAdvance {
    GameValue delay;
    bool resume;
};

// Numeric wait primitives only: no continuation storage, arena traversal or callbacks.
GameValue wait_delay(GameValue argument, GameValue time_step) noexcept;
WaitAdvance advance_wait(GameValue delay, GameValue time_frame) noexcept;
bool wait_is_scheduled(GameValue debug_mode) noexcept;
bool wait_is_frozen(GameValue freeze_mode, bool saved_entity, std::uint32_t flags) noexcept;

} // namespace supercan
