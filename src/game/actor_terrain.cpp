#include "game/actor_terrain.hpp"
#include "game/actor_canonical.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace supercan {
namespace {
using u32 = std::uint32_t;
using i32 = std::int32_t;

u32 word(const void* record, u32 offset) noexcept { return actor_record_word(record, offset); }
i32 signed_word(const void* record, u32 offset) noexcept { return std::bit_cast<i32>(word(record, offset)); }
std::byte* pointer(const void* record, u32 offset) noexcept { return actor_word_pointer(word(record, offset)); }
std::uint16_t half(const std::byte* source) noexcept {
    std::uint16_t value;
    std::memcpy(&value, source, sizeof value);
    return value;
}
// FLD32/FSTP32 transport (quiets signalling NaNs, honours the live x87 state).
void x87_store(float& destination, const float& source) noexcept {
    asm volatile("flds %1; fstps %0" : "=m"(destination) : "m"(source) : "st", "memory");
}
void x87_store(float& destination, const std::byte* source) noexcept {
    asm volatile("flds (%1); fstps %0" : "=m"(destination) : "r"(source) : "st", "memory");
}
u32 saturated_multiply4(u32 value) noexcept { return value > 0x3fffffffU ? 0xffffffffU : value * 4; }
[[noreturn]] void invalid_parameter(const char* site) {
    throw std::runtime_error(std::string(site) + ": checked-iterator failure reaches 1015a6cb "
                             "(CRT invalid-parameter services are not ported)");
}

// 1005d9f0 through the live ActorResources CPU receiver (no D3D device).
ActorModelResource& model_of(ActorResources& resources, const std::byte* type) {
    auto* resource = resources.find_model(std::string_view(reinterpret_cast<const char*>(type + 16)));
    if (!resource || resource->identity() != type)
        throw std::invalid_argument("canonical node/record is not an imported ActorResources model identity");
    return *resource;
}
// 1005da80: CPU G+58 receivers have no G+20 COM object, so nothing is released.
void unlock(const std::byte* type) {
    const auto* geometry = pointer(type, 0x78);
    if (word(geometry, 0x58) && word(geometry, 0x20))
        throw std::runtime_error("1005da80 COM unlock of the G+20 receiver is not ported");
}

// 10110020/10092ee0 at pos == end (the only position these owners use). The
// source value is captured before the count test, so an aliasing source is
// unaffected by reallocation.
template <class T, class Store>
void insert_end(ActorMemory& memory, ActorSourceVector<T>& vector, u32 count, const T* source, Store store) {
    T captured;
    store(captured, *source);
    if (count == 0) return;
    const u32 used = vector.size();
    if (0x3fffffffU - used < count)
        throw std::length_error("10111100 vector<T> too long: CRT exception services are not ported");
    const u32 capacity = vector.begin ? static_cast<u32>(vector.capacity - vector.begin) : 0;
    if (capacity >= used + count) {
        // No-growth branch: 10087dd0/10092eb0 fill the tail, then end is published.
        for (u32 i = 0; i != count; ++i) store(vector.end[i], captured);
        vector.end += count;
        return;
    }
    u32 grown = 0x3fffffffU - (capacity >> 1) < capacity ? 0 : capacity + (capacity >> 1);
    if (grown < used + count) grown = used + count;
    const std::uint64_t bytes = std::uint64_t{grown} * sizeof(T);
    if (bytes > std::numeric_limits<u32>::max())
        throw std::length_error("native source-vector element exceeds the 10049ea0 byte domain");
    // 10049ea0 -> 1015a0a1 throwing allocation; no null result.
    auto* storage = static_cast<T*>(memory.heap_allocate(static_cast<u32>(bytes)));
    if (used) std::memcpy(storage, vector.begin, std::size_t{used} * sizeof(T)); // 10087da0
    for (u32 i = 0; i != count; ++i) store(storage[used + i], captured);
    memory.heap_release(vector.begin); // CRT free after all copies; null skipped
    vector.capacity = storage + grown;
    vector.end = storage + used + count;
    vector.begin = storage;
}
template <class T>
void assign(T& destination, const T& source) noexcept { destination = source; }
void assign_float(float& destination, const float& source) noexcept { x87_store(destination, source); }

// 1014d160 range erase from `first` to end: no storage release, capacity kept.
template <class T>
void erase_tail(ActorSourceVector<T>& vector, T* first) {
    if (!vector.begin || vector.begin > vector.end || first > vector.end) invalid_parameter("1014d160 erase");
    vector.end = first;
}
// 1008c8b0(count, value 0).
void resize(ActorMemory& memory, ActorSourceVector<ActorBody*>& vector, u32 count) {
    const u32 size = vector.size();
    ActorBody* value = nullptr;
    if (size < count) insert_end(memory, vector, count - size, &value, assign<ActorBody*>);
    else if (count < size) erase_tail(vector, vector.begin + count);
}

// 100858e0: ordered maxima, then minima; point load precedes the live bound.
void expand_bounds(FloatVector& minimum, FloatVector& maximum, const FloatVector& point) {
    for (std::size_t i = 0; i != 3; ++i)
        asm volatile("flds %1; flds %0; fcompp; fnstsw %%ax; testb $5, %%ah; jp 1f\n\t"
                     "flds %1; fstps %0\n\t"
                     "1:"
                     : "+m"(maximum[i]) : "m"(point[i]) : "ax", "cc", "st", "st(1)", "memory");
    for (std::size_t i = 0; i != 3; ++i)
        asm volatile("flds %1; flds %0; fcompp; fnstsw %%ax; testb $0x41, %%ah; jnz 1f\n\t"
                     "flds %1; fstps %0\n\t"
                     "1:"
                     : "+m"(minimum[i]) : "m"(point[i]) : "ax", "cc", "st", "st(1)", "memory");
}

// 10087ef0 / 10087f90 / 10087e90 over the live +54 chain.
u32 global_vertex_count(const std::byte* head) {
    u32 total = 0;
    for (const auto* node = head; node; node = pointer(node, 0x54)) {
        const auto* geometry = pointer(node, 0x78);
        total += word(geometry, 0x40) ? word(geometry, 0x40) : word(geometry, 0x44);
    }
    return total;
}
u32 global_triangle_count(const std::byte* head) {
    u32 total = 0;
    for (const auto* node = head; node; node = pointer(node, 0x54)) total += word(pointer(node, 0x78), 0x64);
    return total;
}
u32 node_count(const std::byte* head) {
    i32 count = 0;
    for (const auto* node = head; node; node = pointer(node, 0x54)) ++count;
    return static_cast<u32>(count);
}
std::span<const std::byte> bytes(const void* data, std::uint64_t size) {
    return {static_cast<const std::byte*>(data), static_cast<std::size_t>(size)};
}
} // namespace

ActorLinkedTerrain::ActorLinkedTerrain(ActorRuntime& runtime_, std::byte* head_, void* owner_)
    : runtime(runtime_), head(head_), owner(owner_) {}

ActorLinkedTerrain::~ActorLinkedTerrain() {
    // Native session order: borrowing targets before the arrays (10085ac0).
    release_targets();
    if (auto* captured = body) {
        runtime.delete_body(captured);
        runtime.memory().heap_release(vertices);
        runtime.memory().heap_release(indices);
    } // A null Body skips both copied-buffer frees, exactly as 10085ac0.
    body = nullptr;
    indices = nullptr;
    vertices = nullptr;
    runtime.memory().heap_release(targets.begin);
}

ActorBody* ActorLinkedTerrain::target(std::uint32_t ordinal) const {
    if (!targets.begin || ordinal >= targets.size()) invalid_parameter("10087240");
    return targets.begin[ordinal];
}

void ActorLinkedTerrain::release_targets() {
    // 10084020 count is reread after every deletion.
    for (i32 ordinal = 0; ordinal < static_cast<i32>(targets.size()); ++ordinal)
        runtime.delete_body(target(static_cast<u32>(ordinal)));
    resize(runtime.memory(), targets, 0);
}

void ActorLinkedTerrain::publish() {
    if (body || vertices || indices)
        throw std::logic_error("10088330 republication would overwrite live +08/+38/+3c without release; "
                               "native owner refuses the source leak");
    FloatVector extent, clamped;
    // 1008833f..100883ab: extents, then nonpositive/unordered copies become 1.
    asm volatile(
        "flds 0(%[hi]); fsubs 0(%[lo]); fstps 0(%[e])\n\t"
        "flds 4(%[hi]); fsubs 4(%[lo]); fstps 4(%[e])\n\t"
        "flds 8(%[hi]); fsubs 8(%[lo]); fstps 8(%[e])\n\t"
        "flds 0(%[e]); fsts 0(%[c]); flds 4(%[e]); fsts 4(%[c]); flds 8(%[e]); fsts 8(%[c])\n\t"
        "fldz; fcom %%st(3); fnstsw %%ax; fstp %%st(3); testb $5, %%ah; fld1; jnp 1f\n\t"
        "fsts 0(%[c])\n\t"
        "1: fxch %%st(2); fcomp %%st(3); fnstsw %%ax; testb $0x41, %%ah; jz 2f\n\t"
        "fxch; fsts 4(%[c]); fxch\n\t"
        "2: fcomp %%st(2); fnstsw %%ax; fstp %%st(1); testb $0x41, %%ah; jz 3f\n\t"
        "fstps 8(%[c]); jmp 4f\n\t"
        "3: fstp %%st\n\t"
        "4:"
        : "=m"(extent), "=m"(clamped)
        : [hi] "r"(maximum.data()), [lo] "r"(minimum.data()),
          [e] "r"(extent.data()), [c] "r"(clamped.data()), "m"(maximum), "m"(minimum)
        : "ax", "cc", "st", "st(1)", "st(2)", "st(3)", "memory");
    FloatVector parameters;
    for (std::size_t i = 3; i-- != 0;) x87_store(parameters[i], clamped[i]);
    body = runtime.create_extent_body(parameters); // published before the count guard
    const u32 vertex_count = global_vertex_count(head);
    const u32 triangle_count = global_triangle_count(head);
    if (static_cast<i32>(vertex_count) < 3 || static_cast<i32>(triangle_count) < 1) return;
    auto& memory = runtime.memory();
    vertex_bytes = saturated_multiply4(saturated_multiply4(vertex_count));
    vertices = static_cast<float*>(memory.heap_allocate(vertex_bytes));
    index_bytes = saturated_multiply4(triangle_count * 3U);
    indices = static_cast<u32*>(memory.heap_allocate(index_bytes));
    auto* node = head; // virtual+50 -> +260
    resize(memory, targets, node_count(head));
    u32 base = 0, written = 0, ordinal = 0;
    auto* index_write = indices;
    for (; node; node = pointer(node, 0x54)) {
        runtime.resources().lock_model(model_of(runtime.resources(), node), owner);
        const auto* geometry = pointer(node, 0x78);
        for (i32 i = 0; i < signed_word(geometry, 0x44); ++i, ++written) {
            if (std::uint64_t{written} * 16U + 16U > vertex_bytes)
                throw std::runtime_error("10088330 copies mesh+44 records past its 10087ef0 global vertex "
                                         "allocation (mesh+40 sum); the source overruns the heap block");
            auto* out = vertices + std::size_t{written} * 4U;
            const auto record = static_cast<std::size_t>(i) * 64U;
            x87_store(out[0], pointer(geometry, 0x58) + record);
            x87_store(out[1], pointer(geometry, 0x58) + record + 8);
            x87_store(out[2], pointer(geometry, 0x58) + record + 4);
        }
        auto* node_indices = index_write;
        for (i32 t = 0; t < signed_word(geometry, 0x64); ++t) {
            if (reinterpret_cast<std::byte*>(index_write + 3) > reinterpret_cast<std::byte*>(indices) + index_bytes)
                throw std::runtime_error("10088330 index triples overrun the 10087f90 allocation");
            const auto triangle = static_cast<std::size_t>(t) * 6U;
            index_write[0] = half(pointer(geometry, 0x5c) + triangle + 4) + base;
            index_write[1] = half(pointer(geometry, 0x5c) + triangle + 2) + base;
            index_write[2] = half(pointer(geometry, 0x5c) + triangle) + base;
            index_write += 3;
        }
        base += word(geometry, 0x44);
        auto* shape = runtime.create_geometry();
        const u32 index_words = word(geometry, 0x64) * 3U;
        const auto offset = static_cast<std::size_t>(reinterpret_cast<std::byte*>(node_indices) -
                                                      reinterpret_cast<std::byte*>(indices));
        // 100bc8a0 -> 100bc1b0: GLOBAL vertex count before later nodes are copied.
        shape->bind(runtime.workspace(), bytes(vertices, vertex_bytes), vertex_count, 16,
                    bytes(node_indices, std::min<std::uint64_t>(std::uint64_t{index_words} * 4U, index_bytes - offset)),
                    std::bit_cast<i32>(index_words), 12);
        if (!targets.begin || ordinal >= targets.size()) invalid_parameter("10088330 target vector");
        auto* slot = targets.begin + ordinal;
        *slot = runtime.create_target(*shape);
        unlock(node);
        ++ordinal;
    }
}

ActorLevelCollection::ActorLevelCollection(ActorRuntime& runtime_, std::uint8_t own_vertices_)
    : runtime(runtime_), own_vertices(own_vertices_) {}

ActorLevelCollection::~ActorLevelCollection() {
    while (!published.empty()) {
        runtime.delete_body(published.back());
        published.pop_back();
    }
    primary_target = nullptr;
    secondary_target = nullptr;
    auto& memory = runtime.memory();
    memory.heap_release(indices.begin);
    memory.heap_release(secondary.begin);
    memory.heap_release(vertices.begin);
}

void ActorLevelCollection::reset_bounds() {
    // 10086950: binary32 10194884 (+99999) to +0/+4/+8, 10194880 (-99999) to +c/+10/+14.
    minimum = {99999.f, 99999.f, 99999.f};
    maximum = {-99999.f, -99999.f, -99999.f};
    bounds_published = true;
}

void ActorLevelCollection::append_word(ActorSourceVector<std::uint32_t>& vector, std::uint32_t value) {
    if (vector.begin && vector.end < vector.capacity) { *vector.end++ = value; return; }
    if (vector.begin > vector.end) invalid_parameter("10092830 index insertion");
    insert_end(runtime.memory(), vector, 1, &value, assign<u32>); // 101104e0 -> 10110020
}

void ActorLevelCollection::append(std::byte* record) {
    runtime.resources().lock_model(model_of(runtime.resources(), record), nullptr); // 1005d9f0(record,0)
    const auto* geometry = pointer(record, 0x78);
    const u32 base = vertices.size() / 3U;
    auto append_float = [&](const float& staged) {
        if (vertices.begin && vertices.end < vertices.capacity) { x87_store(*vertices.end++, staged); return; }
        if (vertices.begin > vertices.end) invalid_parameter("10092830 float insertion");
        insert_end(runtime.memory(), vertices, 1, &staged, assign_float); // 10093130 -> 10092ee0
    };
    for (i32 remaining = signed_word(geometry, 0x44), offset = 0; remaining > 0; --remaining, offset += 0x40) {
        const auto* source = pointer(geometry, 0x58) + offset;
        FloatVector staged, point;
        x87_store(staged[0], source);
        x87_store(staged[1], source + 8);
        x87_store(staged[2], source + 4);
        for (std::size_t i = 0; i != 3; ++i) x87_store(point[i], staged[i]);
        if (!bounds_published)
            throw std::runtime_error("105be7c0 bounds before 10086950 are not established "
                                     "(static constructor of 105be788 is unexported)");
        expand_bounds(minimum, maximum, point);
        for (const auto& value : staged) append_float(value);
    }
    const auto* ids = pointer(geometry, 0x5c);
    for (i32 remaining = signed_word(geometry, 0x64); remaining > 0; --remaining, ids += 6) {
        const u32 a = half(ids) + base, b = half(ids + 2) + base, c = half(ids + 4) + base;
        append_word(indices, c);
        append_word(indices, b);
        append_word(indices, a);
    }
    unlock(record);
}

void ActorLevelCollection::pass(std::uint32_t password) {
    u32 triangles = indices.size() / 3U;
    ActorBody** slot = &primary_target;
    if (!indices.begin || indices.size() == 0) invalid_parameter("10092540 primary index vector");
    const u32* index_source = indices.begin;
    if (password & 0xffU) {
        triangles = secondary.size() / 3U;
        slot = &secondary_target;
        if (triangles != 0) {
            if (!secondary.begin || secondary.size() == 0) invalid_parameter("10092540 secondary index vector");
            index_source = secondary.begin;
        }
    }
    if (static_cast<i32>(triangles) < 1) return;
    if (!level_context) throw std::runtime_error("10092540 dereferences a null level context 105be77c (+38/+3c)");
    u32 vertex_count = word(level_context, 0x38);
    const void* vertex_source = pointer(level_context, 0x3c);
    if (own_vertices) {
        vertex_count = vertices.size() / 3U;
        if (!vertices.begin || vertices.size() == 0) invalid_parameter("10092540 own vertex vector");
        vertex_source = vertices.begin;
    }
    published.reserve(published.size() + 1);
    auto* geometry = runtime.create_geometry();
    const u32 index_words = triangles * 3U;
    // 100bc870 -> 100bc1b0(vertices,0xc,count,indices,count*3,0xc,0,1).
    geometry->bind(runtime.workspace(), bytes(vertex_source, std::uint64_t{vertex_count} * 12U), vertex_count, 12,
                   bytes(index_source, std::uint64_t{index_words} * 4U), std::bit_cast<i32>(index_words), 12);
    auto* target = runtime.create_target(*geometry);
    published.push_back(target);
    *slot = target; // published before 100bbfd0; any previous slot handle is not released
    std::array<double, 16> identity{};
    for (std::size_t i = 0; i < 16; i += 5) identity[i] = 1.0;
    geometry->publish_matrix(1, identity.data()); // 100bbfd0 mode1
}

bool ActorLevelCollection::enter(std::byte* input) {
    if (!input || !word(input, 0x78)) return false;
    input_context = input;
    level_context = pointer(input, 0x78);
    const auto* storage = level_context;
    if (signed_word(storage, 0x90) <= 0) return true;
    own_vertices = 1;
    reset_bounds();
    for (i32 ordinal = 0; ordinal < signed_word(storage, 0x90); ++ordinal) {
        append(pointer(storage, 0x94) + static_cast<std::size_t>(ordinal) * 0x7cU);
        storage = level_context; // live 105be77c after every record
    }
    pass(0);
    pass(1);
    return true;
}

void ActorLevelCollection::dispose() {
    input_context = nullptr; // 10092810 clears both contexts first
    level_context = nullptr;
    // 10092d70: +30 then a fresh read of +34.
    for (auto** slot : {&primary_target, &secondary_target}) {
        if (!*slot) continue;
        auto* target = *slot;
        runtime.delete_body(target);
        std::erase(published, target);
        *slot = nullptr;
    }
    minimum = {99999.f, 99999.f, 99999.f};
    maximum = {-99999.f, -99999.f, -99999.f};
    bounds_published = true;
    if (indices.size()) erase_tail(indices, indices.begin);
    if (secondary.size()) erase_tail(secondary, secondary.begin);
    if (vertices.size()) erase_tail(vertices, vertices.begin);
}

} // namespace supercan
