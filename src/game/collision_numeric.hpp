#pragma once
#include "game/numeric.hpp"
#include <cmath>
#include <limits>

namespace supercan::collision_mesh_detail {
using E = long double;
static_assert(std::numeric_limits<E>::digits == 64 && std::numeric_limits<E>::max_exponent == 16384,
              "Collision instruction recipes require native x87 binary80 arithmetic");
static_assert(std::numeric_limits<float>::is_iec559 && std::numeric_limits<float>::digits == 24 &&
              std::numeric_limits<float>::max_exponent == 128);
inline float f32(E x) noexcept { volatile float result = static_cast<float>(x); return result; }
inline E ex(float x) noexcept { return static_cast<E>(x); }
inline E x87_sqrt(E value) noexcept {
    E result;
    asm volatile("fsqrt" : "=t"(result) : "0"(value));
    return result;
}
void helper_cb200(FloatVector&);
} // namespace supercan::collision_mesh_detail
