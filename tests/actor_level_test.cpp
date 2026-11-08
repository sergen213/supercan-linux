// Native LevelInit 10042d80 / 100425c0 on the shipped menu.wmb and orman.wmb, checked
// against an independent decode of the same archive bytes. All gate values below are
// authored installation inputs, not Original defaults.
#include "game/actor_canonical.hpp"
#include "game/actor_level.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <map>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace supercan;
namespace {
constexpr std::array<std::string_view, 16> archive_order{
    "editor_v0", "doku_tg", "doku_mg", "update_v0", "doku_pfg", "doku_pf1",
    "doku_pg", "model_v0", "ses_v0", "harita_v0", "video_p0", "shader_fs",
    "shader_f3", "doku_p1", "doku_t2", "doku_m2"};
void check(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}
std::uint32_t u32(const void* bytes, std::size_t offset) {
    std::uint32_t value;
    std::memcpy(&value, static_cast<const std::uint8_t*>(bytes) + offset, 4);
    return value;
}
std::int32_t s32(const void* bytes, std::size_t offset) { return std::bit_cast<std::int32_t>(u32(bytes, offset)); }
float f32(const void* bytes, std::size_t offset) { return std::bit_cast<float>(u32(bytes, offset)); }
std::string text(const void* bytes, std::size_t offset, std::size_t limit) {
    const auto* first = static_cast<const char*>(bytes) + offset;
    return {first, std::find(first, first + limit, '\0')};
}
std::string upper(std::string value) {
    for (auto& c : value) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return value;
}
std::uint32_t word(const void* pointer) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(pointer)); }
// Independent SSE2 10153b20 model: truncation of the B64 product (all shipped values in range).
std::int32_t q10(float value) {
    const double product = static_cast<double>(value) * 1024.0;
    check(product > -2147483649.0 && product < 2147483648.0, "authored WMB value outside int32 Q10");
    return static_cast<std::int32_t>(std::trunc(product));
}

ActorMemoryConfig memory_config(std::FILE* log) {
    return {.arena_extent = 256u * 1024u * 1024u, .reserved = 0, .used = 0, .overflow_count = 0,
            .shortage_threshold = 0, .capacity_q10 = 4096u * 1024u, .divisor_policy_q10 = 4096, .accounting = 0,
            .heap_mode = ActorHeapMode::direct, .retry_new_handler = false,
            .platform = {.locale_name = "C", .codepage = "UTF-8", .title = "Level test",
                         .overflow_format = "Level test arena overflow: %d\n", .log = log, .window = nullptr,
                         .report_mode = ActorReportMode::console, .status = 0, .edition_q10 = 0,
                         .console_sleep = false}};
}
std::string slurp(std::FILE* file) {
    check(std::fflush(file) == 0 && std::fseek(file, 0, SEEK_SET) == 0, "log rewind");
    std::string result;
    for (int c; (c = std::getc(file)) != EOF;) result.push_back(static_cast<char>(c));
    return result;
}
std::array<ActorDdsFormat, 8> dds_rows{{
    {{0x31545844, 32, 4, 0x31545844, 0, 0, 0, 0, 0}}, {{0x32545844, 32, 4, 0x32545844, 0, 0, 0, 0, 0}},
    {{0x33545844, 32, 4, 0x33545844, 0, 0, 0, 0, 0}}, {{0x34545844, 32, 4, 0x34545844, 0, 0, 0, 0, 0}},
    {{0x35545844, 32, 4, 0x35545844, 0, 0, 0, 0, 0}},
    {{21, 32, 0x41, 0, 32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0xff000000}},
    {{22, 32, 0x40, 0, 32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0}},
    {{20, 32, 0x40, 0, 24, 0x00ff0000, 0x0000ff00, 0x000000ff, 0}}}};
std::array<ActorDdsFormatInfo, 8> dds_info{{
    {0x31545844, 0, 4}, {0x32545844, 0, 8}, {0x33545844, 0, 8}, {0x34545844, 0, 8}, {0x35545844, 0, 8},
    {21, 0, 32}, {22, 0, 32}, {20, 0, 24}}};
ActorDdsFormatInfo dds_fallback_row{0, 0, 32};
// engine_flags = authored DAT_101e130c (bit 2 publishes G+0c bones, so ActorLevel::bind binds E+4ac poses).
ActorResourceConfig resource_config(const std::filesystem::path& root, std::uint32_t engine_flags) {
    return {.root = root, .ordered_archive_stems = {archive_order.begin(), archive_order.end()},
            .cache_configuration = 0, .persistent_prefix = 0, .initial_cache_count = 0,
            .model_flags = 0x20, .engine_flags = engine_flags, .bone_weight_limit_raw = 4096,
            .math_runtime_mode = 1, // authored 105d39a8 word (as previously passed to ActorRuntime)
            .vector_copy = false,
            .dds_formats = dds_rows, .dds_format_info = dds_info, .dds_fallback = &dds_fallback_row};
}

// Compiled-application symbol table (decoded overlay), in function-pointer-slot order.
struct Symbols {
    std::vector<std::string> names;
    std::vector<ActorActionSymbol> rows;
};
Symbols compiled_symbols(const std::filesystem::path& root) {
    const auto path = root / ".." / "ghidra" / "exports" / "supercan-overlay.bin" / "compiled-functions.json";
    std::ifstream file(path);
    check(file.good(), "compiled-functions.json beside the native asset root");
    std::stringstream buffer;
    buffer << file.rdbuf();
    const std::string json = buffer.str();
    const std::regex row(R"re("name":"([^"]*)","decoded_image_offset":"([0-9a-fA-F]+)"[^}]*"function_pointer_slot":"([0-9a-fA-F]+)")re");
    std::map<std::uint32_t, std::pair<std::string, std::uint32_t>> ordered;
    for (auto it = std::sregex_iterator(json.begin(), json.end(), row); it != std::sregex_iterator(); ++it)
        ordered[static_cast<std::uint32_t>(std::stoul((*it)[3], nullptr, 16))] =
            {(*it)[1], static_cast<std::uint32_t>(std::stoul((*it)[2], nullptr, 16))};
    check(!ordered.empty(), "compiled symbol rows");
    Symbols symbols;
    symbols.names.reserve(ordered.size());
    for (auto& [slot, entry] : ordered) symbols.names.push_back(entry.first);
    std::size_t index = 0;
    for (auto& [slot, entry] : ordered) symbols.rows.push_back({symbols.names[index++], entry.second});
    return symbols;
}

struct Gates {
    std::int32_t physics;     // *1020bfc0
    std::int32_t action_gate; // *1020bf30
    std::uint32_t engine_flags{};
};

// Independent 10044bd0 model for finite inputs, written from the machine listing
// canonical-static-decode/level_spatial_entity_bounds_10044bd0.objdump.txt and the
// 10044210 seeds in bounds_seed_xrefs.txt (not from the native port).
std::array<std::uint32_t, 6> expected_entity_bounds(const std::byte* e) {
    const auto* t = actor_word_pointer(u32(e, 0x260));
    const std::uint32_t flags = u32(t, 0);
    std::array<float, 3> mn{}, mx{};
    for (std::size_t k = 0; k < 3; ++k) mn[k] = f32(t, 0x5c + 4 * k), mx[k] = f32(t, 0x68 + 4 * k);
    if (!(flags & 0x10)) {
        if (flags & 0xa0) {
            mn.fill(std::bit_cast<float>(0x72177617u));
            mx.fill(std::bit_cast<float>(0xf2177617u));
            for (const auto* node = t; node; node = actor_word_pointer(u32(node, 0x54))) {
                check(!(u32(node, 0) & 8), "skeletal T chain holds a baked world-space node");
                for (std::size_t k = 0; k < 3; ++k)
                    mn[k] = std::min(mn[k], f32(node, 0x5c + 4 * k)), mx[k] = std::max(mx[k], f32(node, 0x68 + 4 * k));
            }
        }
        for (std::size_t k = 0; k < 3; ++k) {
            const auto scale = static_cast<float>(s32(e, 0x28 + 4 * k) / 1024.0);
            mn[k] *= scale, mx[k] *= scale;
        }
    }
    if (const std::int32_t factor = s32(e, 0x274)) {
        const auto f = static_cast<float>(factor / 1024.0);
        for (std::size_t k = 0; k < 3; ++k) mn[k] *= f, mx[k] *= f;
    } else if (!(flags & 0x80)) {
        // 10044cee..10044dfa compare order and tie picks (matters only for signed zeros).
        const float m1 = mn[1] <= mn[0] ? mn[1] : mn[0], big1 = mx[1] < mx[0] ? mx[0] : mx[1];
        const float low = mn[2] > m1 ? m1 : mn[2], high = mx[2] < big1 ? big1 : mx[2];
        mn.fill(-high <= low ? -high : low);
        mx.fill(-low > high ? -low : high);
    }
    return {std::bit_cast<std::uint32_t>(mn[0]), std::bit_cast<std::uint32_t>(mn[1]), std::bit_cast<std::uint32_t>(mn[2]),
            std::bit_cast<std::uint32_t>(mx[0]), std::bit_cast<std::uint32_t>(mx[1]), std::bit_cast<std::uint32_t>(mx[2])};
}

// Raw WMB objects of type 3/7 in object order (independent of the converter).
std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> raw_entities(const std::vector<std::uint8_t>& file) {
    const auto list = u32(file.data(), 4 + 15 * 8);
    const auto count = s32(file.data(), list);
    std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> result;
    for (std::int32_t i = 0; i < count; ++i) {
        const auto* object = file.data() + list + u32(file.data(), list + 4 + i * 4);
        const auto type = u32(object, 0);
        if (type == 7) result.emplace_back(type, std::vector<std::uint8_t>(object, object + 372));
        else if (type == 3) result.emplace_back(type, std::vector<std::uint8_t>(object, object + 136));
    }
    return result;
}

void level(const std::filesystem::path& root, const Symbols& symbols, const std::string& name, Gates gates,
           std::int32_t expected_entities) {
    const Resources raw_files(root, archive_order);
    const auto bytes = raw_files.get(name).bytes;
    const auto raw = raw_entities(bytes);
    check(static_cast<std::int32_t>(raw.size()) == expected_entities, name + ": independent entity count");

    std::shared_ptr<const ActorMemoryLedger> ledger;
    // Engine cells (authored).
    const std::int32_t path_capacity = 1024, compatibility = 0x1c00;
    const std::uint32_t verbosity = 0, materials = 0;
    std::array<std::int32_t, 3> sun{}, sun_color{}, ambient{};
    std::array<std::array<std::int32_t, 3>, 4> fog{};
    std::array<std::array<std::int32_t, 3>, 4> hull{{{1024, -2048, 3072}, {-512, 4096 * 1024, 4096}, {7, 8, 9}, {-7, -8, -9}}};
    std::array<std::uint8_t, 768> palette{};
    std::uint32_t texture_option = 0;
    // Authored TGA decoder cells: *102254a8 alpha depth (Q10) and *1020be24 (Q10, 16-bit convert gate <=0x4000).
    const std::int32_t alpha_depth = 0x8000, tga_convert = 0x8000;
    bool action_boundary = false;
    // Authored 100788c0(5) clock: 1.0, 2.0, ... per read.
    std::uint32_t clock_calls = 0;
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> log(std::tmpfile(), &std::fclose);
    check(log != nullptr, "temporary acklog");
    {
        ActorRuntime runtime(memory_config(log.get()), resource_config(root, gates.engine_flags));
        ledger = runtime.memory().ledger();
        auto* default_record = static_cast<std::byte*>(runtime.memory().heap_allocate(0x80));
        std::memset(default_record, 0, 0x80);
        const ScreenNumericRuntime numeric{.crt_sse2 = true, .conversion_sse2 = true, .crt_handler_bypass = true};
        ActorLevelInput input{
            .g1022af98 = 2, .g1022afe8 = 0, .v1020bfc0 = gates.physics, .v1020befc = 0,
            .v1020bf30 = gates.action_gate, .v1020becc = 0, .v1020bdf4 = 0, .v1020beac = 0,
            .v1020be88 = 0, .v1020bf2c = 0, .v1020be48 = {1024, 1024, 1024}, .g101f4e0c = 128.f,
            .g1022dbc0 = 0, .g1022dc04 = 0, .g1022dc00 = 0, .g1022da14 = 0, .g105bc958 = 0,
            .g1020c520 = 0, .g1020c524 = 0, .g1020c528 = 0, .g1020c530 = 0, .g1020c534 = 0, .g1020c53c = 0,
            .v10228198 = {0, 0}, .g10211178 = 0, .g10228564 = 0, .g1022c840 = 0.0, .g10200a54 = 0,
            .g101e130c = 0, .g1022c860 = 0, .holdrand = 1, .compiled_actions = symbols.rows,
            .sprite = {.initial_flags = 0, .texture_option = &texture_option, .retain_acquisition = false,
                       .alpha_depth = &alpha_depth, .v1020be24 = &tga_convert},
            .g1022be28 = default_record, .numeric = numeric,
            .elapsed_clock = [&clock_calls] { return static_cast<double>(++clock_calls); }};
        ActorLevelSpatialInput spatial{
            .video_threshold = compatibility, .lod_flags = 0, .lod_reference_raw = 0,
            .lod_far_raw = 4096 * 1024, .lod_near_raw = 1024 * 1024, .cell_size_raw = 64 * 1024,
            .conversion_sse2 = true, .crt_sse2 = true, .crt_handler_bypass = true};
        ActorLevelEnvironmentInput environment{
            .v1020bec4 = {}, .v1020bec0 = {}, .v1020bebc = 0, .g1022dc70 = {0.f, 0.f, 0.f},
            .v1020bde8 = 0, .v1020bd9c = {}};
        ActorWorldEngine engine{
            .g1022be00 = 0, .g1022be04 = 0, .g1022be0c = 0, .g1022be18 = 0, .g1022be1c = 0,
            .g1022be20 = 0, .g1022bdf0 = 0, .g1022bdf8 = 0, .g1022bdf4 = 0, .g1022bdfc = 0,
            .v1020bee4 = &path_capacity, .v1020bec4 = sun.data(), .v1020bec0 = sun_color.data(),
            .v1020bd9c = ambient.data(), .v1020bbc8 = &compatibility, .v1020bc08 = &verbosity,
            .v1020bde0 = &materials, .g105bca6c = {},
            .fog_vectors = {fog[0].data(), fog[1].data(), fog[2].data(), fog[3].data()},
            .hull_vectors = {hull[0].data(), hull[1].data(), hull[2].data(), hull[3].data()},
            .palette = &palette, .g1020c65c = 0, .g10200a84 = 0, .g10228fbc = 0, .g1022afb8 = 1,
            .default_scale = {1.f, 1.f, 1.f}, .conversion_sse2 = true};
        {
            ActorLevel level(runtime, input, spatial, environment, engine, 1);
            bool ready = false;
            std::string failure;
            try { ready = level.init(name); }
            catch (const std::exception& error) { failure = error.what(); }
            const auto logged = slurp(log.get());
            check(logged.starts_with("\nLevelInit at 1.000\n"), name + ": LevelInit log line: " + logged);
            const bool completed = failure.empty() && ready;
            check(clock_calls == (completed ? 5u : 4u), name + ": 100788c0(5) read count; failure: " + failure);
            check(completed == logged.ends_with("...ok\nLevelReady at 5.000"), name + ": LevelReady log line: " + logged);

            if (gates.action_gate >= 0) {
                // Action boundary: the first entity whose action resolves in the compiled
                // table stops creation with an explicit native error naming its overlay offset.
                std::int32_t stop = -1;
                std::string expected;
                for (std::int32_t i = 0; i < expected_entities && stop < 0; ++i) {
                    const auto& [type, object] = raw[static_cast<std::size_t>(i)];
                    const bool long_old_name = type == 3 && object[0x48] != 0;
                    if (long_old_name) continue;
                    const auto action = text(object.data(), type == 3 ? 0x49 : 0x6a, 0x13);
                    if (action.empty() || upper(action) == "NULL") continue;
                    for (const auto& row : symbols.rows)
                        if (row.name == action) {
                            char overlay[16];
                            std::snprintf(overlay, sizeof overlay, "%08x", row.overlay_offset);
                            expected = "overlay action " + action + " at " + overlay;
                            stop = i;
                            break;
                        }
                }
                check(stop >= 0, name + ": some authored action resolves in the compiled table");
                check(failure.find(expected) != std::string::npos, name + ": action boundary error: " + failure);
                check(static_cast<std::int32_t>(level.entities.size()) == stop + 1, name + ": creation stops at the action start");
                action_boundary = true;
            } else {
                check(failure.empty() && ready, name + ": LevelInit failed: " + failure);
                const auto* identity = level.resource->identity();
                const auto* d = level.descriptor;
                check(d == actor_word_pointer(actor_record_word(identity, 0x78)), name + ": 1022c880 = resource+78");
                check(s32(d, 8) == expected_entities, name + ": descriptor+8");
                check(static_cast<std::int32_t>(level.entities.size()) == expected_entities, name + ": one ENTITY per record");
                check(u32(level.root, 0) == 0x50fffffu && u32(level.root, 0x260) == word(identity) &&
                      u32(level.root, 0xc) == word(identity) + 0x10, name + ": level root publication");
                check(level.g1022c868 == 1 && level.g1022c86c == 0, name + ": completion flags");
                if (gates.physics) check(level.collection.input_context == identity && level.collection.level_context == d &&
                                         level.collection.published.empty(), name + ": 10092b70 zero-record collection");
                else check(!level.collection.input_context && !level.collection.level_context, name + ": collection skipped");
                const auto* storage = actor_word_pointer(u32(d, 0xc));
                auto& pool = runtime.memory().state().pool;
                for (std::int32_t i = 0; i < expected_entities; ++i) {
                    const std::string at = name + " entity " + std::to_string(i) + ": ";
                    const auto& s = level.entities[static_cast<std::size_t>(i)];
                    const auto* record = storage + static_cast<std::size_t>(i) * 0x174;
                    const auto* e = s.entity;
                    const auto& [type, object] = raw[static_cast<std::size_t>(i)];
                    check(s.record == record && s.ordinal == i, at + "compact ordinal order");
                    check(u32(record, 0) == word(e) && s32(e, 0x90) == i && u32(e, 8) == word(record) + 0x28, at + "record/entity links");
                    const auto flags = u32(record, 0xdc);
                    if (type == 7) check(std::memcmp(record + 4, object.data() + 4, 0xe4) == 0, at + "record matches WMB bytes");
                    if (!(flags & 0x2000000u))
                        check((u32(e, 0) & 0xfff00000u) == 0x4000000u && pool.identity_map[u32(e, 0) & 0xfffffu] == word(e),
                              at + "registered identity");
                    else check((u32(e, 0) & 0xfff00000u) == 0x5000000u, at + "unregistered identity");
                    // Resource identity.
                    const auto file = text(record, 0x49, 33);
                    const void* expected_type = s.model ? s.model->identity() : s.sprite ? s.sprite->identity() : nullptr;
                    check(expected_type && u32(e, 0x260) == word(expected_type) && u32(e, 0xc) == word(expected_type) + 0x10 &&
                          upper(text(expected_type, 0x10, 32)) == upper(file), at + "resource identity " + file);
                    // Transform and skills against the record floats.
                    const auto* type_record = static_cast<const std::uint8_t*>(expected_type);
                    std::array<std::int32_t, 3> scale{};
                    for (std::size_t k = 0; k < 3; ++k) {
                        scale[k] = q10(f32(record, 0x1c + k * 4));
                        if (scale[k] == 0) scale[k] = 0x400;
                        if (scale[k] != 0x400 && scale[k] < 5) scale[k] = 5;
                        check(s32(e, 0x28 + k * 4) == scale[k], at + "scale");
                    }
                    check(s32(e, 0x10) == q10(f32(record, 4)) && s32(e, 0x14) == q10(f32(record, 8)), at + "position xy");
                    std::int32_t z = q10(f32(record, 0xc));
                    if (flags & 0x10000000u) {
                        const long double floor = static_cast<long double>(z) -
                            static_cast<long double>(f32(type_record, 0x64)) * static_cast<long double>(scale[2]);
                        z = static_cast<std::int32_t>(std::trunc(static_cast<double>(floor)));
                    }
                    check(s32(e, 0x18) == z, at + "position z");
                    check(s32(e, 0x1c) == q10(f32(record, 0x10)) % 0x5a000 && s32(e, 0x20) == q10(f32(record, 0x14)) &&
                          s32(e, 0x24) == q10(f32(record, 0x18)), at + "angles");
                    for (std::size_t k = 0; k < 20; ++k)
                        check(s32(e, 0x94 + k * 4) == q10(f32(record, 0x8c + k * 4)), at + "skill " + std::to_string(k));
                    check(s32(e, 0x44) == q10(f32(record, 0xe0)) && s32(e, 0x4c) == q10(f32(record, 0xe4)) &&
                          s32(e, 0x48) == ((u32(e, 0x34) & 0x400u) ? 0 : q10(f32(record, 0xe4))), at + "ambient/albedo");
                    check((u32(e, 0x34) & (flags & 0xcdffffffu)) == (flags & 0xcdffffffu), at + "record flags");
                    check((u32(e, 0x64) & 0x10009020u) == 0x10009020u, at + "entity state bits");
                    if (record[0x6a] != std::byte{0}) check(u32(e, 0x60) & 1u, at + "action branch marked");
                    else check(u32(e, 0x64) & 0x1000000u, at + "no-action branch");
                    // Containers (1003edd0 then 10084450).
                    // 100425c0:176-178: 1003edd0() && (E+34 & 0x200) == 0, then 10084450.
                    // With physics on, 10084450 never sets 0x200, so the final bit is the pre-call bit.
                    const bool collidable = (u32(type_record, 0) & 0xe0u) && !(u32(e, 0x34) & 0x8000000u);
                    if (collidable && gates.physics && !(u32(e, 0x34) & 0x200u)) {
                        check(s.container != nullptr, at + "collision container missing");
                        check(u32(e, 0x278) == word(s.container), at + "E+278 container publication");
                        check(s.container->source_slot == e, at + "container source slot");
                        check(s.container->selected().body != nullptr, at + "container selected Body");
                        check(s.container->selected().body->owner == s.container, at + "container Body owner");
                    } else if (collidable && !gates.physics) {
                        check(!s.container && (u32(e, 0x34) & 0x200u) && u32(e, 0x278) == 0, at + "physics-off container flag");
                    } else {
                        check(!s.container && u32(e, 0x278) == 0, at + "skipped container");
                    }
                }
                // One-based compact parent links.
                std::int32_t links = 0;
                for (std::int32_t i = 0; i < expected_entities; ++i) {
                    const auto* record = storage + static_cast<std::size_t>(i) * 0x174;
                    const auto parent = s32(record, 0xec);
                    const auto* e = level.entities[static_cast<std::size_t>(i)].entity;
                    if (parent > 0) {
                        check(u32(e, 0x268) == u32(storage + static_cast<std::size_t>(parent - 1) * 0x174, 0),
                              name + ": parent link " + std::to_string(i));
                        ++links;
                    } else {
                        check(u32(e, 0x268) == 0, name + ": unparented entity " + std::to_string(i));
                    }
                }
                if (gates.engine_flags & 2u) {
                    // Skinned lock 1005d000 -> 10044bd0 on a real boned level entity (E+260 set).
                    // An entity whose G was already locked qualifies only as that lock's container owner.
                    const ActorLevelEntity* skeletal = nullptr;
                    for (const auto& s : level.entities)
                        if (s.model && u32(s.entity, 0x4ac) && (u32(s.model->geometry(), 8) & 0xffffu) &&
                            (u32(s.model->geometry(), 0x58) == 0 || s.container)) {
                            skeletal = &s;
                            break;
                        }
                    check(skeletal != nullptr, name + ": boned level entity with an E+4ac pose");
                    auto* e = skeletal->entity;
                    const auto* geometry = skeletal->model->geometry();
                    check(u32(e, 0x260) == word(skeletal->model->identity()) && u32(e, 0x228) == 0,
                          name + ": skeletal E+260 identity and CPU E+228 branch");
                    const bool init_locked = u32(geometry, 0x58) != 0; // container producer mode 3 in LevelInit
                    if (!init_locked) {
                        const std::uint32_t poison = 0x7fc0deadu;
                        for (std::size_t k = 0; k < 6; ++k) std::memcpy(e + 0x490 + 4 * k, &poison, 4);
                        const std::uint32_t state = u32(e, 0x64) & ~0x800u;
                        std::memcpy(e + 0x64, &state, 4);
                        runtime.resources().lock_model(*skeletal->model, e);
                        check(u32(geometry, 0x58) != 0, name + ": skeletal lock published G+58");
                    }
                    const auto expected = expected_entity_bounds(e);
                    for (std::size_t k = 0; k < 6; ++k)
                        check(u32(e, 0x490 + 4 * k) == expected[k],
                              name + ": skeletal lock 10044bd0 bounds word " + std::to_string(k));
                    check(u32(e, 0x64) & 0x800u, name + ": 10044bd0 E+64 0x800");
                    std::cout << name << ": skeletal entity " << skeletal->ordinal << " lock bounds ("
                              << (init_locked ? "LevelInit container" : "explicit") << " lock)\n";
                }
                std::cout << name << ": " << expected_entities << " entities, " << links << " parent links, physics "
                          << gates.physics << '\n';
            }
        }
        runtime.memory().heap_release(default_record);
    }
    check(ledger->live_arena_allocations == 0 && ledger->live_heap_allocations == 0 && ledger->mappings == 0,
          name + ": full retirement returns the ledger to zero");
    if (action_boundary) std::cout << name << ": action start boundary verified\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2 || !std::filesystem::is_directory(std::filesystem::path(argv[1]) / "Data")) {
            std::fputs("actor_level_test: no native asset root supplied; skipped\n", stderr);
            return 77;
        }
        const std::filesystem::path root(argv[1]);
        const auto symbols = compiled_symbols(root);
        level(root, symbols, "menu.wmb", {.physics = 1, .action_gate = -1}, 111);
        level(root, symbols, "orman.wmb", {.physics = 0, .action_gate = -1}, 1625);
        level(root, symbols, "menu.wmb", {.physics = 0, .action_gate = 0}, 111);
        // Bones published (DAT_101e130c bit 2): skinned level-entity locks refresh E+490/E+49c.
        level(root, symbols, "menu.wmb", {.physics = 1, .action_gate = -1, .engine_flags = 2}, 111);
        level(root, symbols, "menu.wmb", {.physics = 0, .action_gate = -1, .engine_flags = 2}, 111);
        std::puts("actor level init, entity creation, containers, links and retirement passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "actor_level_test: %s\n", error.what());
        return 1;
    }
}
