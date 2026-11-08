#include "game/actor_level.hpp"
#include "game/actor_canonical.hpp"
#include "game/numeric.hpp"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>

// Native port of LevelInit 10042d80 and instantiate_world_entity 100425c0 with
// their entity leaves. Evidence: analysis/ghidra/native-actor-source/
// actor-transform-resource-closure.json (level_order, creation_order,
// resource_resolution), allocation-registration-closure.json, machine listings
// native-actor-source/acknex.dll/machine/10042d80.jsonl, ground-evidence/.../100425c0.jsonl,
// 10041d20/10044090/10043f90 machine and canonical-static-decode/*.objdump.txt
// (1003ebc0, 10049680, 1003e060, 10065eb0, 100647f0, 10010ba0, 1007fe80,
// 10007d60, 10043250, 100fe820, 100f9fd0, 100f8250, 10048770, 100484a0).
// The five 100788c0(5) reads are the caller-authored ActorLevelInput::elapsed_clock;
// the first and last feed the 10019520 LevelInit/LevelReady log lines.

namespace supercan {
namespace {
using u32 = std::uint32_t;
using i32 = std::int32_t;

u32 word_of(const void* pointer) {
    const auto value = reinterpret_cast<std::uintptr_t>(pointer);
    if (value > std::numeric_limits<u32>::max())
        throw std::runtime_error("Level object escaped the source pointer-word domain");
    return static_cast<u32>(value);
}
u32 rd(const std::byte* base, u32 offset) noexcept { return actor_record_word(base, offset); }
i32 srd(const std::byte* base, u32 offset) noexcept { return std::bit_cast<i32>(rd(base, offset)); }
void wr(std::byte* base, u32 offset, u32 value) noexcept { std::memcpy(base + offset, &value, 4); }
void orw(std::byte* base, u32 offset, u32 bits) noexcept { wr(base, offset, rd(base, offset) | bits); }
std::byte* at(u32 word) noexcept { return actor_word_pointer(word); }
const char* text(u32 word) noexcept { return reinterpret_cast<const char*>(at(word)); }
[[noreturn]] void unported(const std::string& what) { throw std::runtime_error(what); }

// FLD32 [src+i]; FLD64 1024 (1018bad8); FMUL; 10153b20.
i32 scaled_q10(const std::byte* source, bool sse2) noexcept {
    static constexpr double scale = 1024.0;
    float value;
    std::memcpy(&value, source, 4);
    long double product;
    asm volatile("flds %1; fmull %2; fstpt %0" : "=m"(product) : "m"(value), "m"(scale) : "st");
    return stored_double_to_signed(product, sse2);
}
// FILD Q10; FMUL64 1018d988; FSTP32 (10085f60 retains the B64 factor on x87).
float fixed_float(const std::byte* source) noexcept {
    static constexpr double factor = 1.0 / 1024.0;
    i32 raw;
    std::memcpy(&raw, source, 4);
    float result;
    asm volatile("fildl %1; fmull %2; fstps %0" : "=m"(result) : "m"(raw), "m"(factor) : "st");
    return result;
}
// x87 FLD32/FSTP32 transport (quiets signaling NaNs, raises their status).
void move32(std::byte* destination, const std::byte* source) noexcept {
    float value, result;
    std::memcpy(&value, source, 4);
    asm volatile("flds %1; fstps %0" : "=m"(result) : "m"(value) : "st");
    std::memcpy(destination, &result, 4);
}
float load_float(const std::byte* source) noexcept {
    float value;
    std::memcpy(&value, source, 4);
    return value;
}
// 10078150: copy at most cap-1 bytes, always terminate.
void copy_text(char* destination, const char* source, i32 cap) noexcept {
    char c = *source;
    if (c == 0) { *destination = 0; return; }
    do {
        if (--cap < 1) break;
        ++source;
        *destination++ = c;
        c = *source;
    } while (c != 0);
    *destination = 0;
}
std::string extension(std::string_view name) {
    const auto dot = name.rfind('.');
    std::string result(dot == std::string_view::npos ? std::string_view{} : name.substr(dot + 1));
    for (auto& c : result) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return result;
}
ActorLevelSpatial& make_spatial(ActorMemory& memory, ActorLevelSpatialInput input) {
    auto* storage = memory.heap_allocate(static_cast<u32>(sizeof(ActorLevelSpatial)));
    return *::new(storage) ActorLevelSpatial{.input = std::move(input)};
}
} // namespace

ActorLevel::ActorLevel(ActorRuntime& runtime, ActorLevelInput level, ActorLevelSpatialInput spatial_input,
                       ActorLevelEnvironmentInput environment_input, ActorWorldEngine world_engine,
                       std::uint8_t collection_own_vertices)
    : input(std::move(level)), world(std::move(world_engine)),
      environment{.input = std::move(environment_input)},
      spatial(make_spatial(runtime.memory(), std::move(spatial_input))),
      collection(runtime, collection_own_vertices),
      runtime_(runtime), memory_(runtime.memory()), resources_(runtime.resources()) {
    lights.identity_map = input.g1022dbc0;
}

ActorLevel::~ActorLevel() {
    // Native teardown only (no source level-unload path is claimed here).
    for (auto it = entities.rbegin(); it != entities.rend(); ++it) {
        if (it->container) runtime_.retire(*it->container);
        release_actor_canonical_poses(memory_, it->entity);
        if (it->model) it->model->unborrow();
        if (it->sprite) it->sprite->unborrow();
        if (it->world) it->world->unborrow();
    }
    if (resource) resource->unborrow();
    if (g105bc7b4) memory_.release(at(g105bc7b4));
    // 1006e430 path storage is engine-owned (ActorWorldEngine).
    if (world.g1022bdf0) memory_.release(at(world.g1022bdf0));
    if (world.g1022bdf8) memory_.release(at(world.g1022bdf8));
    spatial.~ActorLevelSpatial();
    memory_.heap_release(&spatial);
}

// 10044140(tag): pool pop 100162a0, optional 100163a0 registration, 10044090.
std::byte* ActorLevel::allocate_entity(i32 tag) {
    auto* entity = static_cast<std::byte*>(memory_.pop_actor());
    if (!entity) {
        if (input.g1022da14 == 0)
            unported("10044140 entity pool exhausted: 1001ba60(0x53c) report is not ported");
        input.g1022da14 = 1;
        return nullptr;
    }
    if (tag >= 0) memory_.register_actor(entity, static_cast<u32>(tag) | 0x4000000u);
    initialize_entity(entity);
    return entity;
}

// 10044090 (machine native-actor-source/acknex.dll/machine/10044090.jsonl).
void ActorLevel::initialize_entity(std::byte* e) {
    std::memset(e + 8, 0, 0x554);
    orw(e, 0x64, 0x10009000u);
    wr(e, 0x30, 0x400); wr(e, 0x2c, 0x400); wr(e, 0x28, 0x400);
    wr(e, 0x38, 0x400); wr(e, 0x40, 0x400);
    wr(e, 0x4c, 0xc800); wr(e, 0x48, 0xc800);
    wr(e, 0x260, word_of(input.g1022be28));
    wr(e, 0x54, 0x20000); wr(e, 0x58, 0x20000); wr(e, 0x5c, 0x20000);
    publish_lighting(e);
    // 1015523a _rand: per-thread holdrand LCG.
    input.holdrand = input.holdrand * 0x343fdu + 0x269ec3u;
    const i32 random = static_cast<i32>((input.holdrand >> 16) & 0x7fffu);
    static constexpr double tenth = 0.1; // 101945b8
    float jitter;
    asm volatile("fildl %1; fmull %2; fstps %0" : "=m"(jitter) : "m"(random), "m"(tenth) : "st");
    std::memmove(e + 0x290, e + 0xc, 0x15 * 4); // REP MOVSD precedes the FSTP
    std::memcpy(e + 0x4a8, &jitter, 4);
    std::memmove(e + 0x2e4, e + 0xc, 0x15 * 4);
    std::memmove(e + 0x338, e + 0xc, 0x15 * 4);
}

// 10047a90 (ECX entity).
void ActorLevel::publish_lighting(std::byte* e) {
    const auto base = environment.g1022da90;
    const auto store16 = [&](u32 offset, i32 value) {
        const auto half = static_cast<std::uint16_t>(static_cast<u32>(value));
        std::memcpy(e + offset, &half, 2);
    };
    store16(0x484, base);
    e[0x480] = std::byte{0x32};
    store16(0x486, static_cast<i32>(static_cast<u32>(environment.g1022db24) - static_cast<u32>(base)));
    store16(0x488, static_cast<i32>(static_cast<u32>(environment.g1022db28) - static_cast<u32>(base)));
    store16(0x48a, static_cast<i32>(static_cast<u32>(environment.g1022db2c) - static_cast<u32>(base)));
}

// 1003f1f0(name, mode) with 1003f1b0.
std::byte* ActorLevel::create_entity(const char* name, u32 mode, std::byte* record, i32 ordinal) {
    auto* e = allocate_entity(-1);
    if (!e) return nullptr;
    entities.push_back({.entity = e, .record = record, .ordinal = ordinal});
    // 1003f1b0: signed (E - backing) / stride.
    const auto& pool = memory_.state().pool;
    const i32 index = static_cast<i32>(word_of(e) - word_of(pool.backing)) / static_cast<i32>(pool.stride);
    if (mode & 0x20) memory_.register_actor(e, static_cast<u32>(index) | 0x4000000u);
    else wr(e, 0, static_cast<u32>(index) | 0x5000000u);
    if (name && *name) {
        if ((input.g1022af98 & 4) == 0) mode |= 1;
        if (const auto* type = load_resource(name, mode, entities.back())) bind(e, type);
    }
    return e;
}

// 1006f750 -> 1006aee0/1006f4d0 extension dispatch onto the native resource owners.
const std::byte* ActorLevel::load_resource(const char* name, u32 mode, ActorLevelEntity& sidecar) {
    const std::string_view view(name);
    if (name[0] == '*' || name[0] == '^')
        unported("1006f4d0 '*'/'^' delegates (1006ded0 mode3 / 10070470) are not ported: " + std::string(view));
    const auto kind = extension(view);
    const bool material = world.v1020bde0 && (*world.v1020bde0 & 0x800u);
    const std::byte* type = nullptr;
    if (kind == "WMB") {
        auto& nested = resources_.import_world(view, mode, world);
        if (mode & 4) level_environment_publish(environment, memory_, input.numeric); // 1006ef30 tail 10047740
        nested.borrow();
        sidecar.world = &nested;
        type = nested.identity();
    } else if (kind == "MDL") {
        if (material) unported("1006f4d0 material tail 10078340/1001e460 (*1020bde0&0x800) is not ported for MDL");
        auto& model = resources_.import_model(view);
        model.borrow();
        sidecar.model = &model;
        type = static_cast<const std::byte*>(model.identity());
    } else if (kind == "DDS" || kind == "TGA" || kind == "BMP" || kind == "PCX" || kind == "PNG" || kind == "JPG") {
        if (material) unported("1006f4d0 material tail 10078340/1001e460 (*1020bde0&0x800) is not ported for sprites");
        auto& sprite = resources_.import_sprite(view, input.sprite);
        sprite.borrow();
        sidecar.sprite = &sprite;
        type = static_cast<const std::byte*>(sprite.identity());
    } else {
        unported("1006f4d0 resource kind '" + kind + "' (OBJ/X 10070660, HMP, or unknown-extension tail) is not ported: " +
                 std::string(view));
    }
    char local[32];
    copy_text(local, name, 0x20);
    if (std::strstr(local, "_0."))
        unported("1006f750 LOD alternates _1./_2./_3. (1006aee0+1006f4d0 mode0) are not ported: " + std::string(view));
    return type;
}

// 10045960 (ECX entity, EDX resource).
void ActorLevel::bind(std::byte* e, const std::byte* type) {
    if (!type || rd(e, 0x260) == word_of(type)) return;
    const u32 flags = rd(type, 0);
    if (flags & 0x100000u) {
        orw(e, 0x64, 0x80);
        if (flags & 0x200000u) orw(e, 0x64, 0x100);
    }
    if (rd(e, 0x26c)) unported("10045700 lightmap release 10033720 is not ported");
    release_actor_canonical_poses(memory_, e); // 10045700
    wr(e, 0xc, word_of(type) + 0x10);
    wr(e, 0x260, word_of(type));
    auto* mutable_type = const_cast<std::byte*>(type);
    if ((flags & 0x20u) && rd(at(rd(type, 0x78)), 0xc))
        bind_actor_canonical_pose(memory_, mutable_type, e); // 10045750 + 10045840(E,2)
    if (rd(e, 0x228) == 0) wr(e, 0x228, default_material(e));
}

// 1003f2e0 (ECX entity).
u32 ActorLevel::default_material(const std::byte* e) const {
    const auto* type = at(rd(e, 0x260));
    const u32 own = rd(type, 0x74);
    if (own) return own;
    if (rd(e, 0x238) & 0x20000u) return input.g1020c534;
    if (rd(e, 0x34) & 0x20000u) return input.g1020c53c;
    const u32 flags = rd(type, 0);
    if (flags & 0x40u) return input.g1020c528;
    if (rd(e, 0x34) & 0x400000u) return input.g1020c530;
    if (static_cast<std::int8_t>(flags & 0xffu) < 0) return input.g1020c524;
    return (flags & 0x20u) ? input.g1020c520 : 0u;
}

// 1001e460(name, 0): material list scan; the "Material %s undefined" log is not reproduced.
u32 ActorLevel::find_material(const char* name) const {
    if (!name) return 0;
    for (u32 node = input.g10211178; node; node = rd(at(node), 4)) {
        const u32 entry = rd(at(node), 8);
        if (entry && memory_.platform().stricmp(text(entry), name) == 0) return node;
    }
    return 0;
}

// 1001dfe0.
void ActorLevel::material_event(std::byte* e) {
    const u32 material = rd(e, 0x228);
    if (material && rd(at(material), 0x10c) && (rd(at(material), 0xf0) & 0xe0000u) == 0)
        unported("1001dfe0 material event 10018a50 is not ported");
}

// 1003fb60 (ECX string).
bool ActorLevel::valid_name(const char* name) const {
    return *name != 0 && memory_.platform().stricmp(name, "ndef") != 0;
}

// 1001a540(step): progress render only when 10200a84 and DAT_101e130c&0x400000.
void ActorLevel::progress(i32 step) const {
    if (world.g10200a84 != 0 && (input.g101e130c & 0x400000u))
        unported("1001a540 progress event/render (" + std::to_string(step) + ") is not ported");
}

// 10041d20(ECX entity, EDX mode); 100425c0 is the only native caller (mode 3).
void ActorLevel::update_entity(std::byte* e, i32 mode) {
    if (mode != 1 && mode != 3) unported("10041d20 modes 0 and 2 are not reached by level creation or entity frame update");
    g1022bdce = 0; g1022bdcc = 0; g1022bdcd = 0; g1022bdcf = 0;
    if ((rd(e, 0) & 0xff000000u) == 0x63000000u) return;
    std::byte* snapshot = e + 0x290;
    const std::byte* auxiliary = e + 0x38c;
    const u32 name = rd(e, 0xc);
    if (name != rd(snapshot, 0) && name && *text(name)) {
        g1022bdcf = 1;
        const u32 type = rd(e, 0x260);
        if (!type || memory_.platform().stricmp(text(name), text(type + 0x10)) != 0)
            unported("10041d20 resource reload 1006f750/10045960 is not ported");
    }
    if (rd(e, 0x23c) != rd(auxiliary, 0x14)) {
        g1022bdcf |= 0x20;
        const u32 other = rd(e, 0x3d8);
        if (!other || memory_.platform().stricmp(text(name), text(other + 0x10)) != 0)
            unported("10041d20 E+23c resource 1006f750 is not ported");
    }
    if (rd(e, 0x228) == 0) wr(e, 0x228, default_material(e));
    if (rd(e, 0x228) != rd(auxiliary, 0)) {
        g1022bdce |= 1;
        material_event(e);
    }
    const u32 type = rd(e, 0x260);
    if (!type || (std::to_integer<u32>(at(type)[0]) & 8u) == 0) {
        const auto scale = [&](u32 offset) {
            if (rd(e, offset) == rd(snapshot, offset - 0xc)) return;
            if (srd(e, offset) < 5) wr(e, offset, 5);
            g1022bdcf |= 2;
        };
        if (rd(e, 0x10) != rd(snapshot, 4)) g1022bdcd |= 0x21;
        scale(0x28);
        if (rd(e, 0x14) != rd(snapshot, 8)) g1022bdcd |= 0x21;
        scale(0x2c);
        if (rd(e, 0x18) != rd(snapshot, 0xc)) g1022bdcd |= 1;
        scale(0x30);
    }
    // 10042074
    if ((input.g1022afe8 & 1) && input.v1020bf2c > 0 && !(rd(e, 0x64) & 0x2000000u) && !(rd(e, 0x8c) & 0x8000u))
        unported("10041d20 interpolation block 100420ac..100423cc is not ported");
    if (g1022bdcf & 3) {
        if ((g1022bdcf & 1) || (rd(e, 0x64) & 3u) != 3u) entity_lod_bounds(spatial, e); // 10044e10
        entity_bounds(e);                                                               // 10044bd0
        orw(e, 0x64, 0x1000);
        entity_link_cells(spatial, e);                                                  // 10066040
    }
    if (g1022bdcd & 1) {
        entity_fixed_to_float(e + 0x10, e + 0x3dc);
        float time, argument;
        asm volatile("fldl %2; fstps %0; flds %0; fstps %1"
                     : "=m"(time), "=m"(argument) : "m"(input.g1022c840) : "st");
        entity_previous_position(e, argument); // 1003f370
        entity_link_cells(spatial, e);
        orw(e, 0x64, 0x10008000u);
    }
    const i32 radius = entity_cell_radius(e); // 10065a30
    if (((g1022bdcd & 1) && !(rd(e, 0x64) & 0x400u)) || (g1022bdcf & 3) || radius != srd(e, 0x27c)) {
        wr(e, 0x27c, static_cast<u32>(radius));
        entity_register_cells(spatial, e); // 10065d30
    }
    if (g1022bdcd & 0xe) {
        entity_fixed_to_float(e + 0x1c, e + 0x3e8);
        orw(e, 0x64, 0x1000);
        if (rd(e, 0x34) & 0x2000u) orw(e, 0x64, 0x8000);
    }
    wr(e, 0x64, rd(e, 0x64) & 0xfffffbffu);
    if (rd(e, 0x278)) {
        const bool rebuild = mode == 3 ? (g1022bdcf & 2) != 0 : (g1022bdcf & 1) != 0;
        if (rebuild || (g1022bdcd & 1) || (g1022bdcd & 0xe))
            unported("10041d20 container virtual refresh (+8/+c) is not ported");
    }
    if (rd(e, 0x274) != rd(e, 0x3d4)) {
        entity_bounds(e);
        wr(e, 0x3d4, rd(e, 0x274));
    }
}

// 10078150 -> 10002900 -> 10010ba0/100fe820 -> 100174f0.
void ActorLevel::resolve_action(std::byte*, const std::byte* record) {
    char name[0x14];
    copy_text(name, reinterpret_cast<const char*>(record + 0x6a), 0x14);
    if (name[0] == 0 || memory_.platform().stricmp(name, "NULL") == 0) return; // PTR 101e1b0c
    if (input.g1022af98 & 1) unported(std::string("10015ca0 script action lookup is not ported: ") + name);
    const std::string_view wanted(name);
    for (const auto& symbol : input.compiled_actions) {
        if (symbol.name != wanted) continue;
        char overlay[16];
        std::snprintf(overlay, sizeof overlay, "%08x", symbol.overlay_offset);
        unported("100174f0 action start: overlay action " + std::string(wanted) + " at " + overlay + " is not ported");
    }
    // Not found: original logs "Action %s undefined" and continues.
}

// 10084450.
void ActorLevel::register_container(ActorLevelEntity& sidecar) {
    auto* e = sidecar.entity;
    if (input.v1020bfc0 == 0) {
        orw(e, 0x34, 0x200);
        return;
    }
    const u32 flags = rd(at(rd(e, 0x260)), 0);
    if ((flags & 0xf0u) != 0x20u && (flags & 0xf0u) != 0x40u)
        unported("10083ab0 producer selector " + std::to_string(flags & 0xf0u) + " is not ported");
    // 10085f60: angles via 100866f0 first, then position; partial 4x4 scratch.
    std::array<float, 16> rotation{};
    actor_angle_matrix(rotation.data(), fixed_float(e + 0x1c), fixed_float(e + 0x20), fixed_float(e + 0x24),
                       input.numeric);
    rotation[3] = rotation[7] = rotation[11] = rotation[12] = rotation[13] = rotation[14] = 0.f;
    rotation[15] = 1.f;
    ActorCreateInfo info{
        .scale_raw = {srd(e, 0x28), srd(e, 0x2c), srd(e, 0x30)},
        .position = {fixed_float(e + 0x10), fixed_float(e + 0x14), fixed_float(e + 0x18)},
        .rotation = rotation,
        .mode = static_cast<i32>((flags >> 5) & 4u),
        .selection = 0,
        .skills = {},
        .animation = {srd(e, 0x38), srd(e, 0x3c)}};
    sidecar.container = sidecar.model ? &runtime_.attach(e, *sidecar.model, std::move(info))
                                      : &runtime_.attach(e, *sidecar.sprite, std::move(info));
}

// 100425c0 (cdecl record, parent, compact ordinal).
std::byte* ActorLevel::instantiate(std::byte* record, std::byte* parent, std::uint32_t ordinal) {
    if (!record) return nullptr;
    u32 mode = (rd(record, 0xdc) & 0x2000000u) ? 0u : 0x20u;
    if (rd(record, 0xdc) & 0x1000u) mode |= 0x10;
    auto* e = create_entity(reinterpret_cast<const char*>(record + 0x49), mode, record, static_cast<i32>(ordinal));
    wr(record, 0, e ? word_of(e) : 0u);
    if (!e) return nullptr;
    const std::size_t sidecar = entities.size() - 1;
    const u32 index = rd(e, 0) & 0xfffffu;
    if (static_cast<i32>(g1022bde0) < static_cast<i32>(index)) g1022bde0 = index;
    if (input.g1022af98 & 0x10) {
        world.g1022be00 = word_of(e);
        g1020c4f0 = word_of(e);
        orw(e, 0x34, 0x8000000u);
        orw(e, 0x238, 0x124000u);
        wr(e, 0x228, input.g1020c53c);
        return e;
    }
    if (input.g1022af98 & 0x20) {
        world.g1022be00 = word_of(e);
        g1020c4f4 = word_of(e);
        orw(e, 0x34, 0x8000000u);
        orw(e, 0x238, 0x64000u);
        wr(e, 0x228, input.g1020c53c);
        wr(e, 0x22c, input.v10228198[0]);
        wr(e, 0x230, input.v10228198[1]);
        return e;
    }
    const bool sse2 = input.numeric.conversion_sse2;
    orw(e, 0x64, 0x20);
    wr(e, 0x90, ordinal);
    wr(e, 8, word_of(record) + 0x28);
    if (rd(record, 0xdc) & 0x2000000u) orw(e, 0x64, 0x2000000u);
    if (rd(record, 0xdc) & 0x24000000u) orw(e, 0x64, 3);
    entity_float_to_fixed(record + 4, e + 0x10, sse2);
    entity_float_to_fixed(record + 0x1c, e + 0x28, sse2);
    entity_float_to_fixed(record + 0x10, e + 0x1c, sse2);
    if (rd(e, 0x28) == 0) wr(e, 0x28, 0x400);
    if (rd(e, 0x2c) == 0) wr(e, 0x2c, 0x400);
    if (rd(e, 0x30) == 0) wr(e, 0x30, 0x400);
    if (rd(record, 0xdc) & 0x10000000u) {
        const auto* type = at(rd(e, 0x260));
        const i32 z = srd(e, 0x18), scale_z = srd(e, 0x30);
        const float minimum = load_float(type + 0x64);
        long double floor;
        asm volatile("fildl %1; flds %2; fimull %3; .byte 0xde,0xe9; fstpt %0"
                     : "=m"(floor) : "m"(z), "m"(minimum), "m"(scale_z) : "st", "st(1)");
        wr(e, 0x18, static_cast<u32>(stored_double_to_signed(floor, sse2)));
    }
    if (parent) unported("1003fa80 parent transform (10043fd0/1004ae00/1004b3b0) is not ported");
    wr(e, 0x44, static_cast<u32>(scaled_q10(record + 0xe0, sse2)));
    const u32 albedo = static_cast<u32>(scaled_q10(record + 0xe4, sse2));
    wr(e, 0x48, albedo);
    wr(e, 0x4c, albedo);
    orw(e, 0x34, rd(record, 0xdc) & 0xcdffffffu);
    if (rd(at(rd(e, 0x260)), 0) & 0x290u) orw(e, 0x34, 0x4000000u); // 1003fa60
    wr(e, 0x1c, static_cast<u32>(srd(e, 0x1c) % 0x5a000));
    if (rd(e, 0x34) & 0x400u) wr(e, 0x48, 0);
    update_entity(e, 3);                  // 10041d20
    entity_snapshot_bounds(spatial, e);   // 1003f190
    if (input.g1022afe8 & 1) {
        wr(e, 0x3bc, rd(e, 0x228));
        wr(e, 0x3c0, rd(e, 0x22c));
        std::memmove(e + 0x338, e + 0xc, 0x15 * 4);
        wr(e, 0x3c4, rd(e, 0x230));
        wr(e, 0x3c8, rd(e, 0x234));
        wr(e, 0x3cc, rd(e, 0x238));
        wr(e, 0x3d0, rd(e, 0x23c));
    }
    for (u32 i = 0; i != 20; ++i) wr(e, 0x94 + i * 4, static_cast<u32>(scaled_q10(record + 0x8c + i * 4, sse2)));
    if (srd(record, 0xe8) > 0) {
        if (srd(record, 0xe8) > world.g1022bdf4) wr(record, 0xe8, static_cast<u32>(world.g1022bdf4));
        const u32 base = world.g1022bdf0;
        u32 path = base;
        if (srd(record, 0xe8) > 1) {
            i32 remaining = srd(record, 0xe8) - 1;
            do {
                --remaining;
                path = path + rd(at(path), 0x28) * 0x18u + rd(at(path), 0x18) * 0x24u + 0x2cu;
            } while (remaining != 0);
        }
        wr(e, 0x25c, path - base + 1u);
    }
    if (valid_name(reinterpret_cast<const char*>(record + 0xf0)))
        wr(e, 0x228, find_material(reinterpret_cast<const char*>(record + 0xf0)));
    if (valid_name(reinterpret_cast<const char*>(record + 0x111))) {
        record[0x131] = std::byte{0};
        wr(e, 0x250, word_of(record) + 0x111);
    }
    if (valid_name(reinterpret_cast<const char*>(record + 0x132))) {
        record[0x152] = std::byte{0};
        wr(e, 0x254, word_of(record) + 0x132);
    }
    if (rd(record, 0x170)) wr(e, 0x26c, rd(record, 0x170));
    if ((input.g1022af98 & 3) == 0 || record[0x6a] == std::byte{0}) {
        orw(e, 0x64, 0x1000000u);
        material_event(e);
    } else {
        orw(e, 0x60, 1);
        if (!(input.g1022afe8 == 2 && input.v1020bf30 <= 0) && input.v1020bf30 >= 0) resolve_action(e, record);
    }
    // 1003edd0, then 10084450.
    const u32 type = rd(e, 0x260);
    if (type && (std::to_integer<u32>(at(type)[0]) & 0xe0u) && !(rd(e, 0x34) & 0x8000000u) && !(rd(e, 0x34) & 0x200u))
        register_container(entities[sidecar]);
    if (input.v1020becc & 0x800u)
        unported("10045210/100480a0 render preparation (1001f980, 10035ce0, 1005bce0) is not ported");
    progress(0);
    return e;
}

// 1003ebc0(capacity): clear 1022bdd0..1022be23, then three arena allocations.
void ActorLevel::reset_level_globals(i32 capacity) {
    g1022bdd0 = g1022bdd4 = g1022bdd8 = g1022bddc = g1022bde0 = g1022bde4 = 0;
    g1022bde8 = g1022bdec = g1022be08 = g1022be10 = g1022be14 = 0;
    world.g1022bdf0 = world.g1022bdf8 = 0;
    world.g1022bdf4 = world.g1022bdfc = 0;
    world.g1022be00 = world.g1022be04 = world.g1022be0c = world.g1022be18 = world.g1022be1c = world.g1022be20 = 0;
    const u32 bytes = static_cast<u32>(capacity) * 4u;
    g1022bdd0 = word_of(memory_.allocate(bytes, 0));
    g1022bdd4 = word_of(memory_.allocate(bytes, 0));
    g1022bde4 = word_of(memory_.allocate(0x4000, 0));
}

// 10048770(entity): light pool pop (100162a0 on 1022dba4) or recycling.
std::byte* ActorLevel::create_light(std::byte* e) {
    u32 node = lights.free_head;
    if (node) {
        lights.count += 1;
        lights.free_head = rd(at(node), 4);
        wr(at(node), 4, lights.allocated_head);
        lights.allocated_head = node;
    } else {
        if (!(input.g1022dc04 & 1)) {
            input.g1022dc04 |= 1;
            node = lights.allocated_head;
            input.g1022dc00 = node;
        } else {
            node = input.g1022dc00;
        }
        if (!node) throw std::runtime_error("Native translation of source null light recycle dereference (10048770)");
        input.g1022dc00 = rd(at(node), 4);
        if (!input.g1022dc00) input.g1022dc00 = lights.allocated_head;
    }
    auto* light = at(node);
    std::memset(light + 8, 0, 0x78);
    wr(light, 0, 0x1a000000u);
    if (!e) {
        wr(light, 0, 0x1a000002u);
        return light;
    }
    wr(light, 8, word_of(e));
    if (rd(e, 0x34) & 0x800000u) wr(light, 0, 0x1a000002u);
    const i32 ordinal = static_cast<i32>(node - lights.backing) / static_cast<i32>(lights.stride) + 1;
    const auto half = static_cast<std::uint16_t>(static_cast<u32>(ordinal));
    std::memcpy(e + 0x552, &half, 2);
    return light;
}

// 100484a0(node, position, range, red, green, blue).
void ActorLevel::publish_light(std::byte* node, const std::byte* position, float range,
                               float red, float green, float blue) {
    if (!node) return;
    std::uint16_t status;
    asm volatile("fld1; flds %1; fcom %%st(1); fnstsw %%ax; fstp %%st(1); fstp %%st(0)"
                 : "=a"(status) : "m"(range) : "st", "st(1)");
    if (((status & 0x100u) != 0) != ((status & 0x400u) != 0)) return; // JNP: range < 1
    orw(node, 0, 8);
    move32(node + 0x4c, position);
    move32(node + 0x50, position + 8);
    move32(node + 0x54, position + 4);
    wr(node, 0x18, 1);
    static constexpr double factor = 1.0 / 1024.0; // 1018d988
    const float threshold = input.g101f4e0c;
    float scratch;
    asm volatile(
        "flds %[range]\n\t"
        "fsts 0x0c(%[n])\n\t"
        "fld %%st(0)\n\t"
        ".byte 0xdc,0xc8\n\t"             // FMUL ST0,ST0
        "fstps %[t]\n\t"
        "flds %[t]\n\t"
        "fsts 0x10(%[n])\n\t"
        "fildl 8(%[v])\n\t"
        "fldl %[d]\n\t"
        ".byte 0xdc,0xc9\n\t"             // FMUL ST1,ST0
        ".byte 0xd9,0xc9\n\t"             // FXCH ST1
        "fstps 0x6c(%[n])\n\t"
        "fildl 4(%[v])\n\t"
        ".byte 0xd8,0xc9\n\t"             // FMUL ST0,ST1
        "fstps %[t]\n\t"
        "flds %[t]\n\t"
        ".byte 0xd8,0xf3\n\t"             // FDIV ST0,ST3
        "fstps 0x70(%[n])\n\t"
        "fimull 0(%[v])\n\t"
        "fstps %[t]\n\t"
        "fdivrs %[t]\n\t"                 // FDIVR m32: m32/ST0
        "fstps 0x74(%[n])\n\t"
        "flds %[thr]\n\t"
        ".byte 0xd8,0xd1\n\t"             // FCOM ST1
        "fnstsw %%ax\n\t"
        "testb $5, %%ah\n\t"
        "jp 1f\n\t"
        ".byte 0xde,0xc1\n\t"             // FADDP ST1,ST0
        "jmp 2f\n"
        "1:\n\t"
        "fstp %%st(0)\n\t"
        ".byte 0xdc,0xc0\n"               // FADD ST0,ST0
        "2:\n\t"
        "fstps %[t]\n\t"
        "flds %[t]\n\t"
        "fstps 0x64(%[n])\n\t"
        "flds %[b]\n\t"
        "fstps 0x24(%[n])\n\t"
        "flds %[g]\n\t"
        "fstps 0x20(%[n])\n\t"
        "flds %[r]\n\t"
        "fstps 0x1c(%[n])"
        : [t] "=m"(scratch)
        : [range] "m"(range), [n] "r"(node), [v] "r"(input.v1020be48.data()), [d] "m"(factor),
          [thr] "m"(threshold), [r] "m"(red), [g] "m"(green), [b] "m"(blue), "m"(input.v1020be48)
        : "ax", "cc", "st", "st(1)", "st(2)", "st(3)", "memory");
    wr(node, 0x2c, rd(node, 0x1c));
    wr(node, 0x30, rd(node, 0x20));
    wr(node, 0x34, rd(node, 0x24));
    wr(node, 0x38, rd(node, 0x28));
}

// 10049680: light pool (1022dba4, stride 0x80) and WMB light records +10/+14.
void ActorLevel::create_lights() {
    g1022db48 = 0;
    const i32 capacity = input.v1020be88 >> 10;
    lights.capacity = static_cast<u32>(capacity);
    lights.stride = 0x80;
    lights.backing = word_of(memory_.allocate(static_cast<u32>(capacity) << 7, 0));
    // 10016230 on the light header.
    if (lights.backing) {
        u32 remaining = lights.capacity - 1u;
        lights.count = 0;
        lights.end = lights.stride * lights.capacity + lights.backing;
        lights.free_head = lights.backing;
        lights.allocated_head = 0;
        u32 current = lights.backing;
        if (static_cast<i32>(remaining) > 0) {
            do {
                const u32 next = lights.stride + current;
                --remaining;
                wr(at(current), 4, next);
                current = next;
            } while (remaining != 0);
        }
        wr(at(current), 4, 0);
        if (lights.identity_map) std::memset(at(lights.identity_map), 0, lights.capacity * 4u);
    }
    g1022dba0 = 0;
    static constexpr double hundred = 100.0; // 1018e500
    for (i32 i = 0; i < srd(descriptor, 0x10); ++i) {
        const auto* record = at(rd(descriptor, 0x14)) + static_cast<u32>(i) * 0x24u;
        if (!(rd(record, 0x20) & 2u)) continue;
        float range, red, green, blue, scratch;
        asm volatile(
            "fldl %[c]\n\t"
            "flds 0x18(%[rec])\n\t"
            ".byte 0xd8,0xf1\n\t"         // FDIV ST0,ST1
            "fstps %[t]\n\t" "flds %[t]\n\t" "fstps %[b]\n\t"
            "flds 0x14(%[rec])\n\t"
            ".byte 0xd8,0xf1\n\t"
            "fstps %[t]\n\t" "flds %[t]\n\t" "fstps %[g]\n\t"
            "fdivrs 0x10(%[rec])\n\t"     // m32/ST0
            "fstps %[t]\n\t" "flds %[t]\n\t" "fstps %[r]\n\t"
            "flds 0x1c(%[rec])\n\t"
            "fstps %[range]"
            : [t] "=m"(scratch), [b] "=m"(blue), [g] "=m"(green), [r] "=m"(red), [range] "=m"(range)
            : [c] "m"(hundred), [rec] "r"(record)
            : "st", "st(1)", "memory");
        publish_light(create_light(nullptr), record + 4, range, red, green, blue);
    }
}

// 100843f0: 10092810, then the 10084350 registry range (10084b50 deletion, 1014d160 erase).
void ActorLevel::dispose_registry() {
    collection.dispose();
    for (auto* actor : runtime_.actors())
        if (!actor->retired) unported("10084b50 deletion of a previously registered container is not ported");
}
void ActorLevel::update_entities() {
    if (!descriptor) return;
    auto& pool = memory_.state().pool;
    for (std::uint32_t current = pool.allocated_head; current;) {
        auto* e = at(current);
        if ((rd(e, 0) & 0xff000000u) == 0x63000000u)
            unported("10042bc0 removal of 0x63000000 entities is not ported");
        if (!(rd(e, 0x64) & 0x200000u)) {
            orw(e, 0x64, 0x200000u);
            if (auto sidecar = std::find_if(entities.begin(), entities.end(), [&](const ActorLevelEntity& item) { return item.entity == e; });
                sidecar != entities.end() && sidecar->model)
                resources_.lock_model(*sidecar->model, e); // 1005cca0
            entity_previous_position(e, static_cast<float>(input.g1022c840)); // 10047c60
        } else {
            entity_previous_position(e, static_cast<float>(input.g1022c840)); // 10047ae0
        }
        if (rd(e, 0x60)) {
            entity_previous_position(e, static_cast<float>(input.g1022c840)); // 100472e0
            if (rd(e, 0x60) & 0x1000u)
                unported("10018c80 entity event invocation is not ported");
            update_entity(e, 1);
        }
        current = rd(e, 4);
    }
}


// 10042d80 (cdecl filename; EAX 0/1).
bool ActorLevel::init(std::string_view filename_view) {
    if (!input.elapsed_clock) throw std::invalid_argument("LevelInit requires the 100788c0(5) clock input");
    auto& platform = memory_.platform();
    const auto echo = [&] { // 10019520 tail: SendMessageA(1020c660,0x1516) while 1022afb8==0
        if (!world.g1022afb8 && platform.has_log()) unported("10019520 console echo SendMessageA is not ported");
    };
    platform.log("\nLevelInit at %3.3f", input.elapsed_clock()); // 10042d81..10042d93
    echo();
    if (resource) unported("LevelInit over a previous native level (old world retirement before 1004c450) is not ported");
    const std::string filename(filename_view);
    // Mirrored live cells: one authoritative value each.
    world.conversion_sse2 = input.numeric.conversion_sse2;
    spatial.input.lod_flags = static_cast<u32>(input.v1020bfc0);
    spatial.input.conversion_sse2 = input.numeric.conversion_sse2;
    spatial.input.crt_sse2 = input.numeric.crt_sse2;
    spatial.input.crt_handler_bypass = input.numeric.crt_handler_bypass;
    if (world.v1020bbc8) spatial.input.video_threshold = *world.v1020bbc8;
    if (input.g1022c860 == 0) {
        memory_.allocate(0, 0); // 1004c330(0,0)
        input.g1022c860 = memory_.mark(); // 1004c440
    }
    g1022c2a8 = g1022c2ac = g1022c2b0 = g1022c2b4 = 0;
    g1022bea8.fill(0);
    resources_.reset_cache();                 // 1006ae70
    memory_.reset_arena(input.g1022c860, 0);  // 1004c450
    if (!memory_.bootstrap()) return false;   // 1005f630
    reset_level_globals(static_cast<i32>(memory_.state().pool.capacity)); // 1003ebc0(*1022d9f8)
    root = static_cast<std::byte*>(memory_.allocate(0x55c, 0));
    if (!root) return false;
    initialize_entity(root);
    wr(root, 0, 0x50fffffu);
    wr(root, 4, memory_.state().pool.allocated_head);
    static_cast<void>(input.elapsed_clock()); // 10042e4b, FSTP ST0
    g1020c588 = word_of(root);
    g1022c884 = input.v1020beac >> 10;
    if (g1022c884 == 0) g1022c884 = 0x400;
    else if (g1022c884 < 8) g1022c884 = 8;
    // 1006f750(filename, 4); null return (1001ba60 0x44c) surfaces as the import's exception.
    resource = &resources_.import_world(filename, 4, world);
    level_environment_publish(environment, memory_, input.numeric); // 1006ef30 tail JMP 10047740
    resource->borrow();
    auto* identity = const_cast<std::byte*>(resource->identity());
    descriptor = at(rd(identity, 0x78));
    wr(root, 0x260, word_of(identity));
    wr(root, 0xc, word_of(identity) + 0x10);
    // 10044e10 reads *(*10225570 + 4) live: ActorWorldEngine::hull_vectors[1] is *10225570.
    if (world.hull_vectors[1]) spatial.input.lod_reference_raw = world.hull_vectors[1][1];
    const bool sse2 = input.numeric.conversion_sse2;
    entity_float_to_fixed(identity + 0x68, root + 0x74, sse2);
    entity_float_to_fixed(identity + 0x5c, root + 0x68, sse2);
    publish_lighting(root);                    // 10047a90
    spatial.root = root;
    spatial.resource = identity;
    spatial.descriptor = descriptor;
    level_grid_prepare(spatial, memory_);      // 10069c20
    create_lights();                           // 10049680
    g1022c81c.fill(0);                         // 1003e060(1022c814)
    g1022bdbc.fill(0);                         // 1003e060(1022bdb4)
    // Camera: defaults 1022dc70..78 into position and angles, then the first type1 record.
    const auto& defaults = environment.input.g1022dc70;
    asm volatile("flds %6; fsts %0; flds %7; fsts %1; flds %8; fsts %2; fstps %5; fxch; fstps %3; fstps %4"
                 : "=m"(g105bb4f8[0]), "=m"(g105bb4f8[1]), "=m"(g105bb4f8[2]),
                   "=m"(g105bb4f8[3]), "=m"(g105bb4f8[4]), "=m"(g105bb4f8[5])
                 : "m"(defaults[0]), "m"(defaults[1]), "m"(defaults[2])
                 : "st", "st(1)", "st(2)");
    const auto* camera = at(rd(descriptor, 4));
    for (i32 i = 0; i < srd(descriptor, 0); ++i, camera += 0x38) {
        if (rd(camera, 0) != 1) continue;
        for (u32 k = 0; k != 6; ++k)
            move32(reinterpret_cast<std::byte*>(&g105bb4f8[k]), camera + 4 + k * 4);
        break;
    }
    for (u32 node = input.g10228564; node; node = rd(at(node), 4)) {
        if (!(rd(at(node), 0x1c) & 0x4000u)) continue;
        entity_float_to_fixed(reinterpret_cast<const std::byte*>(&g105bb4f8[0]), at(node) + 0x28, sse2);
        entity_float_to_fixed(reinterpret_cast<const std::byte*>(&g105bb4f8[3]), at(node) + 0x34, sse2);
    }
    copy_text(g1022b174.data(), filename.c_str(), 0x20);
    static_cast<void>(input.elapsed_clock()); // 10043020, FSTP ST0
    dispose_registry();                        // 100843f0
    if (input.v1020bfc0 != 0) {
        // 10084050: 1007fe80 -> 1007fe10 resizes the contact vectors 105be648/105be658 to
        // zero; no native producer fills them, so they are empty and stay unchanged.
        collection.enter(identity);            // 10092b70(1022c87c)
    }
    static_cast<void>(input.elapsed_clock()); // 1004303f, FSTP ST0
    for (i32 ordinal = 0; ordinal < srd(descriptor, 8); ++ordinal) {
        auto* record = at(rd(descriptor, 0xc)) + static_cast<u32>(ordinal) * 0x174u;
        auto* e = instantiate(record, nullptr, static_cast<u32>(ordinal));
        if (!e) v1020bbf0 += 0x400;
        if (platform.status() & 0x10u) return false;
        if (input.v1020befc != 0 && e && rd(e, 0x260) && (std::to_integer<u32>(at(rd(e, 0x260))[0]) & 0x10u)) {
            const auto* nested = at(rd(at(rd(e, 0x260)), 0x78));
            for (i32 index = 0; index < srd(nested, 8); ++index) {
                if (!instantiate(at(rd(nested, 0xc)) + static_cast<u32>(index) * 0x174u, e, 0xffffffffu))
                    v1020bbf0 += 0x400;
                if (platform.status() & 0x10u) return false;
            }
        }
        if ((input.g1022af98 & 0x80u) && g1020c574 == 0 && e) {
            orw(e, 0x60, 1);
            g1020c574 = word_of(e);
        }
        if (ordinal == 0 && std::memcmp(identity + 0x10, "EMPTY", 6) == 0) g1020c588 = e ? word_of(e) : 0u;
    }
    // One-based compact parent links (record+ec -> actor+268), no range validation.
    auto* record = at(rd(descriptor, 0xc));
    for (i32 index = 0; index < srd(descriptor, 8); ++index, record += 0x174) {
        const i32 parent = srd(record, 0xec);
        const u32 actor = rd(record, 0);
        if (parent <= 0 || !actor || rd(at(actor), 0x268)) continue;
        wr(at(actor), 0x268, rd(at(rd(descriptor, 0xc)) + static_cast<u32>(parent) * 0x174u - 0x174u, 0));
    }
    level_render_passes(spatial, memory_);     // 10065eb0
    if (input.v1020bdf4 > 0 && input.v1020bdf4 < 0x2000) {
        // 100647f0(*1020c65c): allocation through 100387a0(0x130014).
        if (world.g1022afb8 != 0 && (input.g105bc958 & 0x1000u) && g105bc7b4 == 0) {
            auto* buffer = memory_.object_allocate((0x130014u + 4u) & ~3u, 0x130014u);
            if (!buffer) unported("100387a0 failure report 0x3ed is not ported");
            g105bc7b4 = word_of(buffer);
        }
    }
    g1022c868 = 1;
    g1022c86c = 0;
    if (input.g1022afe8 == 2) v1020bf7c = 0x1000;
    g1022bdb0 = 0;
    progress(1);
    platform.log("...ok\nLevelReady at %3.3f", input.elapsed_clock()); // 1004320c..1004321e
    echo();
    if (input.g10200a54 != 0) unported("10018840 on_level_load compiled event call (10018740) is not ported");
    return true;
}

} // namespace supercan
