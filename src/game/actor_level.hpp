#pragma once

#include "game/actor_level_environment.hpp"
#include "game/actor_level_spatial.hpp"
#include "game/actor_resource.hpp"
#include "game/actor_runtime.hpp"
#include "game/actor_terrain.hpp"
#include "game/screen.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <functional>
#include <string_view>
#include <vector>

namespace supercan {

// Compiled application symbol table (*1020c7dc) row, in table order; 100fe820 is a
// linear, case-sensitive, full-length first match. No overlay action is ported, so a
// match is an explicit native error naming its decoded overlay offset.
struct ActorActionSymbol {
    std::string_view name;
    std::uint32_t overlay_offset;
};

// Engine words read by 10042d80/100425c0 and their leaves. Every value is caller
// authored installation state, never an Original default. Pointer-valued globals
// are 32-bit pointer words (actor_word_pointer).
struct ActorLevelInput {
    std::uint32_t g1022af98;  // &1 script actions, &3 action start, &4 resource mode, &0x10/0x20 editor entities, &0x80 player
    std::int32_t g1022afe8;   // run mode: ==2 action gate/1020bf7c, &1 snapshot + 10041d20 interpolation
    std::int32_t v1020bfc0;   // *1020bfc0 physics: 10084050 and 10084450 containers
    std::int32_t v1020befc;   // *1020befc nested WMB entity expansion
    std::int32_t v1020bf30;   // *1020bf30 action start gate
    std::uint32_t v1020becc;  // *1020becc &0x800 10045210, &0x1000 100480a0
    std::int32_t v1020bdf4;   // *1020bdf4 100647f0 gate (0 < v < 0x2000)
    std::int32_t v1020beac;   // *1020beac >>10 -> 1022c884
    std::int32_t v1020be88;   // *1020be88 >>10 light pool capacity (10049680)
    std::int32_t v1020bf2c;   // *1020bf2c 10041d20 interpolation gate
    std::array<std::int32_t, 3> v1020be48; // *1020be48[0..2] (100484a0)
    float g101f4e0c;          // 100484a0 light range threshold (engine-written global)
    std::uint32_t g1022dbc0;  // light pool identity-map word (10016230 clears it when nonzero)
    std::uint32_t g1022dc04, g1022dc00; // light recycling state (10048770)
    std::uint32_t g1022da14;  // 10044140 exhausted-pool report latch
    std::uint32_t g105bc958;  // 100647f0 render flags (&0x1000)
    std::uint32_t g1020c520, g1020c524, g1020c528, g1020c530, g1020c534, g1020c53c; // 1003f2e0 default materials
    std::array<std::uint32_t, 2> v10228198; // *10228198 pair (af98&0x20 entities)
    std::uint32_t g10211178;  // material list head (1001e460): node+4 next, +8 name word
    std::uint32_t g10228564;  // view list head: node+4 next, +1c flags, +28/+34 fixed triples
    double g1022c840;         // 1003f370 time argument
    std::uint32_t g10200a54;  // on_level_load function word for 10018840
    std::uint32_t g101e130c;  // DAT_101e130c (&0x400000 with ActorWorldEngine::g10200a84 gates 1001a540)
    std::uint32_t g1022c860;  // LevelInit arena mark (0 before the first LevelInit)
    std::uint32_t holdrand;   // CRT per-thread _rand seed (1015523a)
    std::span<const ActorActionSymbol> compiled_actions;
    ActorSpriteInput sprite;  // 1006ded0 installation inputs for sprite entities
    std::byte* g1022be28;     // 0x80-byte static default resource record (32-bit addressable, caller-owned)
    ScreenNumericRuntime numeric; // 105d467c/105d4680/105d39a8 CRT words
    // 100788c0(5): elapsed seconds since the 100788c0(0) reset, as the FSTP double
    // the caller pushes. Read five times per LevelInit (first/last are logged).
    std::function<double()> elapsed_clock;
};

// Light pool header 1022dba4 (same layout as ActorPoolState): free, allocated,
// backing, end, count, capacity, stride, identity map.
struct ActorLightPool {
    std::uint32_t free_head, allocated_head, backing, end, count, capacity, stride, identity_map;
};

// Native sidecar for one created ENTITY (source state lives in the 0x55c record).
struct ActorLevelEntity {
    std::byte* entity{};
    std::byte* record{};
    std::int32_t ordinal{};
    ActorModelResource* model{};
    ActorSpriteResource* sprite{};
    ActorWorldResource* world{};
    OwnedActor* container{};
};

// One level load owner (10042d80). Must be destroyed before `runtime`.
class ActorLevel {
public:
    ActorLevel(ActorRuntime& runtime, ActorLevelInput input, ActorLevelSpatialInput spatial,
               ActorLevelEnvironmentInput environment, ActorWorldEngine world,
               std::uint8_t collection_own_vertices);
    ~ActorLevel(); // native retirement of containers, poses and resource borrows
    ActorLevel(const ActorLevel&) = delete;
    ActorLevel& operator=(const ActorLevel&) = delete;

    bool init(std::string_view filename);                          // 10042d80
    std::byte* instantiate(std::byte* record, std::byte* parent,
                           std::uint32_t ordinal);                  // 100425c0
    void update_entities();                         // 10042bc0 non-network entity frame

    ActorLevelInput input;
    ActorWorldEngine world;
    ActorLevelEnvironment environment;
    ActorLevelSpatial& spatial;            // 32-bit addressable native heap storage
    ActorLevelCollection collection;       // 105be788
    // Globals written by this slice.
    std::uint32_t g1022c2a8{}, g1022c2ac{}, g1022c2b0{}, g1022c2b4{};
    std::array<std::uint8_t, 0x400> g1022bea8{};
    // 1022bdd0..1022be23 words not held by ActorWorldEngine (1003ebc0 clears all 0x54 bytes).
    std::uint32_t g1022bdd0{}, g1022bdd4{}, g1022bdd8{}, g1022bddc{}, g1022bde0{}, g1022bde4{},
                  g1022bde8{}, g1022bdec{}, g1022be08{}, g1022be10{}, g1022be14{};
    std::uint8_t g1022bdcc{}, g1022bdcd{}, g1022bdce{}, g1022bdcf{}; // 10041d20 change bytes
    std::byte* root{};          // 1022c878
    ActorWorldResource* resource{}; // 1022c87c
    std::byte* descriptor{};    // 1022c880
    std::uint32_t g1020c588{}, g1020c574{}, g1020c4f0{}, g1020c4f4{};
    std::int32_t g1022c884{};
    std::array<std::uint32_t, 6> g105bb4f8{}; // view position 4f8..500, angles 504..50c (raw binary32)
    std::array<std::uint32_t, 4> g1022c81c{}, g1022bdbc{}; // 1003e060 clears +8..+14 of 1022c814/1022bdb4
    std::array<char, 32> g1022b174{};
    std::uint32_t g1022c868{}, g1022c86c{}, g1022bdb0{};
    std::int32_t v1020bbf0{};   // *1020bbf0 failure counter (+0x400 per failed entity)
    std::int32_t v1020bf7c{};   // *1020bf7c (mode 2 publishes 0x1000)
    std::uint32_t g1022db48{}, g1022dba0{}; // 10049680
    ActorLightPool lights{};
    std::uint32_t g105bc7b4{};  // 100647f0 heap buffer word
    std::vector<ActorLevelEntity> entities; // creation order
private:
    std::byte* allocate_entity(std::int32_t tag);                 // 10044140
    void initialize_entity(std::byte* entity);                    // 10044090
    void publish_lighting(std::byte* entity);                     // 10047a90
    std::byte* create_entity(const char* name, std::uint32_t mode, std::byte* record,
                             std::int32_t ordinal);                // 1003f1f0
    const std::byte* load_resource(const char* name, std::uint32_t mode, ActorLevelEntity& sidecar); // 1006f750
    void bind(std::byte* entity, const std::byte* type);         // 10045960
    std::uint32_t default_material(const std::byte* entity) const; // 1003f2e0
    std::uint32_t find_material(const char* name) const;          // 1001e460
    void material_event(std::byte* entity);                       // 1001dfe0
    void update_entity(std::byte* entity, std::int32_t mode);     // 10041d20
    void resolve_action(std::byte* entity, const std::byte* record); // 10078150/10002900/100174f0
    void register_container(ActorLevelEntity& sidecar);           // 10084450
    void progress(std::int32_t step) const;                       // 1001a540
    bool valid_name(const char* name) const;                      // 1003fb60
    void reset_level_globals(std::int32_t capacity);              // 1003ebc0
    void create_lights();                                         // 10049680
    std::byte* create_light(std::byte* entity);                   // 10048770
    void publish_light(std::byte* node, const std::byte* position, float range,
                       float red, float green, float blue);       // 100484a0
    void dispose_registry();                                      // 100843f0 (10092810, 10084350)
    ActorRuntime& runtime_;
    ActorMemory& memory_;
    ActorResources& resources_;
};

} // namespace supercan
