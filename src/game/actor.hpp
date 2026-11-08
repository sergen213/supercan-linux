#pragma once

#include <cstdint>
#include <span>

namespace supercan {

// Borrowed native 100-DWORD skill views: source ML_TEMP first, destination YOU second.
// Copies only zero-based 48..93, with current-source reads in original store order.
// Overlapping views are supported; no snapshot, conversion, material call or skill2 write.
void model_skill_copy(std::span<const std::uint32_t, 100> source,
                      std::span<std::uint32_t, 100> destination) noexcept;

// Bounded common operation of 10092eb0/10092c10: live FLD32/FSTP32 per word.
// Empty destination returns data() without accessing or validating source.
// Otherwise source must be nonempty (invalid_argument); overlapping views are supported.
// Uses ambient x87 control/status and returns the reached destination end.
std::uint32_t* actor_float_fill(std::span<std::uint32_t> destination,
                               std::span<const std::uint32_t> source);

// 1006de50 on borrowed native resource/descriptor DWORD views, not owned resources.
// Writes only R24, R23, R27, R26, R25, R28 in that order; aliased dimensions stay live.
// Signed SAR halves and Float32 spills use ambient x87 control/status.
void sprite_resource_bounds(std::span<std::uint32_t, 31> resource,
                            std::span<const std::uint32_t, 5> descriptor) noexcept;

} // namespace supercan
