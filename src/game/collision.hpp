#pragma once

#include "game/numeric.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>

namespace supercan {
struct CollisionMeshState;
// Numeric IDs are original dispatch-table indices, not inferred shape aliases.
struct CollisionGeometry {
    std::uint32_t type = 0;
    const void* owner = nullptr;
    std::uint32_t flags = 0; // Source +08; bit 1 requests transform recomputation.
    const FloatVector* position = nullptr;
    const FloatBasis* basis = nullptr;
    std::array<float, 4> parameters{}; // Source +4c,+50,+54,+58 for types 0..5.
    CollisionGeometry* child = nullptr; // Type 6 source +4c.
    std::uint32_t rewrite_identity = 0; // Type 6 source +54.
    FloatVector cached_position{};     // Type 6 source +58.
    FloatBasis cached_basis{};         // Type 6 source +68, omitting unread row pads.
    CollisionMeshState* mesh = nullptr; // Borrowed persistent type7 state.
};

struct CollisionContact {
    FloatVector point;
    std::uint32_t pad0c;
    FloatVector normal;
    std::uint32_t pad1c;
    float depth;
    // Original raw slots +24/+28: geometry identity OR original triangle/raw ID.
    // Unwritten slots keep the caller's supplied alternative and value.
    std::variant<const CollisionGeometry*, std::uint32_t> a;
    std::variant<const CollisionGeometry*, std::uint32_t> b;
};

// Physical output bound includes attempted/prewritten records, independently of
// signed logical capacity. Unsupported IDs/children throw invalid_argument.
std::size_t collision_storage_bound(const CollisionGeometry& a,
                                    const CollisionGeometry& b,
                                    std::int32_t capacity);
// Numeric0..6 does not allocate or initialize pads. Type7 uses its supplied shared
// workspace and persistent caches; no normalization or capacity>=1 policy.
// Arithmetic uses x87 long-double registers and explicit original binary32 stores;
// caller supplies the ambient x87 precision/rounding environment.
// Throws domain_error at original indeterminate stack/unwritten interval reads;
// no invented contact/miss. Borrowed child pointers are restored on errors.
int dispatch_collision(CollisionGeometry& a, CollisionGeometry& b,
                       std::int32_t capacity, std::span<CollisionContact> storage);
} // namespace supercan
