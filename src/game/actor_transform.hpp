#pragma once

#include <cstdint>

namespace supercan {

// Borrowed native float views; ambient x87 control/status, ordered live reads.
// No allocation, validation or alias snapshot.
void actor_project_point(float* out3, const float* matrix16, const float* point3) noexcept;
void actor_refresh_point(float* out3, const float* localcenter3,
                         const float* actorposition3, const float* rotation16) noexcept;

// 10155040/1015505d with caller-supplied live 105d39a8 runtime word.
// Original CRT error-service entries fail visibly; no replacement matherr policy.
long double actor_producer_sqrt(long double input, std::uint32_t live_runtime_mode);

} // namespace supercan
