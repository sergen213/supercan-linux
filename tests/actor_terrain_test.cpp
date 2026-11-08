#include "game/actor_canonical.hpp"
#include "game/actor_terrain.hpp"

#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace supercan;

// Duplicate-free (G+40 == G+44, no entity lump) pair: cicek_b's file-z range
// [0.119,21.4] excludes 0, so zero later-node records are observable. Plus a
// UV-seam pair (G+40 < G+44).
constexpr std::string_view block_a = "cicek_b.mdl", block_b = "g_orman2_2x.mdl";
constexpr std::string_view seam_a = "g_tunel5_6x.mdl", seam_b = "g_tunel5_5x.mdl";
constexpr std::array<std::string_view, 16> archive_order{
    "editor_v0", "doku_tg", "doku_mg", "update_v0", "doku_pfg", "doku_pf1",
    "doku_pg", "model_v0", "ses_v0", "harita_v0", "video_p0", "shader_fs",
    "shader_f3", "doku_p1", "doku_t2", "doku_m2"};
constexpr std::array<float, 16> identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
// Every installation value below is authored, not an Original default.
ActorMemoryConfig memory_config() {
    return {
        .arena_extent = 64u * 1024u * 1024u,
        .reserved = 0, .used = 0, .overflow_count = 0, .shortage_threshold = 0,
        .capacity_q10 = 8u * 1024u, .divisor_policy_q10 = 4096, .accounting = 0,
        .heap_mode = ActorHeapMode::direct, .retry_new_handler = false,
        .platform = {
            .locale_name = "C", .codepage = "UTF-8", .title = "Actor terrain test",
            .overflow_format = "Actor test arena overflow: %d\n",
            .log = stderr, .window = nullptr, .report_mode = ActorReportMode::console,
            .status = 0, .edition_q10 = 0, .console_sleep = false}};
}
std::array<ActorDdsFormat,8> dds_rows{{
    {{0x31545844,32,4,0x31545844,0,0,0,0,0}}, {{0x32545844,32,4,0x32545844,0,0,0,0,0}},
    {{0x33545844,32,4,0x33545844,0,0,0,0,0}}, {{0x34545844,32,4,0x34545844,0,0,0,0,0}},
    {{0x35545844,32,4,0x35545844,0,0,0,0,0}},
    {{21,32,0x41,0,32,0x00ff0000,0x0000ff00,0x000000ff,0xff000000}},
    {{22,32,0x40,0,32,0x00ff0000,0x0000ff00,0x000000ff,0}},
    {{20,32,0x40,0,24,0x00ff0000,0x0000ff00,0x000000ff,0}}}};
std::array<ActorDdsFormatInfo,8> dds_info{{
    {0x31545844,0,4}, {0x32545844,0,8}, {0x33545844,0,8}, {0x34545844,0,8}, {0x35545844,0,8},
    {21,0,32}, {22,0,32}, {20,0,24}}};
ActorDdsFormatInfo dds_fallback_row{0,0,32};
ActorResourceConfig resource_config(const std::filesystem::path& root) {
    return {
        .root = root,
        .ordered_archive_stems = {archive_order.begin(), archive_order.end()},
        .cache_configuration = 0, .persistent_prefix = 0,
        .initial_cache_count = 0, .model_flags = 0x20, .engine_flags = 0,
        .bone_weight_limit_raw = 4096, // authored, same as actor_runtime_test
        .math_runtime_mode = 1, // authored 105d39a8 word (as previously passed to ActorRuntime)
        .vector_copy = false,
        .dds_formats = dds_rows, .dds_format_info = dds_info, .dds_fallback = &dds_fallback_row};
}
ActorCreateInfo create_info() {
    return {.scale_raw = {1024,1024,1024}, .position = {0,0,0}, .rotation = identity,
            .mode = 3, .selection = 0, .skills = {}, .animation = {1024,0}};
}
std::uint32_t word(const void* record, std::uint32_t offset) { return actor_record_word(record, offset); }
std::uint16_t half(const void* record, std::uint32_t offset) {
    std::uint16_t value;
    std::memcpy(&value, static_cast<const std::byte*>(record) + offset, sizeof value);
    return value;
}
const std::byte* pointer(const void* record, std::uint32_t offset) { return actor_word_pointer(word(record, offset)); }
std::uint32_t bits(float value) { return std::bit_cast<std::uint32_t>(value); }
std::uint32_t address(const void* value) {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(value));
}
void put(void* record, std::uint32_t offset, std::uint32_t value) {
    std::memcpy(static_cast<std::byte*>(record) + offset, &value, sizeof value);
}
std::byte* type_of(const ActorModelResource& resource) {
    return const_cast<std::byte*>(static_cast<const std::byte*>(resource.identity()));
}
void ledger_zero(const std::shared_ptr<const ActorMemoryLedger>& ledger, const char* message) {
    check(ledger && ledger->mappings == 0 && ledger->mapped_bytes == 0 &&
          ledger->live_heap_allocations == 0 && ledger->live_arena_allocations == 0 &&
          ledger->heap_allocations == ledger->heap_releases &&
          ledger->arena_allocations == ledger->arena_retirements, message);
}
// Imports the pair into consecutive cache records, then uploads each G+58
// receiver through a real mode-3 actor (the publishers lock with it).
std::array<OwnedActor*,2> upload_pair(ActorRuntime& runtime, std::string_view a, std::string_view b) {
    auto& first = runtime.resources().import_model(a);
    auto& second = runtime.resources().import_model(b);
    check(type_of(second) == type_of(first) + 0x7c, "pair must occupy consecutive 0x7c cache records");
    std::array<OwnedActor*,2> actors{&runtime.create_model(a, create_info()), &runtime.create_model(b, create_info())};
    for (auto* actor : actors)
        check(word(actor->model->geometry(),0x58) != 0 && word(type_of(*actor->model),0x54) == 0,
              "mode-3 actor did not publish the shared G+58 receiver of a single-node T");
    return actors;
}
// Independent bind input: the same kernel over an explicitly prepared buffer.
CollisionMeshTree reference_tree(std::span<const float> vertices, std::uint32_t vertex_count,
                                 const std::uint32_t* indices, std::uint32_t triangles) {
    IndexedCollisionMesh mesh;
    mesh.vertices = std::as_bytes(vertices);
    mesh.indices = std::as_bytes(std::span(indices, std::size_t{triangles} * 3));
    mesh.vertex_count = vertex_count;
    mesh.triangle_count = triangles;
    mesh.vertex_stride = 16;
    mesh.index_stride = 12;
    mesh.vertices_float = true;
    return build_collision_mesh_tree(mesh);
}
bool same_bounds(const IndexedCollisionMesh& mesh, const CollisionMeshTree& tree) {
    for (std::size_t i = 0; i != 3; ++i)
        if (bits(mesh.center[i]) != bits(tree.center[i]) || bits(mesh.extent[i]) != bits(tree.extent[i])) return false;
    return true;
}
// Node vertex i of a linked/level copy is upload record (x,z,y) read as (+0,+8,+4).
bool copied_xzy(const std::byte* upload, std::uint32_t record, const float* out) {
    return bits(out[0]) == word(upload, record*64u) && bits(out[1]) == word(upload, record*64u+8u) &&
           bits(out[2]) == word(upload, record*64u+4u);
}

void linked_publication(const std::filesystem::path& root) {
    std::shared_ptr<const ActorMemoryLedger> ledger;
    {
        ActorRuntime runtime(memory_config(), resource_config(root));
        ledger = runtime.memory().ledger();
        const auto actors = upload_pair(runtime, block_a, block_b);
        auto* node_a = type_of(*actors[0]->model);
        auto* node_b = type_of(*actors[1]->model);
        const auto* ga = actors[0]->model->geometry();
        const auto* gb = actors[1]->model->geometry();
        const auto va = word(ga,0x44), vb = word(gb,0x44), ta = word(ga,0x64), tb = word(gb,0x64);
        check(word(ga,0x40) == va && word(gb,0x40) == vb, "level blocks must be duplicate-free (G+40 == G+44)");
        put(node_a, 0x54, address(node_b)); // caller-authored engine chain: A -> B
        {
            ActorLinkedTerrain linked(runtime, node_a, actors[0]->source_slot);
            linked.minimum = {-10.f, -20.f, -30.f};
            linked.maximum = {-15.f, -20.f, 5.f}; // unordered x, zero y -> 1; z 35
            linked.publish();
            check(linked.body && linked.body->collision.type == 1 &&
                  bits(linked.body->collision.parameters[0]) == bits(1.f) &&
                  bits(linked.body->collision.parameters[1]) == bits(1.f) &&
                  bits(linked.body->collision.parameters[2]) == bits(35.f),
                  "overall type1 Body extents (nonpositive -> 1)");
            const auto v = va + vb;
            check(linked.vertex_bytes == v*16u && linked.index_bytes == (ta+tb)*12u && linked.targets.size() == 2,
                  "global arrays/target vector extents");
            for (std::uint32_t i = 0; i != v; ++i) {
                const bool first = i < va;
                const auto* out = linked.vertices + std::size_t{i}*4;
                check(copied_xzy(pointer(first ? ga : gb,0x58), first ? i : i-va, out),
                      "linked vertex copy must read upload (+0,+8,+4)");
                check(word(out,12) == 0, "stride16 padding must stay as allocated (never written)");
            }
            for (std::uint32_t t = 0; t != ta+tb; ++t) {
                const bool first = t < ta;
                const auto* ids = pointer(first ? ga : gb,0x5c);
                const auto local = first ? t : t-ta, base = first ? 0u : va;
                for (std::uint32_t k = 0; k != 3; ++k)
                    check(linked.indices[t*3+k] == half(ids,(local*3+2-k)*2) + base,
                          "linked triangles must be reversed uint32 IDs plus the node base");
            }
            auto* t0 = linked.target(0);
            auto* t1 = linked.target(1);
            check(t0 && t1 && t0 != t1 && t0 != linked.body && t0->collision.type == 7 && t1->collision.type == 7,
                  "ordered type7 target vector");
            const auto& d0 = t0->geometry->descriptor;
            const auto& d1 = t1->geometry->descriptor;
            check(d0.vertex_count == v && d1.vertex_count == v &&
                  d0.vertices.data() == reinterpret_cast<const std::byte*>(linked.vertices) &&
                  d0.triangle_count == ta && d1.triangle_count == tb &&
                  d0.indices.data() == reinterpret_cast<const std::byte*>(linked.indices) &&
                  d1.indices.data() == reinterpret_cast<const std::byte*>(linked.indices + std::size_t{ta}*3),
                  "each node binds GLOBAL V with only its own index subrange");
            // Node A bound before node B was copied: B's records were still zero.
            std::vector<float> early(std::size_t{v}*4, 0.f);
            std::memcpy(early.data(), linked.vertices, std::size_t{va}*16);
            const std::span<const float> final_vertices(linked.vertices, std::size_t{v}*4);
            check(same_bounds(d0, reference_tree(early, v, linked.indices, ta)),
                  "first binder must scan later-node records as allocated (before they are written)");
            check(!same_bounds(d0, reference_tree(final_vertices, v, linked.indices, ta)),
                  "first binder equals a post-fill rebuild; ordering discriminator lost");
            check(!same_bounds(d0, reference_tree(std::span(early).first(std::size_t{va}*4), va, linked.indices, ta)),
                  "first binder equals a per-node vertex-count bind; zero-record discriminator lost");
            check(same_bounds(d1, reference_tree(final_vertices, v, linked.indices + std::size_t{ta}*3, tb)),
                  "last binder must scan every written global vertex");
            auto* storage = linked.targets.begin;
            linked.release_targets();
            check(linked.targets.size() == 0 && linked.targets.begin == storage &&
                  linked.targets.capacity == storage + 2 && linked.body,
                  "10087500 must delete targets and erase without releasing storage or the Body");
        }
        put(node_a, 0x54, 0);
    }
    ledger_zero(ledger, "linked owner teardown retained allocations or mappings");
}

void linked_global_count_overrun(const std::filesystem::path& root) {
    std::shared_ptr<const ActorMemoryLedger> ledger;
    {
        ActorRuntime runtime(memory_config(), resource_config(root));
        ledger = runtime.memory().ledger();
        const auto actors = upload_pair(runtime, seam_a, seam_b);
        auto* node_a = type_of(*actors[0]->model);
        const auto* ga = actors[0]->model->geometry();
        const auto* gb = actors[1]->model->geometry();
        const auto va = word(ga,0x44), global = word(ga,0x40) + word(gb,0x40);
        check(va > word(ga,0x40) && va < global && va + word(gb,0x44) > global,
              "seam pair must overrun the mesh+40 global count only inside node B");
        put(node_a, 0x54, address(type_of(*actors[1]->model)));
        {
            ActorLinkedTerrain linked(runtime, node_a, actors[0]->source_slot);
            bool refused = false;
            try { linked.publish(); }
            catch (const std::runtime_error& error) { refused = std::string(error.what()).find("10088330") != std::string::npos; }
            check(refused, "mesh+44 copy past the 10087ef0 global allocation must be an explicit 10088330 error");
            check(linked.body && linked.vertex_bytes == global*16u && linked.targets.size() == 2 &&
                  linked.target(0) && !linked.target(1), "partial publication before the overrun");
            const auto& d0 = linked.target(0)->geometry->descriptor;
            std::vector<float> early(std::size_t{global}*4, 0.f);
            std::memcpy(early.data(), linked.vertices, std::size_t{va}*16);
            check(d0.vertex_count == global && same_bounds(d0, reference_tree(early, global, linked.indices, word(ga,0x64))),
                  "node A must bind the global mesh+40 count over its zero tail");
        }
        put(node_a, 0x54, 0);
    }
    ledger_zero(ledger, "overrun linked owner teardown retained allocations or mappings");
}

std::uint32_t grown(std::uint32_t pushes) { // 10092ee0/10110020 one-element growth
    std::uint32_t size = 0, capacity = 0;
    for (std::uint32_t i = 0; i != pushes; ++i, ++size)
        if (size == capacity) {
            capacity = 0x3fffffffu - (capacity >> 1) < capacity ? 0 : capacity + (capacity >> 1);
            if (capacity < size + 1) capacity = size + 1;
        }
    return capacity;
}

void level_collection(const std::filesystem::path& root) {
    std::shared_ptr<const ActorMemoryLedger> ledger;
    {
        ActorRuntime runtime(memory_config(), resource_config(root));
        ledger = runtime.memory().ledger();
        const auto actors = upload_pair(runtime, block_a, block_b);
        const auto* ga = actors[0]->model->geometry();
        const auto* gb = actors[1]->model->geometry();
        const auto va = word(ga,0x44), vb = word(gb,0x44), ta = word(ga,0x64), tb = word(gb,0x64);
        auto& memory = runtime.memory();
        // Caller-authored level input/storage: storage+90 count, +94 record array
        // (the two consecutive cache T records), +38/+3c level vertices.
        auto* storage = static_cast<std::byte*>(memory.heap_allocate(0x98));
        auto* input = static_cast<std::byte*>(memory.heap_allocate(0x7c));
        std::memset(storage, 0, 0x98);
        std::memset(input, 0, 0x7c);
        put(storage, 0x90, 2);
        put(storage, 0x94, address(type_of(*actors[0]->model)));
        put(input, 0x78, address(storage));
        {
            ActorLevelCollection fresh(runtime, 1);
            bool refused = false;
            try { fresh.append(type_of(*actors[0]->model)); }
            catch (const std::runtime_error& error) { refused = std::string(error.what()).find("10086950") != std::string::npos; }
            check(refused && fresh.vertices.size() == 0 && fresh.indices.size() == 0,
                  "append before 10086950 must refuse unestablished bounds without writes");
            refused = false;
            try { fresh.pass(1); }
            catch (const std::runtime_error& error) { refused = std::string(error.what()).find("1015a6cb") != std::string::npos; }
            check(refused, "pass1 must still validate the empty primary vector (1015a6cb)");
        }
        {
            ActorLevelCollection level(runtime, 0);
            check(!level.enter(nullptr) && !level.input_context && !level.level_context,
                  "invalid level input must not publish contexts");
            check(level.enter(input) && level.input_context == input && level.level_context == storage &&
                  level.own_vertices == 1, "10092b70 contexts and own-vertex byte");
            const auto v = va + vb, t = ta + tb;
            check(level.vertices.size() == v*3 && level.indices.size() == t*3 && level.secondary.size() == 0,
                  "record append extents");
            check(static_cast<std::uint32_t>(level.vertices.capacity - level.vertices.begin) == grown(v*3) &&
                  static_cast<std::uint32_t>(level.indices.capacity - level.indices.begin) == grown(t*3),
                  "one-element 1.5x growth (10092ee0/10110020) capacities");
            FloatVector minimum{99999.f,99999.f,99999.f}, maximum{-99999.f,-99999.f,-99999.f};
            for (std::uint32_t i = 0; i != v; ++i) {
                const bool first = i < va;
                const auto* out = level.vertices.begin + std::size_t{i}*3;
                check(copied_xzy(pointer(first ? ga : gb,0x58), first ? i : i-va, out),
                      "level float vector must stage upload (+0,+8,+4)");
                for (std::size_t k = 0; k != 3; ++k) {
                    if (out[k] > maximum[k]) maximum[k] = out[k];
                    if (out[k] < minimum[k]) minimum[k] = out[k];
                }
            }
            for (std::size_t k = 0; k != 3; ++k)
                check(bits(level.minimum[k]) == bits(minimum[k]) && bits(level.maximum[k]) == bits(maximum[k]),
                      "100858e0 bounds from the 10086950 +/-99999 seeds");
            for (std::uint32_t i = 0; i != t; ++i) {
                const bool first = i < ta;
                const auto* ids = pointer(first ? ga : gb,0x5c);
                const auto local = first ? i : i-ta, base = first ? 0u : va;
                for (std::uint32_t k = 0; k != 3; ++k)
                    check(level.indices.begin[i*3+k] == half(ids,(local*3+2-k)*2) + base,
                          "level triangles must be reversed DWORDs plus the float-count/3 base");
            }
            auto* primary = level.primary_target;
            check(primary && primary->collision.type == 7 && !level.secondary_target,
                  "pass0 publishes +30; empty secondary pass1 leaves +34 untouched");
            const auto& d = primary->geometry->descriptor;
            check(d.vertex_count == v && d.triangle_count == t && d.vertex_stride == 12 && d.index_stride == 12 &&
                  d.vertices.data() == reinterpret_cast<const std::byte*>(level.vertices.begin) &&
                  d.indices.data() == reinterpret_cast<const std::byte*>(level.indices.begin),
                  "stride12 level Geometry over the own vectors");
            for (std::size_t i = 0; i != 16; ++i)
                check(bits(primary->geometry->matrix[i]) == bits(identity[i]), "100bbfd0 mode1 identity publication");
            // Caller-authored secondary triple (its source producer is not established).
            for (std::uint32_t id : {2u, 1u, 0u}) level.append_word(level.secondary, id);
            level.pass(0x100); // only the low password byte selects the secondary pass
            auto* rebuilt = level.primary_target;
            check(rebuilt && rebuilt != primary && !level.secondary_target &&
                  rebuilt->geometry->descriptor.vertex_count == v,
                  "low password byte zero must rebuild +30 only, without releasing the old handle");
            // +50 cleared: the active pass binds the live level context +38/+3c,
            // here pointing at the first three staged vertices.
            level.own_vertices = 0;
            put(storage, 0x38, 3);
            put(storage, 0x3c, address(level.vertices.begin));
            level.pass(1);
            const auto& s = level.secondary_target->geometry->descriptor;
            check(level.primary_target == rebuilt && s.vertex_count == 3 && s.triangle_count == 1 &&
                  s.vertices.data() == reinterpret_cast<const std::byte*>(level.vertices.begin) &&
                  s.indices.data() == reinterpret_cast<const std::byte*>(level.secondary.begin),
                  "secondary slot independent of the primary slot, bound over the level context");
            auto* const index_begin = level.indices.begin;
            auto* const index_capacity = level.indices.capacity;
            auto* const secondary_begin = level.secondary.begin;
            auto* const secondary_capacity = level.secondary.capacity;
            auto* const float_begin = level.vertices.begin;
            auto* const float_capacity = level.vertices.capacity;
            level.dispose();
            check(!level.input_context && !level.level_context && !level.primary_target && !level.secondary_target,
                  "10092810/10092d70 contexts and slots");
            check(level.published.size() == 1 && level.published[0] == primary,
                  "only the slot-overwritten pass0 target stays source-leaked until session release");
            for (std::size_t k = 0; k != 3; ++k)
                check(level.minimum[k] == 99999.f && level.maximum[k] == -99999.f, "disposal bound restore");
            check(level.indices.begin == index_begin && level.indices.end == index_begin &&
                  level.indices.capacity == index_capacity &&
                  level.secondary.begin == secondary_begin && level.secondary.end == secondary_begin &&
                  level.secondary.capacity == secondary_capacity &&
                  level.vertices.begin == float_begin && level.vertices.end == float_begin &&
                  level.vertices.capacity == float_capacity && level.own_vertices == 0,
                  "disposal must erase in place, keeping storage, capacity and +50");
        }
        memory.heap_release(input);
        memory.heap_release(storage);
    }
    ledger_zero(ledger, "level collection teardown retained allocations or mappings");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2 || !std::filesystem::is_directory(std::filesystem::path(argv[1])/"Data")) {
            std::fputs("actor terrain real-asset suite skipped (provide native root/Data)\n", stderr);
            return 77;
        }
        check(argc == 2, "usage: actor_terrain_test NATIVE_ASSET_ROOT");
        linked_publication(argv[1]);
        linked_global_count_overrun(argv[1]);
        level_collection(argv[1]);
        std::puts("actor linked publisher, level collection passes and disposal passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "actor_terrain_test: %s\n", error.what());
        return 1;
    }
}
