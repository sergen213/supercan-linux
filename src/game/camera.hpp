#pragma once

#include "numeric.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace supercan {
struct CameraPath {
    std::vector<std::array<GameValue,9>> road;
    std::vector<std::array<GameValue,11>> camera;
    std::vector<std::array<GameValue,10>> ai;
    // Raw Q10: predecessor path, predecessor direct, successor path, successor direct.
    std::array<GameValue,4> transitions{};
};
using CameraPaths = std::array<CameraPath,10>;

// Owns all fields, including unused columns; source bytes are not retained.
// Original file_var_read decimal binary32 scan, signed bias, binary32 store, Q10 truncation.
// Unlike the original unchecked fscanf, invalid/incomplete/extra data throws runtime_error.
// Counts and used indices must be integral and in range; flags remain arbitrary raw truth values.
// ASCII scanf whitespace and adjacent signed decimal fields are supported; NUL is never EOF.
CameraPaths load_camera_paths(std::span<const std::uint8_t> bytes);
} // namespace supercan
