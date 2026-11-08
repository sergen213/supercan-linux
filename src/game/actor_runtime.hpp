#pragma once

#include "game/actor_memory.hpp"
#include "game/actor_resource.hpp"
#include "game/collision_mesh.hpp"
#include "game/numeric.hpp"

#include <array>
#include <optional>
#include <cstdint>
#include <span>
#include <vector>

namespace supercan {

class ActorRuntime;
struct ActorGeometry {
    IndexedCollisionMesh descriptor;
    CollisionMeshTree tree;
    CollisionMeshState collision;
    std::array<float, 16> matrix;
    const double* external_matrix{};
    void bind(CollisionMeshWorkspace& workspace, std::span<const std::byte> vertices,
              std::uint32_t vertex_count, std::uint32_t vertex_stride,
              std::span<const std::byte> indices, std::int32_t index_words,
              std::uint32_t index_stride);
    void publish_matrix(std::uint32_t mode, const double* source);
};

// ODE-layout dxGeom. Its holder (+10) and parent_space (+28) words are never
// nonnull in acknex.dll (geom-space-unreachable.json), so they are not modeled.
struct ActorBody {
    CollisionGeometry collision;
    ActorRuntime* runtime{};
    void* owner{};
    float* transform{}; // Real 64-byte native heap allocation; position then row-padded3x4.
    FloatBasis basis;
    ActorGeometry* geometry{};
    void dirty();
    void translate(float x, float y, float z);
    void rotate(const float* matrix12);
    void publish_collision_transform();
};

struct ActorProducer {
    ActorBody* body{};
    ActorGeometry* attempted_geometry{};
    FloatVector minimum{99999.f,99999.f,99999.f};
    FloatVector maximum{-99999.f,-99999.f,-99999.f};
    FloatVector center;
    float radius;
    void* vertices{};
    void* indices{};
    std::uint32_t vertex_bytes{}, index_bytes{};
    std::int32_t mode{-1};
    std::int32_t selection{};
    std::uint8_t status{};
};

// Authored ent_animate bone-sampling arguments (10045a40 retained percent raw
// and the additive value 10059c80 tests for nonzero) applied to the entity
// frame E+38 / next E+3c after the model's primary pose is bound.
struct ActorBoneSampling {
    std::int32_t retained_old_weight_raw;
    std::uint32_t additive;
};
// These are authored installation inputs, not recovered Original defaults.
// Model bounds, selection count and mesh topology come from the canonical G/T.
struct ActorCreateInfo {
    FixedVector scale_raw;
    FloatVector position;
    std::array<float, 16> rotation;
    std::int32_t mode;
    std::int32_t selection;
    std::array<float, 20> skills;
    ModelAnimationState animation; // Entity +38 frame / +3c next_frame.
    std::optional<ActorBoneSampling> bone_sampling{}; // absent: no ent_animate before the first lock
};
struct OwnedActor {
    void* source_slot{};
    std::uint32_t handle{};
    ActorModelResource* model{};
    ActorSpriteResource* sprite{};
    ActorCreateInfo authored;
    std::array<std::uint32_t, 100> skills{};
    ActorProducer primary;
    ActorProducer secondary;
    bool select_secondary{};
    bool retired{};
    ActorProducer& selected() noexcept { return select_secondary ? secondary : primary; }
};

// One owner: bodies/descriptors before producer arrays, resources before allocator/platform.
// Model producers read the resource-level canonical G+58 CPU receiver (no D3D).
class ActorRuntime {
public:
    ActorRuntime(ActorMemoryConfig memory, ActorResourceConfig resources);
    ActorRuntime(ActorMemoryConfig memory, ActorResourceConfig resources, Resources& registered);
    ~ActorRuntime();
    ActorRuntime(const ActorRuntime&) = delete;
    ActorRuntime& operator=(const ActorRuntime&) = delete;
    ActorMemory& memory() noexcept { return memory_; }
    ActorResources& resources() noexcept { return resources_; }
    std::span<OwnedActor* const> actors() const noexcept { return actors_; }
    OwnedActor& create_model(std::string_view name, ActorCreateInfo authored);
    OwnedActor& create_sprite(std::string_view name, ActorSpriteInput input, ActorCreateInfo authored);
    // 10084450 for a level ENTITY already allocated (10044140) and bound (10045960);
    // `authored` carries the 10085f60/100866f0 transform and (T flags>>5)&4 mode.
    OwnedActor& attach(std::byte* entity, ActorModelResource& resource, ActorCreateInfo authored);
    OwnedActor& attach(std::byte* entity, ActorSpriteResource& resource, ActorCreateInfo authored);
    void set_mode(OwnedActor& actor, std::int32_t mode);
    void publish_transform(OwnedActor& actor, const FloatVector& position,
                           const std::array<float, 16>& rotation, bool force);
    void retire(OwnedActor& actor);
    int collide(ActorBody& a, ActorBody& b, std::int32_t capacity,
                std::span<CollisionContact> output);
private:
    OwnedActor& publish_actor(ActorCreateInfo authored);
    OwnedActor& publish_container(std::byte* entity, ActorCreateInfo authored);
    OwnedActor& produce_model(OwnedActor& actor);
    OwnedActor& produce_sprite(OwnedActor& actor);
    void prepare(OwnedActor& actor, ActorProducer& producer);
    void initialize_sprite(OwnedActor& actor, ActorProducer& producer);
    void generate(OwnedActor& actor, ActorProducer& producer, std::int32_t mode);
    ActorBody* make_body(ActorProducer& producer, std::uint32_t type);
    void dispose_body(ActorBody* body);
    void dispose_geometry(ActorGeometry* geometry);
    void dispose_producer(ActorProducer& producer);
    void refresh(OwnedActor& actor, ActorProducer& producer, bool force);
    ActorMemory memory_;
    ActorResources resources_;
    CollisionMeshWorkspace workspace_;
    std::vector<OwnedActor*> actors_;
    std::vector<ActorGeometry*> geometries_;
    std::vector<ActorBody*> bodies_;

public:
    // --- TerrainOwners block (game/actor_terrain.cpp): parent-zero factories
    // and deletion used by the linked publisher 10088330 and the level
    // collection 10092540/10092d70. Same allocation families/ledgers as above.
    ActorBody* create_extent_body(const FloatVector& parameters); // 100bebc0(0,x,y,z)
    ActorGeometry* create_geometry();                             // 100bc850 (0x98)
    ActorBody* create_target(ActorGeometry& geometry);            // 100bcbc0(0,g,0,0,0)
    void delete_body(ActorBody* body) { dispose_body(body); }     // 100ba900
    CollisionMeshWorkspace& workspace() noexcept { return workspace_; }
};

} // namespace supercan
