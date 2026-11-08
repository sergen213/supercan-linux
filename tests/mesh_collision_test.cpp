#include "game/collision_mesh.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>
#include <variant>
#include <utility>
#include <vector>

namespace {
using namespace supercan;
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
#include "mesh_builder_checks.inc"
#include "mesh_sphere_line_checks.inc"
#include "mesh_box_axial_checks.inc"
#include "mesh_pair_checks.inc"
CollisionGeometry* changing_wrapper = nullptr;
CollisionGeometry* replacement_child = nullptr;
int replace_child_and_throw(CollisionGeometry&, CollisionGeometry&, std::uint32_t,
                            std::uint32_t, std::uint32_t) {
    changing_wrapper->child = replacement_child;
    throw std::domain_error("Supplied callback terminates at an unavailable input boundary");
}

void metadata_and_dispatch_boundaries() {
    const std::array<std::array<float,4>,3> vertices{{{-1,-1,0,0},{1,-1,0,0},{0,1,0,0}}};
    const std::array<std::array<std::uint32_t,3>,1> triangles{{{0,1,2}}};
    IndexedCollisionMesh mesh;
    mesh.vertices = std::as_bytes(std::span(vertices));
    mesh.indices = std::as_bytes(std::span(triangles));
    mesh.vertex_count = 3;
    mesh.triangle_count = 1;
    auto tree = build_collision_mesh_tree(mesh);
    tree.bind(mesh);
    CollisionMeshWorkspace workspace;
    CollisionMeshState state;
    state.mesh = &mesh;
    state.workspace = &workspace;
    const FloatVector zero{0,0,0}, start{0,0,1};
    const FloatBasis identity{1,0,0,0,1,0,0,0,1};
    const FloatBasis downward{1,0,0,0,1,0,0,0,-1};
    CollisionGeometry target;
    target.type = 7;
    target.position = &zero;
    target.basis = &identity;
    target.mesh = &state;
    CollisionGeometry ray;
    ray.type = 5;
    ray.position = &start;
    ray.basis = &downward;
    ray.parameters[0] = 2;
    std::array<CollisionContact,2> output;
    auto reset = [&] {
        for (auto& contact : output)
            contact = {{17,19,23},0x13579bdfU,{29,31,37},0x2468ace0U,41,
                       std::uint32_t(0xa5a5a5a5U),std::uint32_t(0x5a5a5a5aU)};
    };
    check(collision_storage_bound(target,ray,0) == 0, "mesh zero K bound");
    check(collision_storage_bound(target,ray,65537) == 1, "mesh bound uses low16 K");
    check(collision_storage_bound(target,ray,-1) == 65535, "mesh negative K bound");
    check(workspace.line_hits.count == 0 && state.sphere_caches.empty(),
          "storage bound does not execute query or allocate caches");
    reset();
    check(dispatch_collision(target,ray,1,output) == 1, "supplied singleton line hit");
    check(std::get<std::uint32_t>(output[0].a) == 0 &&
          std::get<std::uint32_t>(output[0].b) == 0,
          "mesh line contact carries both source triangle IDs");
    check(output[0].pad0c == 0 && output[0].pad1c == 0x2468ace0U,
          "line writes only point pad");
    const auto direct_normal = output[0].normal;
    reset();
    check(dispatch_collision(ray,target,1,output) == 1, "reverse mesh line hit");
    for (int i = 0; i != 3; ++i)
        check(std::bit_cast<std::uint32_t>(output[0].normal[i]) ==
              std::bit_cast<std::uint32_t>(-direct_normal[i]), "reverse mesh line normal");
    check(std::get<std::uint32_t>(output[0].a) == 0 &&
          std::get<std::uint32_t>(output[0].b) == 0, "reverse retains ID alternatives");
    CollisionGeometry wrapper;
    wrapper.type = 6;
    wrapper.position = &zero;
    wrapper.basis = &identity;
    wrapper.child = &target;
    wrapper.flags = 2;
    wrapper.rewrite_identity = 1;
    reset();
    check(dispatch_collision(wrapper,ray,1,output) == 1, "type6 wrapped7 line hit");
    check(std::get<const CollisionGeometry*>(output[0].a) == &wrapper &&
          std::get<std::uint32_t>(output[0].b) == 0,
          "type6 identity rewrite replaces an ID alternative");
    check(target.position == &zero && target.basis == &identity && target.owner == nullptr,
          "type6 mesh borrowed transform restoration");
    reset();
    check(dispatch_collision(ray,wrapper,1,output) == 1, "reversed type6 wrapped7 line hit");
    check(std::get<std::uint32_t>(output[0].a) == 0 &&
          std::get<const CollisionGeometry*>(output[0].b) == &wrapper,
          "reverse exchanges independent metadata alternatives");
    auto replacement = target;
    changing_wrapper = &wrapper;
    replacement_child = &replacement;
    state.line = replace_child_and_throw;
    bool rejected = false;
    try { (void)dispatch_collision(wrapper,ray,1,output); }
    catch (const std::domain_error&) { rejected = true; }
    check(rejected && wrapper.child == &replacement, "callback child mutation retained on error");
    check(target.position == &zero && target.basis == &identity && target.owner == nullptr,
          "error restores the actual borrowed child despite callback rebinding");
    check(replacement.position == &zero && replacement.basis == &identity,
          "error does not overwrite callback replacement child");
    state.line = nullptr;
    wrapper.child = &target;
    changing_wrapper = replacement_child = nullptr;
    const int owner = 0;
    target.owner = ray.owner = &owner;
    check(collision_storage_bound(target,ray,1) == 0 &&
          dispatch_collision(target,ray,1,{}) == 0, "same owner mesh query filtered");
    check(dispatch_collision(target,target,1,{}) == 0, "mesh self query filtered");
    target.owner = ray.owner = nullptr;
    for (auto type : {3U,4U}) {
        CollisionGeometry inactive;
        inactive.type = type;
        inactive.position = &zero;
        inactive.basis = &identity;
        check(collision_storage_bound(inactive,target,-1) == 0,
              "literal null mesh cell has no physical writes");
        check(dispatch_collision(inactive,target,-1,{}) == 0 &&
              dispatch_collision(target,inactive,-1,{}) == 0,
              "literal null mesh cells in both orientations");
    }
}
} // namespace

int main() {
    const char* stage = "builder";
    try {
        mesh_builder_checks();
        stage = "sphere/line";
        mesh_sphere_line_checks();
        stage = "box/axial";
        mesh_box_axial_checks();
        stage = "mesh77";
        mesh_pair_checks();
        stage = "metadata/dispatch";
        metadata_and_dispatch_boundaries();
    } catch (const std::exception& error) {
        std::cerr << stage << ": " << error.what() << '\n';
        return 1;
    }
}
