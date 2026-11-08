#include "game/actor_runtime.hpp"
#include "game/actor_canonical.hpp"
#include "game/actor_transform.hpp"
#include "game/collision_numeric.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace supercan {
namespace {
float transfer(const float& source) noexcept {
    float result;
    asm volatile("flds %1; fstps %0" : "=m"(result) : "m"(source) : "st", "memory");
    return result;
}
void raw_store(float& destination, const float& source) noexcept {
    std::memcpy(&destination, &source, 4);
}
std::uint32_t saturated_multiply4(std::uint32_t value) noexcept {
    return value > 0x3fffffffU ? 0xffffffffU : value * 4;
}
std::uint32_t native_extent(std::size_t size) {
    if (size > std::numeric_limits<std::uint32_t>::max())
        throw std::length_error("Actor native object exceeds source allocation domain");
    return static_cast<std::uint32_t>(size);
}
void expand_bounds(ActorProducer& producer, const FloatVector& point) {
    for (std::size_t i = 0; i != 3; ++i) {
        // 100858e4..1008591e: point load precedes the live maximum load.
        asm volatile("flds %1; flds %0; fcompp; fnstsw %%ax; testb $5, %%ah; jp 1f\n\t"
                     "flds %1; fstps %0\n\t"
                     "1:"
                     : "+m"(producer.maximum[i]) : "m"(point[i])
                     : "ax", "cc", "st", "st(1)", "memory");
    }
    for (std::size_t i = 0; i != 3; ++i) {
        // 10085921..59 uses the ordered-greater status of minimum vs point.
        asm volatile("flds %1; flds %0; fcompp; fnstsw %%ax; testb $0x41, %%ah; jnz 1f\n\t"
                     "flds %1; fstps %0\n\t"
                     "1:"
                     : "+m"(producer.minimum[i]) : "m"(point[i])
                     : "ax", "cc", "st", "st(1)", "memory");
    }
}
FloatVector scales(const OwnedActor& actor) {
    FloatVector result;
    constexpr double factor = 1.0 / 1024.0;
    // 10083fbd..dd retains the B64 factor for Y and signed-integer Z.
    asm volatile(
        "fildl 0(%[raw]); fldl %[factor]; fmul %%st, %%st(1); fxch; fstps 0(%[out])\n\t"
        "fildl 4(%[raw]); fmul %%st(1), %%st; fstps 4(%[out])\n\t"
        "fimull 8(%[raw]); fstps 8(%[out])"
        : "=m"(result)
        : [raw] "r"(actor.authored.scale_raw.data()), [out] "r"(result.data()),
          [factor] "m"(factor), "m"(actor.authored.scale_raw)
        : "st", "st(1)", "memory");
    return result;
}
std::uint32_t resource_flags(const OwnedActor& actor) {
    return actor.model ? actor.model->flags() : actor.sprite->words()[8];
}
void require_body(const ActorProducer& producer) {
    if (!producer.body)
        throw std::runtime_error("Native translation of source unguarded null Body dereference");
}
}

// 100c0df0 with parent_space +28 always zero: only this Body's flags |= 3.
void ActorBody::dirty() {
    collision.flags |= 3U;
}
// 100ba920 non-holder branch (+10 is always zero).
void ActorBody::translate(float x, float y, float z) {
    if (!transform) throw std::runtime_error("Source Body translation storage is null");
    raw_store(transform[0], x);
    raw_store(transform[1], y);
    raw_store(transform[2], z);
    dirty();
}
// 100ba960 non-holder branch.
void ActorBody::rotate(const float* matrix12) {
    if (!transform || !matrix12) throw std::runtime_error("Source Body matrix storage is null");
    // Source REP MOVSD is forward and not memmove. Its ABI requires DF clear.
    auto* destination = transform + 4;
    auto* source = matrix12;
    std::size_t count = 12;
    asm volatile("rep movsl" : "+D"(destination), "+S"(source), "+c"(count) :: "memory");
    dirty();
}
void ActorBody::publish_collision_transform() {
    const float* matrix = transform + 4;
    collision.position = reinterpret_cast<const FloatVector*>(transform);
    constexpr std::array<std::size_t,9> cells{0,1,2,4,5,6,8,9,10};
    for (std::size_t i = 0; i != cells.size(); ++i) raw_store(basis[i],matrix[cells[i]]);
    collision.basis = &basis;
}
void ActorGeometry::bind(CollisionMeshWorkspace& workspace,
                         std::span<const std::byte> vertices, std::uint32_t vertex_count,
                         std::uint32_t vertex_stride, std::span<const std::byte> indices,
                         std::int32_t index_words, std::uint32_t index_stride) {
    descriptor.triangle_count = std::bit_cast<std::uint32_t>(index_words / 3);
    descriptor.vertex_count = vertex_count;
    // 100d1e30/50 setter returns are ignored by the source binder.
    if (vertices.data() && indices.data()) {
        descriptor.vertices = vertices;
        descriptor.indices = indices;
    }
    if (vertex_stride >= 12 && index_stride >= 12) {
        descriptor.vertex_stride = std::bit_cast<std::int32_t>(vertex_stride);
        descriptor.index_stride = std::bit_cast<std::int32_t>(index_stride);
    }
    descriptor.vertices_float = true;
    collision.mesh = &descriptor;
    collision.workspace = &workspace;
    // Real existing source hierarchy/binder kernels, not a linear substitute.
    // Native vector-backed hierarchy allocation is a qualified platform family.
    tree = build_collision_mesh_tree(descriptor);
    tree.bind(descriptor);
    for (auto& word : matrix) word = 0.f;
    descriptor.previous_matrix = matrix;
    external_matrix = nullptr;
}
void ActorGeometry::publish_matrix(std::uint32_t mode, const double* source) {
    if (mode == 0) { external_matrix = source; return; }
    if (mode != 1) return;
    if (!source) throw std::runtime_error("Source postpublication matrix pointer is null");
    for (std::size_t i = 0; i != 16; ++i)
        asm volatile("fldl %1; fstps %0" : "=m"(matrix[i]) : "m"(source[i]) : "st", "memory");
    descriptor.previous_matrix = matrix;
}

ActorRuntime::ActorRuntime(ActorMemoryConfig memory, ActorResourceConfig resources)
    : memory_(std::move(memory)), resources_(memory_,std::move(resources)) {
    if (!memory_.bootstrap())
        throw std::runtime_error("Actor pool bootstrap failed after source partial publications");
}
ActorRuntime::ActorRuntime(ActorMemoryConfig memory, ActorResourceConfig resources, Resources& registered)
    : memory_(std::move(memory)), resources_(memory_, std::move(resources), registered) {
    if (!memory_.bootstrap())
        throw std::runtime_error("Actor pool bootstrap failed after source partial publications");
}
ActorRuntime::~ActorRuntime() {
    for (auto* actor : actors_) {
        if (!actor->retired) retire(*actor);
        actor->~OwnedActor();
        memory_.heap_release(actor);
    }
    while (!bodies_.empty()) dispose_body(bodies_.back());
    while (!geometries_.empty()) dispose_geometry(geometries_.back());
}
OwnedActor& ActorRuntime::publish_actor(ActorCreateInfo authored) {
    actors_.reserve(actors_.size()+1);
    auto* slot = memory_.pop_actor();
    if (!slot) throw std::runtime_error("Source persistent actor pool is exhausted");
    auto* storage = memory_.heap_allocate(native_extent(sizeof(OwnedActor)),0x55c);
    auto* actor = ::new(storage) OwnedActor;
    actor->source_slot = slot;
    actor->authored = std::move(authored);
    const auto offset = reinterpret_cast<std::uintptr_t>(slot)
                      - reinterpret_cast<std::uintptr_t>(memory_.state().pool.backing);
    const auto ordinal = static_cast<std::uint32_t>(offset / memory_.state().pool.stride);
    actor->handle = ordinal | 0x04000000U;
    memory_.register_actor(slot,actor->handle);
    std::memset(static_cast<std::byte*>(slot)+8,0,0x554);
    auto* words = static_cast<std::uint32_t*>(slot);
    words[0x64/4] |= 0x10009000U;
    for (std::size_t i = 0; i != 3; ++i)
        words[0x28/4+i] = std::bit_cast<std::uint32_t>(actor->authored.scale_raw[i]);
    words[0x38/4] = std::bit_cast<std::uint32_t>(actor->authored.animation.frame_raw);
    words[0x3c/4] = std::bit_cast<std::uint32_t>(actor->authored.animation.next_frame_raw);
    for (std::size_t i = 0; i != actor->authored.skills.size(); ++i) {
        const auto raw = float_to_fixed_rounded(actor->authored.skills[i]);
        actor->skills[i] = std::bit_cast<std::uint32_t>(raw);
        words[0x94/4+i] = actor->skills[i];
    }
    actors_.push_back(actor); // Persistent sidecar registration survives later source failures.
    return *actor;
}
OwnedActor& ActorRuntime::create_model(std::string_view name, ActorCreateInfo authored) {
    auto& resource = resources_.import_model(name);
    auto& actor = publish_actor(std::move(authored));
    actor.model = &resource;
    resource.borrow();
    // Entity model binding (10045960 bone branch) and the authored ent_animate
    // sampling precede producer generation, whose first lock skins this pose.
    auto* type = const_cast<std::byte*>(static_cast<const std::byte*>(resource.identity()));
    auto* entity = static_cast<std::byte*>(actor.source_slot);
    bind_actor_canonical_pose(memory_,type,entity);
    if (actor.authored.bone_sampling)
        animate_actor_canonical_bones(memory_,type,entity,actor.authored.bone_sampling->retained_old_weight_raw,
                                      actor.authored.bone_sampling->additive);
    return produce_model(actor);
}
OwnedActor& ActorRuntime::produce_model(OwnedActor& actor) {
    auto& resource = *actor.model;
    if ((resource.flags() & 0xf0U) != 0x20U)
        throw std::runtime_error("Selected native MDL producer requires explicit source class flags20");
    actor.primary.status = actor.secondary.status = 1;
    actor.primary.selection = actor.secondary.selection = actor.authored.selection;
    if (actor.authored.selection < 0)
        actor.primary.selection = actor.secondary.selection = 0;
    else {
        // T+4c from 1006d5e0: G+6, or max(1,G+6-1) with bones.
        const auto bound = std::bit_cast<std::int32_t>(actor_record_word(resource.identity(), 0x4c))-1;
        if (actor.primary.selection > bound)
            actor.primary.selection = actor.secondary.selection = bound;
    }
    set_mode(actor,actor.authored.mode);
    require_body(actor.selected());
    actor.selected().body->owner = &actor; // 10084400 ->100ba910, no retain/transfer.
    actor.selected().body->collision.owner = &actor;
    return actor;
}
OwnedActor& ActorRuntime::create_sprite(std::string_view name, ActorSpriteInput input,
                                       ActorCreateInfo authored) {
    auto& resource = resources_.import_sprite(name,input);
    auto& actor = publish_actor(std::move(authored));
    actor.sprite = &resource;
    resource.borrow();
    return produce_sprite(actor);
}
OwnedActor& ActorRuntime::produce_sprite(OwnedActor& actor) {
    initialize_sprite(actor,actor.primary);
    initialize_sprite(actor,actor.secondary);
    set_mode(actor,actor.authored.mode);
    require_body(actor.selected());
    actor.selected().body->owner = &actor;
    actor.selected().body->collision.owner = &actor;
    return actor;
}
// 10084450 container (1015a0a1(0x30)) for an existing level ENTITY. 10083ab0
// stores container+4 = actor DWORD0 and actor+278 = container before producers.
OwnedActor& ActorRuntime::publish_container(std::byte* entity, ActorCreateInfo authored) {
    actors_.reserve(actors_.size()+1);
    auto* storage = memory_.heap_allocate(native_extent(sizeof(OwnedActor)),0x30);
    const auto container = reinterpret_cast<std::uintptr_t>(storage);
    if (container > std::numeric_limits<std::uint32_t>::max()) {
        memory_.heap_release(storage);
        throw std::runtime_error("10084450 container escaped the source pointer-word domain");
    }
    auto* actor = ::new(storage) OwnedActor;
    actor->source_slot = entity;
    actor->authored = std::move(authored);
    actor->handle = actor_record_word(entity,0);
    const auto word = static_cast<std::uint32_t>(container);
    std::memcpy(entity+0x278,&word,4);
    actors_.push_back(actor);
    return *actor;
}
OwnedActor& ActorRuntime::attach(std::byte* entity, ActorModelResource& resource, ActorCreateInfo authored) {
    auto& actor = publish_container(entity,std::move(authored));
    actor.model = &resource;
    resource.borrow();
    return produce_model(actor);
}
OwnedActor& ActorRuntime::attach(std::byte* entity, ActorSpriteResource& resource, ActorCreateInfo authored) {
    auto& actor = publish_container(entity,std::move(authored));
    actor.sprite = &resource;
    resource.borrow();
    return produce_sprite(actor);
}
void ActorRuntime::prepare(OwnedActor& actor, ActorProducer& producer) {
    producer.radius = 0.f;
    producer.minimum = {99999.f,99999.f,99999.f};
    producer.maximum = {-99999.f,-99999.f,-99999.f};
    if (actor.model) {
        // 10086349..100863f7: T chain via node+54, bounds node+5c..+70.
        const auto* node = static_cast<const std::byte*>(actor.model->identity());
        const auto bound = [&](std::uint32_t offset) {
            float value;
            std::memcpy(&value, node+offset, sizeof value);
            return transfer(value);
        };
        const FloatVector first{bound(0x5c),bound(0x60),bound(0x64)};
        expand_bounds(producer,first);
        const FloatVector second{bound(0x68),bound(0x6c),bound(0x70)};
        expand_bounds(producer,second);
        if (actor_record_word(node,0x54))
            throw std::runtime_error("Resource chain node +54 producer is not established");
    } else {
        const auto words = actor.sprite->words();
        const FloatVector lo{std::bit_cast<float>(words[23]),std::bit_cast<float>(words[24]),std::bit_cast<float>(words[25])};
        const FloatVector hi{std::bit_cast<float>(words[26]),std::bit_cast<float>(words[27]),std::bit_cast<float>(words[28])};
        expand_bounds(producer,lo);
        expand_bounds(producer,hi);
    }
    const bool unscaled = (resource_flags(actor) & 8U) != 0;
    if (!unscaled) {
        const auto scale = scales(actor);
        // 10086420..61 keeps the three scales live through the six stores.
        asm volatile(
            "flds 0(%[lo]); flds 0(%[s]); fld %%st; fmulp %%st, %%st(2); fxch; fstps 0(%[lo])\n\t"
            "flds 4(%[lo]); flds 4(%[s]); fld %%st; fmulp %%st, %%st(2); fxch; fstps 4(%[lo])\n\t"
            "flds 8(%[lo]); flds 8(%[s]); fld %%st; fmulp %%st, %%st(2); fxch; fstps 8(%[lo])\n\t"
            "flds 0(%[hi]); fmulp %%st, %%st(3); fxch %%st(2); fstps 0(%[hi])\n\t"
            "fmuls 4(%[hi]); fstps 4(%[hi]); fmuls 8(%[hi]); fstps 8(%[hi])"
            : "+m"(producer.minimum), "+m"(producer.maximum)
            : [lo] "r"(producer.minimum.data()), [hi] "r"(producer.maximum.data()),
              [s] "r"(scale.data()), "m"(scale)
            : "st", "st(1)", "st(2)", "st(3)", "st(4)", "memory");
    }
    FloatVector extent, half;
    constexpr double half_factor = 0.5;
    float norm, radius;
    // 1008646d..ca: all extents spill before the first half, then the exact
    // four-stack norm graph. These stores also establish exception ordering.
    asm volatile(
        "flds 0(%[hi]); fsubs 0(%[lo]); fstps 0(%[e])\n\t"
        "flds 4(%[hi]); fsubs 4(%[lo]); fstps 4(%[e])\n\t"
        "flds 8(%[hi]); fsubs 8(%[lo]); fstps 8(%[e])\n\t"
        "flds 0(%[e]); fldl %[factor]; fmul %%st, %%st(1); fxch; fstps 0(%[h])\n\t"
        "flds 4(%[e]); fmul %%st(1), %%st; fstps 4(%[h])\n\t"
        "fmuls 8(%[e]); fstps 8(%[h])\n\t"
        "flds 4(%[h]); flds 0(%[h]); flds 8(%[h]); fld %%st(1)\n\t"
        "fmulp %%st, %%st(2); fld %%st(2); fmulp %%st, %%st(3); fxch\n\t"
        "faddp %%st, %%st(2); fmul %%st, %%st; faddp; fstps %[norm]"
        : "=m"(extent), "=m"(half), [norm] "=m"(norm)
        : [hi] "r"(producer.maximum.data()), [lo] "r"(producer.minimum.data()),
          [e] "r"(extent.data()), [h] "r"(half.data()), [factor] "m"(half_factor),
          "m"(producer.maximum), "m"(producer.minimum)
        : "st", "st(1)", "st(2)", "st(3)", "memory");
    long double sqrt_input;
    asm volatile("flds %1; fstpt %0" : "=m"(sqrt_input) : "m"(norm) : "st", "memory");
    const auto sqrt_result = actor_producer_sqrt(sqrt_input,resources_.math_runtime_mode());
    asm volatile("fldt %1; fstps %0" : "=m"(radius) : "m"(sqrt_result) : "st", "memory");
    asm volatile("flds %1; fstps %0" : "=m"(producer.radius) : "m"(radius) : "st", "memory");
    if (unscaled) { producer.center = {0.f,0.f,0.f}; return; }
    FloatVector center, negative;
    // 10086509..4a spills all centers, then all negated centers.
    asm volatile(
        "flds 0(%[lo]); fadds 0(%[h]); fstps 0(%[c])\n\t"
        "flds 4(%[lo]); fadds 4(%[h]); fstps 4(%[c])\n\t"
        "flds 8(%[lo]); fadds 8(%[h]); fstps 8(%[c])\n\t"
        "flds 0(%[c]); fchs; fstps 0(%[n])\n\t"
        "flds 4(%[c]); fchs; fstps 4(%[n])\n\t"
        "flds 8(%[c]); fchs; fstps 8(%[n])"
        : "=m"(center), "=m"(negative)
        : [lo] "r"(producer.minimum.data()), [h] "r"(half.data()),
          [c] "r"(center.data()), [n] "r"(negative.data()),
          "m"(producer.minimum), "m"(half)
        : "st", "memory");
    // 1008654e..8f retains negated centers for the maximum stores.
    asm volatile(
        "flds 0(%[lo]); flds 0(%[n]); fld %%st; faddp %%st, %%st(2); fxch; fstps 0(%[lo])\n\t"
        "flds 4(%[lo]); flds 4(%[n]); fld %%st; faddp %%st, %%st(2); fxch; fstps 4(%[lo])\n\t"
        "flds 8(%[lo]); flds 8(%[n]); fld %%st; faddp %%st, %%st(2); fxch; fstps 8(%[lo])\n\t"
        "flds 0(%[hi]); faddp %%st, %%st(3); fxch %%st(2); fstps 0(%[hi])\n\t"
        "fadds 4(%[hi]); fstps 4(%[hi]); fadds 8(%[hi]); fstps 8(%[hi])"
        : "+m"(producer.minimum), "+m"(producer.maximum)
        : [lo] "r"(producer.minimum.data()), [hi] "r"(producer.maximum.data()),
          [n] "r"(negative.data()), "m"(negative)
        : "st", "st(1)", "st(2)", "st(3)", "st(4)", "memory");
    for (std::size_t i = 0; i != 3; ++i) raw_store(producer.center[i],center[i]);
}
void ActorRuntime::initialize_sprite(OwnedActor& actor, ActorProducer& producer) {
    producer.selection = actor.authored.selection;
    if (producer.selection < 0) producer.selection = 0;
    else {
        const auto bound = std::bit_cast<std::int32_t>(actor.sprite->words()[19])-1;
        if (producer.selection > bound) producer.selection = bound;
    }
    const auto scale = scales(actor);
    producer.vertex_bytes = 128;
    producer.vertices = memory_.heap_allocate(128);
    const auto* descriptor = actor.sprite->descriptor();
    if (!descriptor || !descriptor->words)
        throw std::runtime_error("Source Sprite dimensions descriptor is null after vertex publication");
    constexpr double half_factor = 0.5;
    for (std::size_t i = 0; i != 8; ++i) {
        FloatVector point;
        float y, z, ny, nz;
        const float x = std::bit_cast<float>(i<4 ? 0xbdcccccdU : 0x3dcccccdU);
        const auto corner = static_cast<unsigned>(i & 3U);
        // 10086b63..95 and its selected corner stores. Dimensions are live
        // signed DWORD reads for every corner, not a cached C++ conversion.
        asm volatile(
            "fildl %[width]; fldl %[half]; fmul %%st, %%st(1); fxch; fstps %[y]\n\t"
            "fimull %[height]; fstps %[z]\n\t"
            "flds %[y]; fld %%st; fchs; fstps %[ny]\n\t"
            "flds %[z]; fld %%st; fchs; fstps %[nz]\n\t"
            "cmpl $1, %[corner]; je 1f; cmpl $2, %[corner]; je 2f; cmpl $3, %[corner]; je 3f\n\t"
            "fstp %%st(1); fstp %%st; flds %[x]; fstps 0(%[p])\n\t"
            "flds %[ny]; fstps 4(%[p]); flds %[nz]; fstps 8(%[p]); jmp 4f\n\t"
            "1: fstp %%st(1); flds %[x]; fstps 0(%[p])\n\t"
            "flds %[ny]; fstps 4(%[p]); fstps 8(%[p]); jmp 4f\n\t"
            "2: flds %[x]; fstps 0(%[p]); fxch; fstps 4(%[p]); fstps 8(%[p]); jmp 4f\n\t"
            "3: fstp %%st; flds %[x]; fstps 0(%[p]); fstps 4(%[p]); flds %[nz]; fstps 8(%[p])\n\t"
            "4:"
            : [y] "=m"(y), [z] "=m"(z), [ny] "=m"(ny), [nz] "=m"(nz), "=m"(point)
            : [width] "m"(descriptor->words[3]), [height] "m"(descriptor->words[4]),
              [half] "m"(half_factor), [x] "m"(x), [corner] "r"(corner), [p] "r"(point.data())
            : "st", "st(1)", "st(2)", "cc", "memory");
        // 10086db3..dfc: all local scaled spills precede vertex transport.
        asm volatile(
            "flds 0(%[p]); fmuls 0(%[s]); fstps 0(%[p])\n\t"
            "flds 4(%[p]); fmuls 4(%[s]); fstps 4(%[p])\n\t"
            "flds 8(%[p]); fmuls 8(%[s]); fstps 8(%[p])\n\t"
            "flds 0(%[p]); fstps 0(%[v]); flds 4(%[p]); fstps 4(%[v]); flds 8(%[p]); fstps 8(%[v])"
            : "+m"(point)
            : [p] "r"(point.data()), [s] "r"(scale.data()), "m"(scale),
              [v] "r"(static_cast<float*>(producer.vertices)+i*4)
            : "st", "memory");
        // Source padding at vertex+12 is intentionally unwritten.
    }
    producer.index_bytes = 144;
    producer.indices = memory_.heap_allocate(144);
    constexpr std::array<std::uint32_t,36> indices{0,1,2,0,2,3,7,6,5,7,5,4,0,4,5,0,5,1,1,5,6,1,6,2,3,7,4,3,4,0,2,6,7,2,7,3};
    for (std::size_t i = 0; i != indices.size(); ++i) static_cast<std::uint32_t*>(producer.indices)[i] = indices[i];
}
ActorBody* ActorRuntime::make_body(ActorProducer& producer, std::uint32_t type) {
    bodies_.reserve(bodies_.size()+1);
    auto* storage = memory_.object_allocate(native_extent(sizeof(ActorBody)),type == 7 ? 0x84U : 0x5cU);
    if (!storage) {
        if (type == 7) throw std::runtime_error("Native translation of source target null+4c/+50/+54 fault");
        return nullptr;
    }
    auto* body = ::new(storage) ActorBody;
    bodies_.push_back(body); // Native lifetime ledger, not source producer publication.
    body->runtime = this;
    body->collision.type = type;
    body->collision.flags = 0xf;
    body->transform = static_cast<float*>(memory_.object_allocate(64,64));
    if (!body->transform) throw std::runtime_error("Native translation of source transform null fill");
    ::new(body->transform) FloatVector{0.f,0.f,0.f};
    body->transform[3] = 0.f;
    auto* matrix = ::new(body->transform+4) std::array<float,12>;
    constexpr std::array<float,12> identity{1,0,0,0,0,1,0,0,0,0,1,0};
    for (std::size_t i = 0; i != 12; ++i) (*matrix)[i] = identity[i];
    body->geometry = type == 7 ? producer.attempted_geometry : nullptr;
    if (type == 7) body->collision.mesh = &body->geometry->collision;
    body->publish_collision_transform();
    producer.body = body; // Source factory return is published only after construction.
    return body;
}
void ActorRuntime::generate(OwnedActor& actor, ActorProducer& producer, std::int32_t mode) {
    if (producer.body) {
        dispose_body(producer.body);
        producer.body = nullptr;
        producer.attempted_geometry = nullptr;
        producer.mode = -1;
        memory_.heap_release(producer.vertices);
        producer.vertices = nullptr;
        memory_.heap_release(producer.indices);
        producer.indices = nullptr;
    }
    if (mode == 0) {
        FloatVector extent, clamped;
        float norm, radius;
        constexpr double half_factor = 0.5;
        // 1008625a..e4: preserve the original extent for the Body; only the
        // norm's separate copy is clamped. All three differences precede FCOM.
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
            "4: flds 4(%[c]); flds 0(%[c]); flds 8(%[c]); fld %%st(1)\n\t"
            "fmulp %%st, %%st(2); fld %%st(2); fmulp %%st, %%st(3); fxch\n\t"
            "faddp %%st, %%st(2); fmul %%st, %%st; faddp; fstps %[norm]"
            : "=m"(extent), "=m"(clamped), [norm] "=m"(norm)
            : [hi] "r"(producer.maximum.data()), [lo] "r"(producer.minimum.data()),
              [e] "r"(extent.data()), [c] "r"(clamped.data()),
              "m"(producer.maximum), "m"(producer.minimum)
            : "ax", "cc", "st", "st(1)", "st(2)", "st(3)", "memory");
        long double sqrt_input;
        asm volatile("flds %1; fstpt %0" : "=m"(sqrt_input) : "m"(norm) : "st", "memory");
        const auto sqrt_result = actor_producer_sqrt(sqrt_input,resources_.math_runtime_mode());
        asm volatile("fldt %1; fstps %0" : "=m"(radius) : "m"(sqrt_result) : "st", "memory");
        asm volatile("flds %1; fmull %2; fstps %0"
                     : "=m"(producer.radius) : "m"(radius), "m"(half_factor) : "st", "memory");
        FloatVector parameters;
        for (std::size_t i = 3; i-- != 0;) parameters[i] = transfer(extent[i]);
        auto* body = make_body(producer,1);
        if (body) for (std::size_t i = 0; i != 3; ++i) raw_store(body->collision.parameters[i],parameters[i]);
    } else if (mode == 3 || mode == 4) {
        std::uint32_t vertices = 8, triangles = 12;
        if (actor.model) {
            // 10085c10: one T node (+54 is rejected in prepare); G=T+78.
            const auto* geometry = actor.model->geometry();
            vertices = actor_record_word(geometry,0x44);
            triangles = actor_record_word(geometry,0x64);
            producer.vertex_bytes = saturated_multiply4(saturated_multiply4(vertices));
            producer.vertices = memory_.heap_allocate(producer.vertex_bytes);
            producer.index_bytes = saturated_multiply4(triangles*3U);
            producer.indices = memory_.heap_allocate(producer.index_bytes);
            const auto scale = (resource_flags(actor)&8U) ? FloatVector{1.f,1.f,1.f} : scales(actor);
            // 1005d9f0: shared resource-level G+58 receiver, uploaded once.
            const auto* upload = resources_.lock_model(*actor.model,actor.source_slot);
            for (std::uint32_t i = 0; i != actor_record_word(geometry,0x44); ++i) {
                constexpr std::array<std::size_t,3> axes{0,2,1};
                for (std::size_t axis = 0; axis != 3; ++axis) {
                    const auto* position = reinterpret_cast<const float*>(upload + std::size_t(i) * 64U);
                    double product;
                    // 10085d73..93 /98..b8 /be..e6: B64 product, then
                    // live B32 center load and reverse subtraction, then B32.
                    asm volatile(
                        "flds %[position]; fmuls %[scale]; fstpl %[product]\n\t"
                        "flds %[center]; fsubrl %[product]; fstps %[out]"
                        : [product] "=m"(product),
                          [out] "=m"(static_cast<float*>(producer.vertices)[std::size_t(i)*4+axis])
                        : [position] "m"(position[axes[axis]]), [scale] "m"(scale[axis]),
                          [center] "m"(producer.center[axis])
                        : "st", "memory");
                }
            }
            const auto* ids = actor_word_pointer(actor_record_word(geometry,0x5c));
            auto* out = static_cast<std::uint32_t*>(producer.indices);
            for (std::uint32_t t = 0; t != actor_record_word(geometry,0x64); ++t)
                for (std::size_t axis = 0; axis != 3; ++axis) {
                    std::uint16_t id;
                    std::memcpy(&id, ids + std::size_t(t) * 6U + (2-axis) * 2U, sizeof id);
                    out[std::size_t(t)*3+axis] = id; // vertex base 0 for the single node
                }
            // 1005da80 is a no-op without the G+20 mesh: G+58 stays published.
        }
        geometries_.reserve(geometries_.size()+1);
        auto* geometry_storage = memory_.object_allocate(native_extent(sizeof(ActorGeometry)),0x98);
        if (!geometry_storage) throw std::runtime_error("Native translation of source null geometry binder fault");
        producer.attempted_geometry = ::new(geometry_storage) ActorGeometry;
        geometries_.push_back(producer.attempted_geometry);
        producer.attempted_geometry->bind(workspace_,
            {static_cast<const std::byte*>(producer.vertices),producer.vertex_bytes},vertices,16,
            {static_cast<const std::byte*>(producer.indices),producer.index_bytes},
            std::bit_cast<std::int32_t>(triangles*3U),12);
        make_body(producer,7);
    }
    producer.mode = mode; // All null-body modes publish raw mode before refresh.
    refresh(actor,producer,false);
}
void ActorRuntime::set_mode(OwnedActor& actor, std::int32_t mode) {
    if (actor.retired) throw std::invalid_argument("Cannot rebuild a retired actor");
    actor.authored.mode = mode;
    if (actor.primary.mode != 3) { prepare(actor,actor.primary); generate(actor,actor.primary,3); }
    actor.select_secondary = mode != 3 && mode != 4;
    if (actor.select_secondary && actor.secondary.mode != mode) {
        prepare(actor,actor.secondary);
        generate(actor,actor.secondary,mode);
    }
}
void ActorRuntime::refresh(OwnedActor& actor, ActorProducer& producer, bool force) {
    if (!force && (resource_flags(actor)&8U)) return;
    FloatVector point;
    actor_refresh_point(point.data(),producer.center.data(),actor.authored.position.data(),actor.authored.rotation.data());
    std::array<float,12> matrix;
    for (std::size_t row = 0; row != 3; ++row) {
        for (std::size_t column = 0; column != 3; ++column)
            matrix[row*4+column] = transfer(actor.authored.rotation[row*4+column]);
        matrix[row*4+3] = 0.f;
    }
    require_body(producer);
    producer.body->translate(point[0],point[1],point[2]);
    require_body(producer);
    producer.body->rotate(matrix.data());
}
void ActorRuntime::publish_transform(OwnedActor& actor, const FloatVector& position,
                                     const std::array<float,16>& rotation, bool force) {
    if (actor.retired) throw std::invalid_argument("Cannot transform a retired actor");
    actor.authored.position = position;
    actor.authored.rotation = rotation;
    refresh(actor,actor.primary,force);
    if (&actor.selected() != &actor.primary) refresh(actor,actor.selected(),force);
}
void ActorRuntime::dispose_body(ActorBody* body) {
    if (!body) return;
    if (body->geometry) {
        dispose_geometry(body->geometry);
        body->geometry = nullptr;
    }
    // 100baea0: no dSpaceRemove (+28 zero) or holder unlink (+10 zero).
    if (body->collision.flags&4U) memory_.heap_release(body->transform);
    body->~ActorBody();
    memory_.heap_release(body);
    const auto found = std::find(bodies_.begin(),bodies_.end(),body);
    if (found != bodies_.end()) bodies_.erase(found);
}
void ActorRuntime::dispose_geometry(ActorGeometry* geometry) {
    geometry->~ActorGeometry();
    memory_.heap_release(geometry);
    const auto found = std::find(geometries_.begin(),geometries_.end(),geometry);
    if (found != geometries_.end()) geometries_.erase(found);
}
void ActorRuntime::dispose_producer(ActorProducer& producer) {
    producer.status = 0;
    if (producer.body) {
        dispose_body(producer.body);
        memory_.heap_release(producer.vertices);
        memory_.heap_release(producer.indices);
    } else if (producer.attempted_geometry) {
        // The native owner must retire a published failed builder before its
        // borrowed arrays; source raw allocations remain in the allocator ledger.
        dispose_geometry(producer.attempted_geometry);
    }
    producer.body = nullptr;
    producer.attempted_geometry = nullptr;
    producer.vertices = nullptr;
    producer.indices = nullptr;
    producer.mode = -1;
}
void ActorRuntime::retire(OwnedActor& actor) {
    if (actor.retired) return;
    dispose_producer(actor.secondary);
    dispose_producer(actor.primary);
    if (actor.model) {
        release_actor_canonical_poses(memory_,static_cast<std::byte*>(actor.source_slot)); // 10045700
        actor.model->unborrow();
    }
    if (actor.sprite) actor.sprite->unborrow();
    actor.retired = true;
}
int ActorRuntime::collide(ActorBody& a, ActorBody& b, std::int32_t capacity,
                        std::span<CollisionContact> output) {
    if (a.runtime != this || b.runtime != this)
        throw std::invalid_argument("Collision bodies must belong to this live runtime");
    a.publish_collision_transform();
    b.publish_collision_transform();
    return dispatch_collision(a.collision,b.collision,capacity,output);
}

// --- TerrainOwners block (see actor_runtime.hpp). Local producers only carry
// the factory inputs; they never publish into an actor's producer slots.
ActorBody* ActorRuntime::create_extent_body(const FloatVector& parameters) {
    ActorProducer producer{};
    auto* body = make_body(producer,1);
    if (body) for (std::size_t i = 0; i != 3; ++i) raw_store(body->collision.parameters[i],parameters[i]);
    return body;
}
ActorGeometry* ActorRuntime::create_geometry() {
    geometries_.reserve(geometries_.size()+1);
    auto* storage = memory_.object_allocate(native_extent(sizeof(ActorGeometry)),0x98);
    if (!storage) throw std::runtime_error("Native translation of source null geometry binder fault");
    auto* geometry = ::new(storage) ActorGeometry;
    geometries_.push_back(geometry);
    return geometry;
}
ActorBody* ActorRuntime::create_target(ActorGeometry& geometry) {
    ActorProducer producer{};
    producer.attempted_geometry = &geometry;
    return make_body(producer,7);
}
} // namespace supercan
