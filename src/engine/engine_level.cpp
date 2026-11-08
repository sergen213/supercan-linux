#include "engine/engine.hpp"

#include <bit>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace supercan::engine {
namespace {
std::uint32_t pointer_word(const void* pointer) {
    const auto value = reinterpret_cast<std::uintptr_t>(pointer);
    if (value > std::numeric_limits<std::uint32_t>::max())
        throw std::runtime_error("10042d80: native level object escaped the 32-bit pointer-word domain");
    return static_cast<std::uint32_t>(value);
}
EngineVar& variable_at(VarTable& vars, std::uint32_t address) {
    for (std::size_t i = 0; i < vars.size(); ++i) {
        if (vars.at(i).slot_cell == address || (i < 295 && 0x1020bbc0u + i * 4 == address)) return vars.at(i);
    }
    throw std::runtime_error("10042d80: missing engine variable cell");
}
} // namespace

bool Engine::initialize_level(std::string_view filename) {
    if (!actor_runtime_) {
        level_dds_rows = {{{{0x31545844, 32, 4, 0x31545844, 0, 0, 0, 0, 0}},
                           {{0x32545844, 32, 4, 0x32545844, 0, 0, 0, 0, 0}},
                           {{0x33545844, 32, 4, 0x33545844, 0, 0, 0, 0, 0}},
                           {{0x34545844, 32, 4, 0x34545844, 0, 0, 0, 0, 0}},
                           {{0x35545844, 32, 4, 0x35545844, 0, 0, 0, 0, 0}},
                           {{21, 32, 0x41, 0, 32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0xff000000}},
                           {{22, 32, 0x40, 0, 32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0}},
                           {{20, 32, 0x40, 0, 24, 0x00ff0000, 0x0000ff00, 0x000000ff, 0}}}};
        level_dds_info = {{{0x31545844, 0, 4}, {0x32545844, 0, 8}, {0x33545844, 0, 8}, {0x34545844, 0, 8},
                           {0x35545844, 0, 8}, {21, 0, 32}, {22, 0, 32}, {20, 0, 24}}};
        const auto nexus = static_cast<std::uint32_t>(core_.options.nexus_mb);
        ActorMemoryConfig memory{
            .arena_extent = nexus << 20, .reserved = 0, .used = 0, .overflow_count = 0,
            .shortage_threshold = 0, .capacity_q10 = nexus * 0x6400u, .divisor_policy_q10 = 0x1000,
            .accounting = 0, .heap_mode = ActorHeapMode::direct, .retry_new_handler = false,
            .platform = {.locale_name = "C", .codepage = "UTF-8", .title = core_.title,
                         .overflow_format = "Engine arena overflow: %d\n", .log = core_.log,
                         .window = platform_.window(), .report_mode = ActorReportMode::console,
                         .status = core_.window_flags, .edition_q10 = static_cast<std::uint32_t>(state_.vars["edition"].x()),
                         .console_sleep = false}};
        ActorResourceConfig resources{
            .root = core_.work_dir, .ordered_archive_stems = {}, .cache_configuration = 0,
            .persistent_prefix = 0, .initial_cache_count = 0, .model_flags = 0x20,
            .engine_flags = core_.runtime_caps(), .bone_weight_limit_raw = static_cast<std::int32_t>(variable_at(state_.vars, 0x1020be90).x()),
            .math_runtime_mode = 1, .vector_copy = false,
            .dds_formats = level_dds_rows, .dds_format_info = level_dds_info, .dds_fallback = &level_dds_fallback};
        actor_runtime_ = std::make_unique<ActorRuntime>(memory, resources, resources_.resources);
        level_default_record = static_cast<std::byte*>(actor_runtime_->memory().heap_allocate(0x80));
        if (!level_default_record) throw std::bad_alloc();
        std::memset(level_default_record, 0, 0x80);

        auto& allocator = actor_runtime_->memory();
        const auto clone_name = [&](const std::string& name) {
            auto* storage = allocator.heap_allocate(static_cast<std::uint32_t>(name.size() + 1));
            if (!storage) throw std::bad_alloc();
            std::memcpy(storage, name.c_str(), name.size() + 1);
            return pointer_word(storage);
        };
        for (auto* node = state_.material_list.head; node; node = node->next) {
            auto& source = static_cast<Material&>(*node);
            auto* target = static_cast<std::byte*>(allocator.object_allocate(0x2c4, 0x2c4));
            if (!target) throw std::bad_alloc();
            std::memcpy(target, source.data.data(), 0x2c4);
            const std::uint32_t id = source.id, next = level_material_head, name = clone_name(source.name);
            std::memcpy(target, &id, 4); std::memcpy(target + 4, &next, 4); std::memcpy(target + 8, &name, 4);
            level_material_head = pointer_word(target);
            level_materials_[source.name] = level_material_head;
        }
        for (auto* node = state_.view_list.head; node; node = node->next) {
            auto& source = static_cast<ViewObject&>(*node);
            auto* target = static_cast<std::byte*>(allocator.object_allocate(0xf8, 0xf8));
            if (!target) throw std::bad_alloc();
            std::memcpy(target, source.data.data(), 0xf8);
            const std::uint32_t id = source.id, next = level_view_head, name = clone_name(source.name);
            std::memcpy(target, &id, 4); std::memcpy(target + 4, &next, 4); std::memcpy(target + 8, &name, 4);
            level_view_head = pointer_word(target);
        }
        level_actions_.clear();
        level_actions_.reserve(registry_.size());
        for (std::size_t i = 0; i < registry_.size(); ++i)
            level_actions_.push_back({registry_.at(i).name, registry_.at(i).code_offset});
    }
    if (actor_level_) throw std::runtime_error("10042d80: previous native level retirement is not ported");
    auto& v = state_.vars;
    const auto a = [&](std::uint32_t address) -> EngineVar& { return variable_at(v, address); };
    const auto ptr = [&](std::uint32_t address) { return a(address).value.data(); };
    const auto uptr = [&](std::uint32_t address) {
        return reinterpret_cast<const std::uint32_t*>(a(address).value.data());
    };
    const auto event_offset = [&](std::uint32_t address) {
        const auto found = state_.events.find(address);
        return found == state_.events.end() || !found->second ? 0u : registry_.at(found->second - 1).code_offset;
    };
    const auto material = [&](std::string_view name) {
        const auto found = level_materials_.find(std::string(name));
        return found == level_materials_.end() ? 0u : found->second;
    };
    std::uint32_t texture_option = 0, alpha_depth = static_cast<std::uint32_t>(a(0x102254a8).x());
    ActorLevelInput input{
        .g1022af98 = core_.app_flags, .g1022afe8 = static_cast<std::int32_t>(core_.options.network),
        .v1020bfc0 = a(0x1020bfc0).x(), .v1020befc = a(0x1020befc).x(),
        .v1020bf30 = a(0x1020bf30).x(), .v1020becc = static_cast<std::uint32_t>(a(0x1020becc).x()),
        .v1020bdf4 = a(0x1020bdf4).x(), .v1020beac = a(0x1020beac).x(),
        .v1020be88 = a(0x1020be88).x(), .v1020bf2c = a(0x1020bf2c).x(),
        .v1020be48 = {a(0x1020be48).value[0], a(0x1020be48).value[1], a(0x1020be48).value[2]},
        .g101f4e0c = std::bit_cast<float>(image_.u32(0x101f4e0c)),
        .g1022dbc0 = 0, .g1022dc04 = 0, .g1022dc00 = 0, .g1022da14 = 0,
        .g105bc958 = core_.options.render_flags,
        .g1020c520 = material("mtl_model"), .g1020c524 = material("mtl_terrain"),
        .g1020c528 = material("mtl_sprite"), .g1020c530 = material("mtl_metal"),
        .g1020c534 = material("mtl_sky"), .g1020c53c = material("mtl_unlit"),
        .v10228198 = {0, 0}, .g10211178 = level_material_head, .g10228564 = level_view_head,
        .g1022c840 = state_.world_time_scale, .g10200a54 = event_offset(0x10200a54),
        .g101e130c = core_.runtime_caps(), .g1022c860 = state_.cells.get(0x1022c860), .holdrand = 1,
        .compiled_actions = level_actions_,
        .sprite = {.initial_flags = 0, .texture_option = &texture_option, .retain_acquisition = false,
                   .alpha_depth = reinterpret_cast<std::int32_t*>(&alpha_depth), .v1020be24 = ptr(0x1020be24)},
        .g1022be28 = level_default_record,
        .numeric = {.crt_sse2 = true, .conversion_sse2 = true, .crt_handler_bypass = true},
        .elapsed_clock = [this] { return clock5(); }};
    ActorLevelSpatialInput spatial{
        .video_threshold = a(0x1020bbc8).x(), .lod_flags = static_cast<std::uint32_t>(input.v1020bfc0),
        .lod_reference_raw = a(0x10225570).value[1], .lod_far_raw = a(0x1020bfb0).x(),
        .lod_near_raw = a(0x1020bfb8).x(), .cell_size_raw = a(0x1020be54).x(),
        .conversion_sse2 = true, .crt_sse2 = true, .crt_handler_bypass = true};
    ActorLevelEnvironmentInput environment{
        .v1020bec4 = {a(0x1020bec4).value[0], a(0x1020bec4).value[1], a(0x1020bec4).value[2]},
        .v1020bec0 = {a(0x1020bec0).value[0], a(0x1020bec0).value[1], a(0x1020bec0).value[2]},
        .v1020bebc = a(0x1020bebc).x(), .g1022dc70 = {0.f, 0.f, 0.f}, .v1020bde8 = a(0x1020bde8).x(),
        .v1020bd9c = {a(0x1020bd9c).value[0], a(0x1020bd9c).value[1], a(0x1020bd9c).value[2]}};
    ActorWorldEngine world{
        .g1022be00 = 0, .g1022be04 = 0, .g1022be0c = 0, .g1022be18 = 0, .g1022be1c = 0,
        .g1022be20 = 0, .g1022bdf0 = 0, .g1022bdf8 = 0, .g1022bdf4 = 0, .g1022bdfc = 0,
        .v1020bee4 = ptr(0x1020bee4), .v1020bec4 = ptr(0x1020bec4), .v1020bec0 = ptr(0x1020bec0),
        .v1020bd9c = ptr(0x1020bd9c), .v1020bbc8 = ptr(0x1020bbc8), .v1020bc08 = uptr(0x1020bc08),
        .v1020bde0 = uptr(0x1020bde0), .g105bca6c = {},
        .fog_vectors = {ptr(0x10225b20), ptr(0x1022556c), ptr(0x102256e8), ptr(0x10225a78)},
        .hull_vectors = {ptr(0x10225b30), ptr(0x10225570), ptr(0x10225b2c), ptr(0x10225a2c)},
        .palette = &state_.palette, .g1020c65c = state_.device_created ? 1u : 0u,
        .g10200a84 = event_offset(0x10200a84), .g10228fbc = state_.device_created ? 1u : 0u,
        .g1022afb8 = core_.options.video, .default_scale = {1.f, 1.f, 1.f}, .conversion_sse2 = true};
    auto level = std::make_unique<ActorLevel>(*actor_runtime_, std::move(input), spatial, environment, world, 1);
    const bool ready = level->init(filename);
    actor_level_ = std::move(level);
    return ready;
}
} // namespace supercan::engine
