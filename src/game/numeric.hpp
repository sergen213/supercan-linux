#pragma once

#include <array>
#include <cstdint>

namespace supercan {
// Original signed32 raw Q10: one = 1024. Integer results wrap, never saturate.
using GameValue = std::int32_t;
GameValue fixed_multiply(GameValue a, GameValue b) noexcept; // Half ties toward positive infinity.
GameValue fixed_divide(GameValue a, GameValue b); // domain_error on zero; overflow_error on IDIV overflow.
GameValue fixed_add(GameValue a, GameValue b) noexcept;
GameValue fixed_subtract(GameValue a, GameValue b) noexcept;
// Mandatory binary32 store; rounding follows the host FP mode, not an assumed x87 control word.
float fixed_to_float(GameValue value) noexcept;
// Scaled finite int32 normal domain only; domain_error for unsupported x87/SSE exception-domain inputs.
GameValue float_to_fixed(float value);
// Selected SSE2 CVTTSD2SI: truncate the scaled input, returning INT_MIN on invalid conversion.
GameValue float_to_fixed_truncated(float value) noexcept;
// 10153b20 (_ftol2) on an x87 ST0 value: sse2 = live CRT word 105d4680 selects
// FSTP64+CVTTSD2SI (INT_MIN on invalid); otherwise ambient FISTP64 with the
// residual carry correction, returning the low word (invalid int64 low word 0).
GameValue stored_double_to_signed(long double st0, bool sse2) noexcept;
// Original FLD32/FMUL64(1024)/FISTP32: ambient x87 rounding/control and status flags.
// Masked invalid stores INT_MIN (also a valid exact result); unmasked exceptions retain hardware behavior.
GameValue float_to_fixed_rounded(float value) noexcept;
// Unscaled stored-double conversion for integer-domain consumers, including bone mutation cache.
GameValue truncate_game_integer(double value) noexcept;
GameValue fixed_integer(GameValue value) noexcept;
// Clamp's upper-bound comparison precedes its lower-bound comparison, even for reversed bounds.
GameValue fixed_clamp(GameValue value, GameValue minimum, GameValue maximum) noexcept;
// Updates speed and returns displacement separately; nonpositive friction takes the linear branch.
GameValue fixed_accelerate(GameValue& speed, GameValue acceleration,
                           GameValue friction, GameValue time_step) noexcept;

using FixedVector = std::array<GameValue,3>;
using FloatVector = std::array<float,3>;
using FloatBasis = std::array<float,9>;
// Observed D3DX SSE/SSE2 graph, ambient MXCSR; no endpoint shortcut, including nonfinite inputs.
// By-value result preserves assignment to any whole input vector; reads exactly three floats per point.
FloatVector catmull_rom(const FloatVector& p0, const FloatVector& p1,
                       const FloatVector& p2, const FloatVector& p3, float t) noexcept;
// Recovered operands/constants/store stages; host math/FPU is not original CRT bitwise parity.
// Indexed signed16 SDK angles; +180 degrees maps to -180 before the inclusive wrap.
GameValue fixed_angle(GameValue angle) noexcept;
GameValue fixed_sine(GameValue angle) noexcept;
GameValue fixed_cosine(GameValue angle) noexcept;
GameValue fixed_lerp(GameValue current, GameValue target, GameValue fraction) noexcept;
FixedVector wrapped_vector_difference(const FixedVector& a, const FixedVector& b) noexcept;
GameValue fixed_distance(const FixedVector& a, const FixedVector& b) noexcept;
float squared_xy_distance(const FixedVector& a, const FixedVector& b) noexcept;
// Direct unindexed float32 radians, not fixed_sine/fixed_cosine; roll is ignored.
FixedVector vec_for_angle(const FixedVector& angles) noexcept;
// Returns raw Q10 length. Roll is untouched; length<.001 leaves all angles untouched.
GameValue vec_to_angle(FixedVector& angles, const FixedVector& vector) noexcept;
FloatBasis float_basis_from_angles(const FloatVector& angles) noexcept;
FloatBasis float_basis_from_fixed_angles(const FixedVector& angles) noexcept;
FloatVector float_apply_basis(const FloatVector& point, const FloatBasis& basis) noexcept;
FixedVector rotate_fixed_vector(const FixedVector& vector, const FixedVector& angles) noexcept;
// 002d6ead: first sample only gates motion; second feeds a separate rounded product.
// Raw Q10 /16 follows both products; wrapped sign crossing or no progress snaps to target.
GameValue smooth_varlerp(GameValue current, GameValue target, GameValue speed,
                        GameValue first_time_step, GameValue second_time_step) noexcept;
// Original helpers sample time_step twice. The first nonpositive sample returns target;
// IDIV faults from the second sample are surfaced by fixed_divide.
GameValue smooth_anglerp(GameValue current, GameValue target, GameValue speed,
                        GameValue first_time_step, GameValue second_time_step);
// Float overshoot signs use ambient FISTP rounding; unordered/equal candidates snap to target.
float smooth_lerp_float(float current, float target, float speed,
                        GameValue first_time_step, GameValue second_time_step);

// Caller owns the CRT stream; even a zero range consumes exactly one draw.
std::uint32_t legacy_random_draw(std::uint32_t& state) noexcept;
GameValue legacy_random(std::uint32_t& state, GameValue range_raw) noexcept;
// Nonzero argument installs all raw32 bits. Zero uses the explicit wall-time sum modulo32.
// Both paths discard one draw and return123 Q10; platform epoch/baseline acquisition is separate.
GameValue legacy_random_seed(std::uint32_t& state, GameValue argument_raw,
                             std::uint32_t epoch_seconds_low,
                             std::uint32_t elapsed_wall_milliseconds_low) noexcept;
} // namespace supercan
