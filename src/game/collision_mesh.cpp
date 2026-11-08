#include "game/collision_mesh.hpp"
#include "game/collision_numeric.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace supercan {
namespace {
using collision_mesh_detail::E;
using collision_mesh_detail::ex;
using collision_mesh_detail::f32;
constexpr std::uint64_t source_address_space = std::uint64_t{1} << 32;

std::size_t record_offset(std::span<const std::byte> bytes, std::uint32_t index,
                          std::int32_t stride, std::size_t width) {
    if (stride <= 0 || static_cast<std::size_t>(stride) < width)
        throw std::invalid_argument("collision mesh stride cannot address a complete record");
    const auto offset = std::uint64_t{index} * static_cast<std::uint32_t>(stride);
    if (offset + width > source_address_space || offset + width > bytes.size())
        throw std::invalid_argument("collision mesh record exceeds source32 or borrowed byte bounds");
    return static_cast<std::size_t>(offset);
}
template<class T>
T load(std::span<const std::byte> bytes, std::size_t offset) {
    T value;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}
std::array<std::uint32_t,3> triangle_indices(const IndexedCollisionMesh& mesh,
                                             std::uint32_t ordinal) {
    if (ordinal >= mesh.triangle_count)
        throw std::invalid_argument("collision mesh triangle ordinal is out of range");
    const auto offset = record_offset(mesh.indices, ordinal, mesh.index_stride, 12);
    std::array<std::uint32_t,3> result;
    for (std::size_t corner = 0; corner < 3; ++corner) {
        result[corner] = load<std::uint32_t>(mesh.indices, offset + corner * 4);
        if (result[corner] >= mesh.vertex_count)
            throw std::invalid_argument("collision mesh original vertex index is out of range");
    }
    return result;
}
std::array<E,3> vertex(const IndexedCollisionMesh& mesh, std::uint32_t index) {
    if (index >= mesh.vertex_count)
        throw std::invalid_argument("collision mesh vertex index is out of range");
    const auto width = mesh.vertices_float ? 12U : 24U;
    const auto offset = record_offset(mesh.vertices, index, mesh.vertex_stride, width);
    std::array<E,3> result;
    for (std::size_t axis = 0; axis < 3; ++axis)
        result[axis] = mesh.vertices_float
            ? ex(load<float>(mesh.vertices, offset + axis * 4))
            : static_cast<E>(load<double>(mesh.vertices, offset + axis * 8));
    return result;
}
void validate_descriptor(const IndexedCollisionMesh& mesh) {
    if (mesh.triangle_count == 0 || mesh.vertex_count == 0)
        throw std::invalid_argument("collision mesh descriptor requires nonempty geometry");
    record_offset(mesh.indices, mesh.triangle_count - 1, mesh.index_stride, 12);
    record_offset(mesh.vertices, mesh.vertex_count - 1, mesh.vertex_stride,
                  mesh.vertices_float ? 12 : 24);
    if (!mesh.triangle_normals.empty() && mesh.triangle_normals.size() < mesh.triangle_count)
        throw std::invalid_argument("collision mesh normal table is truncated");
    if (!mesh.features.empty() && mesh.features.size() < mesh.triangle_count)
        throw std::invalid_argument("collision mesh feature table is truncated");
    for (std::uint32_t ordinal = 0; ordinal < mesh.triangle_count; ++ordinal)
        triangle_indices(mesh, ordinal);
}
E unsigned_x87(std::uint32_t value) {
    E result = static_cast<E>(std::bit_cast<std::int32_t>(value));
    if (value & 0x80000000U) result += ex(4294967296.0f);
    return result;
}

struct Bounds { FloatVector center; FloatVector extent; };
Bounds indexed_bounds(const IndexedCollisionMesh& mesh, std::span<const std::uint32_t> ids,
                      CollisionMeshWorkspace& workspace) {
    constexpr float largest = std::numeric_limits<float>::max();
    FloatVector minimum{largest,largest,largest}, maximum{-largest,-largest,-largest};
    for (const auto id : ids) {
        const auto triangle = collision_mesh_detail::local_triangle(mesh, id, workspace);
        // 100e4020: minimum pass precedes maximum pass, and equal/unordered replaces.
        for (const auto& corner : triangle)
            for (std::size_t axis = 0; axis < 3; ++axis)
                if (!(ex(minimum[axis]) < ex(corner[axis]))) minimum[axis] = corner[axis];
        for (const auto& corner : triangle)
            for (std::size_t axis = 0; axis < 3; ++axis)
                if (!(ex(maximum[axis]) > ex(corner[axis]))) maximum[axis] = corner[axis];
    }
    Bounds result;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        result.center[axis] = f32(ex(f32(ex(minimum[axis]) + ex(maximum[axis]))) * ex(0.5f));
        result.extent[axis] = f32(ex(f32(ex(maximum[axis]) - ex(minimum[axis]))) * ex(0.5f));
    }
    return result;
}
Bounds global_bounds(const IndexedCollisionMesh& mesh) {
    // 100bc1b0 bounds are NOT the indexed tree root bounds. Double Z minimum stays x87.
    constexpr float largest = std::numeric_limits<float>::max();
    FloatVector minimum{largest,largest,largest}, maximum{-largest,-largest,-largest};
    E minimum_z = ex(largest);
    for (std::uint32_t index = 0; index < mesh.vertex_count; ++index) {
        const auto v = vertex(mesh, index);
        for (std::size_t axis = 0; axis < 3; ++axis)
            if (v[axis] > ex(maximum[axis])) maximum[axis] = f32(v[axis]);
        for (std::size_t axis = 0; axis < 2; ++axis)
            if (v[axis] < ex(minimum[axis])) minimum[axis] = f32(v[axis]);
        if (minimum_z > v[2]) minimum_z = v[2];
    }
    Bounds result;
    for (std::size_t axis = 0; axis < 2; ++axis) {
        result.center[axis] = f32((ex(minimum[axis]) + ex(maximum[axis])) * ex(0.5f));
        result.extent[axis] = f32(ex(maximum[axis]) - ex(result.center[axis]));
    }
    const E center_z = (minimum_z + ex(maximum[2])) * ex(0.5f);
    result.center[2] = f32(center_z);
    result.extent[2] = f32(ex(maximum[2]) - center_z);
    return result;
}
E triangle_coordinate(const IndexedCollisionMesh& mesh, std::uint32_t id, std::size_t axis,
                      CollisionMeshWorkspace& workspace) {
    const auto v = collision_mesh_detail::local_triangle(mesh, id, workspace);
    return ((ex(v[2][axis]) + ex(v[1][axis])) + ex(v[0][axis])) * ex(0.3333333432674407958984375f);
}
std::size_t variance_axis(const IndexedCollisionMesh& mesh, std::span<const std::uint32_t> ids,
                          CollisionMeshWorkspace& workspace) {
    FloatVector mean{}, sum{};
    for (const auto id : ids)
        for (std::size_t axis = 0; axis < 3; ++axis)
            mean[axis] = f32(triangle_coordinate(mesh, id, axis, workspace) + ex(mean[axis]));
    E reciprocal = ex(1.0f) / unsigned_x87(static_cast<std::uint32_t>(ids.size()));
    for (auto& component : mean) component = f32(ex(component) * reciprocal);
    for (const auto id : ids) {
        // x/y callbacks spill; Z is carried without a DWORD store (100e47e8..100e4846).
        const float x = f32(triangle_coordinate(mesh, id, 0, workspace));
        const float y = f32(triangle_coordinate(mesh, id, 1, workspace));
        const E z = triangle_coordinate(mesh, id, 2, workspace);
        const std::array<E,3> delta{ex(x)-ex(mean[0]), ex(y)-ex(mean[1]), z-ex(mean[2])};
        for (std::size_t axis = 0; axis < 3; ++axis)
            sum[axis] = f32(delta[axis] * delta[axis] + ex(sum[axis]));
    }
    reciprocal = ex(1.0f) / unsigned_x87(static_cast<std::uint32_t>(ids.size()) - 1);
    const float x = f32(ex(sum[0]) * reciprocal);
    const E retained_y = ex(sum[1]) * reciprocal;
    const float y = f32(retained_y);
    const float z = f32(ex(sum[2]) * reciprocal);
    std::size_t axis = retained_y > ex(x) ? 1 : 0;
    if (ex(z) > ex(axis == 0 ? x : y)) axis = 2;
    return axis;
}
std::size_t partition(const IndexedCollisionMesh& mesh, std::span<std::uint32_t> ids,
                      std::size_t axis, CollisionMeshWorkspace& workspace) {
    E sum = ex(0.0f);
    for (const auto id : ids) {
        const auto v = collision_mesh_detail::local_triangle(mesh, id, workspace);
        sum += ex(v[0][axis]);
        sum += ex(v[1][axis]);
        sum += ex(v[2][axis]);
    }
    const auto denominator = static_cast<std::uint32_t>(ids.size()) * std::uint32_t{3};
    const float plane = f32(sum / unsigned_x87(denominator));
    std::size_t positive = 0;
    for (std::size_t i = 0; i < ids.size(); ++i)
        if (triangle_coordinate(mesh, ids[i], axis, workspace) > ex(plane)) {
            std::swap(ids[i], ids[positive]);
            ++positive;
        }
    return positive == 0 || positive == ids.size() ? ids.size() >> 1 : positive;
}

void validate_candidate_buffer(const CollisionCandidateBuffer& buffer) {
    if (buffer.data.size() > std::numeric_limits<std::uint32_t>::max() / 4U
        || buffer.count > buffer.data.size())
        throw std::invalid_argument("collision candidate words exceed source capacity");
}
// 10153b56 rounds with ambient FISTP, then adjusts by the stored residual to truncate.
std::uint32_t source_truncate(E value) {
    const auto sign = std::bit_cast<std::uint32_t>(f32(value));
    std::int64_t integer;
    asm volatile("fistpq %0" : "=m"(integer) : "t"(value) : "st");
    auto words = std::bit_cast<std::uint64_t>(integer);
    if (words != 0) {
        const auto residual = std::bit_cast<std::uint32_t>(f32(value - static_cast<E>(integer)));
        if (sign & 0x80000000U) {
            if (std::uint64_t{residual ^ 0x80000000U} + 0x7fffffffU > 0xffffffffU) ++words;
        } else if (std::uint64_t{residual} + 0x7fffffffU > 0xffffffffU) --words;
    }
    return static_cast<std::uint32_t>(words);
}
} // namespace

void validate_collision_mesh(const CollisionMeshState& state) {
    if (!state.mesh || !state.workspace)
        throw std::invalid_argument("collision mesh requires borrowed descriptor and shared workspace");
    const auto& mesh = *state.mesh;
    validate_descriptor(mesh);
    validate_candidate_buffer(state.workspace->sphere_scratch.candidates);
    validate_candidate_buffer(state.workspace->box_scratch.candidates);
    validate_candidate_buffer(state.workspace->line_hits);
    validate_candidate_buffer(state.workspace->mesh_pairs);
    for (const auto& cache : state.sphere_caches) validate_candidate_buffer(cache.candidates);
    for (const auto& cache : state.box_caches) validate_candidate_buffer(cache.candidates);
    if (mesh.triangle_count == 1) {
        if (!mesh.singleton || !mesh.nodes.empty())
            throw std::invalid_argument("collision singleton must retain its explicit rootless source state");
        return;
    }
    const auto expected = mesh.no_leaf ? std::uint64_t{mesh.triangle_count} - 1
                                      : std::uint64_t{mesh.triangle_count} * 2 - 1;
    const auto node_width = mesh.quantized ? (mesh.no_leaf ? 20U : 16U) : 32U;
    if (std::uint64_t{mesh.nodes.size()} * node_width >= source_address_space || mesh.root.primitive)
        throw std::invalid_argument("collision hierarchy exceeds source node bounds or has a primitive root");
    std::vector<std::uint8_t> nodes(mesh.nodes.size()), leaves(mesh.triangle_count);
    std::vector<CollisionMeshRef> pending;
    pending.push_back(mesh.root);
    bool partial = false;
    while (!pending.empty()) {
        const auto ref = pending.back();
        pending.pop_back();
        if (ref.null) {
            if (ref.primitive)
                throw std::invalid_argument("collision null node cannot be a primitive reference");
            if (mesh.quantized || !mesh.no_leaf)
                throw std::domain_error("collision hierarchy mode has no closed null-node source return");
            partial = true;
            continue;
        }
        if (ref.primitive) {
            if (!mesh.no_leaf || ref.index >= mesh.triangle_count || leaves[ref.index]++)
                throw std::invalid_argument("collision hierarchy has invalid or repeated primitive ordinal");
            continue;
        }
        if (ref.index >= mesh.nodes.size() || nodes[ref.index]++)
            throw std::invalid_argument("collision hierarchy has a cycle or reused node");
        const auto& node = mesh.nodes[ref.index];
        if (node.leaf) {
            if (mesh.no_leaf || node.triangle >= mesh.triangle_count || leaves[node.triangle]++)
                throw std::invalid_argument("collision hierarchy leaf is invalid or repeated");
        } else {
            pending.push_back(node.children[1]);
            pending.push_back(node.children[0]);
        }
    }
    if (!partial && (mesh.nodes.size() != expected
        || std::find(nodes.begin(), nodes.end(), 0) != nodes.end()
        || std::find(leaves.begin(), leaves.end(), 0) != leaves.end()))
        throw std::invalid_argument("collision hierarchy omits nodes or original primitive ordinals");
}

CollisionMeshTree build_collision_mesh_tree(const IndexedCollisionMesh& mesh) {
    validate_descriptor(mesh);
    if (std::uint64_t{mesh.triangle_count} * 2 - 1 > (source_address_space - 4) / 36
        || std::uint64_t{mesh.triangle_count} * 4 > source_address_space - 4)
        throw std::invalid_argument("selected collision tree exceeds source32 allocation bounds");
    CollisionMeshTree result;
    result.singleton = mesh.triangle_count == 1;
    if (!result.singleton) {
        std::vector<std::uint32_t> order(mesh.triangle_count);
        for (std::uint32_t i = 0; i < mesh.triangle_count; ++i) order[i] = i;
        CollisionMeshWorkspace workspace;
        result.nodes.reserve(mesh.triangle_count - 1);
        struct Subset { std::size_t begin, count; std::uint32_t parent; std::size_t child; };
        std::vector<Subset> pending;
        pending.push_back({0,mesh.triangle_count,0,0});
        while (!pending.empty()) {
            const auto subset = pending.back();
            pending.pop_back();
            auto ids = std::span(order).subspan(subset.begin, subset.count);
            const auto bounds = indexed_bounds(mesh, ids, workspace); // Source also visits leaves.
            if (subset.count == 1) {
                result.nodes[subset.parent].children[subset.child] = {ids[0],true};
                continue;
            }
            const auto index = static_cast<std::uint32_t>(result.nodes.size());
            if (index != 0) result.nodes[subset.parent].children[subset.child] = {index,false};
            auto& node = result.nodes.emplace_back();
            node.center = bounds.center;
            node.extent = bounds.extent;
            const auto positive = partition(mesh, ids, variance_axis(mesh, ids, workspace), workspace);
            pending.push_back({subset.begin + positive,subset.count - positive,index,1});
            pending.push_back({subset.begin,positive,index,0});
        }
        // Packing runs after all indexed construction callbacks, in positive DFS order.
        for (auto& node : result.nodes)
            for (auto& component : node.extent)
                if (ex(component) == ex(0.0f)) component = 10.0f;
    }
    const auto bounds = global_bounds(mesh); // Binder scans all global vertices AFTER tree construction.
    result.center = bounds.center;
    result.extent = bounds.extent;
    return result;
}
void CollisionMeshTree::bind(IndexedCollisionMesh& mesh) const {
    if (mesh.triangle_count == 0
        || singleton != (mesh.triangle_count == 1)
        || nodes.size() != (singleton ? 0 : std::size_t{mesh.triangle_count} - 1))
        throw std::invalid_argument("collision tree binding requires matching original triangle count");
    mesh.nodes = nodes;
    mesh.root = {};
    mesh.singleton |= singleton; // 100d4650 does not clear the old source singleton flag.
    if (!singleton) {
        mesh.quantized = false;
        mesh.no_leaf = true;
    }
    mesh.center = center;
    mesh.extent = extent;
}

namespace collision_mesh_detail {
void candidate_append(CollisionCandidateBuffer& buffer, std::uint32_t word) {
    validate_candidate_buffer(buffer);
    if (buffer.count == buffer.data.size()) {
        const auto needed = std::uint64_t{buffer.count} + 1;
        const auto grown = buffer.data.empty() ? 2U
            : source_truncate(unsigned_x87(static_cast<std::uint32_t>(buffer.data.size())) * ex(buffer.growth));
        const auto capacity = std::max<std::uint64_t>(grown, needed);
        if (capacity > std::numeric_limits<std::uint32_t>::max() / 4U)
            throw std::length_error("collision candidate allocation exceeds source32 byte size");
        buffer.data.resize(static_cast<std::size_t>(capacity)); // Allocation failure propagates.
    }
    buffer.data[buffer.count++] = word;
}
std::array<FloatVector,3> local_triangle(const IndexedCollisionMesh& mesh, std::uint32_t id,
                                        CollisionMeshWorkspace& workspace) {
    const auto indices = triangle_indices(mesh, id);
    std::array<FloatVector,3> result;
    for (std::size_t corner = 0; corner < 3; ++corner) {
        const auto offset = record_offset(mesh.vertices, indices[corner], mesh.vertex_stride,
                                          mesh.vertices_float ? 12 : 24);
        for (std::size_t axis = 0; axis < 3; ++axis)
            if (mesh.vertices_float)
                result[corner][axis] = load<float>(mesh.vertices, offset + axis * 4);
            else
                workspace.double_scratch[corner][axis] =
                    f32(static_cast<E>(load<double>(mesh.vertices, offset + axis * 8)));
    }
    return mesh.vertices_float ? result : workspace.double_scratch;
}
std::array<FloatVector,3> world_triangle(const CollisionGeometry& geometry, std::uint32_t id) {
    if (!geometry.mesh || !geometry.mesh->mesh || !geometry.mesh->workspace
        || !geometry.position || !geometry.basis)
        throw std::invalid_argument("collision world triangle requires supplied mesh and transform");
    auto result = local_triangle(*geometry.mesh->mesh, id, *geometry.mesh->workspace);
    const auto& matrix = *geometry.basis;
    const auto& translation = *geometry.position;
    for (std::size_t corner = 0; corner < 3; ++corner) {
        auto& v = result[corner];
        const FloatVector original = v;
        for (std::size_t row = 0; row < 3; ++row)
            v[row] = f32((ex(original[2]) * ex(matrix[row*3+2])
                         + ex(original[1]) * ex(matrix[row*3+1]))
                         + ex(original[0]) * ex(matrix[row*3]));
        // 100bafe0 rotates all components to DWORD first; translation is a second store.
        for (std::size_t row = 0; row < 3; ++row) {
            const bool translation_first = (corner < 2 && row == 0) || (corner == 2 && row != 0);
            v[row] = translation_first ? f32(ex(translation[row]) + ex(v[row]))
                                       : f32(ex(v[row]) + ex(translation[row]));
        }
    }
    return result;
}
} // namespace collision_mesh_detail
} // namespace supercan
