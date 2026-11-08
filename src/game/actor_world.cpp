// WMB branch of resource acquisition: 1006f750 -> 1006aee0 -> 1006f4d0 -> 1002a790 -> 1006ef30.
// Static decodes: analysis/ghidra/native-actor-source/canonical-static-decode/wmb_*.objdump.txt
// and ground-evidence machine 1006ef30/1006e4a0.
#include "game/actor_resource.hpp"
#include "game/actor_canonical.hpp"
#include "game/numeric.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <string>

namespace supercan {
namespace {
[[noreturn]] void unported(const char* address, const std::string& what) {
    throw std::runtime_error(std::string(address) + ": " + what + " is not ported");
}
std::uint32_t get(const void* record, std::uint32_t offset) { return actor_record_word(record, offset); }
std::int32_t sget(const void* record, std::uint32_t offset) { return std::bit_cast<std::int32_t>(get(record, offset)); }
void put(std::byte* record, std::uint32_t offset, std::uint32_t value) { std::memcpy(record + offset, &value, 4); }
std::uint32_t word_of(const void* pointer) {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(pointer));
}
// FLD m32; FSTP m32 under the live x87 state (quiets signaling NaNs).
void x87_move(void* destination, const void* source) {
    asm volatile("flds %1; fstps %0" : "=m"(*static_cast<float*>(destination))
                 : "m"(*static_cast<const float*>(source)) : "st", "memory");
}
// FILD m32; FSTP m32.
void x87_integer(void* destination, std::int32_t value) {
    asm volatile("fildl %1; fstps %0" : "=m"(*static_cast<float*>(destination)) : "m"(value) : "st", "memory");
}
// FLD left; FLD right; FCOMPP; FNSTSW AX: AH of comparing right (ST0) with left (ST1).
std::uint8_t x87_compare(const void* left, const void* right) {
    std::uint16_t status;
    asm volatile("flds %1; flds %2; fcompp; fnstsw %0" : "=a"(status)
                 : "m"(*static_cast<const float*>(left)), "m"(*static_cast<const float*>(right))
                 : "st", "st(1)", "memory");
    return static_cast<std::uint8_t>(status >> 8);
}
bool below(std::uint8_t ah) { return std::popcount(static_cast<unsigned>(ah & 5u)) == 1; } // TEST AH,5; JP skips
bool above(std::uint8_t ah) { return (ah & 0x41u) == 0; }                                 // TEST AH,41; JNZ skips
// 1006ae10: int3 colour vector from a packed RGB word.
void color(std::int32_t* vector, std::uint32_t value) {
    vector[0] = static_cast<std::int32_t>((value & 0xffu) << 10);
    vector[1] = static_cast<std::int32_t>((value & 0xff00u) * 4u);
    vector[2] = (std::bit_cast<std::int32_t>(value) >> 6) & 0x3fc00;
}
// 10078150: copy at most limit-1 bytes, always terminate.
void bounded_copy(std::byte* destination, const std::uint8_t* source, int limit) {
    auto value = *source;
    while (value && --limit >= 1) {
        *destination++ = static_cast<std::byte>(value);
        value = *++source;
    }
    *destination = std::byte{};
}
// 1006e4a0 entity tail shared by OLD/NEW: be04 flag, then record bounds (+5c..+70) per axis max/min.
void entity_bounds(std::byte* record, std::byte* entity, std::uint32_t be04) {
    if (be04) put(entity, 0xdc, get(entity, 0xdc) | 0x10000000u);
    for (std::uint32_t axis = 0; axis < 12; axis += 4) {
        if (above(x87_compare(record + 0x68 + axis, entity + 4 + axis))) x87_move(record + 0x68 + axis, entity + 4 + axis);
        if (below(x87_compare(record + 0x5c + axis, entity + 4 + axis))) x87_move(record + 0x5c + axis, entity + 4 + axis);
    }
}
// 1006c720: authored int16 leaf bound with the source's +-29000 wrap fold, then FILD/FSTP.
std::int32_t leaf_bound(std::int16_t value) {
    if (value > 0x7148) return value * 1024 - 0x1c4aeb8;
    if (value < -29000) return value * 1024 + 0x1c4aeb8;
    return value;
}

struct Wmb {
    std::span<const std::uint8_t> file;
    const std::uint8_t* at(std::uint32_t offset, std::uint32_t length) const {
        if (offset > file.size() || length > file.size() - offset)
            throw std::runtime_error("1006ef30: WMB read outside the acquired file at byte " + std::to_string(offset));
        return file.data() + offset;
    }
    std::uint32_t u32(std::uint32_t offset) const { return get(at(offset, 4), 0); }
    std::uint32_t list_offset(unsigned list) const { return u32(4 + list * 8); }
    std::uint32_t list_length(unsigned list) const { return u32(8 + list * 8); }
};
} // namespace

const std::byte* ActorWorldResource::descriptor() const noexcept { return actor_word_pointer(get(identity_, 0x78)); }
std::uint32_t ActorWorldResource::flags() const noexcept { return get(identity_, 0); }
void ActorWorldResource::borrow() {
    if (!ready_) throw std::logic_error("actor world acquisition is incomplete");
    if (borrowers_ == UINT32_MAX) throw std::overflow_error("actor resource borrower overflow");
    ++borrowers_;
}
void ActorWorldResource::unborrow() {
    if (!borrowers_) throw std::logic_error("actor resource borrower underflow");
    --borrowers_;
}

ActorWorldResource& ActorResources::import_world(std::string_view name, std::uint32_t mode, ActorWorldEngine& engine) {
    if (auto* existing = find_world(name)) { // 1006f4d0: flags bit0 clear returns the record untouched
        if (!existing->ready_) throw std::logic_error("actor world retains an incomplete acquisition");
        return *existing;
    }
    // 1006f750: newly loaded "_0." names fetch LOD alternates _1./_2./_3.
    if (name.find("_0.") != std::string_view::npos) unported("1006f750", "world LOD alternate acquisition");
    auto owned = std::make_unique<ActorWorldResource>();
    auto& result = *owned;
    result.identity_ = cache_record(name, 1u); // 1006aee0
    worlds_.push_back(std::move(owned));
    auto* identity = result.identity_;
    if (mode & 4u) put(identity, 0, get(identity, 0) | 0x100u);
    if (name.front() == '*' || name.front() == '^') unported("1006f4d0", "'*'/'^' resource delegation 1006ded0/10070470");
    const char* stored = result.name();
    if ((mode & 4u) && !std::strstr(stored, ".WMB")) unported("1006f4d0", "mode4 non-WMB delegate 1006f3d0");
    const char* dot = std::strrchr(stored, '.'); // 10078450 extension, then __stricmp "WMB"
    if (!dot || std::strlen(dot) >= 5 || std::strcmp(dot + 1, "WMB") != 0)
        throw std::invalid_argument("import_world requires a .WMB resource");
    {
        const auto source = resources_.get(name); // 1002a790; 10038800 disposes it after conversion
        convert_world(result, source.bytes, engine);
    }
    // Nonlevel descriptor+90 node substitution is unreachable: 1006e280 refuses nonzero block counts.
    if (*engine.v1020bde0 & 0x800u) unported("1006f4d0", "material binding 10078340/1001e460");
    put(identity, 0, get(identity, 0) & ~1u);
    result.ready_ = true;
    return result;
}

void ActorResources::convert_world(ActorWorldResource& resource, std::span<const std::uint8_t> bytes,
                                   ActorWorldEngine& engine) {
    auto& platform = memory_.platform();
    std::byte* record = resource.identity_;
    const Wmb wmb{bytes};
    const auto level = [&] { return (get(record, 0) & 0x100u) != 0; };
    const auto allocate = [&](std::uint32_t size) {
        auto* pointer = static_cast<std::byte*>(memory_.allocate(size, 0)); // 1004c330(size,0)
        if (pointer) resource.allocations_.push_back(pointer);
        return pointer;
    };
    const auto require = [](const void* pointer, const char* address) {
        if (!pointer) throw std::runtime_error(std::string(address) + ": 1004c330 returned null; source writes through it");
    };
    const auto log_echo = [&] { // 10019520 tail: SendMessageA(1020c660,0x1516) while 1022afb8==0
        if (!engine.g1022afb8 && platform.has_log()) unported("10019520", "console echo SendMessageA");
    };
    const auto progress = [&] { // 1001a540
        if (engine.g10200a84 && (config_.engine_flags & 0x400000u)) unported("1001a540", "progress event dispatch");
    };
    const auto ftol = [&](long double value) { return stored_double_to_signed(value, engine.conversion_sse2); };
    const auto malformed = [&](const char* address) -> void { // 1001ba60(0x44d, name)
        throw std::runtime_error(std::string(address) + ": error 0x44d malformed WMB list in " + resource.name());
    };

    // 1006ef30
    put(record, 0, get(record, 0) | 0x10u);
    if (bytes.size() < 4 || std::memcmp(bytes.data(), "WMB", 3) != 0)
        throw std::runtime_error("1006ef30: error 0x453 not a WMB file: " + std::string(resource.name()));
    std::int32_t version;
    switch (bytes[3]) {
    case '2': version = 1; break;
    case '3': version = 3; break;
    case '4': version = 4; break;
    case '5': version = 5; break;
    case '6': version = 6; break;
    case '7': version = 7; break;
    default: throw std::runtime_error("1006ef30: error 0x453 unsupported WMB version (stale 105bcae4)");
    }
    wmb.at(0, 0xa4);
    std::byte* d = allocate(0x15c);
    require(d, "1006ef30");
    put(record, 0x78, word_of(d));
    bool lightmaps = false, terrain = false; // 105bcaa0 / 105bcaa4
    if (level()) {
        engine.g1022be04 = engine.g1022be18 = engine.g1022be0c = engine.g1022be1c = engine.g1022be00 = 0;
        put(record, 0x68, std::bit_cast<std::uint32_t>(5000.f));
        for (std::uint32_t offset : {0x5cu, 0x60u, 0x64u}) put(record, offset, std::bit_cast<std::uint32_t>(-5000.f));
        for (std::uint32_t offset : {0x6cu, 0x70u}) put(record, offset, std::bit_cast<std::uint32_t>(5000.f));
        // 1006b700 (list0)
        if (wmb.list_length(0)) {
            const auto offset = wmb.list_offset(0);
            std::memcpy(engine.palette->data(), wmb.at(offset + 0x10, 768), 768);
            if (engine.g1020c65c) unported("1006a780", "render palette policy 100335d0");
            if (wmb.u32(offset + 8) > 6u) {
                for (unsigned i = 0; i < 4; ++i) engine.g105bca6c[i] = wmb.u32(offset + 0x2c310u + i * 4u);
                engine.g105bca6c[4] = 0;
                for (unsigned i = 0; i < 4; ++i) color(engine.fog_vectors[i], engine.g105bca6c[i]);
            }
        }
    }

    // 1006e4a0 (list15)
    put(d, 8, 0); put(d, 0, 0); put(d, 0x18, 0); put(d, 0x10, 0);
    if (level()) { engine.g1022bdfc = 0; engine.g1022bdf4 = 0; }
    const auto path_storage = [&](std::int32_t authored) { // 1006e430
        if (!level()) return;
        const std::int32_t capacity = *engine.v1020bee4 >> 10;
        const std::int32_t paths = engine.g1022bdf4 > capacity ? engine.g1022bdf4 : capacity;
        const std::uint32_t hundred = static_cast<std::uint32_t>(capacity) * 100u;
        const std::int32_t points = engine.g1022bdfc > std::bit_cast<std::int32_t>(hundred) ? engine.g1022bdfc : std::bit_cast<std::int32_t>(hundred);
        const std::uint32_t nodes = authored > std::bit_cast<std::int32_t>(hundred) ? static_cast<std::uint32_t>(authored) : hundred;
        engine.g1022bdf0 = word_of(memory_.allocate(static_cast<std::uint32_t>(paths) * 0x2cu + nodes * 0xcu, 0));
        engine.g1022bdf8 = word_of(memory_.allocate(static_cast<std::uint32_t>(points) << 4, 0));
    };
    if (!wmb.list_length(15)) {
        path_storage(0);
    } else {
        const auto base = wmb.list_offset(15);
        const auto count = std::bit_cast<std::int32_t>(wmb.u32(base));
        const auto object = [&](std::int32_t index) { return base + wmb.u32(base + 4u + static_cast<std::uint32_t>(index) * 4u); };
        for (std::int32_t i = 0; i < count; ++i) {
            switch (wmb.u32(object(i))) {
            case 1: put(d, 0, get(d, 0) + 1); break;
            case 2: put(d, 0x10, get(d, 0x10) + 1); break;
            case 3: case 7: put(d, 8, get(d, 8) + 1); break;
            case 4: put(d, 0x18, get(d, 0x18) + 1); break;
            case 6: unported("1006e4a0", "path objects (10153b20 node counts, vec_dist 10005440 edges)");
            case 8: put(d, 0x20, get(d, 0x20) + 1); break;
            default: break;
            }
        }
        platform.log("\n%d entities %d cameras %d lights %d sounds %d paths\n",
                     sget(d, 8), sget(d, 0), sget(d, 0x10), sget(d, 0x18), engine.g1022bdf4);
        log_echo();
        std::byte* cameras = sget(d, 0) > 0 ? allocate(get(d, 0) * 0x38u) : nullptr;
        put(d, 4, word_of(cameras));
        std::byte* lights = sget(d, 0x10) > 0 ? allocate(get(d, 0x10) * 0x24u) : nullptr;
        put(d, 0x14, word_of(lights));
        std::byte* entity = sget(d, 8) > 0 ? allocate(get(d, 8) * 0x174u) : nullptr;
        put(d, 0xc, word_of(entity));
        if (level()) engine.g1022be20 = word_of(entity);
        std::byte* sounds = sget(d, 0x18) > 0 ? allocate(get(d, 0x18) << 6) : nullptr;
        put(d, 0x1c, word_of(sounds));
        const auto regions = sget(d, 0x20) > 0x100 ? get(d, 0x20) : 0x100u;
        std::byte* region = allocate(regions * 0x38u);
        put(d, 0x24, word_of(region));
        path_storage(0);
        for (std::int32_t i = 0; i < count; ++i) {
            const auto offset = object(i);
            const auto type = wmb.u32(offset);
            const auto copy = [&](std::byte*& cursor, std::uint32_t size) { // REP MOVSD
                require(cursor, "1006e4a0");
                std::memcpy(cursor, wmb.at(offset, size), size);
                cursor += size;
            };
            switch (type) {
            case 1: copy(cameras, 0x38); break;
            case 2: copy(lights, 0x24); break;
            case 8: copy(region, 0x38); break;
            case 3: {
                const auto* s = wmb.at(offset, 0x88);
                require(entity, "1006e4a0");
                std::memcpy(entity + 0x28, s + 0x28, 0x14);
                if (s[0x48] == 0) {
                    std::memcpy(entity + 0x49, s + 0x3c, 0xc);
                    entity[0x55] = static_cast<std::byte>(s[0x48]);
                    std::memcpy(entity + 0x6a, s + 0x49, 0x14);
                } else {
                    bounded_copy(entity + 0x49, s + 0x3c, 0x21);
                }
                put(entity, 0, static_cast<std::uint32_t>(i));
                for (std::uint32_t at = 4; at < 0x28; at += 4) x87_move(entity + at, s + at);
                // Scale: any axis < 0 or > 256 (unordered keeps) reloads all three from 101f4e9c.
                const float zero = 0.f, limit = 256.f;
                for (std::uint32_t at = 0x1c; at < 0x28; at += 4) {
                    if (below(x87_compare(&zero, entity + at)) || below(x87_compare(entity + at, &limit)))
                        for (std::uint32_t axis = 0; axis < 12; axis += 4)
                            x87_move(entity + 0x1c + axis, &engine.default_scale[axis / 4]);
                }
                x87_move(entity + 0xe0, s + 0x84);
                put(entity, 0xe4, std::bit_cast<std::uint32_t>(50.f)); // FLD/FSTP 10192af0
                put(entity, 0xdc, get(s, 0x80));
                for (std::uint32_t at = 0; at < 0x20; at += 4) x87_move(entity + 0x8c + at, s + 0x60 + at);
                entity_bounds(record, entity, engine.g1022be04);
                entity += 0x174;
                break;
            }
            case 7:
                require(entity, "1006e4a0");
                std::memcpy(entity, wmb.at(offset, 0x174), 0x174);
                put(entity, 0, static_cast<std::uint32_t>(i));
                entity_bounds(record, entity, engine.g1022be04);
                entity += 0x174;
                break;
            case 4: unported("1006e4a0", "sound objects (10029250)");
            case 5: {
                const auto* s = wmb.at(offset, 0x3c);
                const auto flags = get(s, 0x18);
                if (version >= 6) {
                    if (flags & 1u) lightmaps = true;
                    if (flags & 0x40u) terrain = true;
                }
                put(d, 0x158, version >= 7 ? 0x100u << (s[0x21] & 31u) : 0x100u);
                put(d, 0x154, s[0x20]);
                if (!level()) break;
                float angle;
                std::memcpy(&angle, s + 0x10, 4);
                engine.v1020bec4[0] = ftol(static_cast<long double>(angle) * 1024.0L);
                std::memcpy(&angle, s + 0x14, 4);
                engine.v1020bec4[1] = ftol(static_cast<long double>(angle) * 1024.0L);
                if (version < 6) break;
                if (!(flags & 2u)) engine.g1022be04 = 1;
                if (flags & 4u) engine.g1022be0c = 1;
                if (*engine.v1020bbc8 >= 0x1c00) {
                    if (get(s, 0x28)) color(engine.v1020bd9c, get(s, 0x28));
                    if (get(s, 0x24)) color(engine.v1020bec0, get(s, 0x24));
                }
                if (flags & 0x20u) {
                    for (unsigned c = 0; c < 4; ++c) engine.g105bca6c[c] = get(s, 0x2c + c * 4);
                    for (unsigned c = 0; c < 4; ++c) color(engine.fog_vectors[c], engine.g105bca6c[c]);
                    engine.g105bca6c[4] = 0;
                }
                break;
            }
            default: malformed("1006e4a0");
            }
        }
    }
    if (level()) progress();

    // 1006bf40 (list16)
    if (lightmaps && wmb.list_length(16)) {
        const auto length = wmb.list_length(16);
        put(d, 0x150, 3);
        auto* pixels = allocate(length);
        put(d, 0x14c, word_of(pixels));
        if (pixels) {
            std::memcpy(pixels, wmb.at(wmb.list_offset(16), length), length);
            const auto side = get(d, 0x158);
            const auto divisor = std::bit_cast<std::int32_t>(side * side * 3u);
            const auto dividend = std::bit_cast<std::int32_t>(length);
            if (!divisor || (divisor == -1 && dividend == INT32_MIN))
                throw std::runtime_error("1006bf40: IDIV by the lightmap extent faults");
            const auto count = dividend / divisor;
            put(d, 0x80, static_cast<std::uint32_t>(count));
            if (count) {
                engine.g1022be1c = 1;
                auto* maps = allocate(static_cast<std::uint32_t>(count) * 100u);
                put(d, 0x84, word_of(maps));
                for (std::int32_t i = 0; maps && i < sget(d, 0x80); ++i, maps += 100) {
                    const auto extent = get(d, 0x158);
                    put(maps, 0, 0xffffffffu);
                    put(maps, 0xc, extent);
                    put(maps, 0x10, extent);
                    put(maps, 0x14, 3);
                    put(maps, 0x1c, extent * extent * static_cast<std::uint32_t>(i) * 3u + get(d, 0x14c));
                    put(maps, 0x20, 0x10000000u);
                }
            }
        }
    }
    if (level()) progress();
    // 1006c0e0 (list19) keeps file-buffer pixel pointers in 32-bit words.
    if (terrain && wmb.list_length(19)) unported("1006c0e0", "terrain lightmaps");
    if (level()) progress();
    platform.log(" %d lmaps", sget(d, 0x88) + sget(d, 0x80));
    log_echo();
    // 1006afd0 (list2)
    if (!wmb.list_length(2)) {
        put(d, 0x7c, 0);
    } else {
        const auto count = wmb.u32(wmb.list_offset(2));
        put(d, 0x78, count);
        auto* table = allocate(count * 4u);
        put(d, 0x7c, word_of(table));
        if (table && std::bit_cast<std::int32_t>(count) > 0) unported("1006afd0", "WMB texture records");
    }
    if (level()) progress();
    if (wmb.list_length(6)) unported("1006bab0", "WMB materials");
    platform.log(" %d textures", sget(d, 0x78));
    log_echo();
    // 1006e280 (list17)
    if (version >= 7 && wmb.list_length(17)) {
        const auto count = wmb.u32(wmb.list_offset(17));
        put(d, 0x90, count);
        if (count) unported("1006e280", "block mesh conversion 1006d770 (" + std::to_string(std::bit_cast<std::int32_t>(count)) + " blocks)");
        put(d, 0x94, 0); // 1004c330(0) is null: source returns 0 before its loop
    }
    // 1006cd00 (list1)
    if (wmb.list_length(1) % 0x14u) malformed("1006cd00");
    if (wmb.list_length(1)) unported("1006cd00", "BSP planes");
    put(d, 0x2c, 0); put(d, 0x28, 0);
    if (!get(d, 0x90)) {
        if (wmb.list_length(3) / 0xcu) unported("1006b8b0", "BSP vertices");
        put(d, 0x3c, 0); put(d, 0x38, 0);
        if (wmb.list_length(12)) unported("1006be50", "BSP edges");
        if (wmb.list_length(13) & 3u) malformed("1006cc80");
        if (wmb.list_length(13)) unported("1006cc80", "BSP surface edges");
        put(d, 0x64, 0); put(d, 0x60, 0);
        if (wmb.list_length(7)) unported("1006c1f0", "BSP faces");
    }
    if (wmb.list_length(11)) unported("1006cb70", "BSP mark surfaces");
    // 1006b860 (list4)
    if (!wmb.list_length(4)) {
        put(d, 0x148, 0);
    } else {
        auto* visibility = allocate(wmb.list_length(4));
        require(visibility, "1006b860");
        put(d, 0x148, word_of(visibility));
        std::memcpy(visibility, wmb.at(wmb.list_offset(4), wmb.list_length(4)), wmb.list_length(4));
    }
    // 1006c720 (list10)
    if (const auto length = wmb.list_length(10)) {
        const std::uint32_t stride = version >= 3 ? 0x24 : 0x1c;
        if (length % stride) malformed("1006c720");
        const auto count = length / stride;
        auto* leaf = allocate(count * 0x34u);
        put(d, 0x34, word_of(leaf));
        put(d, 0x30, count);
        const auto* s = wmb.at(wmb.list_offset(10), count * stride);
        for (std::uint32_t i = 0; i < count; ++i, s += stride, leaf += 0x34) {
            require(leaf, "1006c720");
            const auto half = [&](std::uint32_t at) { std::int16_t v; std::memcpy(&v, s + at, 2); return v; };
            const auto uhalf = [&](std::uint32_t at) { std::uint16_t v; std::memcpy(&v, s + at, 2); return v; };
            x87_integer(leaf + 0x8, leaf_bound(half(0x8)));
            x87_integer(leaf + 0x14, leaf_bound(half(0xe)));
            x87_integer(leaf + 0xc, leaf_bound(half(0xa)));
            x87_integer(leaf + 0x18, leaf_bound(half(0x10)));
            x87_integer(leaf + 0x10, leaf_bound(half(0xc)));
            x87_integer(leaf + 0x1c, leaf_bound(half(0x12)));
            auto contents = get(s, 0);
            if (std::bit_cast<std::int32_t>(contents) < 0) {
                contents &= 0xfffffff2u;
                if (contents & 0x10u) contents = 0xffffff00u;
            }
            put(leaf, 0, contents);
            const auto marks = get(d, 0x74);
            put(leaf, 0x28, marks + (version >= 3 ? get(s, 0x1c) : uhalf(0x14)) * 4u);
            put(leaf, 0x2c, version >= 3 ? get(s, 0x20) : uhalf(0x16));
            put(leaf, 0x24, get(s, 4) == 0xffffffffu ? 0u : get(d, 0x148) + get(s, 4));
        }
    }
    if (wmb.list_length(5)) unported("1006c490", "BSP nodes (1006be20)");
    if (wmb.list_length(9)) unported("1006c9c0", "BSP clip nodes");
    // 1006b9a0 (list14): three hull records; only the first model is read.
    for (std::uint32_t hull = 0; hull < 3; ++hull) d[0xec + hull * 0x2c] = std::byte{1};
    if (const auto length = wmb.list_length(14)) {
        if (length % 0xa0u) malformed("1006b9a0");
        const auto* model = wmb.at(wmb.list_offset(14), 0xa0);
        put(d, 0x30, get(model, 0x94));
        put(d, 0xa0, get(model, 0x24));
        for (std::uint32_t hull = 0; hull < 3; ++hull) {
            auto* h = d + hull * 0x2c;
            put(h, 0xcc, get(model, 0x28 + hull * 4));
            put(h, 0xd0, get(d, 0x68) - 1u);
            for (std::uint32_t axis = 0; axis < 12; axis += 4) {
                const auto low = sget(model, 0x40 + hull * 12 + axis), high = sget(model, 0x70 + hull * 12 + axis);
                x87_integer(h + 0xd4 + axis, low);
                x87_integer(h + 0xe0 + axis, high);
                if (low < high) h[0xec] = std::byte{};
            }
        }
    }
    if (level()) {
        if (*engine.v1020bc08 & 0x800u) {
            float values[6];
            std::memcpy(values, record + 0x5c, sizeof values);
            platform.log("\nSize %.0fx%.0fx%.0f",
                         static_cast<double>(static_cast<long double>(values[3]) - values[0]),
                         static_cast<double>(static_cast<long double>(values[4]) - values[1]),
                         static_cast<double>(static_cast<long double>(values[5]) - values[2]));
            log_echo();
        }
        progress();
    }
    // 1006b5e0: 10035ce0(ECX=bitmap, EDX=0) per lightmap; device gates closed return 0.
    const auto realize = [&](const std::byte* bitmap) {
        if (engine.g10228fbc && engine.g1022afb8 && bitmap) unported("10035ce0", "bitmap realization 10034940");
    };
    if (auto* maps = actor_word_pointer(get(d, 0x84)))
        for (std::int32_t i = 0; i < sget(d, 0x80); ++i, maps += 100) realize(maps);
    if (auto* maps = actor_word_pointer(get(d, 0x8c)))
        for (std::int32_t i = 0; i < sget(d, 0x88); ++i, maps += 100) { realize(maps); put(maps, 0x1c, 0); }
    // The +78 texture pass of 1006b5e0 and 1006b310's animation chains are empty: 1006afd0 refused textures.
    if (level()) progress();
    // 1006cad0
    for (std::uint32_t at = 0xa8; at <= 0xbc; at += 4) put(d, at, 0);
    put(d, 0x9c, get(d, 0x2c));
    put(d, 0xa0, 0);
    const auto nodes = sget(d, 0x48);
    auto* tail = allocate(static_cast<std::uint32_t>(nodes) << 4);
    put(d, 0xa4, static_cast<std::uint32_t>(nodes - 1));
    put(d, 0x98, word_of(tail));
    if (nodes > 0) unported("1006cad0", "hull node conversion 10071700");
    if (!level()) return;
    // 1006ef30 mode4 tail: exchange hull0/hull1 bounds with the engine vectors (x -1024 / x -1/1024).
    for (std::uint32_t axis = 0; axis < 3; ++axis) {
        const auto at = axis * 4;
        for (std::uint32_t hull = 0; hull < 2; ++hull) {
            auto* h = d + hull * 0x2c;
            auto* maximum = engine.hull_vectors[hull * 2];
            auto* minimum = engine.hull_vectors[hull * 2 + 1];
            if (h[0xec] == std::byte{}) {
                float value;
                std::memcpy(&value, h + 0xe0 + at, 4);
                maximum[axis] = ftol(static_cast<long double>(value) * -1024.0L);
                std::memcpy(&value, h + 0xd4 + at, 4);
                minimum[axis] = ftol(static_cast<long double>(value) * -1024.0L);
            } else {
                const float high = static_cast<float>(static_cast<long double>(maximum[axis]) * -0x1p-10L);
                std::memcpy(h + 0xe0 + at, &high, 4);
                const float low = static_cast<float>(static_cast<long double>(minimum[axis]) * -0x1p-10L);
                std::memcpy(h + 0xd4 + at, &low, 4);
            }
        }
    }
}

void ActorResources::retire(ActorWorldResource& resource) {
    if (resource.borrowers_) throw std::logic_error("actor world still has live borrowers");
    const auto found = std::find_if(worlds_.begin(), worlds_.end(), [&](const auto& item) { return item.get() == &resource; });
    if (found == worlds_.end()) throw std::invalid_argument("actor world belongs to another resource owner");
    destroy(resource);
    worlds_.erase(found);
}
void ActorResources::destroy(ActorWorldResource& resource) {
    for (auto* allocation : resource.allocations_) memory_.release(allocation);
    resource.allocations_.clear();
    resource.ready_ = false;
}

} // namespace supercan
