#include "game/collision.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>

namespace {
using supercan::CollisionContact;
using supercan::CollisionGeometry;
using supercan::FloatBasis;
using supercan::FloatVector;
using supercan::collision_storage_bound;
using supercan::dispatch_collision;
constexpr FloatBasis identity{1,0,0, 0,1,0, 0,0,1};
constexpr FloatBasis direction_x{0,0,1, 0,1,0, -1,0,0};
constexpr FloatVector origin{0,0,0};
const CollisionGeometry sentinel_a{}, sentinel_b{};

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
std::uint32_t bits(float value) { return std::bit_cast<std::uint32_t>(value); }
bool identity_slot(const std::variant<const CollisionGeometry*, std::uint32_t>& slot,
                   const CollisionGeometry* geometry) {
    const auto value = std::get_if<const CollisionGeometry*>(&slot);
    return value && *value == geometry;
}
bool same(const FloatVector& a, const FloatVector& b) {
    for (std::size_t i = 0; i < a.size(); ++i)
        if (bits(a[i]) != bits(b[i])) return false;
    return true;
}
CollisionGeometry geometry(std::uint32_t type, const FloatVector& position,
                           const FloatBasis& basis = identity,
                           std::array<float,4> parameters = {}) {
    CollisionGeometry result;
    result.type = type;
    result.position = &position;
    result.basis = &basis;
    result.parameters = parameters;
    return result;
}
CollisionContact sentinel() {
    return {{17,19,23}, 0x13579bdfU, {29,31,37}, 0x2468ace0U,
            41, &sentinel_a, &sentinel_b};
}
using Records = std::array<CollisionContact,9>;
Records records() {
    Records result;
    result.fill(sentinel());
    return result;
}
void pads(const CollisionContact& record) {
    check(record.pad0c == 0x13579bdfU && record.pad1c == 0x2468ace0U,
          "contact padding overwritten");
}
void untouched(const CollisionContact& record) {
    const auto expected = sentinel();
    check(same(record.point, expected.point) && same(record.normal, expected.normal)
          && bits(record.depth) == bits(expected.depth)
          && record.a == expected.a && record.b == expected.b,
          "unwritten contact fields changed");
    pads(record);
}
void identities_only(const CollisionContact& record, const CollisionGeometry& a,
                     const CollisionGeometry& b) {
    check(identity_slot(record.a, &a) && identity_slot(record.b, &b), "rejected contact identities");
    auto numeric = record;
    numeric.a = &sentinel_a;
    numeric.b = &sentinel_b;
    untouched(numeric);
}
void contact(const CollisionContact& record, const FloatVector& point,
             const FloatVector& normal, float depth,
             const CollisionGeometry& a, const CollisionGeometry& b) {
    check(record.point == point, "contact point");
    check(record.normal == normal, "contact normal");
    check(bits(record.depth) == bits(depth), "contact scalar bits");
    check(identity_slot(record.a, &a) && identity_slot(record.b, &b), "contact identity order");
    pads(record);
}
void suffix(const Records& output, std::size_t first) {
    for (std::size_t i = first; i < output.size(); ++i) untouched(output[i]);
}
template<class Function>
void rejects(Function function, const char* message) {
    try { function(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error(message);
}
template<class Function>
void rejects_indeterminate(Function function) {
    try { function(); }
    catch (const std::domain_error&) { return; }
    throw std::runtime_error("zero-area selector invented an uninitialized-index fallback");
}

// Expected literals below come from original machine recipes cb5e0, c0550,
// bd4f0, bd580, bddc0, be210, be410, c0970, be980 and c17b0 in
// analysis/ghidra/original-collision-kernel-contract.json, not native outputs.
void scalar_contacts() {
    FloatVector p{0,0,0}, q{2,0,0};
    auto a = geometry(0,p,identity,{2,0,0,0});
    auto b = geometry(0,q,identity,{1,0,0,0});
    for (const std::int32_t capacity : {0,-1,-65536,65536,1,3}) {
        auto out = records();
        check(collision_storage_bound(a,b,capacity) == 1, "00 physical bound");
        check(dispatch_collision(a,b,capacity,out) == 1, "00 ignores capacity");
        contact(out[0], {1.5f,0,0}, {-1,0,0}, 1, a,b);
        suffix(out,1);
    }
    q = {3,0,0};
    auto out = records();
    check(dispatch_collision(a,b,0,out) == 1, "00 tangency");
    contact(out[0], {2,0,0}, {-1,0,0}, 0, a,b);
    q = {4,0,0};
    out = records();
    check(dispatch_collision(a,b,0,out) == 0, "00 separation");
    identities_only(out[0],a,b);
    suffix(out,1);
    q = origin;
    p = {-0.0f,0,0};
    out = records();
    check(dispatch_collision(a,b,-1,out) == 1, "00 coincident");
    contact(out[0], p, {1,0,0}, 3, a,b);
    check(bits(out[0].point[0]) == 0x80000000U, "00 degenerate raw point copy");
    check(same(out[0].normal,{1,0,0}), "00 fixed normal positive zero");

    auto box = geometry(1,origin,identity,{2,2,2,0});
    p = origin;
    out = records();
    check(dispatch_collision(a,box,0,out) == 1, "01 interior");
    contact(out[0], origin, {-1,0,0}, 3, a,box); // x wins equal margins; zero picks -x.
    p = {4,0,0};
    out = records();
    check(dispatch_collision(a,box,-1,out) == 0, "01 exterior separation");
    identities_only(out[0],a,box);
    p = {3,0,0};
    out = records();
    check(dispatch_collision(a,box,-1,out) == 1, "01 exterior tangency");
    contact(out[0], {1,0,0}, {1,0,0}, 0, a,box);

    auto plane = geometry(4,origin,identity,{0,0,1,0});
    p = {0,0,1};
    a.parameters[0] = 1;
    out = records();
    check(dispatch_collision(a,plane,0,out) == 1, "04 tangent despite capacity zero");
    contact(out[0], origin, {0,0,1}, 0, a,plane);
    auto reverse = records();
    check(dispatch_collision(plane,a,-1,reverse) == 1, "40 reverse");
    contact(reverse[0], origin, {-0.0f,-0.0f,-1}, 0, plane,a);
    check(same(reverse[0].normal,{-0.0f,-0.0f,-1}), "swap flips signed zero");
    p[2] = 2;
    reverse = records();
    check(dispatch_collision(plane,a,0,reverse) == 0, "40 separation");
    identities_only(reverse[0],a,plane); // Count zero must not reverse prewritten tags.
    suffix(reverse,1);
}

void capsule_contacts() {
    auto capsule = geometry(2,origin,identity,{1,2,0,0});
    FloatVector sphere_position{2,0,0};
    auto sphere = geometry(0,sphere_position,identity,{1,0,0,0});
    auto out = records();
    check(dispatch_collision(capsule,sphere,0,out) == 1, "20 contact");
    contact(out[0], {1,0,0}, {-1,0,0}, 0, capsule,sphere);
    FloatVector box_position{2,0,0};
    auto box = geometry(1,box_position,identity,{2,2,2,0});
    out = records();
    check(dispatch_collision(capsule,box,-1,out) == 1, "21 contact");
    contact(out[0], {1,0,1}, {-1,0,0}, 0, capsule,box); // cbeb0 initial zero selects + endpoint.
    suffix(out,1);

    FloatVector other_position{1,0,0};
    auto other = geometry(2,other_position,identity,{1,2,0,0});
    for (const std::int32_t capacity : {0,1,65536,-65536,2,-1,65538}) {
        out = records();
        const bool two = (static_cast<std::uint32_t>(capacity) & 0xffffU) >= 2;
        check(collision_storage_bound(capsule,other,capacity) == (two ? 2U : 1U),
              "22 capacity low16 bound");
        check(dispatch_collision(capsule,other,capacity,out) == (two ? 2 : 1),
              "22 capacity low16 count");
        contact(out[0], {0.5f,0,two ? -1.0f : 0.0f}, {-1,0,0}, 1, capsule,other);
        if (two) contact(out[1], {0.5f,0,1}, {-1,0,0}, 1, capsule,other);
        suffix(out,two ? 2U : 1U);
    }
    auto plane = geometry(4,origin,identity,{0,0,1,0});
    for (const std::int32_t capacity : {0,65536,-65536,2,-1}) {
        out = records();
        const bool two = (static_cast<std::uint32_t>(capacity) & 0xffffU) >= 2;
        check(dispatch_collision(capsule,plane,capacity,out) == (two ? 2 : 1),
              "24 low16 capacity");
        contact(out[0], {0,0,-2}, {0,0,1}, 2, capsule,plane);
        if (two) contact(out[1], origin, {0,0,1}, 0, capsule,plane);
        suffix(out,two ? 2U : 1U);
    }
    capsule.parameters[1] = 0;
    out = records();
    check(dispatch_collision(capsule,plane,2,out) == 2, "24 duplicate endpoints retained");
    contact(out[0], {0,0,-1}, {0,0,1}, 1, capsule,plane);
    contact(out[1], {0,0,-1}, {0,0,1}, 1, capsule,plane);
    FloatVector high{0,0,4};
    capsule.position = &high;
    out = records();
    check(dispatch_collision(capsule,plane,2,out) == 0, "24 separation");
    suffix(out,0); // Unlike 04, first rejection writes no identities.
}

void box_plane_contacts() {
    auto box = geometry(1,origin,identity,{2,2,2,0});
    auto plane = geometry(4,origin,identity,{1,1,1,0});
    for (const std::int32_t capacity : {0,65536,-65536,2,3,-1,65539}) {
        auto out = records();
        const auto low = static_cast<std::uint32_t>(capacity) & 0xffffU;
        const std::size_t bound = low < 1 ? 1 : (low > 3 ? 3 : low);
        check(collision_storage_bound(box,plane,capacity) == bound, "14 physical bound");
        const int count = bound == 1 ? 1 : 2;
        check(dispatch_collision(box,plane,capacity,out) == count, "14 partial count");
        contact(out[0], {-1,-1,-1}, {1,1,1}, 3, box,plane);
        if (count == 2) contact(out[1], {-1,1,-1}, {1,1,1}, 1, box,plane);
        if (bound == 3) {
            check(same(out[2].normal,{1,1,1}), "14 unreturned normal prewrite");
            out[2].normal = sentinel().normal;
            untouched(out[2]);
        }
        suffix(out,bound);
    }
    plane.parameters[3] = -2;
    auto out = records();
    check(dispatch_collision(box,plane,3,out) == 1, "14 count one physical three");
    contact(out[0], {-1,-1,-1}, {1,1,1}, 1, box,plane);
    for (std::size_t i : {1U,2U}) {
        check(same(out[i].normal,{1,1,1}), "14 both rejected normals prewritten");
        out[i].normal = sentinel().normal;
        untouched(out[i]);
    }
    out = records();
    check(dispatch_collision(plane,box,3,out) == 1, "41 partial reversal");
    check(same(out[0].normal,{-1,-1,-1}), "41 returned normal reversed");
    check(identity_slot(out[0].a, &plane) && identity_slot(out[0].b, &box), "41 returned identities reversed");
    check(same(out[1].normal,{1,1,1}) && same(out[2].normal,{1,1,1}),
          "41 unreturned normals not reversed");
    for (std::size_t i : {1U,2U}) {
        out[i].normal = sentinel().normal;
        untouched(out[i]);
    }
    plane.parameters[3] = -4;
    out = records();
    check(dispatch_collision(box,plane,3,out) == 0, "14 broad separation");
    identities_only(out[0],box,plane);
    suffix(out,1);
}
void box_box_contacts() {
    FloatVector offset{2,0,0};
    auto a = geometry(1,origin,identity,{4,4,4,0});
    auto b = geometry(1,offset,identity,{2,2,2,0});
    constexpr std::array<FloatVector,4> points{
        FloatVector{1,-1,-1}, FloatVector{1,-1,1},
        FloatVector{1,1,1}, FloatVector{1,1,-1}};
    // A0 and B0 SAT gaps tie; first axis survives. Incident face points are
    // not moved to the overlap midpoint (x=1.5) by the face manifold branch.
    // 100c0146..100c01d3 construct tangent XY (-1,-1),(-1,+1),(+1,+1),(+1,-1);
    // all-fit 100c03d0..100c03fb preserves that order without angular selection.
    for (const std::int32_t capacity : {0,1,65536,-65536,4,-1,65540}) {
        auto out = records();
        const auto low = static_cast<std::uint32_t>(capacity) & 0xffffU;
        const std::size_t bound = low == 0 ? 1 : (low > 8 ? 8 : low);
        const int count = low < 4 ? 1 : 4;
        check(collision_storage_bound(a,b,capacity) == bound, "11 physical bound");
        check(dispatch_collision(a,b,capacity,out) == count, "11 low16 face count");
        for (int i = 0; i < count; ++i) {
            contact(out[static_cast<std::size_t>(i)], points[static_cast<std::size_t>(i)],
                    {-1,-0.0f,-0.0f}, 1, a,b);
            check(same(out[static_cast<std::size_t>(i)].normal,{-1,-0.0f,-0.0f}),
                  "11 wrapper negation zero bits");
        }
        suffix(out,static_cast<std::size_t>(count));
    }
    offset[0] = 3;
    auto out = records();
    check(dispatch_collision(a,b,4,out) == 4, "11 touching face accepted");
    for (std::size_t i = 0; i < points.size(); ++i)
        contact(out[i], {2,points[i][1],points[i][2]}, {-1,-0.0f,-0.0f}, 0, a,b);
    suffix(out,4);
    offset[0] = 4;
    out = records();
    check(dispatch_collision(a,b,-1,out) == 0, "11 SAT separation");
    suffix(out,0); // The wrapper does not prewrite identity fields.
    const FloatBasis twice_identity{2,0,0, 0,2,0, 0,0,2};
    a.parameters = {2,2,2,0};
    b.parameters = {2,2,2,0};
    b.position = &origin;
    b.basis = &twice_identity;
    // No basis repair: code8 beats face gaps -3 with normalized edge gap -2.
    // cb6e0 assumes unit lines even for V=2*eY: s=3,t=-6, hence this exact
    // midpoint of (2,-1,1) and (2,-10,-2), not a clamped edge-segment midpoint.
    for (const std::int32_t capacity : {0,-1,65536}) {
        out = records();
        check(dispatch_collision(a,b,capacity,out) == 1, "11 edge ignores zero capacity");
        contact(out[0], {2,-5.5f,-0.5f}, {-0.0f,-0.0f,-1}, 2, a,b);
        check(same(out[0].normal,{-0.0f,-0.0f,-1}), "11 edge wrapper zero signs");
        suffix(out,1);
    }
    a.parameters = {4,4,4,0};
    offset = {2,0,0};
    b.position = &offset;
    b.basis = &identity;
    b.parameters = {2,0,2,0};
    // Four repeated line vertices survive strict clipping; m2 then reaches
    // the original zero-area/NaN selector's indeterminate stack-index read.
    out = records();
    rejects_indeterminate([&] { (void)dispatch_collision(a,b,2,out); });
    suffix(out,0);
    int child_owner = 0, parent_owner = 0;
    a.owner = &child_owner;
    auto wrapper = geometry(6,origin);
    wrapper.child = &a;
    wrapper.flags = 2;
    wrapper.owner = &parent_owner;
    wrapper.rewrite_identity = 1;
    rejects_indeterminate([&] { (void)dispatch_collision(wrapper,b,2,out); });
    check(a.position == &origin && a.basis == &identity && a.owner == &child_owner,
          "type6 domain error restores borrowed child state");
    check(wrapper.cached_position == origin && wrapper.cached_basis == identity
          && wrapper.flags == 2, "type6 domain error preserves recomputed cache/flags");
    suffix(out,0);
}


void ray_contacts() {
    FloatVector start{-3,0,0};
    auto ray = geometry(5,start,direction_x,{2,0,0,0});
    auto sphere = geometry(0,origin,identity,{1,0,0,0});
    auto box = geometry(1,origin,identity,{2,2,2,0});
    auto capsule = geometry(2,origin,identity,{1,2,0,0});
    for (auto* shape : {&sphere,&box,&capsule}) {
        auto out = records();
        check(dispatch_collision(ray,*shape,0,out) == 1, "5x exact maximum contact");
        contact(out[0], {-1,0,0}, {-1,0,0}, 2, ray,*shape);
        suffix(out,1);
        ray.parameters[0] = 1;
        out = records();
        check(dispatch_collision(ray,*shape,-1,out) == 0, "5x maximum rejection");
        identities_only(out[0],ray,*shape);
        suffix(out,1);
        ray.parameters[0] = 2;
    }
    start = origin;
    ray.parameters[0] = 1;
    auto out = records();
    check(dispatch_collision(ray,box,0,out) == 1, "51 inside exit");
    contact(out[0], {1,0,0}, {-1,0,0}, 1, ray,box); // Exit intentionally has entry sign.
    FloatBasis tied_direction{0,0,1, 0,1,1, -1,0,0};
    start = {-2,-2,0};
    ray.basis = &tied_direction;
    out = records();
    check(dispatch_collision(ray,box,0,out) == 1, "51 interval tie");
    contact(out[0], {-1,-1,0}, {-1,0,0}, 1, ray,box); // Axis0 wins strict ties.
    ray.basis = &direction_x;
    start = {-1,0,0};
    auto plane = geometry(4,origin,identity,{1,0,0,0});
    out = records();
    check(dispatch_collision(ray,plane,0,out) == 1, "54 contact");
    contact(out[0], origin, {-1,-0.0f,-0.0f}, 1, ray,plane);
    check(same(out[0].normal,{-1,-0.0f,-0.0f}), "54 normal polarity zero bits");
    ray.parameters[0] = 0;
    out = records();
    check(dispatch_collision(ray,plane,0,out) == 0, "54 range rejection");
    suffix(out,0);
    ray.basis = &identity;
    ray.parameters[0] = 4;
    out = records();
    check(dispatch_collision(ray,plane,-1,out) == 0, "54 exact parallel rejection");
    suffix(out,0);
}

void unordered_policies() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    auto a = geometry(0,origin,identity,{nan,0,0,0});
    FloatVector q{2,0,0};
    auto b = geometry(0,q,identity,{1,0,0,0});
    auto out = records();
    check(dispatch_collision(a,b,0,out) == 1, "00 unordered sum accepted");
    check(std::isnan(out[0].depth) && std::isnan(out[0].point[0])
          && out[0].normal == FloatVector{-1,0,0}, "00 unordered outputs");
    pads(out[0]);
    suffix(out,1);
    a.parameters[0] = 1;
    q[0] = nan;
    out = records();
    check(dispatch_collision(a,b,0,out) == 1, "00 unordered distance accepted");
    for (std::size_t i = 0; i < 3; ++i)
        check(std::isnan(out[0].normal[i]), "00 unordered distance is not fixed-normal branch");
    check(std::isnan(out[0].depth), "00 unordered distance scalar");
    pads(out[0]);
    suffix(out,1);
    q[0] = 2;
    auto nan_sphere = geometry(0,q,identity,{nan,0,0,0});
    auto nan_box = geometry(1,origin,identity,{2,2,2,0});
    out = records();
    check(dispatch_collision(nan_sphere,nan_box,0,out) == 1,
          "01 exterior unordered depth accepted");
    check(out[0].point == FloatVector{1,0,0}
          && out[0].normal == FloatVector{1,0,0} && std::isnan(out[0].depth),
          "01 exterior unordered fields");
    pads(out[0]);
    suffix(out,1);
    auto plane = geometry(4,origin,identity,{0,0,1,nan});
    a.parameters[0] = 1;
    out = records();
    check(dispatch_collision(a,plane,0,out) == 0, "04 unordered depth rejected");
    identities_only(out[0],a,plane);
    auto capsule = geometry(2,origin,identity,{1,2,0,0});
    out = records();
    check(dispatch_collision(capsule,plane,2,out) == 1,
          "24 first unordered accepted second unordered rejected");
    check(std::isnan(out[0].depth) && out[0].point == FloatVector{0,0,-2},
          "24 first unordered fields");
    suffix(out,1);
    auto box = geometry(1,origin,identity,{2,2,2,0});
    out = records();
    check(dispatch_collision(box,plane,3,out) == 3, "14 unordered depths accepted");
    for (std::size_t i = 0; i < 3; ++i) {
        check(std::isnan(out[i].depth), "14 stored unordered depth");
        pads(out[i]);
    }
    suffix(out,3);
}

void dispatch_filters_and_errors() {
    auto a = geometry(0,origin,identity,{1,0,0,0});
    auto b = geometry(0,origin,identity,{1,0,0,0});
    auto out = records();
    check(dispatch_collision(a,a,0,out) == 0, "same geometry filter");
    check(collision_storage_bound(a,a,0) == 0
          && dispatch_collision(a,a,0,{}) == 0, "same geometry permits empty storage");
    suffix(out,0);
    int owner = 0;
    a.owner = b.owner = &owner;
    check(dispatch_collision(a,b,0,out) == 0, "same nonnull owner filter");
    check(collision_storage_bound(a,b,0) == 0
          && dispatch_collision(a,b,0,{}) == 0, "same owner permits empty storage");
    suffix(out,0);
    a.owner = b.owner = nullptr;
    check(dispatch_collision(a,b,0,out) == 1, "null owners do not filter");
    for (std::uint32_t type = 0; type <= 5; ++type) {
        auto inactive = geometry(3,origin);
        auto other = geometry(type,origin);
        out = records();
        check(collision_storage_bound(inactive,other,-1) == 0, "type3 null bound");
        check(dispatch_collision(inactive,other,-1,{}) == 0, "type3 null cell");
        check(dispatch_collision(other,inactive,-1,out) == 0, "type3 reverse null cell");
        suffix(out,0);
    }
    for (std::uint32_t type : {4U,5U}) {
        auto c = geometry(type,origin);
        auto d = geometry(type,origin);
        check(collision_storage_bound(c,d,3) == 0, "44/55 null bound");
        check(dispatch_collision(c,d,3,{}) == 0, "44/55 null cell");
    }
    auto wrapper = geometry(6,origin);
    wrapper.flags = 2;
    check(collision_storage_bound(wrapper,a,0) == 0, "missing type6 child bound");
    out = records();
    check(dispatch_collision(wrapper,a,0,out) == 0, "missing type6 child");
    suffix(out,0);
    for (std::uint32_t unsupported : {8U,9U,10U,11U,12U,13U,14U,15U,
                                      std::numeric_limits<std::uint32_t>::max()}) {
        auto bad = geometry(unsupported,origin);
        out = records();
        rejects([&] { (void)collision_storage_bound(bad,a,0); }, "unsupported bound accepted");
        rejects([&] { (void)dispatch_collision(a,bad,0,out); }, "unsupported type invented miss");
        auto inactive = geometry(3,origin);
        rejects([&] { (void)dispatch_collision(inactive,bad,0,out); },
                "null cell hides unsupported type");
        suffix(out,0);
        wrapper.child = &bad;
        wrapper.cached_position = {43,47,53};
        rejects([&] { (void)dispatch_collision(wrapper,a,0,out); }, "unsupported child accepted");
        check(wrapper.cached_position == FloatVector{43,47,53}, "unsupported child mutated cache");
        check(bad.position == &origin && bad.basis == &identity && bad.owner == nullptr,
              "unsupported child mutated borrowed state");
        suffix(out,0);
        auto middle = geometry(6,origin);
        middle.child = &bad;
        middle.flags = 2;
        middle.cached_position = {59,61,67};
        wrapper.child = &middle;
        rejects([&] { (void)collision_storage_bound(wrapper,a,0); },
                "unsupported nested child bound accepted");
        rejects([&] { (void)dispatch_collision(a,wrapper,0,out); },
                "unsupported nested child invented miss");
        check(wrapper.cached_position == FloatVector{43,47,53}
              && middle.cached_position == FloatVector{59,61,67}
              && middle.position == &origin && middle.basis == &identity,
              "unsupported nested child mutates adapters");
        suffix(out,0);
        // Boundary validation must precede even identity/owner/null dispatch filters.
        bad.owner = a.owner = &owner;
        rejects([&] { (void)dispatch_collision(bad,a,0,out); }, "owner filter hides unsupported type");
        rejects([&] { (void)dispatch_collision(bad,bad,0,out); }, "identity filter hides unsupported type");
        a.owner = nullptr;
    }
    wrapper.child = &wrapper;
    rejects([&] { (void)collision_storage_bound(wrapper,a,0); }, "self child cycle bound accepted");
    rejects([&] { (void)dispatch_collision(wrapper,a,0,out); }, "self child cycle accepted");
    auto nested = geometry(6,origin);
    wrapper.child = &nested;
    nested.child = &wrapper;
    rejects([&] { (void)dispatch_collision(a,wrapper,0,out); }, "nested child cycle accepted");
    suffix(out,0);
    rejects([&] { (void)dispatch_collision(a,b,0,{}); }, "ignored capacity needs physical storage");
    auto box = geometry(1,origin,identity,{2,2,2,0});
    auto plane = geometry(4,origin,identity,{1,1,1,-2});
    out = records();
    rejects([&] { (void)dispatch_collision(box,plane,3,std::span(out).first(1)); },
            "partial-count normals need full physical storage");
    suffix(out,0);
    wrapper.child = &a;
    wrapper.cached_position = {43,47,53};
    rejects([&] { (void)dispatch_collision(wrapper,b,0,{}); }, "type6 insufficient storage accepted");
    check(wrapper.cached_position == FloatVector{43,47,53} && a.position == &origin
          && a.basis == &identity && a.owner == nullptr, "span error mutates transform state");
}

void transformed_children() {
    FloatVector local{1,0,0}, parent{2,0,0}, target{4,0,0};
    FloatBasis local_basis = identity;
    const FloatBasis quarter_turn{0,-1,0, 1,0,0, 0,0,1};
    int child_owner = 0, parent_owner = 0;
    auto child = geometry(0,local,local_basis,{1,0,0,0});
    auto other = geometry(0,target,identity,{1,0,0,0});
    auto wrapper = geometry(6,parent);
    wrapper.child = &child;
    wrapper.flags = 0x102U;
    wrapper.owner = &parent_owner;
    child.owner = &child_owner;
    auto out = records();
    check(collision_storage_bound(wrapper,other,0) == 1, "type6 child physical bound");
    check(dispatch_collision(wrapper,other,0,out) == 1, "type6 dirty child contact");
    contact(out[0], {3.5f,0,0}, {-1,0,0}, 1, child,other);
    check(wrapper.cached_position == FloatVector{3,0,0} && wrapper.cached_basis == identity,
          "type6 composed cache");
    check(wrapper.flags == 0x102U, "type6 dirty flag cleared");
    check(child.position == &local && child.basis == &local_basis && child.owner == &child_owner,
          "type6 borrowed pointer and owner restoration");
    local[0] = 2; // Borrowed mutation must be observed on another dirty call.
    wrapper.rewrite_identity = 1;
    out = records();
    check(dispatch_collision(wrapper,other,0,out) == 1, "type6 repeated dirty recompute");
    contact(out[0], target, {1,0,0}, 2, wrapper,other);
    check(wrapper.cached_position == target && wrapper.flags == 0x102U,
          "type6 dirty recompute cache/flags");
    check(child.position == &local && child.basis == &local_basis && child.owner == &child_owner,
          "type6 repeated restore");
    wrapper.flags = 0;
    parent = {100,0,0};
    local = {100,0,0};
    out = records();
    check(dispatch_collision(wrapper,other,0,out) == 1, "type6 clean uses cached transform");
    contact(out[0], target, {1,0,0}, 2, wrapper,other);
    check(wrapper.cached_position == target, "type6 clean recomputed cache");
    out = records();
    check(dispatch_collision(other,wrapper,0,out) == 1, "type6 reversed wrapper");
    contact(out[0], target, {-1,-0.0f,-0.0f}, 2, other,wrapper);
    check(same(out[0].normal,{-1,-0.0f,-0.0f}), "type6 outer swap zero signs");
    other.owner = &parent_owner;
    out = records();
    check(dispatch_collision(wrapper,other,0,out) == 0, "type6 parent owner filter");
    suffix(out,0);
    other.owner = nullptr;
    child.owner = other.owner = &child_owner;
    out = records();
    check(dispatch_collision(wrapper,other,0,out) == 1, "type6 temporary owner replaces child owner");
    check(child.owner == &child_owner, "type6 child owner restore after dispatch");
    other.owner = nullptr;
    wrapper.flags = 2;
    wrapper.basis = &quarter_turn;
    parent = {2,0,0};
    local = {1,0,0};
    target = {2,2,0};
    local_basis = quarter_turn;
    out = records();
    check(dispatch_collision(wrapper,other,0,out) == 1, "type6 rotated child contact");
    contact(out[0], {2,1.5f,0}, {0,-1,0}, 1, wrapper,other);
    check(wrapper.cached_position == FloatVector{2,1,0}
          && wrapper.cached_basis == FloatBasis{-1,0,0, 0,-1,0, 0,0,1},
          "type6 rowmajor matrix composition");
    check(child.position == &local && child.basis == &local_basis && child.owner == &child_owner,
          "type6 rotated borrowed state restore");
    target = {2,4,0};
    out = records();
    check(dispatch_collision(wrapper,other,0,out) == 0, "type6 child separation");
    identities_only(out[0],child,other); // Rewrite only returned records.
    check(child.position == &local && child.basis == &local_basis && child.owner == &child_owner,
          "type6 rejection restore");
}
} // namespace

int main() {
    try {
        scalar_contacts();
        capsule_contacts();
        box_plane_contacts();
        box_box_contacts();
        ray_contacts();
        unordered_policies();
        dispatch_filters_and_errors();
        transformed_children();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
