#pragma once

#include "game/collision.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace supercan {
// References retain the original pointer/primitive distinction without host pointer tagging.
struct CollisionMeshRef {
    std::uint32_t index = 0;
    bool primitive = false;
    bool null = false;
};
struct CollisionMeshNode {
    FloatVector center{};
    FloatVector extent{};
    std::array<std::int16_t, 3> quantized_center{};
    std::array<std::uint16_t, 3> quantized_extent{};
    std::array<CollisionMeshRef, 2> children{}; // Original positive/negative children.
    bool leaf = false;
    std::uint32_t triangle = 0;
};
struct IndexedCollisionMesh {
    std::span<const std::byte> indices;
    std::span<const std::byte> vertices;
    std::uint32_t triangle_count = 0;
    std::uint32_t vertex_count = 0;
    std::int32_t index_stride = 12;
    std::int32_t vertex_stride = 16;
    bool vertices_float = true;
    bool quantized = false;
    bool no_leaf = false; // Factory flags start0; selected N>1 builder sets this.
    bool singleton = false;
    std::span<const CollisionMeshNode> nodes;
    CollisionMeshRef root{};
    FloatVector center_scale{};
    FloatVector extent_scale{};
    FloatVector center{};
    FloatVector extent{};
    std::span<const FloatVector> triangle_normals;
    std::span<const std::uint8_t> features;
    std::array<float, 16> previous_matrix{}; // Terrain binder initializes zeros, not identity.
};
struct CollisionCandidateBuffer {
    std::vector<std::uint32_t> data; // Size is source capacity, including retained spare words.
    std::uint32_t count = 0;
    float growth = 2.0f;
};
struct CollisionSphereCache {
    CollisionCandidateBuffer candidates;
    const IndexedCollisionMesh* model = nullptr;
    FloatVector center{};
    float radius_squared = 0;
    float inflation = 1.1f;
    const CollisionGeometry* key = nullptr;
};
struct CollisionBoxCache {
    CollisionCandidateBuffer candidates;
    const IndexedCollisionMesh* model = nullptr;
    FloatVector center{};
    FloatVector extent{};
    FloatBasis basis{1,0,0,0,1,0,0,0,1};
    float inflation = 1.1f;
    const CollisionGeometry* key = nullptr;
};
struct CollisionMeshQueryState {
    std::uint32_t flags = 0;
    const IndexedCollisionMesh* model = nullptr;
    const IndexedCollisionMesh* model_b = nullptr;
    CollisionCandidateBuffer* candidates = nullptr;
    std::uint32_t node_tests = 0;
    std::uint32_t triangle_tests = 0;
    std::uint32_t triangle_bv_tests = 0;
    std::array<float, 160> lanes{}; // Original query-context float stores, by source offset.
};
struct CollisionMeshKernelState {
    CollisionGeometry* a = nullptr;
    CollisionGeometry* b = nullptr;
    CollisionContact* output = nullptr;
    std::uint32_t count = 0;
    std::uint32_t capacity = 0;
    std::array<float, 160> lanes{};
    void* temporary = nullptr; // Source axial 40-byte payload records; owner uses RAII.
    std::uint32_t temporary_count = 0;
    std::uint32_t temporary_capacity = 0;
};
struct CollisionMeshWorkspace {
    CollisionSphereCache sphere_scratch;
    CollisionBoxCache box_scratch;
    CollisionCandidateBuffer line_hits; // Four words per original {id,t,u,v}.
    CollisionCandidateBuffer mesh_pairs; // Two words per primitive pair.
    CollisionMeshQueryState sphere_query{0x12};
    CollisionMeshQueryState box_query{0x2};
    CollisionMeshQueryState line_query{};
    CollisionMeshQueryState pair_query{};
    CollisionMeshKernelState box_kernel;
    CollisionMeshKernelState axial_kernel;
    std::array<FloatVector, 3> double_scratch{}; // Shared original 105c02b4 alias.
    bool full_box_sat = true;
    bool triangle_bv_axes = true;
    bool line_nearest = false;
    bool line_culling = true;
    std::uint32_t pair_mode = 0x10;
    std::uint32_t pair_cached_a = 0;
    std::uint32_t pair_cached_b = 1;
    bool pair_cache_initialized = false;
    const IndexedCollisionMesh* pair_cached_model_a = nullptr;
    const IndexedCollisionMesh* pair_cached_model_b = nullptr;
    CollisionMeshWorkspace() {
        line_query.lanes[0x84/4] = 0x1.fffffep127f;
        line_query.candidates = &line_hits;
    }
    CollisionMeshWorkspace(const CollisionMeshWorkspace&) = delete;
    CollisionMeshWorkspace& operator=(const CollisionMeshWorkspace&) = delete;
};
struct CollisionMeshState {
    const IndexedCollisionMesh* mesh = nullptr;
    CollisionMeshWorkspace* workspace = nullptr; // Explicit shared, nonreentrant source instance.
    int (*accept)(CollisionGeometry&, CollisionGeometry&, std::uint32_t) = nullptr;
    int (*bulk)(CollisionGeometry&, CollisionGeometry&, std::uint32_t*, std::int32_t) = nullptr;
    int (*line)(CollisionGeometry&, CollisionGeometry&, std::uint32_t,
                std::uint32_t, std::uint32_t) = nullptr;
    bool sphere_cache_enabled = false;
    bool box_cache_enabled = false;
    std::vector<CollisionSphereCache> sphere_caches;
    std::vector<CollisionBoxCache> box_caches;
};
struct CollisionMeshTree {
    std::vector<CollisionMeshNode> nodes;
    FloatVector center{};
    FloatVector extent{};
    bool singleton = false;
    // Borrowed descriptor must not outlive this owner or original index/vertex bytes.
    void bind(IndexedCollisionMesh&) const;
};
CollisionMeshTree build_collision_mesh_tree(const IndexedCollisionMesh&);
void validate_collision_mesh(const CollisionMeshState&);
namespace collision_mesh_detail {
void candidate_append(CollisionCandidateBuffer&, std::uint32_t);
std::array<FloatVector, 3> local_triangle(const IndexedCollisionMesh&, std::uint32_t,
                                         CollisionMeshWorkspace&);
std::array<FloatVector, 3> world_triangle(const CollisionGeometry&, std::uint32_t);
int kernel_100bb900(CollisionGeometry&, CollisionGeometry&, std::int32_t, CollisionContact*);
int kernel_100ca970(CollisionGeometry&, CollisionGeometry&, std::int32_t, CollisionContact*);
int kernel_100c3100(CollisionGeometry&, CollisionGeometry&, std::int32_t, CollisionContact*);
int kernel_100c8100(CollisionGeometry&, CollisionGeometry&, std::int32_t, CollisionContact*);
int kernel_100c5750(CollisionGeometry&, CollisionGeometry&, std::int32_t, CollisionContact*);
} // namespace collision_mesh_detail
} // namespace supercan
