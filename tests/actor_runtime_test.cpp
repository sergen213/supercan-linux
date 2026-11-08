#include "game/actor_canonical.hpp"
#include "game/actor_transform.hpp"
#include "game/actor_runtime.hpp"
#include "game/skeleton.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <string_view>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {
using namespace supercan;
constexpr std::string_view model_name = "g_tunel5_6x.mdl";
constexpr std::string_view skeletal_name = "MENU_SUPERCAN.MDL"; // real authored 51-bone menu character
constexpr std::array<std::string_view, 16> archive_order{
    "editor_v0", "doku_tg", "doku_mg", "update_v0", "doku_pfg", "doku_pf1",
    "doku_pg", "model_v0", "ses_v0", "harita_v0", "video_p0", "shader_fs",
    "shader_f3", "doku_p1", "doku_t2", "doku_m2"};
constexpr std::array<float, 16> identity{
    1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
constexpr std::array<float, 16> quarter_turn{
    0,1,0,0, -1,0,0,0, 0,0,1,0, 0,0,0,1};

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// Every installation/smoke value below is authored, not an Original default.
ActorMemoryConfig memory_config() {
    return {
        .arena_extent = 64u * 1024u * 1024u,
        .reserved = 0, .used = 0, .overflow_count = 0, .shortage_threshold = 0,
        .capacity_q10 = 8u * 1024u, .divisor_policy_q10 = 4096, .accounting = 0,
        .heap_mode = ActorHeapMode::direct, .retry_new_handler = false,
        .platform = {
            .locale_name = "C", .codepage = "UTF-8", .title = "Actor runtime test",
            .overflow_format = "Actor test arena overflow: %d\n",
            .log = stderr, .window = nullptr, .report_mode = ActorReportMode::console,
            .status = 0, .edition_q10 = 0, .console_sleep = false}};
}

void fallback_pool_and_registration() {
    auto config = memory_config();
    config.arena_extent = 4096;
    config.used = 4096;
    config.reserved = 0;
    config.overflow_count = 1;
    config.shortage_threshold = 0;
    config.capacity_q10 = 2048;
    std::shared_ptr<const ActorMemoryLedger> ledger;
    {
        ActorMemory memory(std::move(config));
        ledger = memory.ledger();
        check(memory.bootstrap(), "actual fallback bootstrap failed");
        auto& pool = memory.state().pool;
        for (const auto* backing : {pool.backing, static_cast<void*>(pool.identity_map)}) {
            const auto allocation = memory.provenance(backing);
            check(allocation.family == ActorAllocationFamily::custom_fallback &&
                  allocation.mapping_extent != 0 &&
                  reinterpret_cast<std::uintptr_t>(backing)+allocation.mapping_extent <=
                      std::uint64_t{UINT32_MAX}+1u,
                  "fallback pool mapping escaped source pointer-word domain");
            // Exercise the actual mapping's final byte, not just pointer arithmetic.
            auto* last = static_cast<volatile std::byte*>(const_cast<void*>(backing))+
                         allocation.mapping_extent-1u;
            const auto retained = *last;
            *last = retained;
        }
        void* first = memory.pop_actor();
        check(first && pool.allocated_count == 1, "first actual actor pool pop");
        memory.register_actor(first, 0x04000000u);
        const auto first_word = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(first));
        check(static_cast<std::uint32_t*>(first)[0] == 0x04000000u &&
              pool.identity_map[0] == first_word, "first actor registration");
        void* second = memory.pop_actor();
        check(second && second != first && pool.allocated_count == 2 &&
              pool.identity_map[0] == first_word && pool.identity_map[1] == 0 &&
              static_cast<std::uint32_t*>(second)[0] == 0,
              "second pop overwrote the first registered identity or invented a tag");
        memory.register_actor(second, 0x04000001u);
        check(static_cast<std::uint32_t*>(second)[0] == 0x04000001u &&
              pool.identity_map[0] == first_word &&
              pool.identity_map[1] == static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(second)),
              "second actor registration map");
        check(memory.pop_actor() == nullptr && pool.allocated_count == 2,
              "exhausted pool invented an actor or changed allocation count");
    }
    check(ledger && ledger->mappings == 0 && ledger->mapped_bytes == 0 &&
          ledger->live_heap_allocations == 0 && ledger->live_arena_allocations == 0 &&
          ledger->heap_allocations == ledger->heap_releases,
          "fallback pool teardown retained real mappings");
}

struct AllocationMarker {};
struct InstalledHandler {
    std::new_handler previous;
    explicit InstalledHandler(std::new_handler handler) : previous(std::set_new_handler(handler)) {}
    ~InstalledHandler() { std::set_new_handler(previous); }
    InstalledHandler(const InstalledHandler&) = delete;
    InstalledHandler& operator=(const InstalledHandler&) = delete;
};
unsigned handler_calls = 0;
std::array<int,2> handler_errno{};
void return_then_throw_handler() {
    const auto call = handler_calls++;
    if (call < handler_errno.size()) handler_errno[call] = errno;
    if (call == 0) { errno = EDOM; return; }
    throw AllocationMarker{};
}
void oversized_throwing_handler_retry() {
    auto config = memory_config();
    config.retry_new_handler = false;
    ActorMemory memory(std::move(config));
    handler_calls = 0;
    handler_errno = {};
    bool propagated = false;
    {
        InstalledHandler installed(return_then_throw_handler);
        errno = E2BIG;
        try { memory.heap_allocate(UINT32_MAX); }
        catch (const AllocationMarker&) { propagated = true; }
    }
    check(propagated && handler_calls == 2 &&
          handler_errno[0] == E2BIG && handler_errno[1] == ENOMEM,
          "throwing allocation handler/retry or source errno order");
}
void failed_backend_handler() {
    ++handler_calls;
    handler_errno[0] = errno;
    errno = EDOM;
    throw AllocationMarker{};
}
int limited_backend_child() {
    auto config = memory_config();
    config.retry_new_handler = true;
    ActorMemory memory(std::move(config)); // All owner setup precedes the real limit.
    struct rlimit original{};
    if (::getrlimit(RLIMIT_AS, &original) != 0) return 96;
    const long page_size = ::sysconf(_SC_PAGESIZE);
    std::FILE* statm = std::fopen("/proc/self/statm", "r");
    if (!statm) return 101;
    unsigned long long pages{};
    const int parsed = std::fscanf(statm, "%llu", &pages);
    const int closed = std::fclose(statm);
    constexpr rlim_t headroom = 64u*1024u*1024u;
    if (parsed != 1 || closed != 0 || page_size <= 0 ||
        pages > (std::numeric_limits<rlim_t>::max()-headroom)/
                    static_cast<unsigned long long>(page_size)) return 102;
    const auto current_vm = static_cast<rlim_t>(pages)*static_cast<rlim_t>(page_size);
    struct rlimit limited = original;
    // Allow 64MiB beyond the child's actual current virtual size (including
    // sanitizer reservations), but deny the subsequent 256MiB mapping.
    // Preserve a lower existing soft limit, and never change the hard limit.
    limited.rlim_cur = std::min(original.rlim_cur, current_vm+headroom);
    if (::setrlimit(RLIMIT_AS, &limited) != 0) return 97;
    handler_calls = 0;
    handler_errno = {};
    bool propagated = false;
    int caught_errno = 0;
    bool unexpected = false;
    {
        InstalledHandler installed(failed_backend_handler);
        errno = E2BIG;
        try { memory.object_allocate(256u*1024u*1024u, 256u*1024u*1024u); }
        catch (const AllocationMarker&) { caught_errno = errno; propagated = true; }
        catch (...) { unexpected = true; }
    }
    // Restore the actual previous process limit before destruction or child exit,
    // including the unexpected-return/exception paths.
    if (::setrlimit(RLIMIT_AS, &original) != 0) return 98;
    return !unexpected && propagated && handler_calls == 1 &&
           handler_errno[0] == E2BIG && caught_errno == EDOM ? 0 : 99;
}
void failed_backend_errno_timing() {
    const auto child = ::fork();
    check(child != -1, "forking real allocation-limit consumer");
    if (child == 0) {
        try { _exit(limited_backend_child()); }
        catch (...) { _exit(100); }
    }
    int status{};
    pid_t waited;
    do { waited = ::waitpid(child, &status, 0); } while (waited == -1 && errno == EINTR);
    check(waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
          "actual RLIMIT_AS failed-backend handler errno regression");
}
// Authored D3DX format rows (installation inputs, not Original defaults): the
// canonical loader resolves external-skin extents (1006f750) through the native
// DDS metadata reader, which requires explicit live tables.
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
        .initial_cache_count = 0, .model_flags = 0x20, .engine_flags = 0, .bone_weight_limit_raw = 4096,
        .math_runtime_mode = 1, // authored 105d39a8 word (as previously passed to ActorRuntime)
        .vector_copy = false,
        .dds_formats = dds_rows, .dds_format_info = dds_info, .dds_fallback = &dds_fallback_row};
}
ActorCreateInfo create_info(std::int32_t mode) {
    return {
        .scale_raw = {1024,1024,1024}, .position = {0,0,0}, .rotation = identity,
        .mode = mode, .selection = 0, .skills = {}, .animation = {1024,0}};
}
std::uint32_t word(const void* record, std::uint32_t offset) { return actor_record_word(record, offset); }
std::uint16_t half(const void* record, std::uint32_t offset) {
    std::uint16_t value;
    std::memcpy(&value, static_cast<const std::byte*>(record)+offset, sizeof value);
    return value;
}
const std::byte* pointer(const void* record, std::uint32_t offset) { return actor_word_pointer(word(record, offset)); }
// Test-authored live mutation of the source T bounds (+5c..+70) read by 10086340.
void author_type_bounds(const ActorModelResource& resource, const std::array<float,6>& bounds) {
    auto* type = const_cast<std::byte*>(static_cast<const std::byte*>(resource.identity()));
    std::memcpy(type+0x5c, bounds.data(), sizeof bounds);
}
float expected_vertex(const float& raw, const float& scale, const float& center) {
    double product;
    float output;
    asm volatile("flds %2; fmuls %3; fstpl %1; flds %4; fsubrl %1; fstps %0"
                 : "=m"(output), "=m"(product)
                 : "m"(raw), "m"(scale), "m"(center) : "st", "memory");
    return output;
}
struct ParsedSource {
    std::vector<std::array<float,3>> positions, normals; // file order, groups concatenated
    std::vector<std::array<std::uint32_t,3>> triangles;  // source-global IDs
    std::uint32_t expected_set0_duplicates{};
    bool single_skinset{true};
    std::array<std::uint32_t,6> bounds{};
    std::int32_t registered_frames{};
};
// Independent of the canonical builder: parser records, UV-value classes in
// triangle order (set0 only), and plain ordered min/max from the +/-3e30 seeds.
ParsedSource parse_source(const Model& model) {
    ParsedSource parsed;
    std::array<float,6> bounds;
    for (std::size_t i = 0; i != 3; ++i) {
        bounds[i] = std::bit_cast<float>(0x72177617u);
        bounds[3+i] = std::bit_cast<float>(0xf2177617u);
    }
    auto extend = [&](const std::array<float,3>& p) {
        for (std::size_t i = 0; i != 3; ++i) {
            if (p[i] < bounds[i]) bounds[i] = p[i];
            if (p[i] > bounds[3+i]) bounds[3+i] = p[i];
        }
    };
    std::uint32_t prefix = 0;
    bool first_frame_empty = true;
    for (std::size_t g = 0; g != model.source_groups.size(); ++g) {
        const auto& source = model.source_groups[g];
        const auto& animation = model.animation_groups.at(g);
        parsed.single_skinset &= source.skinset_count == 1;
        for (std::size_t v = 0; v != source.base_positions.size(); ++v) {
            parsed.positions.push_back(source.base_positions[v]);
            parsed.normals.push_back(animation.base.at(v).normal);
            extend(source.base_positions[v]);
        }
        for (std::size_t f = 0; f != animation.frames.size(); ++f) {
            if (f == 0 && !animation.frames[f].vertices.empty()) first_frame_empty = false;
            for (const auto& vertex : animation.frames[f].vertices) extend(vertex.position);
        }
        std::vector<std::vector<std::int32_t>> classes(source.base_positions.size());
        for (const auto& triangle : source.triangles) {
            parsed.triangles.push_back({prefix+triangle.vertex[0],prefix+triangle.vertex[1],prefix+triangle.vertex[2]});
            for (std::size_t k = 0; k != 3; ++k) {
                const auto raw = triangle.skinsets[0].uv[k];
                const std::int32_t id = raw == 0xffff ? -1 : raw;
                auto& seen = classes[triangle.vertex[k]];
                const bool known = std::any_of(seen.begin(), seen.end(), [&](std::int32_t other) {
                    if (other == id) return true;
                    if (other < 0 || id < 0) return false;
                    return source.uvs.at(other)[0] == source.uvs.at(id)[0] &&
                           source.uvs.at(other)[1] == source.uvs.at(id)[1];
                });
                if (!known) seen.push_back(id);
            }
        }
        for (const auto& seen : classes)
            if (seen.size() > 1) parsed.expected_set0_duplicates += static_cast<std::uint32_t>(seen.size()-1);
        prefix += static_cast<std::uint32_t>(source.base_positions.size());
    }
    for (std::size_t i = 0; i != 6; ++i) parsed.bounds[i] = std::bit_cast<std::uint32_t>(bounds[i]);
    const auto frames = static_cast<std::int32_t>(model.frame_names.size());
    parsed.registered_frames = frames == 0 ? 1 : first_frame_empty ? frames : frames+1;
    return parsed;
}
// 10083dd0 refresh: translation is the producer center rotated into place plus
// the actor position (actor_refresh_point, covered by its own kernel tests).
void transform_is(const ActorBody& body, const FloatVector& center, const FloatVector& position,
                  const std::array<float,16>& rotation) {
    check(body.transform != nullptr, "missing owning Body transform allocation");
    FloatVector point;
    actor_refresh_point(point.data(), center.data(), position.data(), rotation.data());
    for (std::size_t axis = 0; axis != 3; ++axis)
        check(std::bit_cast<std::uint32_t>(body.transform[axis]) == std::bit_cast<std::uint32_t>(point[axis]),
              "Body position publication");
    for (std::size_t row = 0; row != 3; ++row) {
        for (std::size_t column = 0; column != 3; ++column)
            check(body.transform[4+row*4+column] == rotation[row*4+column],
                  "Body rotation publication");
        check(body.transform[4+row*4+3] == 0, "Body row padding publication");
    }
}
void secondary_absent(OwnedActor& actor) {
    check(!actor.select_secondary && &actor.selected() == &actor.primary,
          "modes 3/4 must select primary");
    check(!actor.secondary.body && !actor.secondary.attempted_geometry &&
          !actor.secondary.vertices && !actor.secondary.indices && actor.secondary.mode == -1,
          "modes 3/4 generated a secondary producer");
}
void owner_is(const ActorBody& body, const OwnedActor* owner) {
    check(body.owner == owner && body.collision.owner == owner,
          "source owner publication must occur only at actor creation");
}

void owning_routing_and_retirement(const std::filesystem::path& root) {
    std::shared_ptr<const ActorMemoryLedger> ledger;
    {
        ActorRuntime runtime(memory_config(), resource_config(root));
        ledger = runtime.memory().ledger();
        auto& resource = runtime.resources().import_model(model_name);
        check(!resource.source().bytes.empty(), "real model import");
        // Independent expectations come from a separate native parse of the same
        // acquisition plus the raw header, captured before dropping the encoded bytes.
        const auto parsed_model = load_model(resource.source().bytes, nullptr, true, true);
        check(parsed_model.bones.empty(), "authored smoke requires a nonskeletal tunnel model");
        const auto parsed = parse_source(parsed_model);
        const auto& bytes = resource.source().bytes;
        std::uint32_t entity_lump;
        std::memcpy(&entity_lump, bytes.data()+0x14, sizeof entity_lump);
        const auto source_count = static_cast<std::uint32_t>(parsed.positions.size());
        const auto triangle_count = static_cast<std::uint32_t>(parsed.triangles.size());
        const auto* type = static_cast<const std::byte*>(resource.identity());
        const auto* geometry = resource.geometry();
        check(geometry && word(type,0x78) == static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(geometry)),
              "canonical G not published at T+78");
        check((word(type,0) & 0xf4020u) == 0xf4020u, "10070660 T flags 0xf4020 missing");
        const auto expanded = word(geometry,0x44), first_duplicate = word(geometry,0x40);
        check(word(geometry,0x64) == triangle_count, "G+64 must equal the parser triangle total");
        check(expanded > source_count && first_duplicate == source_count,
              "real UV-seam duplicates must follow every source vertex (G+40/G+44)");
        if (entity_lump == 0 && parsed.single_skinset)
            check(expanded == source_count+parsed.expected_set0_duplicates,
                  "expanded count differs from independent set0 UV-class duplicate count");
        else
            check(expanded >= source_count+parsed.expected_set0_duplicates, "expanded count lost set0 duplicates");
        check(static_cast<std::int16_t>(half(geometry,6)) == parsed.registered_frames &&
              static_cast<std::int32_t>(word(type,0x4c)) == parsed.registered_frames &&
              half(geometry,4) == half(geometry,6),
              "registered frame count (1006d5e0 T+4c) differs from the base-frame rule");
        for (std::size_t i = 0; i != 6; ++i)
            check(word(type,0x5c+4*static_cast<std::uint32_t>(i)) == parsed.bounds[i],
                  "T bounds differ from the independent ordered min/max over all frame positions");
        const auto* base = pointer(geometry,0x1c);
        const auto* remapped = pointer(geometry,0x60);
        const auto* expanded_ids = pointer(geometry,0x5c);
        for (std::uint32_t t = 0; t != triangle_count; ++t)
            for (std::uint32_t k = 0; k != 3; ++k) {
                const auto source_id = half(remapped,(t*3+k)*2);
                const auto expanded_id = half(expanded_ids,(t*3+k)*2);
                check(source_id == parsed.triangles[t][k], "G+60 remapped ID differs from parser topology");
                check(expanded_id < expanded, "G+5c ID outside the expanded vertices");
                const auto alias = word(base,expanded_id*0x38u+0x2c);
                check(expanded_id < first_duplicate ? expanded_id == source_id && alias == 0xffffffffu
                                                    : alias == source_id,
                      "expanded triangle ID does not alias its source vertex");
            }
        const auto* resource_identity = resource.identity();
        runtime.resources().release_acquisition(resource);
        check(resource.source().bytes.empty(), "encoded model acquisition not released");
        check(resource.geometry() == geometry, "canonical G depended on released acquisition bytes");

        auto info = create_info(0);
        info.skills[0] = 1.25f;
        auto& actor = runtime.create_model(model_name, info);
        check(actor.model == &resource && actor.model->identity() == resource_identity &&
              resource.source().bytes.empty(), "actor did not reuse the imported native resource");
        check(actor.select_secondary && &actor.selected() == &actor.secondary,
              "mode 0 must select secondary");
        auto* primary = actor.primary.body;
        auto* secondary = actor.secondary.body;
        check(primary && secondary && primary != secondary, "real dual owning Bodies");
        check(primary->collision.type == 7 && secondary->collision.type == 1 &&
              actor.primary.mode == 3 && actor.secondary.mode == 0, "numeric producer routing");
        owner_is(*primary, nullptr);
        owner_is(*secondary, &actor);
        check(primary->geometry && primary->geometry->descriptor.vertex_count == expanded &&
              primary->geometry->descriptor.triangle_count == triangle_count,
              "primary did not bind the canonical expanded mesh");
        check(actor.primary.vertex_bytes == expanded*16u &&
              actor.primary.index_bytes == triangle_count*12u, "owning mesh array extents");
        const auto* upload = pointer(geometry,0x58);
        check(upload && runtime.memory().provenance(upload).requested == expanded*64u &&
              runtime.memory().provenance(upload).family == ActorAllocationFamily::arena,
              "1005d340 CPU receiver must be one arena G+44*64 allocation");
        check((word(type,0) & 0x14000u) == 0, "first upload must clear T flags 0x10000/0x4000");
        bool unequal_yz = false;
        const auto* produced = static_cast<const float*>(actor.primary.vertices);
        const auto* indices = static_cast<const std::uint32_t*>(actor.primary.indices);
        for (std::uint32_t v = 0; v != expanded; ++v) {
            const auto alias = word(base,v*0x38u+0x2c);
            const auto source = v < first_duplicate ? v : alias;
            check(source < source_count, "expanded vertex without a source primary");
            const auto& raw = parsed.positions[source];
            const auto& normal = parsed.normals[source];
            unequal_yz |= raw[1] != raw[2];
            constexpr std::array<std::size_t,3> uploaded_axes{0,2,1};
            for (std::size_t axis = 0; axis != 3; ++axis) {
                check(word(upload,v*64u+4u*static_cast<std::uint32_t>(axis)) ==
                      std::bit_cast<std::uint32_t>(raw[uploaded_axes[axis]]),
                      "CPU upload position must be file(x,z,y), propagated along duplicate chains");
                check(word(upload,v*64u+12u+4u*static_cast<std::uint32_t>(axis)) ==
                      std::bit_cast<std::uint32_t>(normal[uploaded_axes[axis]]),
                      "CPU upload normal must be negated file (nx,nz,ny)");
                const float scale = 1.f;
                check(std::bit_cast<std::uint32_t>(produced[v*4+axis]) ==
                      std::bit_cast<std::uint32_t>(expected_vertex(raw[axis],scale,actor.primary.center[axis])),
                      "producer coordinates must be x87 (fileXYZ*scale)-center");
            }
            for (std::uint32_t k = 0; k != 4; ++k)
                check(word(upload,v*64u+0x18u+4u*k) == word(base,v*0x38u+0x18u+4u*k),
                      "first upload must copy each record's own UV words");
            check(word(upload,v*64u+0x38u) == 0xffu && word(upload,v*64u+0x3cu) == 0xffffffffu &&
                  word(base,v*0x38u+0x28u) == 0xffffffffu, "bone-free upload binding/0xff words");
        }
        for (std::uint32_t t = 0; t != triangle_count; ++t)
            for (std::uint32_t axis = 0; axis != 3; ++axis)
                check(indices[t*3+axis] == half(expanded_ids,(t*3+2-axis)*2),
                      "producer indices must be reversed G+5c expanded IDs");
        check(unequal_yz, "upload regression needs a real raw vertex with fileY != fileZ");
        const auto* source_words = static_cast<const std::uint32_t*>(actor.source_slot);
        check(source_words[0] == actor.handle && source_words[0x38/4] == 1024 &&
              source_words[0x94/4] == 1280, "persistent actor publication");
        for (std::size_t axis = 0; axis != 3; ++axis) {
            float extent;
            asm volatile("flds %1; fsubs %2; fstps %0" : "=m"(extent)
                         : "m"(actor.secondary.maximum[axis]), "m"(actor.secondary.minimum[axis]) : "st", "memory");
            check(std::bit_cast<std::uint32_t>(secondary->collision.parameters[axis]) ==
                  std::bit_cast<std::uint32_t>(extent), "T bounds did not reach numeric1 Body extents");
        }
        transform_is(*primary, actor.primary.center, {0,0,0}, identity);
        transform_is(*secondary, actor.secondary.center, {0,0,0}, identity);

        // 10083dd0 publishes primary and selected secondary transforms in mode0.
        runtime.publish_transform(actor, {11,13,17}, quarter_turn, false);
        transform_is(*primary, actor.primary.center, {11,13,17}, quarter_turn);
        transform_is(*secondary, actor.secondary.center, {11,13,17}, quarter_turn);
        const auto* primary_vertices = actor.primary.vertices;
        const auto* primary_indices = actor.primary.indices;
        std::array<float,16> parked_transform;
        std::copy_n(secondary->transform, parked_transform.size(), parked_transform.begin());
        for (const auto mode : {3,4}) {
            runtime.set_mode(actor, mode);
            check(!actor.select_secondary && &actor.selected() == &actor.primary,
                  "transition to modes3/4 selected secondary");
            check(actor.primary.body == primary && actor.primary.vertices == primary_vertices &&
                  actor.primary.indices == primary_indices && actor.primary.mode == 3,
                  "persistent numeric7 primary was regenerated");
            check(actor.secondary.body == secondary && actor.secondary.mode == 0,
                  "skipped secondary identity was not preserved");
            const auto translated_x = 23.f+static_cast<float>(mode);
            runtime.publish_transform(actor, {translated_x,29,31}, identity, true);
            transform_is(*primary, actor.primary.center, {translated_x,29,31}, identity);
            check(std::equal(parked_transform.begin(), parked_transform.end(), secondary->transform),
                  "modes3/4 refreshed the parked secondary");
            owner_is(*primary, nullptr);
            owner_is(*secondary, &actor);
        }
        runtime.set_mode(actor, 0);
        check(actor.select_secondary && actor.primary.body == primary && actor.secondary.body == secondary,
              "return to mode0 regenerated a persistent producer");
        runtime.publish_transform(actor, {37,41,43}, identity, false);
        transform_is(*primary, actor.primary.center, {37,41,43}, identity);
        transform_is(*secondary, actor.secondary.center, {37,41,43}, identity);
        owner_is(*primary, nullptr);
        owner_is(*secondary, &actor);

        const auto arena_before = ledger->arena_allocations;
        auto& initial3 = runtime.create_model(model_name, create_info(3));
        auto& initial4 = runtime.create_model(model_name, create_info(4));
        check(pointer(geometry,0x58) == upload && ledger->arena_allocations == arena_before,
              "later actors must reuse the shared resource-level G+58 receiver");
        check(initial3.primary.vertex_bytes == actor.primary.vertex_bytes &&
              std::equal(static_cast<const std::byte*>(actor.primary.vertices),
                         static_cast<const std::byte*>(actor.primary.vertices)+actor.primary.vertex_bytes,
                         static_cast<const std::byte*>(initial3.primary.vertices)),
              "shared receiver produced different producer vertices for identical actors");
        secondary_absent(initial3);
        secondary_absent(initial4);
        owner_is(*initial3.primary.body, &initial3);
        owner_is(*initial4.primary.body, &initial4);
        runtime.set_mode(initial3, 0);
        check(initial3.select_secondary && initial3.secondary.body &&
              initial3.secondary.body->collision.type == 1, "mode3 to0 did not create numeric1 Body");
        owner_is(*initial3.primary.body, &initial3);
        owner_is(*initial3.secondary.body, nullptr); // set_mode is not actor creation.

        // Known safe numeric1/1 separated case: offset by twice both canonical
        // X extents beyond the first actor; no mesh/indeterminate-contact assumptions.
        const float separation = 37.f + 2.f*(secondary->collision.parameters[0] +
                                             initial3.secondary.body->collision.parameters[0]) + 1000.f;
        runtime.publish_transform(initial3, {separation,0,0}, identity, false);
        std::array<CollisionContact,4> contacts{};
        check(runtime.collide(*secondary, *initial3.secondary.body, 4, contacts) == 0,
              "separated owning numeric1 Bodies collided");
        check(secondary->collision.position == reinterpret_cast<const FloatVector*>(secondary->transform) &&
              secondary->collision.basis == &secondary->basis, "collision transform not published");

        check(resource.borrowers() == 3, "resource borrower accounting");
        bool refused = false;
        try { runtime.resources().retire(resource); }
        catch (const std::logic_error&) { refused = true; }
        check(refused && resource.borrowers() == 3 &&
              runtime.resources().find_model(model_name) == &resource, "live borrower retirement not refused");

        // Actual 100861e0 mode1 bypasses the factory, publishes its mode, then
        // faults at the unguarded refresh. Its earlier numeric1 Body must already
        // have been disposed; persistent actor/resource publications do not roll back.
        auto* retained_primary = initial3.primary.body;
        const auto* retained_primary_vertices = initial3.primary.vertices;
        const auto* retained_primary_indices = initial3.primary.indices;
        const auto pool_count = runtime.memory().state().pool.allocated_count;
        const auto ordinal = initial3.handle&0xfffffu;
        const auto registered_slot = static_cast<std::uint32_t>(
            reinterpret_cast<std::uintptr_t>(initial3.source_slot));
        check(runtime.memory().state().pool.identity_map[ordinal] == registered_slot,
              "actor identity was not registered before partial mode publication");
        const auto releases_before = ledger->heap_releases;
        const auto mappings_before = ledger->mappings;
        bool source_failure = false;
        try { runtime.set_mode(initial3, 1); }
        catch (const std::runtime_error& error) {
            source_failure = true;
            std::printf("actor mode1 visible source failure: %s\n", error.what());
        }
        check(source_failure && initial3.secondary.mode == 1 && !initial3.secondary.body &&
              !initial3.secondary.attempted_geometry && !initial3.secondary.vertices &&
              !initial3.secondary.indices && initial3.select_secondary && initial3.authored.mode == 1,
              "mode1 bypass did not retain its real partial publication/failure boundary");
        check(initial3.primary.body == retained_primary &&
              initial3.primary.vertices == retained_primary_vertices &&
              initial3.primary.indices == retained_primary_indices && initial3.primary.mode == 3,
              "mode1 failure regenerated or disposed the persistent primary");
        check(ledger->heap_releases == releases_before+2u &&
              ledger->mappings+2u == mappings_before,
              "mode1 bypass did not actually release numeric1 Body and transform mappings");
        check(resource.borrowers() == 3 && runtime.actors().size() == 3 &&
              runtime.memory().state().pool.allocated_count == pool_count &&
              runtime.memory().state().pool.identity_map[ordinal] == registered_slot &&
              static_cast<const std::uint32_t*>(initial3.source_slot)[0] == initial3.handle,
              "mode1 source failure rolled back persistent actor/resource publications");
        runtime.set_mode(initial3, 3);
        check(!initial3.select_secondary && initial3.authored.mode == 3 &&
              &initial3.selected() == &initial3.primary &&
              initial3.primary.body == retained_primary &&
              initial3.primary.vertices == retained_primary_vertices &&
              initial3.primary.indices == retained_primary_indices &&
              initial3.secondary.mode == 1 && !initial3.secondary.body,
              "mode3 did not recover selection without rebuilding persistent primary");
        runtime.retire(actor);
        runtime.retire(actor); // Repeated actor retirement must not double-release.
        runtime.retire(initial3);
        runtime.retire(initial4);
        check(resource.borrowers() == 0, "actor retirement retained resource borrowers");
        for (const auto* retired : runtime.actors())
            check(retired->retired && !retired->primary.body && !retired->secondary.body &&
                  !retired->primary.vertices && !retired->primary.indices &&
                  !retired->secondary.vertices && !retired->secondary.indices,
                  "retired actor retained a producer allocation");
        check(pointer(geometry,0x58) == upload,
              "actor retirement must not retire the resource-level G+58 receiver");
        runtime.resources().retire(resource);
        check(!runtime.resources().find_model(model_name), "resource not unlinked after borrowers retired");
    }
    check(ledger && ledger->heap_allocations > 0 && ledger->arena_allocations > 0,
          "owning runtime did not exercise both real allocation families");
    check(ledger->mappings == 0 && ledger->mapped_bytes == 0 &&
          ledger->live_heap_allocations == 0 && ledger->live_arena_allocations == 0 &&
          ledger->heap_allocations == ledger->heap_releases &&
          ledger->arena_allocations == ledger->arena_retirements,
          "runtime teardown left native allocations or mappings live");
}

// geom-space-unreachable.json: every acknex geom is built with space 0 and no
// dGeomSetBody exists, so 100c0df0 only ORs 3 into the moved Body's own flags
// and 100baea0 frees geometry, then the placeable (flags&4) storage, then the Body.
void body_dirty_and_disposal(const std::filesystem::path& root) {
    std::shared_ptr<const ActorMemoryLedger> ledger;
    {
        ActorRuntime runtime(memory_config(), resource_config(root));
        ledger = runtime.memory().ledger();
        auto& actor = runtime.create_model(model_name, create_info(3));
        auto* body = actor.primary.body;
        check(body && body->geometry && body->collision.type == 7 && (body->collision.flags & 4U),
              "real tunnel trimesh Body is not placeable");
        // Test-authored clear of the dirty bits; bit 8 is an unrelated sentinel.
        body->collision.flags = 0x104U;
        const FloatVector position{3.5f,-2.25f,8.f};
        runtime.publish_transform(actor, position, quarter_turn, true);
        check(body->collision.flags == 0x107U, "100c0df0 must OR 3 and keep every other flag");
        transform_is(*body, actor.primary.center, position, quarter_turn);
        runtime.retire(actor);
        check(!actor.primary.body && !actor.primary.attempted_geometry, "retired producer kept its Body");

        auto* box = runtime.create_extent_body({1.f,2.f,3.f});
        check(box && box->collision.type == 1 && box->collision.flags == 0xfU && !box->geometry,
              "100bebc0 box Body flags/geometry");
        box->collision.flags = 4U;
        box->translate(1.f,2.f,3.f);
        check(box->collision.flags == 7U && box->transform[0] == 1.f && box->transform[1] == 2.f &&
              box->transform[2] == 3.f, "Body translation must store raw position then dirty itself");
        auto releases = ledger->heap_releases;
        auto mappings = ledger->mappings;
        runtime.delete_body(box);
        check(ledger->heap_releases == releases+2u && ledger->mappings+2u == mappings,
              "box disposal must release exactly its transform and Body");

        auto* target = runtime.create_target(*runtime.create_geometry());
        check(target && target->geometry && target->collision.type == 7, "100bcbc0 target Body");
        releases = ledger->heap_releases;
        mappings = ledger->mappings;
        runtime.delete_body(target);
        check(ledger->heap_releases == releases+3u && ledger->mappings+3u == mappings,
              "target disposal must release geometry, transform and Body");
    }
    check(ledger && ledger->mappings == 0 && ledger->mapped_bytes == 0 &&
          ledger->live_heap_allocations == 0 && ledger->live_arena_allocations == 0 &&
          ledger->heap_allocations == ledger->heap_releases &&
          ledger->arena_allocations == ledger->arena_retirements,
          "Body dirty/disposal teardown left native allocations or mappings live");
}

// Real boned MDL through the canonical route: DAT_101e130c bit 2 publishes
// G+0c/G+08, bit 0x1000000 adds the G+10 strongest-four binder. The independent
// reference is the parser's retained skeleton driven through skeleton.cpp.
void skeletal_canonical(const std::filesystem::path& root, bool weighted) {
    std::shared_ptr<const ActorMemoryLedger> ledger;
    {
        auto config = resource_config(root);
        config.engine_flags = weighted ? 0x1000002u : 2u;
        ActorRuntime runtime(memory_config(), std::move(config));
        ledger = runtime.memory().ledger();
        auto& resource = runtime.resources().import_model(skeletal_name);
        const Model model = load_model(resource.source().bytes, nullptr, true, true); // independent parse
        check(!model.bones.empty() && model.animation_groups.size() == 1 && model.source_groups.size() == 1,
              "skeletal smoke requires a real single-group boned model");
        const auto* type = static_cast<const std::byte*>(resource.identity());
        const auto* geometry = resource.geometry();
        const auto bone_count = static_cast<std::uint32_t>(model.bones.size());
        check(half(geometry,8) == bone_count, "G+08 must publish the authored bone count");
        const auto* table = pointer(geometry,0xc);
        for (std::uint32_t b = 0; b != bone_count; ++b) {
            const auto& bone = model.bones[b];
            check(table && std::memcmp(table+b*0x24u, bone.position.data(), 12) == 0 &&
                  word(table,b*0x24u+0xcu) == std::bit_cast<std::uint32_t>(bone.parent) &&
                  std::strncmp(reinterpret_cast<const char*>(table+b*0x24u+0x10u), bone.name.c_str(), 19) == 0,
                  "G+0c bone record differs from the parser (raw xyz, signed parent, 19-byte name)");
        }
        std::uint32_t matrix_frames = 0;
        for (const auto& frame : model.bone_frames) matrix_frames += frame.matrices.empty() ? 0u : 1u;
        check(matrix_frames == model.bone_frames.size() && matrix_frames != 0 &&
              model.animation_groups[0].frames.empty(), "skeletal smoke requires matrix-only authored frames");
        const auto registered = static_cast<std::int16_t>(half(geometry,6));
        check(registered == static_cast<std::int16_t>(matrix_frames+1) && half(geometry,4) == 1,
              "boned frame list must hold the base vertex frame plus one matrix frame per authored frame");
        check(static_cast<std::int32_t>(word(type,0x4c)) == std::max(1, registered-1),
              "1006d5e0 boned selection count must be max(1,G+6-1)");
        const auto* list = pointer(geometry,0);
        check(word(pointer(list,0),0) == 0, "frame list entry 0 must stay the base vertex frame");
        for (std::uint32_t f = 0; f != matrix_frames; ++f) {
            const auto* frame = pointer(list,(f+1u)*4u);
            const auto& matrices = model.bone_frames[f].matrices;
            check(word(frame,0) == matrices.size(), "matrix frame +00 count");
            for (std::uint32_t k = 0; k != matrices.size(); ++k)
                check(word(frame,0x34u+k*0x44u) == matrices[k].bone &&
                      std::memcmp(frame+0x38u+k*0x44u, matrices[k].matrix.data(), 64) == 0,
                      "matrix frame entry differs from the parser's raw bone/float16 record");
        }
        const auto expanded = word(geometry,0x44), first_duplicate = word(geometry,0x40);
        const auto* base = pointer(geometry,0x1c);
        auto source_of = [&](std::uint32_t v) { return v < first_duplicate ? v : word(base,v*0x38u+0x2cu); };
        auto reference = make_model_skeletal_pose(model, 4096, weighted);
        const auto* records = pointer(geometry,0x10);
        if (weighted) {
            check(reference.influence_count > 1 &&
                  static_cast<std::uint8_t>(geometry[0x82]) == reference.influence_count,
                  "G+82 must be min(reader influence count, setting>>10, 4)");
            check(records && runtime.memory().provenance(records).requested == expanded*32u,
                  "G+10 must be one arena G+44*32 allocation");
            for (std::uint32_t v = 0; v != expanded; ++v) {
                const auto& binding = reference.bindings[0].at(source_of(v));
                for (std::uint32_t lane = 0; lane != 4; ++lane)
                    check(word(records,v*32u+lane*4u) == std::bit_cast<std::uint32_t>(binding.weights[lane]) &&
                          (binding.weights[lane] == 0 ||
                           word(records,v*32u+0x10u+lane*4u) == std::bit_cast<std::uint32_t>(binding.bones[lane])),
                          "G+10 record differs from the independent strongest-four binding (duplicates included)");
            }
        } else
            check(!records && geometry[0x82] == std::byte{0}, "bit 0x1000000 clear must not bind G+10/G+82");

        auto info = create_info(3);
        info.animation = {3584, 0}; // frame 3 plus half of frame 4: both sparse matrix loops
        info.bone_sampling = ActorBoneSampling{0, 0};
        auto& actor = runtime.create_model(skeletal_name, info);
        const auto* entity = static_cast<const std::byte*>(actor.source_slot);
        const auto* pose = pointer(entity,0x4ac);
        check(pose && runtime.memory().provenance(pose).source_extent == bone_count*0x94u,
              "10045960 must publish a 10045750 primary pose of G+08*0x94 bytes at E+4ac");
        check(word(entity,0x4bc) == 3584u && (word(entity,0x64) & 0x4000u) == 0,
              "10045a40 accumulator or the 10059ba0 dirty-flag clear");
        animate_model_bones(model, reference, {3584, 0});
        update_model_bone_hierarchy(model, reference);
        for (std::uint32_t b = 0; b != bone_count; ++b) {
            const auto* entry = pose + b*0x94u;
            const auto& expected = reference.slots[0][b];
            check(std::memcmp(entry+8, expected.bind_point.data(), 12) == 0 &&
                  word(entry,4) == expected.status &&
                  std::memcmp(entry+0x14, expected.derived.data(), 64) == 0 &&
                  std::memcmp(entry+0x54, expected.local.data(), 64) == 0,
                  "E+4ac pose differs from the verified bind/sample/hierarchy kernels");
        }
        std::vector<ModelMorphVertex> skinned(model.animation_groups[0].base.size());
        sample_skinned_model_group(model, reference, 0, skinned);
        const auto* upload = pointer(geometry,0x58);
        check(upload && runtime.memory().provenance(upload).requested == expanded*64u, "G+58 receiver");
        bool posed = false;
        for (std::uint32_t v = 0; v != expanded; ++v) {
            const auto source = source_of(v);
            check(source < skinned.size(), "expanded vertex without a source primary");
            constexpr std::array<std::size_t,3> axes{0,2,1};
            for (std::uint32_t axis = 0; axis != 3; ++axis) {
                const std::array<float,2> expected{skinned[source].position[axes[axis]],
                                                   skinned[source].normal[axes[axis]]};
                for (std::uint32_t part = 0; part != 2; ++part) {
                    const auto actual = word(upload,v*64u+part*12u+axis*4u);
                    if (!weighted)
                        check(actual == std::bit_cast<std::uint32_t>(expected[part]),
                              "rigid 1005b590 upload differs from the verified skeleton kernel bits");
                    else // Original keeps zero-weight lanes and x87 accumulation; the reference skips/rounds in double.
                        check(std::abs(std::bit_cast<float>(actual)-expected[part]) <=
                              1e-4f*std::max(1.f, std::abs(expected[part])),
                              "weighted 1005b590 upload differs from the skeleton kernel reference");
                }
                const float uploaded = std::bit_cast<float>(word(upload,v*64u+axis*4u));
                posed |= uploaded != model.animation_groups[0].base[source].position[axes[axis]];
                check(std::bit_cast<float>(word(type,0x5c+4u*static_cast<std::uint32_t>(axes[axis]))) <= uploaded &&
                      uploaded <= std::bit_cast<float>(word(type,0x68+4u*static_cast<std::uint32_t>(axes[axis]))),
                      "1005b590 must widen T bounds over every skinned position");
            }
            if (!weighted) {
                check(word(upload,v*64u+0x38u) == 0xffu && word(upload,v*64u+0x3cu) == word(base,v*0x38u+0x28u),
                      "null-G+10 upload must carry 0xff and the rigid binding");
            } else {
                std::uint32_t bones_word = 0, weights_word = 0;
                for (std::uint32_t lane = 4; lane-- != 0;)
                    bones_word = (bones_word << 8) + word(records,v*32u+0x10u+lane*4u);
                for (std::uint32_t lane = 0; lane != 4; ++lane) {
                    const double scaled = static_cast<double>(std::bit_cast<float>(word(records,v*32u+lane*4u)))*255.0;
                    weights_word += static_cast<std::uint32_t>(static_cast<std::int64_t>(std::trunc(scaled))) << (8u*lane);
                }
                check(word(upload,v*64u+0x3cu) == bones_word && word(upload,v*64u+0x38u) == weights_word,
                      "packed G+10 bone/weight bytes differ from the uploaded +3c/+38 words");
            }
        }
        check(posed, "sampled frame left every skinned position at the bind pose");
        runtime.retire(actor);
        check(word(entity,0x4ac) == 0 && resource.borrowers() == 0, "retirement must release the E+4ac pose");
        runtime.resources().retire(resource);
    }
    check(ledger && ledger->mappings == 0 && ledger->mapped_bytes == 0 &&
          ledger->live_heap_allocations == 0 && ledger->live_arena_allocations == 0 &&
          ledger->heap_allocations == ledger->heap_releases &&
          ledger->arena_allocations == ledger->arena_retirements,
          "skeletal teardown left native allocations or mappings live");
}

// Real shipped MDL4 FISH.MDL (menu entity 50) through MDLxR -> MDL4R 101783e0.
// Every expectation below is decoded here from the raw 316 bytes (A6 MDL4 layout:
// 0x54 header, skins, s16 UV pairs, 12-byte triangles, type-2 frame of u16 xyz +
// normal index), not from the reader port. Normals are regenerated by 1005cdb0
// because the non-kind-8 normal wrappers return false; they are compared with an
// independent long-double reference within 1e-5 (sqrt/rounding paths differ).
void fish_mdl4_canonical(const std::filesystem::path& root) {
    std::shared_ptr<const ActorMemoryLedger> ledger;
    {
        ActorRuntime runtime(memory_config(), resource_config(root));
        ledger = runtime.memory().ledger();
        auto& resource = runtime.resources().import_model("fish.mdl");
        const auto& file = resource.source().bytes;
        check(file.size() == 316 && std::memcmp(file.data(), "MDL4", 4) == 0,
              "FISH.MDL must be the shipped 316-byte MDL4 member");
        auto i32at = [&](std::size_t o) { std::int32_t v; std::memcpy(&v, file.data()+o, 4); return v; };
        auto u16at = [&](std::size_t o) { std::uint16_t v; std::memcpy(&v, file.data()+o, 2); return v; };
        auto f32at = [&](std::size_t o) { float v; std::memcpy(&v, file.data()+o, 4); return v; };
        check(i32at(0x30) == 1 && i32at(0x34) == 4 && i32at(0x38) == 1 && i32at(0x3c) == 6 &&
              i32at(0x40) == 8 && i32at(0x44) == 1 && i32at(0x48) == 10, "FISH header counts");
        check(i32at(0x54) == 2, "FISH skin type 2 (2 bytes per texel)");
        constexpr std::size_t uv_at = 0x58 + 4*1*2, tri_at = uv_at + 10*4, frame_at = tri_at + 8*12;
        constexpr std::size_t vert_at = frame_at + 0x24;
        check(i32at(frame_at) == 2 && std::strcmp(reinterpret_cast<const char*>(file.data()+frame_at+0x14), "Frame0") == 0 &&
              vert_at + 6*8 == file.size(), "FISH single type-2 frame layout");
        std::array<std::array<float,3>,6> position{};
        for (std::size_t v = 0; v != 6; ++v)
            for (std::size_t a = 0; a != 3; ++a)
                position[v][a] = static_cast<float>(static_cast<long double>(f32at(8+4*a)) * u16at(vert_at+8*v+2*a) +
                                                    static_cast<long double>(f32at(0x14+4*a)));
        std::array<std::array<float,2>,10> uv{};
        for (std::size_t i = 0; i != 10; ++i)
            uv[i] = {static_cast<float>(static_cast<std::int16_t>(u16at(uv_at+4*i))/4.0L),
                     static_cast<float>(static_cast<std::int16_t>(u16at(uv_at+4*i+2))/1.0L)};
        std::array<std::array<std::uint16_t,6>,8> triangle{};
        for (std::size_t t = 0; t != 8; ++t)
            for (std::size_t k = 0; k != 6; ++k) triangle[t][k] = u16at(tri_at+12*t+2*k);
        std::uint32_t duplicates = 0;
        for (std::uint16_t v = 0; v != 6; ++v) {
            std::vector<std::array<float,2>> seen;
            for (const auto& t : triangle)
                for (std::size_t k = 0; k != 3; ++k)
                    if (t[k] == v && std::find(seen.begin(), seen.end(), uv.at(t[3+k])) == seen.end())
                        seen.push_back(uv[t[3+k]]);
            if (seen.size() > 1) duplicates += static_cast<std::uint32_t>(seen.size()-1);
        }

        const auto* type = static_cast<const std::byte*>(resource.identity());
        const auto* geometry = resource.geometry();
        check(geometry && word(type,0x78) == static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(geometry)),
              "MDL4 canonical G not published at T+78");
        check((word(type,0) & 0xf4020u) == 0xf4020u && (word(type,0) & 0x3000u) == 0,
              "T flags: 0xf4020 set, 0x2000 cleared after 1005cdb0, no 0x1000 UV1");
        const auto expanded = word(geometry,0x44);
        check(word(geometry,0x64) == 8 && word(geometry,0x40) == 6 && expanded == 6+duplicates,
              "G+64/G+40/G+44 differ from the independent triangle/UV-class counts");
        check(half(geometry,0xa) == 1 && half(geometry,8) == 0 && !pointer(geometry,0xc) &&
              half(geometry,4) == 1 && half(geometry,6) == 1 && word(type,0x4c) == 1,
              "MDL4 skins/bones/frame-list counts");
        const auto* list = pointer(geometry,0);
        const auto* frame = pointer(list,0);
        const auto* base = pointer(geometry,0x1c);
        check(word(frame,0) == 0 && base == frame+0x34 &&
              std::strcmp(reinterpret_cast<const char*>(frame+0x20), "Frame0") == 0,
              "base vertex frame must carry the 100ec2c0 MDLxR+74 frame name");
        const auto* remapped = pointer(geometry,0x60);
        const auto* expanded_ids = pointer(geometry,0x5c);
        for (std::uint32_t t = 0; t != 8; ++t)
            for (std::uint32_t k = 0; k != 3; ++k) {
                const auto source_id = half(remapped,(t*3+k)*2);
                const auto expanded_id = half(expanded_ids,(t*3+k)*2);
                check(source_id == triangle[t][k], "G+60 remapped ID differs from the raw MDL4 triangle");
                check(expanded_id < expanded && (expanded_id < 6 ? expanded_id == source_id
                                                                 : word(base,expanded_id*0x38u+0x2cu) == source_id),
                      "G+5c expanded ID does not alias its source vertex");
                const auto& raw_uv = uv[triangle[t][3+k]];
                check(word(base,expanded_id*0x38u+0x18u) == std::bit_cast<std::uint32_t>(raw_uv[0]) &&
                      word(base,expanded_id*0x38u+0x1cu) == std::bit_cast<std::uint32_t>(raw_uv[1]*0.5f),
                      "UV0 must be (s16/4)*1 and (s16/1)*(1/power_of_two(1))");
            }
        std::array<std::array<long double,3>,6> normal{};
        for (const auto& t : triangle) {
            const auto& a = position[t[0]];
            const auto& b = position[t[1]];
            const auto& c = position[t[2]];
            std::array<long double,3> e1{}, e2{};
            for (std::size_t i = 0; i != 3; ++i) { e1[i] = b[i]-a[i]; e2[i] = c[i]-a[i]; }
            std::array<long double,3> n{e2[1]*e1[2]-e2[2]*e1[1], e2[2]*e1[0]-e2[0]*e1[2], e2[0]*e1[1]-e1[0]*e2[1]};
            const long double length = std::sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);
            for (std::size_t i = 0; i != 3; ++i) {
                if (length != 0) n[i] /= length;
                normal[t[0]][i] += n[i];
                normal[t[1]][i] += n[i];
                normal[t[2]][i] += n[i];
            }
        }
        std::array<std::uint32_t,6> bounds{};
        for (std::size_t a = 0; a != 3; ++a) {
            float low = position[0][a], high = position[0][a];
            for (const auto& p : position) { low = std::min(low, p[a]); high = std::max(high, p[a]); }
            bounds[a] = std::bit_cast<std::uint32_t>(low);
            bounds[3+a] = std::bit_cast<std::uint32_t>(high);
        }
        for (std::size_t i = 0; i != 6; ++i)
            check(word(type,0x5c+4*static_cast<std::uint32_t>(i)) == bounds[i], "T bounds over the decoded MDL4 positions");
        for (std::uint32_t v = 0; v != expanded; ++v) {
            const auto source = v < 6 ? v : word(base,v*0x38u+0x2cu);
            check(source < 6, "expanded vertex without a source primary");
            for (std::uint32_t a = 0; a != 3; ++a)
                check(word(base,v*0x38u+4u*a) == std::bit_cast<std::uint32_t>(position[source][a]),
                      "base position must be x87 scale*u16+offset of the source vertex");
            check(word(base,v*0x38u+0x20u) == word(base,v*0x38u+0x18u) && word(base,v*0x38u+0x24u) == word(base,v*0x38u+0x1cu) &&
                  word(base,v*0x38u+0x28u) == 0xffffffffu, "UV1 copies UV0; MDL4 binding is -1");
        }
        for (std::uint32_t v = 0; v != 6; ++v) {
            const long double length = std::sqrt(normal[v][0]*normal[v][0]+normal[v][1]*normal[v][1]+normal[v][2]*normal[v][2]);
            check(length > 0, "every FISH vertex lies on a non-degenerate face");
            for (std::uint32_t a = 0; a != 3; ++a) {
                const float actual = std::bit_cast<float>(word(base,v*0x38u+0xcu+4u*a));
                check(std::abs(static_cast<long double>(actual) - normal[v][a]/length) <= 1e-5L,
                      "1005cdb0 regenerated normal differs from the independent face-sum reference");
            }
        }

        auto& actor = runtime.create_model("fish.mdl", create_info(3));
        const auto* upload = pointer(geometry,0x58);
        check(upload && runtime.memory().provenance(upload).requested == expanded*64u, "FISH G+58 receiver");
        constexpr std::array<std::uint32_t,3> axes{0,2,1};
        for (std::uint32_t v = 0; v != expanded; ++v) {
            const auto source = v < 6 ? v : word(base,v*0x38u+0x2cu);
            for (std::uint32_t a = 0; a != 3; ++a)
                check(word(upload,v*64u+4u*a) == std::bit_cast<std::uint32_t>(position[source][axes[a]]) &&
                      word(upload,v*64u+12u+4u*a) == word(base,source*0x38u+0xcu+4u*axes[a]),
                      "upload must carry the source (x,z,y) position and regenerated normal");
            for (std::uint32_t k = 0; k != 4; ++k)
                check(word(upload,v*64u+0x18u+4u*k) == word(base,v*0x38u+0x18u+4u*k), "upload UV words");
            check(word(upload,v*64u+0x38u) == 0xffu && word(upload,v*64u+0x3cu) == 0xffffffffu,
                  "bone-free upload binding/0xff words");
        }
        runtime.retire(actor);
        runtime.resources().retire(resource);
    }
    check(ledger && ledger->mappings == 0 && ledger->mapped_bytes == 0 &&
          ledger->live_heap_allocations == 0 && ledger->live_arena_allocations == 0 &&
          ledger->heap_allocations == ledger->heap_releases &&
          ledger->arena_allocations == ledger->arena_retirements,
          "FISH teardown left native allocations or mappings live");
}

struct IsolatedPC24 {
    std::array<std::uint32_t,7> environment;
    std::uint32_t simd_control;
    IsolatedPC24() {
        constexpr std::uint16_t control = 0x007f; // Authored PC24, nearest, all masked.
        constexpr std::uint32_t simd_nearest = 0x1f80;
        asm volatile("fnstenv %0; stmxcsr %1; fnclex; fldcw %2; ldmxcsr %3"
                     : "=m"(environment), "=m"(simd_control)
                     : "m"(control), "m"(simd_nearest) : "memory");
    }
    ~IsolatedPC24() {
        asm volatile("fldenv %0; ldmxcsr %1"
                     : : "m"(environment), "m"(simd_control) : "memory");
    }
    IsolatedPC24(const IsolatedPC24&) = delete;
    IsolatedPC24& operator=(const IsolatedPC24&) = delete;
};
float expected_pc24_scale(std::int32_t raw) {
    constexpr double factor = 1.0/1024.0;
    float scale;
    asm volatile("fildl %1; fmull %2; fstps %0"
                 : "=m"(scale) : "m"(raw), "m"(factor) : "st", "memory");
    return scale;
}
float double_vertex_reference(const float& raw, const float& scale, const float& center) {
    float output;
    // Deliberately independent SSE-double lowering, unaffected by x87 PC24.
    asm volatile("cvtss2sd %1, %%xmm0; cvtss2sd %2, %%xmm1; mulsd %%xmm1, %%xmm0; "
                 "cvtss2sd %3, %%xmm1; subsd %%xmm1, %%xmm0; "
                 "cvtsd2ss %%xmm0, %%xmm0; movss %%xmm0, %0"
                 : "=m"(output) : "m"(raw), "m"(scale), "m"(center)
                 : "xmm0", "xmm1", "memory");
    return output;
}
void owning_pc24_product(const std::filesystem::path& root) {
    std::shared_ptr<const ActorMemoryLedger> ledger;
    {
        ActorRuntime runtime(memory_config(), resource_config(root));
        ledger = runtime.memory().ledger();
        auto& resource = runtime.resources().import_model(model_name);
        check((resource.flags()&8u) == 0, "PC24 scenario requires a real scaled model");
        const auto parsed = parse_source(load_model(resource.source().bytes, nullptr, true, true));
        runtime.resources().release_acquisition(resource);
        auto info = create_info(3);
        info.scale_raw = {5121,5123,5125}; // Explicit authored nonunit raw scales.
        author_type_bounds(resource, {-1,-1,-1,4,4,4});
        const auto* geometry = resource.geometry();
        const auto expanded = word(geometry,0x44), first_duplicate = word(geometry,0x40);
        const auto* base = pointer(geometry,0x1c);
        OwnedActor* actor = nullptr;
        bool vertices_match = true, uploads_match = true, discriminator = false;
        std::size_t compared = 0;
        std::uint32_t first_vertex = 0, first_axis = 0, first_expected = 0, first_double = 0;
        {
            IsolatedPC24 precision;
            std::array<float,3> scale;
            for (std::size_t axis = 0; axis != 3; ++axis)
                scale[axis] = expected_pc24_scale(info.scale_raw[axis]);
            actor = &runtime.create_model(model_name, info);
            const auto* output = static_cast<const float*>(actor->primary.vertices);
            const auto* upload = pointer(geometry,0x58);
            if (!output) vertices_match = false;
            if (!upload) uploads_match = false;
            for (std::uint32_t v = 0; v != expanded; ++v) {
                const auto source = v < first_duplicate ? v : word(base,v*0x38u+0x2c);
                if (source >= parsed.positions.size()) { uploads_match = vertices_match = false; break; }
                const auto& raw = parsed.positions[source];
                constexpr std::array<std::size_t,3> axes{0,2,1};
                for (std::uint32_t axis = 0; axis != 3; ++axis) {
                    if (upload)
                        uploads_match &= word(upload,v*64u+4u*axis) == std::bit_cast<std::uint32_t>(raw[axes[axis]]) &&
                                         word(upload,v*64u+12u+4u*axis) ==
                                             std::bit_cast<std::uint32_t>(parsed.normals[source][axes[axis]]);
                    const auto expected = std::bit_cast<std::uint32_t>(
                        expected_vertex(raw[axis],scale[axis],actor->primary.center[axis]));
                    const auto double_reference = std::bit_cast<std::uint32_t>(
                        double_vertex_reference(raw[axis],scale[axis],actor->primary.center[axis]));
                    if (!discriminator && expected != double_reference) {
                        first_vertex = v;
                        first_axis = axis;
                        first_expected = expected;
                        first_double = double_reference;
                        discriminator = true;
                    }
                    if (output)
                        vertices_match &= std::bit_cast<std::uint32_t>(output[std::size_t(v)*4+axis]) == expected;
                    ++compared;
                }
            }
        } // Restore the original x87 environment/CW and MXCSR before assertions.
        check(actor && actor->primary.body && actor->primary.body->collision.type == 7 &&
              !actor->secondary.body && resource.source().bytes.empty(),
              "PC24 consumer was not a real owning scaled model creation");
        check(actor->primary.center[0] != 0 && actor->primary.center[1] != 0 &&
              actor->primary.center[2] != 0, "PC24 authored nonsymmetric bounds need nonzero centers");
        check(compared != 0 && uploads_match, "PC24 real uploaded XYZ/normal records");
        check(discriminator, "real PC24 asset has no discriminator against SSE-double product/subtraction");
        std::printf("actor PC24 discriminator: expanded vertex=%u axis=%u x87=%08x double=%08x; "
                    "raw scales5121/5123/5125, T bounds[-1,4], CW=0x007f\n",
                    first_vertex,first_axis,first_expected,first_double);
        check(vertices_match, "owning producer replaced PC24 x87 product/subtraction with SSE-double lowering");
        runtime.retire(*actor);
        check(resource.borrowers() == 0, "PC24 retirement retained resource borrower");
        runtime.resources().retire(resource);
    }
    check(ledger && ledger->mappings == 0 && ledger->mapped_bytes == 0 &&
          ledger->live_heap_allocations == 0 && ledger->live_arena_allocations == 0 &&
          ledger->heap_allocations == ledger->heap_releases &&
          ledger->arena_allocations == ledger->arena_retirements,
          "PC24 owning consumer teardown retained allocations or mappings");
}

int exception_pipe = -1;
volatile std::sig_atomic_t exception_armed = 0;
struct ExceptionReport { int signal, code, armed; };
void first_exception(int signal, siginfo_t* information, void*) {
    const ExceptionReport report{signal, information->si_code, static_cast<int>(exception_armed)};
    const auto count = ::write(exception_pipe, &report, sizeof(report));
    _exit(count == static_cast<ssize_t>(sizeof(report)) ? 0 : 92);
}
void preparation_exception_order(const std::filesystem::path& root) {
    int descriptors[2];
    check(::pipe(descriptors) == 0, "creating exception report pipe");
    const auto child = ::fork();
    if (child == -1) {
        ::close(descriptors[0]);
        ::close(descriptors[1]);
        throw std::runtime_error("forking isolated x87 consumer");
    }
    if (child == 0) {
        ::close(descriptors[0]);
        exception_pipe = descriptors[1];
        struct sigaction action{};
        action.sa_sigaction = first_exception;
        action.sa_flags = SA_SIGINFO;
        if (::sigemptyset(&action.sa_mask) != 0 || ::sigaction(SIGFPE, &action, nullptr) != 0) _exit(93);
        try {
            ActorRuntime runtime(memory_config(), resource_config(root));
            auto& resource = runtime.resources().import_model(model_name);
            runtime.resources().release_acquisition(resource);
            auto info = create_info(0);
            // +/-99999 are initial extrema sentinels, not bounds clamps.
            // A smallest-subnormal source bound can trap during its earlier FSTP32
            // transfer. Use the next NORMAL after FLT_MIN: all bound transfers,
            // unit-scale stores and X extent are exact normal binary32 values.
            // X/2 is tiny AND inexact; Y difference exceeds FLT_MAX. Retained
            // 10086340 spills all XYZ extents before any half-extent, so overflow
            // must precede underflow. An interleaved axis loop reports underflow.
            const float x = std::bit_cast<float>(0x00800001u);
            const float y = std::numeric_limits<float>::max();
            author_type_bounds(resource, {0,-y,0,x,y,0});
            constexpr std::uint16_t control = 0x0367; // Nearest, extended; OE/UE unmasked, DE/PE masked.
            exception_armed = 1;
            asm volatile("fnclex; fldcw %0" : : "m"(control) : "memory");
            runtime.create_model(model_name, std::move(info));
            asm volatile("fwait" : : : "memory");
            _exit(94); // No exception is a regression, not a successful child.
        } catch (...) { _exit(95); }
    }
    ::close(descriptors[1]);
    ExceptionReport report{};
    std::size_t received = 0;
    while (received != sizeof(report)) {
        const auto count = ::read(descriptors[0], reinterpret_cast<char*>(&report)+received,
                                  sizeof(report)-received);
        if (count > 0) received += static_cast<std::size_t>(count);
        else if (count == -1 && errno == EINTR) continue;
        else break;
    }
    ::close(descriptors[0]);
    int status{};
    pid_t waited;
    do { waited = ::waitpid(child, &status, 0); } while (waited == -1 && errno == EINTR);
    check(waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0 &&
          received == sizeof(report), "isolated x87 child failed before reporting its first exception");
    std::printf("actor preparation first SIGFPE: code=%d (%s); Xhi=0x00800001, Y=+/-FLT_MAX, CW=0x0367\n",
                report.code, report.code == FPE_FLTOVF ? "overflow" :
                             report.code == FPE_FLTUND ? "underflow" : "unexpected");
    check(report.signal == SIGFPE && report.armed == 1 && report.code == FPE_FLTOVF,
          "source must spill Y overflow before halving X into underflow");
}
} // namespace

int main(int argc, char** argv) {
    try {
        fallback_pool_and_registration();
        oversized_throwing_handler_retry();
        failed_backend_errno_timing();
        if (argc < 2 || !std::filesystem::is_directory(std::filesystem::path(argv[1])/"Data")) {
            std::fputs("actor memory regressions passed; real-asset runtime subsuite skipped (provide native root/Data)\n", stderr);
            return 77;
        }
        check(argc == 2, "usage: actor_runtime_test NATIVE_ASSET_ROOT");
        owning_routing_and_retirement(argv[1]);
        body_dirty_and_disposal(argv[1]);
        owning_pc24_product(argv[1]);
        fish_mdl4_canonical(argv[1]);
        skeletal_canonical(argv[1], false);
        skeletal_canonical(argv[1], true);
        preparation_exception_order(argv[1]);
        std::puts("actor runtime owning routing, skeletal pose, publication, retirement and x87 order passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "actor_runtime_test: %s\n", error.what());
        return 1;
    }
}
