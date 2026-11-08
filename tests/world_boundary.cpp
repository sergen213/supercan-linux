// Native WMB level resource (1006f750(name,4) -> 1006ef30) on the shipped worlds, checked
// against an independent decode of the same archive bytes.
#include "game/actor_resource.hpp"
#include "game/actor_canonical.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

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
float f32(const void* bytes, std::size_t offset) { return std::bit_cast<float>(u32(bytes, offset)); }
std::string text(const void* bytes, std::size_t offset, std::size_t limit) {
    const auto* first = static_cast<const char*>(bytes) + offset;
    return {first, std::find(first, first + limit, '\0')};
}
std::string slurp(std::FILE* file, long from) {
    std::string result;
    if (std::fseek(file, from, SEEK_SET) != 0) throw std::runtime_error("log seek");
    for (int c; (c = std::fgetc(file)) != EOF;) result.push_back(static_cast<char>(c));
    return result;
}
// Independent 1006e4a0 OLD_ENTITY conversion from the raw 136-byte record.
std::array<std::uint8_t, 0x174> old_entity(const std::uint8_t* raw, std::uint32_t ordinal, const std::array<float, 3>& fallback) {
    std::array<std::uint8_t, 0x174> out{};
    std::memcpy(out.data(), &ordinal, 4);
    std::memcpy(out.data() + 4, raw + 4, 0x24);
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float scale = f32(out.data(), 0x1c + axis * 4);
        if (scale < 0.f || scale > 256.f) std::memcpy(out.data() + 0x1c, fallback.data(), 12);
    }
    std::memcpy(out.data() + 0x28, raw + 0x28, 0x14);
    if (raw[0x48] == 0) {
        std::memcpy(out.data() + 0x49, raw + 0x3c, 13);
        std::memcpy(out.data() + 0x6a, raw + 0x49, 0x14);
    } else {
        const auto name = text(raw, 0x3c, 32);
        std::memcpy(out.data() + 0x49, name.data(), name.size());
    }
    std::memcpy(out.data() + 0x8c, raw + 0x60, 0x20);
    std::memcpy(out.data() + 0xdc, raw + 0x80, 8);
    const float albedo = 50.f;
    std::memcpy(out.data() + 0xe4, &albedo, 4);
    return out;
}

struct Expected {
    const char* world;
    std::int32_t entities;
    const char* first_name;
    std::array<float, 3> position, angles, scale;
};

void originals(const std::filesystem::path& root) {
    std::FILE* log = std::tmpfile();
    check(log != nullptr, "temporary log");
    ActorMemory memory({
        .arena_extent = 64u * 1024u * 1024u, .reserved = 0, .used = 0, .overflow_count = 0,
        .shortage_threshold = 0, .capacity_q10 = 8u * 1024u, .divisor_policy_q10 = 4096, .accounting = 0,
        .heap_mode = ActorHeapMode::direct, .retry_new_handler = false,
        .platform = {.locale_name = "C", .codepage = "UTF-8", .title = "World test",
            .overflow_format = "World test arena overflow: %d\n", .log = log, .window = nullptr,
            .report_mode = ActorReportMode::console, .status = 0, .edition_q10 = 0, .console_sleep = false}});
    const auto ledger = memory.ledger();
    const Resources raw_files(root, archive_order); // independent byte source
    // Authored engine cells (installation inputs, not Original defaults).
    const std::int32_t path_capacity = 1024, compatibility = 0x1c00;
    const std::uint32_t verbosity = 0, materials = 0;
    std::array<std::int32_t, 3> sun{}, sun_color{}, ambient{};
    std::array<std::array<std::int32_t, 3>, 4> fog{};
    std::array<std::array<std::int32_t, 3>, 4> hull{{{1024, -2048, 3072}, {-512, 0, 4096}, {7, 8, 9}, {-7, -8, -9}}};
    std::array<std::uint8_t, 768> palette{};
    ActorWorldEngine engine{
        .g1022be00 = 9, .g1022be04 = 9, .g1022be0c = 9, .g1022be18 = 9, .g1022be1c = 9,
        .g1022be20 = 0, .g1022bdf0 = 0, .g1022bdf8 = 0, .g1022bdf4 = 0, .g1022bdfc = 0,
        .v1020bee4 = &path_capacity, .v1020bec4 = sun.data(), .v1020bec0 = sun_color.data(),
        .v1020bd9c = ambient.data(), .v1020bbc8 = &compatibility, .v1020bc08 = &verbosity,
        .v1020bde0 = &materials, .g105bca6c = {},
        .fog_vectors = {fog[0].data(), fog[1].data(), fog[2].data(), fog[3].data()},
        .hull_vectors = {hull[0].data(), hull[1].data(), hull[2].data(), hull[3].data()},
        .palette = &palette, .g1020c65c = 0, .g10200a84 = 0, .g10228fbc = 0, .g1022afb8 = 1,
        .default_scale = {1.f, 1.f, 1.f}, .conversion_sse2 = true};
    const Expected expected[] = {
        {"menu", 111, "koc_mdl_136121", {-2800.f, -1600.f, 82.38999938964844f}, {80.81167602539062f, 9.54205322265625f, 357.0557556152344f}, {2.0859999656677246f, 2.0859999656677246f, 2.0859999656677246f}},
        {"orman", 1625, "koc_mdl_154623", {0.f, 0.f, 0.f}, {360.f, 0.f, 0.f}, {1.f, 1.f, 1.f}},
        {"test", 363, "AGAC_MESE_GOV.MDL", {-178.01499938964844f, -26.312999725341797f, -6.993000030517578f}, {157.22885131835938f, 358.22998046875f, 359.1392517089844f}, {0.753000020980835f, 0.753000020980835f, 0.753000020980835f}},
        {"tunel", 427, "ALTIN_MDL113819", {-12220.4560546875f, 75477.0078125f, -31349.01953125f}, {0.f, 0.f, 0.f}, {1.f, 1.f, 1.f}}};
    {
        ActorResources resources(memory, {.root = root,
            .ordered_archive_stems = {archive_order.begin(), archive_order.end()},
            .cache_configuration = 0, .persistent_prefix = 0, .initial_cache_count = 0, .model_flags = 0x20,
            .engine_flags = 0, .bone_weight_limit_raw = 4096,
            .math_runtime_mode = 1, // authored: source hardware fast path, not an Original default
            .vector_copy = false,
            .dds_formats = {}, .dds_format_info = {}, .dds_fallback = nullptr});
        for (const auto& e : expected) {
            const std::string name = std::string(e.world) + ".wmb";
            const auto bytes = raw_files.get(name).bytes;
            const auto* file = bytes.data();
            const auto list = [&](unsigned index) { return std::array<std::uint32_t, 2>{u32(file, 4 + index * 8), u32(file, 8 + index * 8)}; };
            const long log_start = std::ftell(log);
            engine.g1022be04 = engine.g1022be0c = engine.g1022be1c = 9;
            auto& world = resources.import_world(name, 4, engine);
            check(&resources.import_world(name, 4, engine) == &world, "cached world identity is returned untouched");
            const auto* record = world.identity();
            const auto* d = world.descriptor();
            check(world.flags() == 0x112u, "record flags 2|10|100 with bit0 cleared");
            std::string upper = name;
            for (auto& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            check(text(record, 16, 31) == upper, "uppercase cache name");
            const auto provenance = memory.provenance(d);
            check(provenance.family == ActorAllocationFamily::arena && provenance.requested == 0x15c, "0x15c arena descriptor");

            // Independent object walk.
            const auto objects = list(15);
            const auto count = std::bit_cast<std::int32_t>(u32(file, objects[0]));
            std::int32_t entities = 0;
            const std::uint8_t* info = nullptr;
            for (std::int32_t i = 0; i < count; ++i) {
                const auto* object = file + objects[0] + u32(file, objects[0] + 4 + i * 4);
                const auto type = u32(object, 0);
                entities += type == 3 || type == 7;
                if (type == 5) info = object;
            }
            check(entities == e.entities && std::bit_cast<std::int32_t>(actor_record_word(d, 8)) == entities,
                  name + ": descriptor+8 converted entity count");
            check(info != nullptr, name + ": INFO object");
            check(actor_record_word(d, 0) == 0 && actor_record_word(d, 4) == 0 && actor_record_word(d, 0x10) == 0 &&
                  actor_record_word(d, 0x18) == 0, name + ": no cameras/lights/sounds");
            check(actor_record_word(d, 0x90) == 0 && actor_record_word(d, 0x94) == 0, name + ": zero WMB blocks -> no mesh records");
            const auto* storage = actor_word_pointer(actor_record_word(d, 0xc));
            check(engine.g1022be20 == actor_record_word(d, 0xc), name + ": mode4 1022be20 entity storage");
            check(memory.provenance(storage).requested == static_cast<std::uint32_t>(entities) * 0x174u, name + ": 0x174 record storage");

            // Converted records against the raw bytes, with independent bounds accumulation.
            std::array<float, 3> minimum{-5000.f, -5000.f, -5000.f}, maximum{5000.f, 5000.f, 5000.f};
            const std::uint8_t* first = nullptr;
            const std::uint8_t* second = nullptr;
            for (std::int32_t i = 0, slot = 0; i < count; ++i) {
                const auto* object = file + objects[0] + u32(file, objects[0] + 4 + i * 4);
                const auto type = u32(object, 0);
                if (type != 3 && type != 7) continue;
                const auto* converted = reinterpret_cast<const std::uint8_t*>(storage) + slot * 0x174;
                if (slot == 0) first = converted;
                if (slot == 1) second = converted;
                if (type == 7) {
                    check(u32(converted, 0) == static_cast<std::uint32_t>(i) && std::memcmp(converted + 4, object + 4, 0x170) == 0,
                          name + ": NEW_ENTITY copied with object ordinal");
                } else {
                    const auto want = old_entity(object, static_cast<std::uint32_t>(i), engine.default_scale);
                    check(std::memcmp(converted, want.data(), want.size()) == 0, name + ": OLD_ENTITY conversion of object " + std::to_string(i));
                }
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    const float value = f32(converted, 4 + axis * 4);
                    if (value > maximum[axis]) maximum[axis] = value;
                    if (value < minimum[axis]) minimum[axis] = value;
                }
                ++slot;
            }
            for (std::size_t axis = 0; axis < 3; ++axis)
                check(f32(record, 0x5c + axis * 4) == minimum[axis] && f32(record, 0x68 + axis * 4) == maximum[axis],
                      name + ": record bounds +5c..+70");
            check(text(first, 0x28, 33) == e.first_name, name + ": first entity name");
            for (std::size_t axis = 0; axis < 3; ++axis)
                check(f32(first, 4 + axis * 4) == e.position[axis] && f32(first, 0x10 + axis * 4) == e.angles[axis] &&
                      f32(first, 0x1c + axis * 4) == e.scale[axis], name + ": first entity transform");
            if (e.world == std::string("menu"))
                check(text(second, 0x49, 33) == "ZBD_KAFA.MDL" && text(second, 0x6a, 33) == "nesne_char_ZBD2", "menu short filename/action");
            if (e.world == std::string("tunel"))
                check(text(first, 0x49, 33) == "G_TUNEL5_6X.MDL" && text(first, 0x6a, 33).empty(), "tunel long filename");

            // INFO-derived descriptor and engine cells.
            const auto flags = u32(info, 0x18);
            check(actor_record_word(d, 0x154) == info[0x20] && actor_record_word(d, 0x158) == (0x100u << (info[0x21] & 31u)),
                  name + ": INFO lightmap extent");
            check(sun[0] == static_cast<std::int32_t>(f32(info, 0x10) * 1024.f) && sun[1] == static_cast<std::int32_t>(f32(info, 0x14) * 1024.f),
                  name + ": sun angles Q10");
            check(engine.g1022be04 == ((flags & 2u) ? 0u : 1u) && engine.g1022be0c == ((flags & 4u) ? 1u : 0u) &&
                  engine.g1022be00 == 0 && engine.g1022be18 == 0, name + ": level flags");
            const auto packed = [](std::uint32_t c) { return std::array<std::int32_t, 3>{
                static_cast<std::int32_t>((c & 0xff) << 10), static_cast<std::int32_t>((c & 0xff00) << 2),
                static_cast<std::int32_t>((c & 0xff0000) >> 6)}; };
            check(ambient == packed(u32(info, 0x28)) && sun_color == packed(u32(info, 0x24)), name + ": INFO colours");
            if (flags & 0x20u)
                for (unsigned c = 0; c < 4; ++c)
                    check(engine.g105bca6c[c] == u32(info, 0x2c + c * 4) && fog[c] == packed(u32(info, 0x2c + c * 4)), name + ": fog colours");
            check(std::memcmp(palette.data(), file + list(0)[0] + 16, 768) == 0 && palette[48] == 15 && palette[49] == 11 &&
                  palette[50] == 7, name + ": palette");

            // Lightmaps (list16) when INFO flag 1 selects them.
            const auto side = actor_record_word(d, 0x158);
            const auto maps = list(16);
            check((flags & 1u) && maps[1] == side * side * 3u, name + ": one shipped lightmap");
            check(actor_record_word(d, 0x80) == 1 && actor_record_word(d, 0x150) == 3 && engine.g1022be1c == 1, name + ": lightmap count");
            const auto* pixels = actor_word_pointer(actor_record_word(d, 0x14c));
            check(std::memcmp(pixels, file + maps[0], maps[1]) == 0, name + ": lightmap pixels copied");
            const auto* bitmap = actor_word_pointer(actor_record_word(d, 0x84));
            check(actor_record_word(bitmap, 0) == 0xffffffffu && actor_record_word(bitmap, 0xc) == side &&
                  actor_record_word(bitmap, 0x10) == side && actor_record_word(bitmap, 0x14) == 3 &&
                  actor_record_word(bitmap, 0x1c) == actor_record_word(d, 0x14c) && actor_record_word(bitmap, 0x20) == 0x10000000u,
                  name + ": lightmap bitmap record");

            // BSP leaf (list10) and model (list14) remnants.
            const auto leaf_list = list(10);
            const auto* leaf_raw = file + leaf_list[0];
            check(actor_record_word(d, 0x30) == u32(file, list(14)[0] + 0x94), name + ": model+94 replaces leaf count");
            const auto* leaf = actor_word_pointer(actor_record_word(d, 0x34));
            const auto contents = u32(leaf_raw, 0);
            check(leaf_list[1] == 0x24 && actor_record_word(leaf, 0) == (contents & 0xfffffff2u) && (contents & 0x10u) == 0,
                  name + ": leaf contents");
            check(actor_record_word(d, 0xa4) == 0xffffffffu && actor_record_word(d, 0x98) == 0 && actor_record_word(d, 0xa0) == 0,
                  name + ": hull tail");
            // Model bounds are zero, so all hulls stay invalid and take the engine vectors x -1/1024.
            for (std::uint32_t h = 0; h < 2; ++h)
                for (std::uint32_t axis = 0; axis < 3; ++axis) {
                    check(std::to_integer<int>(d[0xec + h * 0x2c]) == 1, name + ": hull invalid flag");
                    check(f32(d, 0xe0 + h * 0x2c + axis * 4) == static_cast<float>(hull[h * 2][axis]) / -1024.f &&
                          f32(d, 0xd4 + h * 0x2c + axis * 4) == static_cast<float>(hull[h * 2 + 1][axis]) / -1024.f,
                          name + ": hull bounds from engine vectors");
                }

            // Path storage 1006e430 (capacity 1) and the 10019520 log lines.
            check(engine.g1022bdf4 == 0 && engine.g1022bdfc == 0, name + ": no paths");
            check(memory.provenance(actor_word_pointer(engine.g1022bdf0)).requested == 0x2cu + 100u * 0xcu &&
                  memory.provenance(actor_word_pointer(engine.g1022bdf8)).requested == 100u << 4, name + ": path storage");
            memory.release(actor_word_pointer(engine.g1022bdf0));
            memory.release(actor_word_pointer(engine.g1022bdf8));
            const auto logged = slurp(log, log_start);
            check(logged == "\n" + std::to_string(entities) + " entities 0 cameras 0 lights 0 sounds 0 paths\n 1 lmaps 0 textures",
                  name + ": acklog lines: " + logged);
            world.borrow();
            bool refused = false;
            try { resources.retire(world); } catch (const std::logic_error&) { refused = true; }
            check(refused, name + ": borrowed world refuses retirement");
            world.unborrow();
            resources.retire(world);
            std::cout << name << ": descriptor+8=" << entities << " descriptor+90=" << actor_record_word(d, 0x90) << '\n';
        }
    }
    check(ledger->live_arena_allocations == 0 && ledger->live_heap_allocations == 0, "ledger returns to zero");
    std::fclose(log);
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 2) {
            std::cout << "world_boundary: no native asset root supplied; skipped\n";
            return 77;
        }
        originals(argv[1]);
        std::cout << "WMB level resource regressions passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
