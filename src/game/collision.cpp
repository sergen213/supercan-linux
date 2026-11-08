#include "game/collision.hpp"
#include "game/collision_mesh.hpp"
#include "game/collision_numeric.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>

namespace supercan {
using collision_mesh_detail::E;
using collision_mesh_detail::ex;
using collision_mesh_detail::f32;
using collision_mesh_detail::x87_sqrt;
using collision_mesh_detail::helper_cb200;
void collision_mesh_detail::helper_cb200(FloatVector& v) {
    const float x = v[0], y = v[1], z = v[2];
    const float ax = f32(std::fabs(ex(x)));
    const float ay = f32(std::fabs(ex(y)));
    const float az = f32(std::fabs(ex(z)));
    // cb250/cb2cf TEST41 JNZ includes unordered in the X-selection arm.
    if (!(ay > ax) && !(az > ax)) {
        if (ax == 0.0f) {
            v[0] = 1.0f;
            v[1] = 0.0f;
            v[2] = 0.0f;
            return;
        }
        const E rec = E(1) / ex(ax);
        const float ry = f32(ex(y) * rec);
        const E rz_live = rec * ex(z);
        const float rz = f32(rz_live);
        const float g = f32(E(1) / x87_sqrt((rz_live * ex(rz) + ex(ry) * ex(ry)) + E(1)));
        v[0] = f32(static_cast<E>(std::copysign(static_cast<double>(g), static_cast<double>(x))));
        v[1] = f32(ex(g) * ex(ry));
        v[2] = f32(ex(g) * ex(rz));
    } else if (ay > ax && !(az > ay)) {
        const E rec = E(1) / ex(ay);
        const E rx = ex(x) * rec;
        const E rz_live = rec * ex(z);
        const float rz = f32(rz_live);
        const E g_live = E(1) / x87_sqrt((rz_live * ex(rz) + rx * rx) + E(1));
        const float g = f32(g_live);
        v[0] = f32(g_live * rx);
        v[1] = f32(static_cast<E>(std::copysign(static_cast<double>(g), static_cast<double>(y))));
        v[2] = f32(ex(g) * ex(rz));
    } else {
        const E rec = E(1) / ex(az);
        const E rx = ex(x) * rec;
        const E ry_live = rec * ex(y);
        const float ry = f32(ry_live);
        const E g_live = E(1) / x87_sqrt((ry_live * ex(ry) + rx * rx) + E(1));
        const float g = f32(g_live);
        v[0] = f32(g_live * rx);
        v[1] = f32(ex(g) * ex(ry));
        v[2] = f32(static_cast<E>(std::copysign(static_cast<double>(g), static_cast<double>(z))));
    }
}
namespace {
float basis(const CollisionGeometry& g, int row, int column) noexcept {
    return (*g.basis)[3 * row + column];
}
int dispatch_unchecked(CollisionGeometry&, CollisionGeometry&, std::int32_t,
                       CollisionContact*);
int helper_cb5e0(const FloatVector&, float, const FloatVector&, float,
                CollisionContact&);


int helper_cb5e0(const FloatVector& p, float rp, const FloatVector& q, float rq,
                CollisionContact& out) {
    const E dz = ex(p[2]) - ex(q[2]);
    const E dy = ex(p[1]) - ex(q[1]);
    const E dx = ex(p[0]) - ex(q[0]);
    const float dx32 = f32(dx);
    const float distance = f32(x87_sqrt((dx * dx + dy * dy) + dz * dz));
    const E sum = ex(rp) + ex(rq);
    if (ex(distance) > sum) return 0;
    if (distance <= 0.0f) {
        out.point[0] = p[0];
        out.point[1] = p[1];
        const float pz = p[2];
        out.depth = f32(sum);
        out.point[2] = pz;
        out.normal[0] = 1.0f;
        out.normal[1] = 0.0f;
        out.normal[2] = 0.0f;
        return 1;
    }
    const E inv = E(1) / ex(distance);
    out.normal[0] = f32(ex(dx32) * inv);
    out.normal[1] = f32((ex(p[1]) - ex(q[1])) * inv);
    out.normal[2] = f32((ex(p[2]) - ex(q[2])) * inv);
    const E k = ((ex(rq) - ex(rp)) - ex(distance)) * E(0.5);
    out.point[0] = f32(k * ex(out.normal[0]) + ex(p[0]));
    out.point[1] = f32(k * ex(out.normal[1]) + ex(p[1]));
    out.point[2] = f32(k * ex(out.normal[2]) + ex(p[2]));
    out.depth = f32(sum - ex(distance));
    return 1;
}

void helper_cb7b0(const FloatVector& p0, const FloatVector& p1,
                 const FloatVector& q0, const FloatVector& q1,
                 FloatVector& outp, FloatVector& outq) {
    FloatVector u, v, w, x, y;
    for (int i = 0; i != 3; ++i) u[i] = f32(ex(p1[i]) - ex(p0[i]));
    for (int i = 0; i != 3; ++i) v[i] = f32(ex(q1[i]) - ex(q0[i]));
    // Projection z on first use retains the difference across its FST.
    const auto project_pair = [&](const FloatVector& end, const FloatVector& start,
                                  FloatVector& delta, float& du, float& dv) {
        delta[0] = f32(ex(end[0]) - ex(start[0]));
        delta[1] = f32(ex(end[1]) - ex(start[1]));
        const E z = ex(end[2]) - ex(start[2]);
        delta[2] = f32(z);
        du = f32((z * ex(u[2]) + ex(delta[1]) * ex(u[1])) + ex(delta[0]) * ex(u[0]));
        dv = f32((ex(delta[2]) * ex(v[2]) + ex(delta[1]) * ex(v[1])) + ex(delta[0]) * ex(v[0]));
    };
    const auto copy_pair = [&](const FloatVector& p, const FloatVector& q) {
        outp[0] = p[0]; outp[1] = p[1]; outp[2] = p[2];
        outq[0] = q[0]; outq[1] = q[1]; outq[2] = q[2];
    };
    float a, b, c, d, e, f;
    project_pair(q0, p0, w, a, b);
    if (a <= 0.0f && b >= 0.0f) { copy_pair(p0, q0); return; }
    project_pair(q1, p0, x, c, d);
    if (c <= 0.0f && d <= 0.0f) { copy_pair(p0, q1); return; }
    project_pair(q0, p1, y, e, f);
    if (e >= 0.0f && f >= 0.0f) { copy_pair(p1, q0); return; }
    const E zx = ex(q1[0]) - ex(p1[0]);
    const E zy = ex(q1[1]) - ex(p1[1]);
    const E zz = ex(q1[2]) - ex(p1[2]);
    const float g = f32((zz * ex(u[2]) + zy * ex(u[1])) + zx * ex(u[0]));
    const float h = f32((zz * ex(v[2]) + zy * ex(v[1])) + zx * ex(v[0]));
    if (g >= 0.0f && h <= 0.0f) { copy_pair(p1, q1); return; }
    const float lu = f32((ex(u[2]) * ex(u[2]) + ex(u[1]) * ex(u[1])) + ex(u[0]) * ex(u[0]));
    FloatVector scaled;
    const auto edge_residual = [&](const FloatVector& delta, const FloatVector& direction,
                                   E quotient, const FloatVector& other, bool negate) {
        scaled[0] = f32(ex(direction[0]) * quotient);
        const E rx = (negate ? -ex(delta[0]) : ex(delta[0])) - ex(scaled[0]);
        scaled[1] = f32(ex(direction[1]) * quotient);
        const E ry = (negate ? -ex(delta[1]) : ex(delta[1])) - ex(scaled[1]);
        scaled[2] = f32(ex(direction[2]) * quotient);
        const E rz = (negate ? -ex(delta[2]) : ex(delta[2])) - ex(scaled[2]);
        return (rz * ex(other[2]) + ry * ex(other[1])) + rx * ex(other[0]);
    };
    const auto write_scaled_p = [&] {
        outp[0] = f32(ex(scaled[0]) + ex(p0[0]));
        outp[1] = f32(ex(scaled[1]) + ex(p0[1]));
        outp[2] = f32(ex(scaled[2]) + ex(p0[2]));
    };
    if (a >= 0.0f && e <= 0.0f && edge_residual(w, u, ex(a) / ex(lu), v, false) >= 0) {
        write_scaled_p();
        outq[0] = q0[0]; outq[1] = q0[1]; outq[2] = q0[2];
        return;
    }
    if (c >= 0.0f && g <= 0.0f && edge_residual(x, u, ex(c) / ex(lu), v, false) <= 0) {
        write_scaled_p();
        outq[0] = q1[0]; outq[1] = q1[1]; outq[2] = q1[2];
        return;
    }
    const float lv = f32((ex(v[2]) * ex(v[2]) + ex(v[1]) * ex(v[1])) + ex(v[0]) * ex(v[0]));
    const auto write_scaled_q = [&] {
        outq[0] = f32(ex(scaled[0]) + ex(q0[0]));
        outq[1] = f32(ex(scaled[1]) + ex(q0[1]));
        outq[2] = f32(ex(scaled[2]) + ex(q0[2]));
    };
    if (b <= 0.0f && d >= 0.0f && edge_residual(w, v, -(ex(b) / ex(lv)), u, true) >= 0) {
        outp[0] = p0[0]; outp[1] = p0[1]; outp[2] = p0[2];
        write_scaled_q(); return;
    }
    if (f <= 0.0f && h >= 0.0f && edge_residual(y, v, -(ex(f) / ex(lv)), u, true) <= 0) {
        outp[0] = p1[0]; outp[1] = p1[1]; outp[2] = p1[2];
        write_scaled_q(); return;
    }
    const E uv = (ex(v[2]) * ex(u[2]) + ex(v[1]) * ex(u[1])) + ex(v[0]) * ex(u[0]);
    const E determinant = ex(lv) * ex(lu) - uv * uv;
    if (determinant <= 0) { copy_pair(p0, q0); return; }
    const E inv = E(1) / determinant;
    const E s = (ex(lv) * ex(a) - uv * ex(b)) * inv;
    const float t = f32((uv * ex(a) - ex(lu) * ex(b)) * inv);
    outp[0] = f32(ex(u[0]) * s + ex(p0[0]));
    outp[1] = f32(ex(u[1]) * s + ex(p0[1]));
    outp[2] = f32(ex(u[2]) * s + ex(p0[2]));
    outq[0] = f32(ex(t) * ex(v[0]) + ex(q0[0]));
    outq[1] = f32(ex(t) * ex(v[1]) + ex(q0[1]));
    outq[2] = f32(ex(t) * ex(v[2]) + ex(q0[2]));
}

void helper_cbeb0(const FloatVector& positive, const FloatVector& negative,
                 const FloatVector& center, const FloatBasis& matrix,
                 const std::array<float,4>& dimensions, FloatVector& outa, FloatVector& outb) {
    FloatVector r, world;
    for (int i = 0; i != 3; ++i) r[i] = f32(ex(positive[i]) - ex(center[i]));
    std::array<E,3> p;
    p[0] = (ex(r[2]) * ex(matrix[6]) + ex(r[1]) * ex(matrix[3])) + ex(r[0]) * ex(matrix[0]);
    p[1] = ex(f32((ex(r[2]) * ex(matrix[7]) + ex(r[1]) * ex(matrix[4])) + ex(r[0]) * ex(matrix[1])));
    p[2] = ex(f32((ex(r[2]) * ex(matrix[8]) + ex(r[1]) * ex(matrix[5])) + ex(r[0]) * ex(matrix[2])));
    world[0] = f32(ex(negative[0]) - ex(positive[0]));
    world[1] = f32(ex(negative[1]) - ex(positive[1]));
    const E wz = ex(negative[2]) - ex(positive[2]);
    world[2] = f32(wz);
    std::array<E,3> direction;
    direction[0] = (wz * ex(matrix[6]) + ex(world[1]) * ex(matrix[3])) + ex(world[0]) * ex(matrix[0]);
    direction[1] = ex(f32((ex(world[2]) * ex(matrix[7]) + ex(world[1]) * ex(matrix[4])) + ex(world[0]) * ex(matrix[1])));
    direction[2] = ex(f32((ex(world[2]) * ex(matrix[8]) + ex(world[1]) * ex(matrix[5])) + ex(world[0]) * ex(matrix[2])));
    FloatVector sign;
    for (int i = 0; i != 3; ++i) {
        sign[i] = 1.0f;
        if (direction[i] < 0) {
            sign[i] = -1.0f;
            p[i] = i == 0 ? -p[i] : ex(f32(-p[i]));
            direction[i] = i == 0 ? -direction[i] : ex(f32(-direction[i]));
        }
    }
    FloatVector square, half, tau;
    for (int i = 0; i != 3; ++i) square[i] = f32(direction[i] * direction[i]);
    for (int i = 0; i != 3; ++i) half[i] = f32(ex(dimensions[i]) * E(0.5));
    std::array<std::uint32_t,3> state;
    for (int i = 0; i != 3; ++i) {
        if (!(direction[i] > 0)) { state[i] = 0; tau[i] = 2.0f; }
        else if (p[i] < -ex(half[i])) {
            state[i] = UINT32_MAX;
            tau[i] = f32((-ex(half[i]) - p[i]) / direction[i]);
        } else {
            state[i] = p[i] > ex(half[i]) ? 1u : 0u;
            tau[i] = f32((ex(half[i]) - p[i]) / direction[i]);
        }
    }
    const auto weight = [&](int i) { return ex(state[i] != 0 ? square[i] : 0.0f); };
    float t = 0.0f;
    const E g0 = (-(weight(0) * ex(tau[0])) - ex(tau[1]) * weight(1)) - ex(tau[2]) * weight(2);
    float saved = f32(g0);
    if (!(g0 >= 0)) {
        for (;;) {
            E event = 1;
            if (tau[0] > t && tau[0] < 1.0f) event = ex(tau[0]);
            if (tau[1] > t && tau[1] < 1.0f && ex(tau[1]) < event) event = ex(tau[1]);
            if (tau[2] > t && tau[2] < 1.0f && ex(tau[2]) < event) event = ex(tau[2]);
            const E next = ((event - ex(tau[0])) * weight(0) + (event - ex(tau[1])) * weight(1)) + (event - ex(tau[2])) * weight(2);
            if (next >= 0) {
                const E slope = (next - ex(saved)) / (event - ex(t));
                t = f32(ex(t) - ex(saved) / slope);
                break;
            }
            for (int i = 0; i != 3; ++i) if (ex(tau[i]) == event) {
                ++state[i];
                tau[i] = f32((ex(half[i]) - p[i]) / direction[i]);
            }
            t = f32(event);
            saved = f32(next);
            if (!(event < 1)) { t = 1.0f; break; }
        }
    }
    outa[0] = f32(ex(t) * ex(world[0]) + ex(positive[0]));
    outa[1] = f32(ex(t) * ex(world[1]) + ex(positive[1]));
    outa[2] = f32(ex(t) * ex(world[2]) + ex(positive[2]));
    std::array<E,3> q;
    for (int i = 0; i != 3; ++i) {
        q[i] = (ex(t) * direction[i] + p[i]) * ex(sign[i]);
        const float lower = f32(-ex(half[i]));
        if (q[i] < ex(lower)) q[i] = ex(lower);
        else if (q[i] > ex(half[i])) q[i] = ex(half[i]);
    }
    const float rx = f32((q[0] * ex(matrix[0]) + q[1] * ex(matrix[1])) + q[2] * ex(matrix[2]));
    const float ry = f32((q[2] * ex(matrix[5]) + q[1] * ex(matrix[4])) + q[0] * ex(matrix[3]));
    const E rz = (q[2] * ex(matrix[8]) + q[1] * ex(matrix[7])) + q[0] * ex(matrix[6]);
    outb[0] = f32(ex(rx) + ex(center[0]));
    outb[1] = f32(ex(ry) + ex(center[1]));
    outb[2] = f32(rz + ex(center[2]));
}

int kernel_100bd4b0(CollisionGeometry& a, CollisionGeometry& b, std::int32_t, CollisionContact* out) {
    out->a = &a; out->b = &b;
    const float rb = b.parameters[0];
    const FloatVector* cb = b.position;
    const float ra = a.parameters[0];
    return helper_cb5e0(*a.position, ra, *cb, rb, *out);
}

int kernel_100c0550(CollisionGeometry& a, CollisionGeometry& b, std::int32_t, CollisionContact* out) {
    out->b = &b; out->a = &a;
    const E dx = ex((*a.position)[0]) - ex((*b.position)[0]);
    const float dy = f32(ex((*a.position)[1]) - ex((*b.position)[1]));
    const float dz = f32(ex((*a.position)[2]) - ex((*b.position)[2]));
    FloatVector half, q;
    bool clamped = false;
    E h2 = 0;
    for (int i = 0; i != 3; ++i) {
        if (i != 2) half[i] = f32(ex(b.parameters[i]) * E(0.5));
        q[i] = f32((ex(dz) * ex(basis(b,2,i)) + ex(dy) * ex(basis(b,1,i))) + dx * ex(basis(b,0,i)));
        if (i == 2) { h2 = ex(b.parameters[2]) * E(0.5); half[2] = f32(h2); }
        const E lower = i == 2 ? -h2 : -ex(half[i]);
        if (ex(q[i]) < lower) { q[i] = f32(lower); clamped = true; }
        if (q[i] > half[i]) { q[i] = half[i]; clamped = true; }
    }
    if (!clamped) {
        int axis = 0;
        E best = ex(half[0]) - std::fabs(ex(q[0]));
        for (int i = 1; i != 3; ++i) {
            const E candidate = ex(half[i]) - std::fabs(ex(q[i]));
            const float stored = f32(candidate);
            if (candidate < best) { axis = i; best = ex(stored); }
        }
        const bool positive = q[axis] > 0.0f;
        out->point[0] = (*a.position)[0];
        out->point[1] = (*a.position)[1];
        out->point[2] = (*a.position)[2];
        FloatVector e{0.0f,0.0f,0.0f};
        e[axis] = positive ? 1.0f : -1.0f;
        for (int r = 0; r != 3; ++r)
            out->normal[r] = f32((ex(e[2]) * ex(basis(b,r,2)) + ex(e[1]) * ex(basis(b,r,1))) + ex(e[0]) * ex(basis(b,r,0)));
        out->depth = f32(best + ex(a.parameters[0]));
        return 1;
    }
    FloatVector w;
    for (int r = 0; r != 3; ++r)
        w[r] = f32((ex(q[2]) * ex(basis(b,r,2)) + ex(q[1]) * ex(basis(b,r,1))) + ex(q[0]) * ex(basis(b,r,0)));
    const E rx = dx - ex(w[0]);
    const float ry = f32(ex(dy) - ex(w[1]));
    const E rz = ex(dz) - ex(w[2]);
    const float rz32 = f32(rz);
    const E depth = ex(a.parameters[0]) - x87_sqrt((rz * ex(rz32) + ex(ry) * ex(ry)) + rx * rx);
    const float stored_depth = f32(depth);
    if (depth < 0) return 0;
    out->point[0] = f32(ex(w[0]) + ex((*b.position)[0]));
    out->point[1] = f32(ex(w[1]) + ex((*b.position)[1]));
    const E pz = ex(w[2]) + ex((*b.position)[2]);
    out->normal[1] = ry;
    out->normal[2] = rz32;
    out->point[2] = f32(pz);
    out->normal[0] = f32(rx);
    helper_cb200(out->normal);
    out->depth = stored_depth;
    return 1;
}

int kernel_100bd4f0(CollisionGeometry& a, CollisionGeometry& b, std::int32_t, CollisionContact* out) {
    out->a = &a; out->b = &b;
    const E depth = (ex(b.parameters[3]) - ((ex((*a.position)[2]) * ex(b.parameters[2]) + ex((*a.position)[1]) * ex(b.parameters[1])) + ex((*a.position)[0]) * ex(b.parameters[0]))) + ex(a.parameters[0]);
    if (!(depth >= 0)) return 0;
    out->normal[0] = b.parameters[0];
    out->normal[1] = b.parameters[1];
    out->normal[2] = b.parameters[2];
    for (int i = 0; i != 3; ++i)
        out->point[i] = f32(ex((*a.position)[i]) - ex(b.parameters[i]) * ex(a.parameters[0]));
    out->depth = f32(depth);
    return 1;
}

int kernel_100bd580(CollisionGeometry& a, CollisionGeometry& b, std::int32_t capacity, CollisionContact* out) {
    out->b = &b; out->a = &a;
    FloatVector s, magnitude;
    s[0] = f32(((ex(b.parameters[0]) * ex(basis(a,0,0)) + ex(b.parameters[1]) * ex(basis(a,1,0))) + ex(basis(a,2,0)) * ex(b.parameters[2])) * ex(a.parameters[0]));
    for (int i = 1; i != 3; ++i)
        s[i] = f32(((ex(basis(a,2,i)) * ex(b.parameters[2]) + ex(basis(a,1,i)) * ex(b.parameters[1])) + ex(basis(a,0,i)) * ex(b.parameters[0])) * ex(a.parameters[i]));
    for (int i = 0; i != 3; ++i) magnitude[i] = f32(std::fabs(ex(s[i])));
    const E depth = (((ex(magnitude[2]) + ex(magnitude[1])) + ex(magnitude[0])) * E(0.5) + ex(b.parameters[3])) - ((ex((*a.position)[2]) * ex(b.parameters[2]) + ex((*a.position)[1]) * ex(b.parameters[1])) + ex((*a.position)[0]) * ex(b.parameters[0]));
    const float depth0 = f32(depth);
    if (depth < 0) return 0;
    std::uint32_t k = std::uint32_t(capacity) & 0xffffu;
    if (k < 1) k = 1;
    else if (k > 3) k = 3;
    E px = ex((*a.position)[0]);
    FloatVector base;
    base[1] = (*a.position)[1]; base[2] = (*a.position)[2];
    for (int i = 0; i != 3; ++i) {
        const bool subtract = s[i] > 0.0f;
        const E x = (i == 0 ? ex(basis(a,0,i)) * ex(a.parameters[i]) : ex(a.parameters[i]) * ex(basis(a,0,i))) * E(0.5);
        px = subtract ? px - x : px + x;
        if (i == 2) base[0] = f32(px);
        const E y = (ex(a.parameters[i]) * ex(basis(a,1,i))) * E(0.5);
        base[1] = f32(subtract ? ex(base[1]) - y : ex(base[1]) + y);
        const E z = (ex(basis(a,2,i)) * ex(a.parameters[i])) * E(0.5);
        base[2] = f32(subtract ? ex(base[2]) - z : ex(base[2]) + z);
    }
    out[0].point[0] = base[0]; out[0].point[1] = base[1]; out[0].point[2] = base[2];
    out[0].normal[0] = b.parameters[0]; out[0].normal[1] = b.parameters[1]; out[0].normal[2] = b.parameters[2];
    out[0].depth = depth0;
    int count = 1;
    if (k != 1) {
        out[1].normal[0] = b.parameters[0]; out[1].normal[1] = b.parameters[1]; out[1].normal[2] = b.parameters[2];
        if (k == 3) {
            out[2].normal[0] = b.parameters[0]; out[2].normal[1] = b.parameters[1]; out[2].normal[2] = b.parameters[2];
        }
        int first, second;
        if (magnitude[0] < magnitude[1]) {
            if (magnitude[2] < magnitude[0]) { first = 2; second = magnitude[0] < magnitude[1] ? 0 : 1; }
            else { first = 0; second = magnitude[1] < magnitude[2] ? 1 : 2; }
        } else {
            if (magnitude[2] < magnitude[1]) { first = 2; second = magnitude[0] < magnitude[1] ? 0 : 1; }
            else { first = 1; second = !(magnitude[0] < magnitude[2]) ? 2 : 0; }
        }
        const E depth1e = ex(depth0) - ex(magnitude[first]);
        const float depth1 = f32(depth1e);
        const auto flip = [&](int axis, CollisionContact& contact) {
            const bool add = s[axis] > 0.0f;
            for (int r = 0; r != 3; ++r) {
                const E product = (r == 2 || (r == 0 && axis == 0)) ? ex(basis(a,r,axis)) * ex(a.parameters[axis]) : ex(a.parameters[axis]) * ex(basis(a,r,axis));
                contact.point[r] = f32(add ? ex(base[r]) + product : ex(base[r]) - product);
            }
        };
        if (!(depth1e < 0)) {
            flip(first, out[1]); out[1].depth = depth1; count = 2;
            if (k == 3) {
                const E depth2 = ex(depth1) - ex(magnitude[second]);
                if (!(depth2 < 0)) { flip(second, out[2]); out[2].depth = f32(depth2); count = 3; }
            }
        }
    }
    for (int i = 0; i != count; ++i) { out[i].a = &a; out[i].b = &b; }
    return count;
}

int kernel_100bdc40(CollisionGeometry& a, CollisionGeometry& b, std::int32_t, CollisionContact* out) {
    out->a = &a; out->b = &b;
    E t = ((ex((*b.position)[2]) - ex((*a.position)[2])) * ex(basis(a,2,2))
           + (ex((*b.position)[1]) - ex((*a.position)[1])) * ex(basis(a,1,2)))
           + (ex((*b.position)[0]) - ex((*a.position)[0])) * ex(basis(a,0,2));
    const float half = f32(ex(a.parameters[1]) * E(0.5));
    if (t > ex(half)) t = ex(half);
    const float lower = f32(-ex(half));
    if (t < ex(lower)) t = ex(lower);
    FloatVector q;
    q[0] = f32(t * ex(basis(a,0,2)) + ex((*a.position)[0]));
    q[1] = f32(t * ex(basis(a,1,2)) + ex((*a.position)[1]));
    const E qz = t * ex(basis(a,2,2)) + ex((*a.position)[2]);
    const float rb = b.parameters[0], ra = a.parameters[0];
    const FloatVector* cb = b.position;
    q[2] = f32(qz);
    return helper_cb5e0(q, ra, *cb, rb, *out);
}

int kernel_100bdd00(CollisionGeometry& a, CollisionGeometry& b, std::int32_t, CollisionContact* out) {
    out->a = &a; out->b = &b;
    const E half = ex(a.parameters[1]) * E(0.5);
    FloatVector positive, negative, qa, qb;
    for (int i = 0; i != 3; ++i) positive[i] = f32(half * ex(basis(a,i,2)) + ex((*a.position)[i]));
    negative[0] = f32(ex((*a.position)[0]) - half * ex(basis(a,0,2)));
    negative[1] = f32(ex((*a.position)[1]) - half * ex(basis(a,1,2)));
    const E nz = ex((*a.position)[2]) - half * ex(basis(a,2,2));
    const float radius = a.parameters[0];
    negative[2] = f32(nz);
    helper_cbeb0(positive, negative, *b.position, *b.basis, b.parameters, qa, qb);
    return helper_cb5e0(qa, radius, qb, 0.0f, *out);
}

int kernel_100bddc0(CollisionGeometry& a, CollisionGeometry& b, std::int32_t capacity, CollisionContact* out) {
    out->a = &a; out->b = &b;
    const E ha = ex(a.parameters[1]) * E(0.5);
    const float hb = f32(ex(b.parameters[1]) * E(0.5));
    FloatVector u{basis(a,0,2),basis(a,1,2),basis(a,2,2)};
    FloatVector v{basis(b,0,2),basis(b,1,2),basis(b,2,2)};
    const FloatVector* ca = a.position;
    const FloatVector* cb = b.position;
    const E w = (ex(v[2]) * ex(u[2]) + ex(v[1]) * ex(u[1])) + ex(v[0]) * ex(u[0]);
    FloatVector pa, pb;
    if (E(1) - w * w < ex(0.00001f)) {
        if (w < 0) for (int i = 0; i != 3; ++i) v[i] = f32(-ex(v[i]));
        const float q = f32((((ex((*ca)[2]) - ex((*cb)[2])) * ex(u[2])) + (ex((*ca)[1]) - ex((*cb)[1])) * ex(u[1])) + (ex((*ca)[0]) - ex((*cb)[0])) * ex(u[0]));
        float lo = f32(-ex(hb) - ex(q));
        float hi = f32(ex(hb) - ex(q));
        if (-ha > ex(lo)) lo = f32(-ha);
        if (ha < ex(hi)) hi = f32(ha);
        if (lo <= hi) {
            const auto points = [&](E t) {
                pa[0] = f32(t * ex(u[0]) + ex((*ca)[0]));
                pa[1] = f32(t * ex(u[1]) + ex((*ca)[1]));
                pa[2] = f32(t * ex(u[2]) + ex((*ca)[2]));
                const E tq = t + ex(q);
                pb[0] = f32(ex(v[0]) * tq + ex((*cb)[0]));
                pb[1] = f32(ex(v[1]) * tq + ex((*cb)[1]));
                pb[2] = f32(tq * ex(v[2]) + ex((*cb)[2]));
            };
            if ((std::uint32_t(capacity) & 0xffffu) >= 2 && lo < hi) {
                const float rb = b.parameters[0], ra = a.parameters[0];
                points(ex(lo));
                if (helper_cb5e0(pa, ra, pb, rb, out[0])) {
                    const float ra2 = a.parameters[0], rb2 = b.parameters[0];
                    points(ex(hi));
                    if (helper_cb5e0(pa, ra2, pb, rb2, out[1])) {
                        out[1].b = &b; out[1].a = &a;
                        return 2;
                    }
                }
            }
            const float ra = a.parameters[0], rb = b.parameters[0];
            points((ex(hi) + ex(lo)) * E(0.5));
            return helper_cb5e0(pa, ra, pb, rb, out[0]);
        }
    }
    FloatVector ap, am, bp, bm;
    const auto endpoints = [](const FloatVector& center, const FloatVector& axis, E half,
                              FloatVector& plus, FloatVector& minus) {
        const E x = ex(axis[0]) * half;
        plus[0] = f32(x + ex(center[0]));
        const E y = ex(axis[1]) * half;
        plus[1] = f32(y + ex(center[1]));
        const E z = ex(axis[2]) * half;
        const float zs = f32(z);
        plus[2] = f32(z + ex(center[2]));
        minus[0] = f32(ex(center[0]) - x);
        minus[1] = f32(ex(center[1]) - y);
        minus[2] = f32(ex(center[2]) - ex(zs));
    };
    endpoints(*a.position, u, ha, ap, am);
    endpoints(*b.position, v, ex(hb), bp, bm);
    helper_cb7b0(ap, am, bp, bm, pa, pb);
    return helper_cb5e0(pa, a.parameters[0], pb, b.parameters[0], out[0]);
}

int kernel_100be210(CollisionGeometry& a, CollisionGeometry& b, std::int32_t capacity, CollisionContact* out) {
    const E dot = (ex(basis(a,2,2)) * ex(b.parameters[2]) + ex(b.parameters[1]) * ex(basis(a,1,2))) + ex(b.parameters[0]) * ex(basis(a,0,2));
    const E sign = dot > 0 ? E(-1) : E(1);
    FloatVector p;
    p[0] = f32(ex((*a.position)[0]) + ((ex(basis(a,0,2)) * ex(a.parameters[1])) * sign) * E(0.5));
    p[1] = f32(ex((*a.position)[1]) + ((ex(basis(a,1,2)) * ex(a.parameters[1])) * sign) * E(0.5));
    const E pz = ex((*a.position)[2]) + ((ex(basis(a,2,2)) * ex(a.parameters[1])) * sign) * E(0.5);
    p[2] = f32(pz);
    const E depth = (ex(b.parameters[3]) - ((pz * ex(b.parameters[2]) + ex(p[1]) * ex(b.parameters[1])) + ex(p[0]) * ex(b.parameters[0]))) + ex(a.parameters[0]);
    if (depth < 0) return 0;
    out[0].normal[0] = b.parameters[0]; out[0].normal[1] = b.parameters[1]; out[0].normal[2] = b.parameters[2];
    out[0].point[0] = f32(ex(p[0]) - ex(b.parameters[0]) * ex(a.parameters[0]));
    out[0].point[1] = f32(ex(p[1]) - ex(b.parameters[1]) * ex(a.parameters[0]));
    out[0].point[2] = f32(ex(p[2]) - ex(a.parameters[0]) * ex(b.parameters[2]));
    out[0].depth = f32(depth);
    int count = 1;
    if ((std::uint32_t(capacity) & 0xffffu) >= 2) {
        for (int i = 0; i != 3; ++i)
            p[i] = f32(ex((*a.position)[i]) - ((ex(basis(a,i,2)) * ex(a.parameters[1])) * sign) * E(0.5));
        const E depth2 = (ex(b.parameters[3]) - ((ex(p[2]) * ex(b.parameters[2]) + ex(p[1]) * ex(b.parameters[1])) + ex(p[0]) * ex(b.parameters[0]))) + ex(a.parameters[0]);
        if (depth2 >= 0) {
            out[1].normal[0] = b.parameters[0]; out[1].normal[1] = b.parameters[1]; out[1].normal[2] = b.parameters[2];
            out[1].point[0] = f32(ex(p[0]) - ex(b.parameters[0]) * ex(a.parameters[0]));
            out[1].point[1] = f32(ex(p[1]) - ex(b.parameters[1]) * ex(a.parameters[0]));
            out[1].point[2] = f32(ex(p[2]) - ex(a.parameters[0]) * ex(b.parameters[2]));
            out[1].depth = f32(depth2); count = 2;
        }
    }
    for (int i = 0; i != count; ++i) { out[i].a = &a; out[i].b = &b; }
    return count;
}

// Literal pair (1,1), original 100c08d0 and 100bec40 closure.
// Integrated inside collision.cpp's anonymous namespace; requires E, ex, f32.
int box_clip_100bcec0(const float quad[8], const float bounds[2], float output[16]) noexcept;
void box_select_100bd0a0(int n, const float xy[16], int m, int seed, int* output);

void box_mul_100baf50(FloatVector* out, const FloatBasis* matrix,
                     const float* vector) noexcept {
    for (int row = 0; row != 3; ++row) {
        (*out)[row] = f32((ex((*matrix)[3 * row + 2]) * ex(vector[2]) +
                          ex((*matrix)[3 * row + 1]) * ex(vector[1])) +
                         ex((*matrix)[3 * row]) * ex(vector[0]));
    }
}

void box_transpose_100bea70(FloatVector* out, const FloatBasis* matrix,
                           const FloatVector* vector) noexcept {
    for (int column = 0; column != 3; ++column) {
        (*out)[column] = f32((ex((*matrix)[6 + column]) * ex((*vector)[2]) +
                             ex((*matrix)[3 + column]) * ex((*vector)[1])) +
                            ex((*matrix)[column]) * ex((*vector)[0]));
    }
}

E box_dot_100bcd90(const FloatVector& vector, const FloatBasis& matrix,
                  int column) noexcept {
    return (ex(matrix[6 + column]) * ex(vector[2]) +
            ex(vector[1]) * ex(matrix[3 + column])) +
           ex(vector[0]) * ex(matrix[column]);
}

E box_dot_100bcdb0(const FloatBasis& a, int i, const FloatBasis& b, int j) noexcept {
    return (ex(a[6 + i]) * ex(b[6 + j]) + ex(a[3 + i]) * ex(b[3 + j])) +
           ex(a[i]) * ex(b[j]);
}

void box_lines_100cb6e0(const FloatVector& p, const FloatVector& u,
                       const FloatVector& q, const FloatVector& v,
                       float* s_out, float* t_out) noexcept {
    const E dx = ex(q[0]) - ex(p[0]);
    const E dy = ex(q[1]) - ex(p[1]);
    const E dz = ex(q[2]) - ex(p[2]);
    const float c = f32((ex(u[2]) * ex(v[2]) + ex(v[1]) * ex(u[1])) +
                        ex(u[0]) * ex(v[0]));
    const float a = f32((dz * ex(u[2]) + dx * ex(u[0])) + dy * ex(u[1]));
    const E b = -((dy * ex(v[1]) + dx * ex(v[0])) + dz * ex(v[2]));
    const E determinant = ex(1.0f) - ex(c) * ex(c);
    if (determinant <= ex(0.0001f)) {
        *s_out = 0.0f;
        *t_out = 0.0f;
        return;
    }
    const E inverse = ex(1.0f) / determinant;
    *s_out = f32((b * ex(c) + ex(a)) * inverse);
    *t_out = f32((ex(a) * ex(c) + b) * inverse);
}

int box_100bec40(const FloatVector* center_a, const FloatBasis* basis_a,
                const float* sizes_a, const FloatVector* center_b,
                const FloatBasis* basis_b, const float* sizes_b,
                FloatVector* normal, float* selected_depth, int* selected_axis,
                int capacity, CollisionContact* out) {
    float d[3], t[3], a[3], b[3], rotation[3][3], absolute[3][3];
    for (int k = 0; k != 3; ++k)
        d[k] = f32(ex((*center_b)[k]) - ex((*center_a)[k]));
    for (int i = 0; i != 3; ++i)
        t[i] = f32((ex(d[2]) * ex((*basis_a)[6 + i]) +
                     ex(d[1]) * ex((*basis_a)[3 + i])) +
                    ex(d[0]) * ex((*basis_a)[i]));
    for (int i = 0; i != 3; ++i) a[i] = f32(ex(sizes_a[i]) * ex(0.5f));
    for (int j = 0; j != 3; ++j) b[j] = f32(ex(sizes_b[j]) * ex(0.5f));
    rotation[0][0] = f32((ex((*basis_a)[0]) * ex((*basis_b)[0]) +
                          ex((*basis_a)[6]) * ex((*basis_b)[6])) +
                         ex((*basis_a)[3]) * ex((*basis_b)[3]));
    for (int i = 0; i != 3; ++i) {
        for (int j = 0; j != 3; ++j) {
            if (i != 0 || j != 0)
                rotation[i][j] = f32(box_dot_100bcdb0(*basis_a, i, *basis_b, j));
        }
    }
    for (int i = 0; i != 3; ++i)
        for (int j = 0; j != 3; ++j)
            absolute[i][j] = f32(std::fabs(ex(rotation[i][j])));
    float best = -0x1.fffffep+127f;
    int code = 0;
    const float* axis_values = nullptr;
    bool negative = false;
    FloatVector local_axis;
    for (int i = 0; i != 3; ++i) {
        const E radius = ((ex(absolute[i][2]) * ex(b[2]) +
                            ex(absolute[i][1]) * ex(b[1])) +
                           ex(absolute[i][0]) * ex(b[0])) + ex(a[i]);
        const E gap = std::fabs(ex(t[i])) - radius;
        if (gap > ex(0.0f)) return 0;
        if (gap > ex(best)) {
            best = f32(gap);
            axis_values = basis_a->data() + i;
            negative = ex(t[i]) < ex(0.0f);
            code = i + 1;
        }
    }
    for (int j = 0; j != 3; ++j) {
        const E projection = (ex(d[2]) * ex((*basis_b)[6 + j]) +
                              ex(d[1]) * ex((*basis_b)[3 + j])) +
                             ex(d[0]) * ex((*basis_b)[j]);
        const E radius = ((ex(absolute[2][j]) * ex(a[2]) +
                            ex(absolute[1][j]) * ex(a[1])) +
                           ex(absolute[0][j]) * ex(a[0])) + ex(b[j]);
        const E gap = std::fabs(projection) - radius;
        if (gap > ex(0.0f)) return 0;
        if (gap > ex(best)) {
            best = f32(gap);
            axis_values = basis_b->data() + j;
            const E sign_projection = j == 0 ? projection :
                (ex(d[2]) * ex((*basis_b)[6 + j]) +
                 ex(d[1]) * ex((*basis_b)[3 + j])) + ex(d[0]) * ex((*basis_b)[j]);
            negative = sign_projection < ex(0.0f);
            code = j + 4;
        }
    }
    for (int i = 0; i != 3; ++i) {
        for (int j = 0; j != 3; ++j) {
            const int axis_code = 7 + 3 * i + j;
            E projection, radius, component0, component1;
            if (i == 0) {
                projection = ex(t[2]) * ex(rotation[1][j]) - ex(t[1]) * ex(rotation[2][j]);
                component0 = -ex(rotation[2][j]);
                component1 = ex(rotation[1][j]);
            } else if (i == 1) {
                projection = ex(t[0]) * ex(rotation[2][j]) - ex(t[2]) * ex(rotation[0][j]);
                component0 = -ex(rotation[0][j]);
                component1 = ex(rotation[2][j]);
            } else {
                projection = ex(t[1]) * ex(rotation[0][j]) - ex(t[0]) * ex(rotation[1][j]);
                component0 = -ex(rotation[1][j]);
                component1 = ex(rotation[0][j]);
            }
            const float projection32 = f32(projection);
            switch (axis_code) {
            case 7: radius = ((ex(absolute[0][1])*ex(b[2]) + ex(absolute[0][2])*ex(b[1])) + ex(absolute[2][0])*ex(a[1])) + ex(absolute[1][0])*ex(a[2]); break;
            case 8: radius = ((ex(absolute[0][0])*ex(b[2]) + ex(absolute[0][2])*ex(b[0])) + ex(absolute[2][1])*ex(a[1])) + ex(absolute[1][1])*ex(a[2]); break;
            case 9: radius = ((ex(absolute[2][2])*ex(a[1]) + ex(absolute[0][0])*ex(b[1])) + ex(absolute[1][2])*ex(a[2])) + ex(absolute[0][1])*ex(b[0]); break;
            case 10: radius = ((ex(absolute[1][1])*ex(b[2]) + ex(absolute[1][2])*ex(b[1])) + ex(absolute[2][0])*ex(a[0])) + ex(absolute[0][0])*ex(a[2]); break;
            case 11: radius = ((ex(absolute[1][0])*ex(b[2]) + ex(absolute[1][2])*ex(b[0])) + ex(absolute[2][1])*ex(a[0])) + ex(absolute[0][1])*ex(a[2]); break;
            case 12: radius = ((ex(absolute[1][0])*ex(b[1]) + ex(absolute[1][1])*ex(b[0])) + ex(absolute[2][2])*ex(a[0])) + ex(absolute[0][2])*ex(a[2]); break;
            case 13: radius = ((ex(absolute[2][1])*ex(b[2]) + ex(absolute[2][2])*ex(b[1])) + ex(absolute[1][0])*ex(a[0])) + ex(absolute[0][0])*ex(a[1]); break;
            case 14: radius = ((ex(absolute[2][0])*ex(b[2]) + ex(absolute[2][2])*ex(b[0])) + ex(absolute[1][1])*ex(a[0])) + ex(absolute[0][1])*ex(a[1]); break;
            default: radius = ((ex(absolute[2][0])*ex(b[1]) + ex(absolute[2][1])*ex(b[0])) + ex(absolute[1][2])*ex(a[0])) + ex(absolute[0][2])*ex(a[1]); break;
            }
            const E gap = std::fabs(projection) - radius;
            const float gap32 = f32(gap);
            if (gap > ex(0.0f)) return 0;
            const float negative_component32 = f32(component0);
            const E length = axis_code == 12 ?
                x87_sqrt(component1 * component1 + component0 * component0) :
                x87_sqrt(component0 * component0 + component1 * component1);
            if (!(length > ex(0.0f))) continue;
            const E inverse = ex(1.0f) / length;
            const E normalized_gap = ex(gap32) * inverse;
            if (!(ex(1.05f) * normalized_gap > ex(best))) continue;
            best = f32(normalized_gap);
            if (i == 0) {
                local_axis[0] = f32(ex(0.0f) * inverse);
                local_axis[1] = f32(ex(negative_component32) * inverse);
                local_axis[2] = f32(inverse * component1);
            } else if (i == 1) {
                local_axis[0] = f32(component1 * inverse);
                local_axis[1] = f32(ex(0.0f) * inverse);
                local_axis[2] = f32(ex(negative_component32) * inverse);
            } else {
                local_axis[0] = f32(ex(negative_component32) * inverse);
                local_axis[1] = f32(component1 * inverse);
                local_axis[2] = f32(inverse * ex(0.0f));
            }
            // Publish cross-axis storage only after all three original float stores.
            axis_values = local_axis.data();
            negative = ex(projection32) < ex(0.0f);
            code = axis_code;
        }
    }
    if (code == 0) return 0;
    if (code <= 6) {
        (*normal)[0] = axis_values[0];
        (*normal)[1] = axis_values[3];
        (*normal)[2] = axis_values[6];
    } else {
        box_mul_100baf50(normal, basis_a, axis_values);
    }
    if (negative)
        for (int k = 0; k != 3; ++k) (*normal)[k] = f32(-ex((*normal)[k]));
    *selected_depth = f32(-ex(best));
    if (code > 6) {
        FloatVector p = *center_a;
        for (int i = 0; i != 3; ++i) {
            const E sign = box_dot_100bcd90(*normal, *basis_a, i) > ex(0.0f) ? ex(1.0f) : ex(-1.0f);
            for (int k = 0; k != 3; ++k)
                p[k] = f32((ex((*basis_a)[3*k+i]) * ex(a[i])) * sign + ex(p[k]));
        }
        FloatVector q = *center_b;
        for (int j = 0; j != 3; ++j) {
            const E sign = box_dot_100bcd90(*normal, *basis_b, j) > ex(0.0f) ? ex(-1.0f) : ex(1.0f);
            for (int k = 0; k != 3; ++k)
                q[k] = f32((sign * ex((*basis_b)[3*k+j])) * ex(b[j]) + ex(q[k]));
        }
        const int i = (code - 7) / 3, j = (code - 7) % 3;
        FloatVector u, v;
        for (int k = 0; k != 3; ++k) u[k] = f32(ex((*basis_a)[3*k+i]));
        for (int k = 0; k != 3; ++k) v[k] = f32(ex((*basis_b)[3*k+j]));
        float s, t_line;
        box_lines_100cb6e0(p, u, q, v, &s, &t_line);
        const E px = ex(s)*ex(u[0]) + ex(p[0]);
        const E py = ex(s)*ex(u[1]) + ex(p[1]);
        const float pz = f32(ex(s)*ex(u[2]) + ex(p[2]));
        const E qx = ex(t_line)*ex(v[0]) + ex(q[0]);
        const float qy = f32(ex(t_line)*ex(v[1]) + ex(q[1]));
        const float qz = f32(ex(t_line)*ex(v[2]) + ex(q[2]));
        out[0].point[0] = f32((qx + px) * ex(0.5f));
        out[0].point[1] = f32((ex(qy) + py) * ex(0.5f));
        out[0].point[2] = f32((ex(qz) + ex(pz)) * ex(0.5f));
        out[0].depth = *selected_depth;
        *selected_axis = code;
        return 1;
    }
    const bool a_reference = code <= 3;
    const FloatVector* reference_center = a_reference ? center_a : center_b;
    const FloatVector* incident_center = a_reference ? center_b : center_a;
    const FloatBasis* reference_basis = a_reference ? basis_a : basis_b;
    const FloatBasis* incident_basis = a_reference ? basis_b : basis_a;
    const float* reference_half = a_reference ? a : b;
    const float* incident_half = a_reference ? b : a;
    FloatVector reference_normal;
    for (int k = 0; k != 3; ++k)
        reference_normal[k] = a_reference ? (*normal)[k] : f32(-ex((*normal)[k]));
    FloatVector incident_normal;
    box_transpose_100bea70(&incident_normal, incident_basis, &reference_normal);
    const E nx = std::fabs(ex(incident_normal[0]));
    const E ny = std::fabs(ex(incident_normal[1]));
    const E nz = std::fabs(ex(incident_normal[2]));
    const int face = ny > nx ? (ny > nz ? 1 : 2) : (nx > nz ? 0 : 2);
    const int u = face == 0 ? 1 : 0, v = face == 2 ? 1 : 2;
    FloatVector offset;
    // TEST AH,5 / JP also selects subtraction on unordered input.
    if (!(ex(incident_normal[face]) < ex(0.0f))) {
        for (int k = 0; k != 3; ++k)
            offset[k] = f32((ex((*incident_center)[k]) - ex((*reference_center)[k])) -
                            ex((*incident_basis)[3*k+face]) * ex(incident_half[face]));
    } else {
        for (int k = 0; k != 3; ++k)
            offset[k] = f32(ex((*incident_basis)[3*k+face]) * ex(incident_half[face]) +
                            (ex((*incident_center)[k]) - ex((*reference_center)[k])));
    }
    const int reference_face = a_reference ? code - 1 : code - 4;
    const int r = reference_face == 0 ? 1 : 0, s = reference_face == 2 ? 1 : 2;
    const float cx = f32((ex(offset[1])*ex((*reference_basis)[3+r]) + ex(offset[2])*ex((*reference_basis)[6+r])) + ex(offset[0])*ex((*reference_basis)[r]));
    const float cy = f32((ex(offset[1])*ex((*reference_basis)[3+s]) + ex(offset[2])*ex((*reference_basis)[6+s])) + ex(offset[0])*ex((*reference_basis)[s]));
    float c00 = f32(box_dot_100bcdb0(*reference_basis, r, *incident_basis, u));
    float c01 = f32(box_dot_100bcdb0(*reference_basis, r, *incident_basis, v));
    float c10 = f32(box_dot_100bcdb0(*reference_basis, s, *incident_basis, u));
    float c11 = f32(box_dot_100bcdb0(*reference_basis, s, *incident_basis, v));
    const E ux = ex(c00)*ex(incident_half[u]), uy = ex(c10)*ex(incident_half[u]);
    const E vx = ex(c01)*ex(incident_half[v]);
    const float vy = f32(ex(c11)*ex(incident_half[v]));
    float quad[8];
    quad[0] = f32((ex(cx)-ux)-vx);
    quad[1] = f32((ex(cy)-uy)-ex(vy));
    quad[2] = f32(vx+(ex(cx)-ux));
    quad[3] = f32(ex(vy)+(ex(cy)-uy));
    quad[4] = f32((vx+ux)+ex(cx));
    quad[5] = f32((ex(vy)+uy)+ex(cy));
    quad[6] = f32((ux+ex(cx))-vx);
    quad[7] = f32((uy+ex(cy))-ex(vy));
    const float bounds[2] = {reference_half[r], reference_half[s]};
    float clipped[16];
    const int clipped_count = box_clip_100bcec0(quad, bounds, clipped);
    if (clipped_count < 1) return 0;
    const E inverse = ex(1.0f)/(ex(c11)*ex(c00)-ex(c10)*ex(c01));
    c00 = f32(ex(c00)*inverse);
    c01 = f32(ex(c01)*inverse);
    c10 = f32(ex(c10)*inverse);
    c11 = f32(inverse*ex(c11));
    FloatVector points[8];
    float depths[8];
    int accepted = 0;
    for (int i = 0; i != clipped_count; ++i) {
        const E dx = ex(clipped[2*i])-ex(cx), dy = ex(clipped[2*i+1])-ex(cy);
        const float alpha = f32(dx*ex(c11)-dy*ex(c01));
        const E beta = dy*ex(c00)-dx*ex(c10);
        points[accepted][0] = f32((beta*ex((*incident_basis)[v]) + ex(alpha)*ex((*incident_basis)[u])) + ex(offset[0]));
        points[accepted][1] = f32((ex(alpha)*ex((*incident_basis)[3+u]) + beta*ex((*incident_basis)[3+v])) + ex(offset[1]));
        points[accepted][2] = f32((beta*ex((*incident_basis)[6+v]) + ex(alpha)*ex((*incident_basis)[6+u])) + ex(offset[2]));
        const E depth = ex(reference_half[reference_face]) -
            ((ex(reference_normal[2])*ex(points[accepted][2]) + ex(reference_normal[0])*ex(points[accepted][0])) + ex(reference_normal[1])*ex(points[accepted][1]));
        depths[accepted] = f32(depth);
        if (depth >= ex(0.0f)) {
            clipped[2*accepted] = clipped[2*i];
            clipped[2*accepted+1] = clipped[2*i+1];
            ++accepted;
        }
    }
    if (accepted < 1) return 0;
    int count = capacity;
    if (count > accepted) count = accepted;
    if (count < 1) count = 1;
    int indices[8];
    if (accepted > count) {
        int seed = 0;
        float deepest = depths[0];
        for (int i = 1; i != accepted; ++i) {
            if (ex(deepest) < ex(depths[i])) {
                deepest = depths[i];
                seed = i;
            }
        }
        box_select_100bd0a0(accepted, clipped, count, seed, indices);
    }
    for (int i = 0; i != count; ++i) {
        const int selected = accepted > count ? indices[i] : i;
        out[i].point[0] = f32(ex(points[selected][0])+ex((*reference_center)[0]));
        out[i].point[1] = f32(ex(points[selected][1])+ex((*reference_center)[1]));
        out[i].point[2] = f32(ex(points[selected][2])+ex((*reference_center)[2]));
        out[i].depth = depths[selected];
    }
    *selected_axis = code;
    return count;
}

int kernel_100c08d0(CollisionGeometry& a, CollisionGeometry& b,
                    std::int32_t capacity, CollisionContact* out) {
    FloatVector normal;
    float depth;
    int axis;
    const int count = box_100bec40(a.position, a.basis, a.parameters.data(),
                                  b.position, b.basis, b.parameters.data(),
                                  &normal, &depth, &axis,
                                  static_cast<int>(static_cast<std::uint32_t>(capacity) & 0xffffu), out);
    for (int i = 0; i < count; ++i) {
        out[i].normal[0] = f32(-ex(normal[0]));
        out[i].normal[1] = f32(-ex(normal[1]));
        out[i].normal[2] = f32(-ex(normal[2]));
        out[i].a = &a;
        out[i].b = &b;
    }
    return count;
}
// Included in the collision anonymous namespace providing E, f32(E), and ex(float).
// GNU-compatible x86/x86-64, binary32 float and x87 long double; no FP reassociation.
int box_clip_100bcec0(const float quad[8], const float bounds[2],
                     float output[16]) noexcept {
    float temporary[16];
    const float* source = quad;
    float* destination = output;
    int count = 4;
    const auto copy_word = [](float* to, const float* from) noexcept {
        unsigned int bits;
        __builtin_memcpy(&bits, from, 4);
        __builtin_memcpy(to, &bits, 4);
    };
    const auto finish = [&](const float* last, int size) noexcept {
        if (last != output) {
            for (int i = 0; i < 2 * size; ++i)
                copy_word(output + i, last + i);
        }
        return size;
    };
    for (int plane = 0; plane < 4; ++plane) {
        const int axis = plane / 2;
        const int other = 1 - axis;
        const E sign = (plane & 1) ? E(1) : E(-1);
        int written = 0;
        for (int i = 0; i < count; ++i) {
            if (sign * ex(source[2 * i + axis]) < ex(bounds[axis])) {
                copy_word(destination + 2 * written, source + 2 * i);
                copy_word(destination + 2 * written + 1, source + 2 * i + 1);
                if (++written == 8)
                    return finish(destination, written);
            }
            const int next = i + 1 < count ? i + 1 : 0;
            // The machine reclassifies current after its raw DWORD copies.
            const bool inside_current = sign * ex(source[2 * i + axis]) < ex(bounds[axis]);
            const bool inside_next = sign * ex(source[2 * next + axis]) < ex(bounds[axis]);
            if (inside_current != inside_next) {
                const E delta_other = ex(source[2 * next + other]) - ex(source[2 * i + other]);
                const E delta_axis = ex(source[2 * next + axis]) - ex(source[2 * i + axis]);
                const E slope = delta_other / delta_axis;
                const E offset = sign * ex(bounds[axis]) - ex(source[2 * i + axis]);
                destination[2 * written + other] = f32(slope * offset + ex(source[2 * i + other]));
                destination[2 * written + axis] = f32(sign * ex(bounds[axis]));
                if (++written == 8)
                    return finish(destination, written);
            }
        }
        count = written;
        source = destination;
        destination = destination == output ? temporary : output;
    }
    return finish(source, count);
}

void box_select_100bd0a0(int n, const float xy[16], int m, int seed,
                       int* output) {
    const auto x = [&](int i) noexcept { return ex(xy[2 * i]); };
    const auto y = [&](int i) noexcept { return ex(xy[2 * i + 1]); };
    E cx;
    E cy;
    if (n == 1) {
        cx = x(0);
        cy = y(0);
    } else if (n == 2) {
        cx = (x(1) + x(0)) * ex(0.5f);
        cy = (y(1) + y(0)) * ex(0.5f);
    } else {
        E area = ex(0.0f);
        float moment_x = 0.0f;
        float moment_y = 0.0f;
        int j = 0;
        // Four-edge stores are deliberately asymmetric; do not replace with
        // a uniform shoelace loop or round the retained cross products.
        for (; j + 4 <= n - 1; j += 4) {
            const E a0 = y(j + 1) * x(j) - y(j) * x(j + 1);
            const float c0 = f32(a0);
            const E area0 = area + a0;
            const E mx0 = (x(j + 1) + x(j)) * ex(c0) + ex(moment_x);
            const float my0 = f32((y(j + 1) + y(j)) * ex(c0) + ex(moment_y));

            const E a1 = x(j + 1) * y(j + 2) - y(j + 1) * x(j + 2);
            const float c1 = f32(a1);
            const float area01 = f32(a1 + area0);
            const E mx1 = (x(j + 2) + x(j + 1)) * ex(c1) + mx0;
            const E my1 = (y(j + 1) + y(j + 2)) * ex(c1) + ex(my0);

            const E a2 = y(j + 3) * x(j + 2) - y(j + 2) * x(j + 3);
            const float area012 = f32(ex(area01) + a2);
            moment_x = f32((x(j + 2) + x(j + 3)) * a2 + mx1);
            moment_y = f32((y(j + 3) + y(j + 2)) * a2 + my1);

            const E a3 = y(j + 4) * x(j + 3) - y(j + 3) * x(j + 4);
            const float c3 = f32(a3);
            area = a3 + ex(area012);
            moment_x = f32((x(j + 4) + x(j + 3)) * ex(c3) + ex(moment_x));
            moment_y = f32((y(j + 4) + y(j + 3)) * ex(c3) + ex(moment_y));
        }
        for (; j < n - 1; ++j) {
            const E a = x(j) * y(j + 1) - x(j + 1) * y(j);
            area = area + a;
            moment_x = f32((x(j + 1) + x(j)) * a + ex(moment_x));
            moment_y = f32((y(j) + y(j + 1)) * a + ex(moment_y));
        }
        const E closing = y(0) * x(n - 1) - y(n - 1) * x(0);
        const float closing32 = f32(closing);
        const float reciprocal = f32(ex(1.0f) / ((closing + area) * ex(3.0f)));
        cx = ((x(0) + x(n - 1)) * ex(closing32) + ex(moment_x)) * ex(reciprocal);
        cy = ((y(n - 1) + y(0)) * ex(closing32) + ex(moment_y)) * ex(reciprocal);
    }

    float angles[8];
    for (int i = 0; i < n; ++i) {
        const E dy = y(i) - cy;
        const E dx = x(i) - cx;
        E angle;
        __asm__ volatile("fpatan" : "=t"(angle) : "0"(dx), "u"(dy) : "st(1)");
        angles[i] = f32(angle);
    }
    int available[8];
    for (int i = 0; i < n; ++i)
        available[i] = 1;
    output[0] = seed;
    available[seed] = 0;
    if (m <= 1)
        return;

    const E pi = ex(0x1.921fb6p+1f);   // 101ae244, bits 40490fdb
    const E tau = ex(0x1.921fb6p+2f);  // 101ae248, bits 40c90fdb
    const E step = tau / E(m);
    for (int j = 1; j < m; ++j) {
        E target = E(j) * step + ex(angles[seed]);
        if (target > pi)
            target = target - tau;
        E best = ex(1000000000.0f);
        bool chosen = false;
        for (int i = 0; i < n; ++i) {
            if (available[i] == 0)
                continue;
            E distance = __builtin_fabsl(ex(angles[i]) - target);
            float distance32 = f32(distance);
            if (distance > pi) {
                distance = tau - distance;
                distance32 = f32(distance);
            }
            if (distance < best) {
                output[j] = i;
                best = ex(distance32);
                chosen = true;
            }
        }
        // Original 100bd481 reads stale stack contents if the scan never wins.
        // Stop at that indeterminate-state boundary without inventing an index.
        if (!chosen)
            throw std::domain_error("Original collision selector requires indeterminate stack index");
        available[output[j]] = 0;
    }
}

// Integrate inside collision.cpp's anonymous namespace, after common ex/f32/basis.
// Source: original-collision-kernel-contract.json, pairs_5_and_default,
// embedded original_machine_instructions; the FST stages below are intentional.


int helper_be410(CollisionGeometry& a, const FloatVector& center,
                 float radius, int interior, CollisionContact& out) {
    const E dx = ex((*a.position)[0]) - ex(center[0]);
    const E dy = ex((*a.position)[1]) - ex(center[1]);
    const E dz = ex((*a.position)[2]) - ex(center[2]);
    const float b = f32((dz * ex(basis(a, 2, 2)) + dy * ex(basis(a, 1, 2)))
                        + dx * ex(basis(a, 0, 2)));
    const float c = f32(((dz * dz + dy * dy) + dx * dx) - ex(radius) * ex(radius));
    const E disc = ex(b) * ex(b) - ex(c);
    if (disc < E(0)) return 0;
    const E root = x87_sqrt(disc);
    float t;
    if (interior == 0 || !(c >= 0.0f)) {
        const E near = -ex(b) - root;
        t = f32(near); // be4a2 FST before the live-value test.
        if (near < E(0)) {
            const E far = root - ex(b);
            t = f32(far);
            if (far < E(0)) return 0;
        }
    } else {
        const E far = root - ex(b);
        t = f32(far);
        if (far < E(0)) return 0;
    }
    if (t > a.parameters[0]) return 0;
    out.point[0] = f32(ex(t) * ex(basis(a, 0, 2)) + ex((*a.position)[0]));
    out.point[1] = f32(ex(t) * ex(basis(a, 1, 2)) + ex((*a.position)[1]));
    out.point[2] = f32(ex(t) * ex(basis(a, 2, 2)) + ex((*a.position)[2]));
    // be523 TEST5 JNP takes only ordered less; unordered uses +1 when exterior.
    const E polarity = c < 0.0f || interior != 0 ? E(-1) : E(1);
    out.normal[0] = f32((ex(out.point[0]) - ex(center[0])) * polarity);
    out.normal[1] = f32((ex(out.point[1]) - ex(center[1])) * polarity);
    out.normal[2] = f32((ex(out.point[2]) - ex(center[2])) * polarity);
    helper_cb200(out.normal);
    out.depth = t;
    return 1;
}

int kernel_100be580(CollisionGeometry& a, CollisionGeometry& b,
                    std::int32_t, CollisionContact* out) {
    out->a = &a;
    out->b = &b;
    const float radius = b.parameters[0];
    return helper_be410(a, *b.position, radius, 0, *out);
}

int kernel_100be5b0(CollisionGeometry& a, CollisionGeometry& b,
                    std::int32_t, CollisionContact* out) {
    out->a = &a;
    out->b = &b;
    const float h = f32(ex(b.parameters[1]) * E(0.5));
    const float dx = f32(ex((*a.position)[0]) - ex((*b.position)[0]));
    const float dy = f32(ex((*a.position)[1]) - ex((*b.position)[1]));
    const float dz = f32(ex((*a.position)[2]) - ex((*b.position)[2]));
    const E q = (ex(dz) * ex(basis(b, 2, 2)) + ex(dy) * ex(basis(b, 1, 2)))
                 + ex(dx) * ex(basis(b, 0, 2));
    const float ex0 = f32(q * ex(basis(b, 0, 2)) - ex(dx));
    const float ey0 = f32(q * ex(basis(b, 1, 2)) - ex(dy));
    const float ez0 = f32(q * ex(basis(b, 2, 2)) - ex(dz));
    const E c_live = ((ex(ez0) * ex(ez0) + ex(ey0) * ex(ey0)) + ex(ex0) * ex(ex0))
                      - ex(b.parameters[0]) * ex(b.parameters[0]);
    const float c = f32(c_live);
    int interior = 0;
    E endpoint_s;
    if (c_live < E(0)) {
        E s = q;
        if (s < -ex(h)) s = -ex(h);
        else if (s > ex(h)) s = ex(h);
        const E cx = s * ex(basis(b, 0, 2)) + ex((*b.position)[0]);
        const E cy = s * ex(basis(b, 1, 2)) + ex((*b.position)[1]);
        const E cz = s * ex(basis(b, 2, 2)) + ex((*b.position)[2]);
        const float ez = f32(ex((*a.position)[2]) - cz);
        const E ey = ex((*a.position)[1]) - cy;
        const E exx = ex((*a.position)[0]) - cx;
        const E squared = (exx * exx + ey * ey) + ex(ez) * ex(ez);
        // be702 TEST41 JNZ accepts ordered <= and unordered as endpoint fallback.
        if (!(ex(b.parameters[0]) * ex(b.parameters[0]) > squared)) {
            endpoint_s = s < E(0) ? -ex(h) : ex(h);
            goto endpoint;
        }
        interior = 1;
    }
    {
        const E p = (ex(basis(a, 2, 2)) * ex(basis(b, 2, 2))
                     + ex(basis(a, 1, 2)) * ex(basis(b, 1, 2)))
                     + ex(basis(a, 0, 2)) * ex(basis(b, 0, 2));
        const E vx = p * ex(basis(b, 0, 2)) - ex(basis(a, 0, 2));
        const E vy = p * ex(basis(b, 1, 2)) - ex(basis(a, 1, 2));
        const E vz = p * ex(basis(b, 2, 2)) - ex(basis(a, 2, 2));
        const float aa = f32((vz * vz + vy * vy) + vx * vx);
        E bb_live = (vz * ex(ez0) + vy * ex(ey0)) + vx * ex(ex0);
        bb_live = bb_live + bb_live;
        const float bb = f32(bb_live);
        const E disc_live = bb_live * ex(bb) - (ex(aa) * ex(c)) * E(4);
        const float disc = f32(disc_live);
        if (disc_live < E(0)) {
            if (interior == 0) return 0;
            // be7a5 compares retained direction dot p, not origin dot q.
            endpoint_s = p < E(0) ? -ex(h) : ex(h);
            goto endpoint;
        }
        const E root = x87_sqrt(ex(disc));
        const E rec = E(1) / (ex(aa) + ex(aa));
        const E first = (-ex(bb) - root) * rec;
        float t = f32(first);
        if (first < E(0)) {
            t = f32((root - ex(bb)) * rec);
            if (t < 0.0f) return 0; // be802 reloads the rounded second root.
        }
        if (t > a.parameters[0]) return 0;
        out->point[0] = f32(ex(t) * ex(basis(a, 0, 2)) + ex((*a.position)[0]));
        out->point[1] = f32(ex(t) * ex(basis(a, 1, 2)) + ex((*a.position)[1]));
        const E live_z = ex(t) * ex(basis(a, 2, 2)) + ex((*a.position)[2]);
        out->point[2] = f32(live_z); // be85e FST retains live z for projection.
        const float hit_dx = f32(ex(out->point[0]) - ex((*b.position)[0]));
        const float hit_dy = f32(ex(out->point[1]) - ex((*b.position)[1]));
        const E hit_q = ((live_z - ex((*b.position)[2])) * ex(basis(b, 2, 2))
                         + ex(hit_dy) * ex(basis(b, 1, 2)))
                         + ex(hit_dx) * ex(basis(b, 0, 2));
        // be8ba TEST1 JNZ sends unordered to the single endpoint helper too.
        if (hit_q >= -ex(h) && hit_q <= ex(h)) {
            const E polarity = interior != 0 ? E(-1) : E(1);
            out->normal[0] = f32((ex(out->point[0])
                                  - (hit_q * ex(basis(b, 0, 2)) + ex((*b.position)[0]))) * polarity);
            out->normal[1] = f32((ex(out->point[1])
                                  - (hit_q * ex(basis(b, 1, 2)) + ex((*b.position)[1]))) * polarity);
            out->normal[2] = f32((ex(out->point[2])
                                  - (hit_q * ex(basis(b, 2, 2)) + ex((*b.position)[2]))) * polarity);
            helper_cb200(out->normal);
            out->depth = t;
            return 1;
        }
        endpoint_s = hit_q < E(0) ? -ex(h) : ex(h);
    }
endpoint:
    const float radius = b.parameters[0];
    FloatVector center;
    center[0] = f32(endpoint_s * ex(basis(b, 0, 2)) + ex((*b.position)[0]));
    center[1] = f32(endpoint_s * ex(basis(b, 1, 2)) + ex((*b.position)[1]));
    center[2] = f32(endpoint_s * ex(basis(b, 2, 2)) + ex((*b.position)[2]));
    return helper_be410(a, center, radius, interior, *out);
}

int kernel_100be980(CollisionGeometry& a, CollisionGeometry& b,
                    std::int32_t, CollisionContact* out) {
    const E numerator = ex(b.parameters[3])
                         - ((ex(b.parameters[2]) * ex((*a.position)[2])
                             + ex(b.parameters[1]) * ex((*a.position)[1]))
                             + ex(b.parameters[0]) * ex((*a.position)[0]));
    const E polarity = numerator > E(0) ? E(-1) : E(1);
    const E denominator = (ex(basis(a, 2, 2)) * ex(b.parameters[2])
                           + ex(b.parameters[1]) * ex(basis(a, 1, 2)))
                           + ex(b.parameters[0]) * ex(basis(a, 0, 2));
    if (denominator == E(0)) return 0;
    const E t = numerator / denominator;
    if (t < E(0) || t > ex(a.parameters[0])) return 0;
    out->point[0] = f32(t * ex(basis(a, 0, 2)) + ex((*a.position)[0]));
    out->point[1] = f32(t * ex(basis(a, 1, 2)) + ex((*a.position)[1]));
    out->point[2] = f32(t * ex(basis(a, 2, 2)) + ex((*a.position)[2]));
    out->normal[0] = f32(polarity * ex(b.parameters[0]));
    out->normal[1] = f32(polarity * ex(b.parameters[1]));
    const E normal_z = polarity * ex(b.parameters[2]);
    out->a = &a;
    out->b = &b;
    out->normal[2] = f32(normal_z);
    out->depth = f32(t);
    return 1;
}

int kernel_100c0970(CollisionGeometry& a, CollisionGeometry& b,
                    std::int32_t, CollisionContact* out) {
    out->a = &a;
    out->b = &b;
    const E dx = ex((*a.position)[0]) - ex((*b.position)[0]);
    const E dy = ex((*a.position)[1]) - ex((*b.position)[1]);
    const E dz = ex((*a.position)[2]) - ex((*b.position)[2]);
    float q[3], v[3], sign[3], h[3];
    for (int i = 0; i != 3; ++i)
        q[i] = f32((dz * ex(basis(b, 2, i)) + dy * ex(basis(b, 1, i)))
                    + dx * ex(basis(b, 0, i)));
    const float ux = basis(a, 0, 2), uy = basis(a, 1, 2), uz = basis(a, 2, 2);
    for (int i = 0; i != 3; ++i)
        v[i] = f32((ex(uz) * ex(basis(b, 2, i)) + ex(uy) * ex(basis(b, 1, i)))
                    + ex(ux) * ex(basis(b, 0, i)));
    for (int i = 0; i != 3; ++i) {
        if (v[i] < 0.0f) {
            q[i] = f32(-ex(q[i]));
            v[i] = f32(-ex(v[i]));
            sign[i] = 1.0f;
        } else sign[i] = -1.0f;
    }
    for (int i = 0; i != 3; ++i) h[i] = f32(ex(b.parameters[i]) * E(0.5));
    for (int i = 0; i != 3; ++i) {
        if (q[i] < -h[i] && v[i] <= 0.0f) return 0;
        if (q[i] > h[i]) return 0;
    }
    if (v[0] == 0.0f && v[1] == 0.0f && v[2] == 0.0f) return 0;
    float near = -std::numeric_limits<float>::max();
    E far = ex(std::numeric_limits<float>::max());
    int near_axis = 0, far_axis = 0;
    for (int i = 0; i != 3; ++i) {
        if (v[i] == 0.0f) continue;
        const E rec = E(1) / ex(v[i]);
        const E lo = (-ex(h[i]) - ex(q[i])) * rec;
        if (lo > ex(near)) {
            near = f32(lo);
            near_axis = i;
        }
        const E hi = (ex(h[i]) - ex(q[i])) * rec;
        const float stored_hi = f32(hi); // c0c55/c0cb7/c0d18 FST occurs even if not selected.
        if (hi < far) {
            far = ex(stored_hi);
            far_axis = i;
        }
    }
    if (ex(near) > far) return 0;
    E t = far;
    int axis = far_axis;
    if (near >= 0.0f) {
        t = ex(near);
        axis = near_axis;
    }
    if (t < E(0) || t > ex(a.parameters[0])) return 0;
    out->point[0] = f32(t * ex(basis(a, 0, 2)) + ex((*a.position)[0]));
    out->point[1] = f32(t * ex(basis(a, 1, 2)) + ex((*a.position)[1]));
    out->point[2] = f32(t * ex(basis(a, 2, 2)) + ex((*a.position)[2]));
    out->normal[0] = f32(ex(basis(b, 0, axis)) * ex(sign[axis]));
    out->normal[1] = f32(ex(basis(b, 1, axis)) * ex(sign[axis]));
    out->normal[2] = f32(ex(basis(b, 2, axis)) * ex(sign[axis]));
    out->depth = f32(t);
    return 1;
}

void helper_c1630(FloatBasis& out, const FloatBasis& left, const FloatBasis& right) {
    // c1650 first sum is ((k1+k0)+k2); all later sums are ((k2+k1)+k0).
    // Write directly, row-major: original has no alias-safe matrix temporary.
    out[0] = f32((ex(left[1]) * ex(right[3]) + ex(left[0]) * ex(right[0]))
                  + ex(left[2]) * ex(right[6]));
    for (int r = 0; r != 3; ++r)
        for (int c = 0; c != 3; ++c) {
            if (r == 0 && c == 0) continue;
            out[3 * r + c] = f32((ex(left[3 * r + 2]) * ex(right[6 + c])
                                  + ex(left[3 * r + 1]) * ex(right[3 + c]))
                                  + ex(left[3 * r]) * ex(right[c]));
        }
}

void helper_c1720(CollisionGeometry& a) {
    const FloatBasis* parent_matrix = a.basis;
    const FloatVector* child_position = a.child->position;
    for (int r = 0; r != 3; ++r)
        a.cached_position[r] = f32((ex((*parent_matrix)[3 * r + 2]) * ex((*child_position)[2])
                                   + ex((*parent_matrix)[3 * r + 1]) * ex((*child_position)[1]))
                                   + ex((*parent_matrix)[3 * r]) * ex((*child_position)[0]));
    const FloatVector* parent_position = a.position;
    CollisionGeometry* child = a.child;
    for (int r = 0; r != 3; ++r)
        a.cached_position[r] = f32(ex((*parent_position)[r]) + ex(a.cached_position[r]));
    const FloatBasis* right = child->basis;
    const FloatBasis* left = a.basis;
    helper_c1630(a.cached_basis, *left, *right);
}

int kernel_100c17b0(CollisionGeometry& a, CollisionGeometry& b,
                    std::int32_t cap, CollisionContact* out) {
    if (a.child == nullptr) return 0;
    CollisionGeometry* const borrowed_child = a.child;
    const FloatBasis* saved_basis = a.child->basis;
    const void* saved_owner = a.child->owner;
    const FloatVector* saved_position = a.child->position;
    if ((a.flags & 2u) != 0) helper_c1720(a);
    a.child->position = &a.cached_position;
    a.child->basis = &a.cached_basis;
    a.child->owner = a.owner;
    int count;
    try {
        count = dispatch_unchecked(*a.child, b, cap, out);
    } catch (...) {
        // Native rejected-domain/callback exceptions restore the actual borrowed
        // child even if a synchronous callback rebound the wrapper child slot.
        borrowed_child->position = saved_position;
        borrowed_child->basis = saved_basis;
        borrowed_child->owner = saved_owner;
        throw;
    }
    if (a.rewrite_identity != 0 && count > 0)
        for (int i = 0; i != count; ++i) out[i].a = &a;
    // c1838..c1852 reloads the child for each restoration, in this order.
    a.child->position = saved_position;
    a.child->basis = saved_basis;
    a.child->owner = saved_owner;
    return count;
}


using Kernel = int (*)(CollisionGeometry&, CollisionGeometry&, std::int32_t,
                       CollisionContact*);
struct Cell { Kernel kernel; bool swap; };
using collision_mesh_detail::kernel_100bb900;
using collision_mesh_detail::kernel_100ca970;
using collision_mesh_detail::kernel_100c3100;
using collision_mesh_detail::kernel_100c8100;
using collision_mesh_detail::kernel_100c5750;
// Original 105be850 rows 0..7; 3/7 and 4/7 are literal null cells.
constexpr Cell cells[8][8] = {
    {{kernel_100bd4b0,0},{kernel_100c0550,0},{kernel_100bdc40,1},{nullptr,0},{kernel_100bd4f0,0},{kernel_100be580,1},{kernel_100c17b0,1},{kernel_100bb900,1}},
    {{kernel_100c0550,1},{kernel_100c08d0,0},{kernel_100bdd00,1},{nullptr,0},{kernel_100bd580,0},{kernel_100c0970,1},{kernel_100c17b0,1},{kernel_100ca970,1}},
    {{kernel_100bdc40,0},{kernel_100bdd00,0},{kernel_100bddc0,0},{nullptr,0},{kernel_100be210,0},{kernel_100be5b0,1},{kernel_100c17b0,1},{kernel_100c3100,1}},
    {{nullptr,0},{nullptr,0},{nullptr,0},{nullptr,0},{nullptr,0},{nullptr,0},{kernel_100c17b0,1},{nullptr,0}},
    {{kernel_100bd4f0,1},{kernel_100bd580,1},{kernel_100be210,1},{nullptr,0},{nullptr,0},{kernel_100be980,1},{kernel_100c17b0,1},{nullptr,0}},
    {{kernel_100be580,0},{kernel_100c0970,0},{kernel_100be5b0,0},{nullptr,0},{kernel_100be980,0},{nullptr,0},{kernel_100c17b0,1},{kernel_100c8100,1}},
    {{kernel_100c17b0,0},{kernel_100c17b0,0},{kernel_100c17b0,0},{kernel_100c17b0,0},{kernel_100c17b0,0},{kernel_100c17b0,0},{kernel_100c17b0,0},{kernel_100c17b0,0}},
    {{kernel_100bb900,0},{kernel_100ca970,0},{kernel_100c3100,0},{nullptr,0},{nullptr,0},{kernel_100c8100,0},{kernel_100c17b0,1},{kernel_100c5750,0}}
};

int dispatch_unchecked(CollisionGeometry& a, CollisionGeometry& b,
                       std::int32_t capacity, CollisionContact* out) {
    if (&a == &b || (a.owner != nullptr && a.owner == b.owner)) return 0;
    const Cell cell = cells[a.type][b.type];
    if (!cell.kernel) return 0;
    const int count = cell.swap ? cell.kernel(b,a,capacity,out)
                                : cell.kernel(a,b,capacity,out);
    if (cell.swap) {
        for (int i = 0; i < count; ++i) {
            // FCHS and binary32 store, rather than normalization or subtraction.
            out[i].normal[0] = f32(-ex(out[i].normal[0]));
            const auto identity = out[i].a;
            out[i].a = out[i].b;
            out[i].b = identity;
            out[i].normal[1] = f32(-ex(out[i].normal[1]));
            out[i].normal[2] = f32(-ex(out[i].normal[2]));
        }
    }
    return count;
}

const CollisionGeometry* next_child(const CollisionGeometry* g) noexcept {
    return g && g->type == 6 ? g->child : nullptr;
}
void validate_chain(const CollisionGeometry& root) {
    const CollisionGeometry* slow = &root;
    const CollisionGeometry* fast = &root;
    for (const CollisionGeometry* g = &root; g; g = next_child(g)) {
        if (g->type > 7)
            throw std::invalid_argument("Unsupported original collision numeric type");
        if (g->type == 7) {
            if (!g->mesh)
                throw std::invalid_argument("Missing borrowed type7 collision state");
            validate_collision_mesh(*g->mesh);
        }
        slow = next_child(slow);
        fast = next_child(next_child(fast));
        if (slow && slow == fast)
            throw std::invalid_argument("Cyclic collision transform child");
    }
}
std::size_t storage_bound_unchecked(const CollisionGeometry& a,
                                   const CollisionGeometry& b,
                                   std::int32_t capacity) noexcept {
    if (a.type == 6)
        return a.child ? storage_bound_unchecked(*a.child,b,capacity) : 0;
    if (b.type == 6)
        return b.child ? storage_bound_unchecked(a,*b.child,capacity) : 0;
    if (!cells[a.type][b.type].kernel) return 0;
    const std::uint32_t low = static_cast<std::uint32_t>(capacity) & 0xffffu;
    if (a.type == 7 || b.type == 7) return low;
    if (a.type == 1 && b.type == 1)
        return low < 1 ? 1 : (low > 8 ? 8 : low);
    if ((a.type == 1 && b.type == 4) || (a.type == 4 && b.type == 1))
        return low < 1 ? 1 : (low > 3 ? 3 : low);
    if ((a.type == 2 && b.type == 2) ||
        (a.type == 2 && b.type == 4) || (a.type == 4 && b.type == 2))
        return low >= 2 ? 2 : 1;
    return 1;
}
} // namespace

std::size_t collision_storage_bound(const CollisionGeometry& a,
                                    const CollisionGeometry& b,
                                    std::int32_t capacity) {
    validate_chain(a);
    validate_chain(b);
    if (&a == &b || (a.owner != nullptr && a.owner == b.owner)) return 0;
    return storage_bound_unchecked(a,b,capacity);
}

int dispatch_collision(CollisionGeometry& a, CollisionGeometry& b,
                       std::int32_t capacity, std::span<CollisionContact> storage) {
    const std::size_t required = collision_storage_bound(a,b,capacity);
    if (storage.size() < required)
        throw std::invalid_argument("Insufficient physical collision contact storage");
    return dispatch_unchecked(a,b,capacity,storage.data());
}
} // namespace supercan
