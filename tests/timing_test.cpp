#include "game/timing.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <stdexcept>

namespace {
using namespace supercan;

void clock_modes() {
    CounterClock clock(1000);
    assert(clock.sample(0, 10000) == 0.0);
    assert(clock.sample(5, 10500) == 0.5);
    assert(clock.sample(6, 10750) == 0.75); // Mode5 did not advance last.
    assert(clock.sample(6, 11000) == 0.25);
    assert(clock.sample(2, 12000) == 0.0);
    assert(clock.sample(2, 19000) == 0.0); // Repeated pause is a no-op.
    assert(clock.sample(5, 19000) == 2.0);
    assert(clock.sample(4, 19000) == 19.0); // Absolute mode forces a live sample.
    assert(clock.sample(6, 19000) == 0.0);
    assert(clock.sample(3, 19000) == 0.0);
    assert(clock.sample(5, 19000) == 2.1);
    assert(clock.sample(6, 19000) == 0.1);
    assert(clock.sample(1, 20000) == 0.0);
    assert(clock.sample(5, 20500) == 2.6); // Removes only live-held paused time.
    assert(clock.sample(6, 20500) == 0.5);
    assert(clock.sample(-1, 22000) == -1.0);
    assert(clock.sample(7, 22000) == -1.0);
    assert(clock.sample(6, 21000) == 0.5); // Invalid modes did not change last.

    clock.sample(2, 22000);
    clock.sample(0, 90000); // Reset while held uses held, not live.
    assert(clock.base == 22000 && clock.last == 22000 && clock.held == 0 && !clock.paused);
    assert(clock.sample(5, 22500) == 0.5);
    clock.sample(1, 23000); // Unpaused resume leaves base alone.
    assert(clock.sample(5, 23500) == 1.5);

    CounterClock zero(1000);
    zero.sample(0, 0);
    zero.sample(2, 0);
    assert(zero.paused && zero.held == 0);
    assert(zero.sample(5, 500) == 0.5); // Held zero samples live even while paused.
    zero.sample(2, 750);
    assert(zero.held == 0); // Repeated pause cannot repair the sentinel.
    zero.sample(1, 1000);
    assert(zero.sample(5, 1500) == 0.5);

    CounterClock fractional(97);
    fractional.sample(0, 0);
    fractional.sample(3, 1000); // Step does not require pause and starts from held0.
    assert(fractional.held == 9 && !fractional.paused && fractional.last == 0);
    assert(fractional.sample(5, 1000) == 9.0 / 97.0);
    CounterClock small(9);
    small.sample(3, 1000);
    assert(small.sample(5, 18) == 2.0); // Integer frequency/10 is zero; sentinel survives.

    CounterClock wrapped(10);
    wrapped.held = std::numeric_limits<std::int64_t>::max();
    wrapped.sample(3, 0);
    assert(wrapped.held == std::numeric_limits<std::int64_t>::min());
    wrapped.sample(0, 0);
    assert(wrapped.sample(5, std::numeric_limits<std::int64_t>::max()) == -0.1);

    for (const std::int64_t frequency : {0, -1}) {
        bool rejected = false;
        try { CounterClock invalid(frequency); }
        catch (const std::invalid_argument&) { rejected = true; }
        assert(rejected);
    }
}

void frame_pipeline() {
    TimingState defaults(0.0f);
    prepare_frame_timing(defaults, 0.0625, 0);
    assert(defaults.TIME_TOTAL == 64000 && defaults.time_frame == 1024);
    assert(defaults.time_step == 1024 && defaults.time_step_float == 1.0f);
    assert(defaults.time_frame_raw_float == 1024.0f && defaults.TIME_FAC == 1024);
    assert(defaults.total_ticks == 1024 && defaults.total_frames == 0 && defaults.total_secs == 0);
    assert(defaults.seconds_accumulator == 0); // Preparation is not seconds dispatch.
    assert(!advance_timing_seconds(defaults));
    assert(defaults.seconds_accumulator == 1024);

    TimingState capped(0.0f);
    prepare_frame_timing(capped, 1.0, 16);
    assert(capped.time_frame == 16384 && capped.time_step == 4096 && capped.TIME_FAC == 256);
    assert(capped.total_ticks == 16384); // Real elapsed, not capped step.

    TimingState locked(0.0f);
    locked.fps_lock = 1; // Raw nonzero, not a Q10 threshold.
    prepare_frame_timing(locked, 1.0, 0);
    assert(locked.time_step == 32 && locked.time_frame == 16384 && locked.TIME_FAC == 20560);
    locked.fps_max = 0;
    prepare_frame_timing(locked, 2.0, 0);
    assert(locked.time_step == 4096); // Lock denominator floors to one, then min-FPS cap.
    locked.fps_max = -1024;
    locked.fps_min = -1024;
    prepare_frame_timing(locked, 3.0, 0);
    assert(locked.time_step == 16384); // Both denominators floor to raw1024.

    TimingState factor(0.0f);
    factor.time_factor = 2048;
    prepare_frame_timing(factor, 1.0, 0);
    assert(factor.time_step == 8192 && factor.TIME_FAC == 128); // Cap before factor, no second cap.
    factor.time_factor = -1024;
    prepare_frame_timing(factor, 2.0, 0);
    assert(factor.time_step == 10 && factor.TIME_FAC == 20560);

    TimingState at16(0.0f);
    at16.time_smooth = 512;
    prepare_frame_timing(at16, 1.0, 16);
    assert(at16.time_step == 4096);
    TimingState at17(0.0f);
    at17.time_smooth = 512;
    prepare_frame_timing(at17, 1.0, 17);
    assert(at17.time_step == 2560 && at17.TIME_FAC == 409);
    TimingState below_min(0.0f);
    below_min.time_step = 1;
    below_min.time_smooth = 2048;
    prepare_frame_timing(below_min, 1.0, 17);
    assert(below_min.time_step == -4094 && below_min.TIME_FAC == 20560); // No post-smoothing minimum.
    TimingState above_cap(0.0f);
    above_cap.time_smooth = -1024;
    prepare_frame_timing(above_cap, 1.0, 17);
    assert(above_cap.time_step == 7168); // Smoothing is not clamped.
    TimingState min_before_smoothing(0.0f);
    min_before_smoothing.time_factor = -1024;
    min_before_smoothing.time_smooth = 2048;
    prepare_frame_timing(min_before_smoothing, 1.0, 17);
    assert(min_before_smoothing.time_step == 2038);

    TimingState negative(2.0f);
    prepare_frame_timing(negative, 1.0, 0);
    assert(negative.TIME_TOTAL == -1024000 && negative.time_frame == -16384);
    assert(negative.time_step == 10 && negative.total_ticks == -16384);
    TimingState precision(0.0001f);
    prepare_frame_timing(precision, 1.0, 0);
    assert(precision.elapsed_seconds == 0.99990000000252621248);
    assert(precision.TIME_TOTAL == 1023897 && precision.time_frame == 16382);
    TimingState sample_precision(16777216.0f);
    prepare_frame_timing(sample_precision, 16777217.0, 0);
    assert(sample_precision.previous_timestamp == 16777216.0f && sample_precision.TIME_TOTAL == 0);
    assert(sample_precision.time_step == 10);

    TimingState playback(0.0f);
    playback.record_mode = 2048;
    playback.time_step = -123;
    playback.time_frame = 16777217;
    playback.time_factor = 0;
    playback.time_smooth = 2048;
    playback.total_ticks = std::numeric_limits<GameValue>::max();
    playback.total_frames = std::numeric_limits<GameValue>::max();
    prepare_frame_timing(playback, 1.0, 99);
    assert(playback.TIME_TOTAL == 1024000 && playback.previous_timestamp == 1.0f);
    assert(playback.time_step == -123 && playback.time_frame == 16777217);
    assert(playback.total_ticks == -2130706432 && playback.total_frames == -2147482625);
    assert(playback.time_step_float == -0.1201171875f && playback.time_frame_raw_float == 16777216.0f);
    assert(playback.TIME_FAC == 20560);
    playback.total_frames = -1;
    prepare_frame_timing(playback, 2.0, 99);
    assert(playback.total_frames == -1);
    playback.record_mode = 2049; // Only exact record2 bypasses updates.
    prepare_frame_timing(playback, 3.0, 16);
    assert(playback.time_frame == 16384 && playback.time_step == 10);
}

void seconds_dispatch() {
    TimingState state(0.0f);
    state.time_frame = 49152;
    assert(advance_timing_seconds(state));
    assert(state.total_secs == 1024 && state.seconds_accumulator == 32768);
    state.time_frame = 0;
    assert(advance_timing_seconds(state));
    assert(state.total_secs == 2048 && state.seconds_accumulator == 16384);
    assert(advance_timing_seconds(state)); // Equality dispatches once.
    assert(state.total_secs == 3072 && state.seconds_accumulator == 0);
    assert(!advance_timing_seconds(state));
    state.freeze_mode = 1;
    state.time_frame = 16384;
    assert(!advance_timing_seconds(state));
    assert(state.seconds_accumulator == 0 && state.total_secs == 3072);
    prepare_frame_timing(state, 1.0, 0);
    assert(state.total_ticks == 16384); // Freeze does not gate preparation.
    state.freeze_mode = -1;
    assert(advance_timing_seconds(state));
    state.total_secs = std::numeric_limits<GameValue>::max();
    assert(advance_timing_seconds(state));
    assert(state.total_secs == -2147482625);
    state.seconds_accumulator = std::numeric_limits<GameValue>::max();
    state.time_frame = 1;
    assert(!advance_timing_seconds(state));
    assert(state.seconds_accumulator == std::numeric_limits<GameValue>::min());
}

void wait_boundaries() {
    assert(wait_delay(0, 1024) == 0 && wait_delay(1024, 1024) == 0);
    assert(wait_delay(2048, 1024) == 1024);
    assert(wait_delay(std::numeric_limits<GameValue>::max(), 1024) == 1047551);
    assert(wait_delay(-1024, 1024) == -15360);
    assert(wait_delay(-1, 1024) == 0);
    assert(wait_delay(std::numeric_limits<GameValue>::min(), 1024) == 0);
    assert(wait_delay(-134217728, 1024) == 0); // Negated sixteen-fold product wraps negative.
    assert(wait_delay(-134217727, 1024) == -1047551);
    assert(wait_delay(-1, 2000000) == 0); // Upward branch does not subsequently cap.
    assert(wait_delay(-1000000, 2000000) == 951425); // Downward cap may make delay positive.

    auto result = advance_wait(wait_delay(1024, 1024), 512);
    assert(result.resume && result.delay == 0);
    result = advance_wait(1024, 512);
    assert(!result.resume && result.delay == 0); // No resume immediately after frame countdown.
    assert(advance_wait(result.delay, 512).resume);
    result = advance_wait(-512, 512);
    assert(!result.resume && result.delay == 0); // Strict equality carries to another phase.
    assert(advance_wait(result.delay, 512).resume);
    assert(advance_wait(-511, 512).resume);
    assert(!advance_wait(0, 0).resume);
    result = advance_wait(0, -10);
    assert(!result.resume && result.delay == -10);
    result = advance_wait(-1024, 4096);
    assert(!result.resume && result.delay == 0); // Large frame uses min1024 threshold, then clamps carry.
    result = advance_wait(-15360, 4096);
    assert(!result.resume && result.delay == -11264); // Consumer uses time_frame, not producer time_step.
    result = advance_wait(std::numeric_limits<GameValue>::min(), std::numeric_limits<GameValue>::min());
    assert(!result.resume && result.delay == 0); // Wrapped negation and accumulation.

    assert(wait_is_scheduled(0) && wait_is_scheduled(-1));
    assert(!wait_is_scheduled(1) && !wait_is_scheduled(1024));
    assert(!wait_is_frozen(1023, true, 0));
    assert(wait_is_frozen(1024, true, 0));
    assert(!wait_is_frozen(1024, false, 0));
    assert(!wait_is_frozen(2047, false, 0));
    assert(wait_is_frozen(2048, false, 0));
    assert(!wait_is_frozen(2048, true, 8));
    assert(wait_is_frozen(2048, false, 0x100)); // Native continuation bit is not the bit8 exception.
}
}

int main() {
    clock_modes();
    frame_pipeline();
    seconds_dispatch();
    wait_boundaries();
}
