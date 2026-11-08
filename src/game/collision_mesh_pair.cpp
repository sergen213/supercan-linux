#include "game/collision_mesh.hpp"
#include "game/collision_numeric.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

namespace supercan::collision_mesh_detail {
namespace {
using PairMatrix = std::array<float,16>;
// Private helpers for collision_mesh_pair.cpp, inside its existing detail namespace.
// Requires collision_numeric.hpp, <array>, <cmath>, <stdexcept>, and <utility>.
using Triangle = std::array<FloatVector,3>;
struct PairIntersectionResult {
    bool hit;
    bool coplanar;
    // Meaningful only for hit && !coplanar; original other paths do not write endpoints.
    FloatVector low, high;
};

static std::array<unsigned,2> pair_coplanar_axes(const FloatVector& n) {
    const float x=f32(std::fabs(ex(n[0]))), y=f32(std::fabs(ex(n[1])));
    const E z=std::fabs(ex(n[2]));
    if (x>y) return ex(x)>z ? std::array<unsigned,2>{1,2}
                                      : std::array<unsigned,2>{0,1};
    return !(z>ex(y)) ? std::array<unsigned,2>{0,2}
                     : std::array<unsigned,2>{0,1}; // LEU(z,y)
}

// c37b0 and d4f00 have identical projected edge machinery, but distinct
// reverse-containment add orders. All products here are binary80, never FMA.
static bool pair_coplanar_edges(const Triangle& a, const Triangle& b,
                               unsigned i, unsigned j) {
    for (unsigned ae=0;ae<3;++ae) {
        const FloatVector& p=a[ae];
        const FloatVector& q=a[(ae+1)%3];
        const float ai=f32(ex(q[i])-ex(p[i]));
        const float aj=f32(ex(q[j])-ex(p[j]));
        for (unsigned be=0;be<3;++be) {
            const FloatVector& r=b[be];
            const FloatVector& s=b[(be+1)%3];
            const E bi=ex(r[i])-ex(s[i]), bj=ex(r[j])-ex(s[j]);
            const float ci=f32(ex(p[i])-ex(r[i]));
            const float cj=f32(ex(p[j])-ex(r[j]));
            const float determinant=f32(bi*ex(aj)-bj*ex(ai));
            const float d=f32(ex(ci)*bj-ex(cj)*bi);
            const bool positive=determinant>0.0F && d>=0.0F && d<=determinant;
            const bool negative=determinant<0.0F && d<=0.0F && d>=determinant;
            if (!positive && !negative) continue;
            const E e=ex(cj)*ex(ai)-ex(ci)*ex(aj);
            if (positive ? (e>=E{0} && e<=ex(determinant))
                         : (e<=E{0} && e>=ex(determinant))) return true;
        }
    }
    return false;
}

static E pair_coplanar_line(const FloatVector& r, const FloatVector& p,
                           unsigned i, unsigned j, E u, E v, bool reverse_add) {
    const E c=-(u*ex(r[i]))-v*ex(r[j]);
    if (reverse_add) return (c+u*ex(p[i]))+v*ex(p[j]);
    return (c+v*ex(p[j]))+u*ex(p[i]);
}

static bool pair_coplanar_contains(const Triangle& t, const FloatVector& p,
                                  unsigned i, unsigned j, bool reverse_add) {
    const E u0=ex(t[1][j])-ex(t[0][j]), v0=-(ex(t[1][i])-ex(t[0][i]));
    const E l0=pair_coplanar_line(t[0],p,i,j,u0,v0,reverse_add);
    const E u1=ex(t[2][j])-ex(t[1][j]), v1=-(ex(t[2][i])-ex(t[1][i]));
    const E l1=pair_coplanar_line(t[1],p,i,j,u1,v1,reverse_add);
    // These stores precede the first product comparison even on its failure.
    const float u2=f32(ex(t[0][j])-ex(t[2][j]));
    const float v2=f32(-(ex(t[0][i])-ex(t[2][i])));
    if (!(l1*l0>E{0})) return false;
    const E l2=pair_coplanar_line(t[2],p,i,j,ex(u2),ex(v2),reverse_add);
    return l2*l0>E{0};
}

static bool pair_coplanar_c37b0(const FloatVector& n,
                              const Triangle& a, const Triangle& b) {
    const auto axes=pair_coplanar_axes(n);
    const unsigned i=axes[0],j=axes[1];
    if (pair_coplanar_edges(a,b,i,j)) return true;
    if (pair_coplanar_contains(b,a[0],i,j,false)) return true;
    return pair_coplanar_contains(a,b[0],i,j,false);
}

static bool pair_coplanar_d4f00(const FloatVector& n,
                              const Triangle& a, const Triangle& b) {
    const auto axes=pair_coplanar_axes(n);
    const unsigned i=axes[0],j=axes[1];
    if (pair_coplanar_edges(a,b,i,j)) return true;
    if (pair_coplanar_contains(b,a[0],i,j,false)) return true;
    return pair_coplanar_contains(a,b[0],i,j,true);
}

// c44c0 and d5b30 use this exact ordered pivot schedule. -1 means all
// distances compare ordered equal to zero; NaN follows the NEU branches.
static int pair_interval_pivot(const FloatVector& d, float p01, float p02) {
    if (p01>0.0F) return 2;
    if (p02>0.0F) return 1;
    if (ex(d[1])*ex(d[2])>E{0} || d[0]!=0.0F) return 0;
    if (d[1]!=0.0F) return 1;
    if (d[2]==0.0F) return -1;
    return 2;
}

static std::array<unsigned,2> pair_interval_other(unsigned pivot) {
    if (pivot==0) return {1,2};
    if (pivot==1) return {0,2};
    return {0,1};
}

struct PairInterval {
    std::array<float,2> scalar;
    std::array<FloatVector,2> point;
};

// c43e0: x scaled delta spills, y stays live, z difference and delta spill.
static void pair_interval_endpoint(const FloatVector& r, const FloatVector& w,
                                   unsigned k, float dr, float dw,
                                   float& scalar, FloatVector& point) {
    const E fraction=ex(dr)/(ex(dr)-ex(dw));
    scalar=f32((ex(w[k])-ex(r[k]))*fraction+ex(r[k]));
    const E dx=ex(w[0])-ex(r[0]), dy=ex(w[1])-ex(r[1]);
    const float dz=f32(ex(w[2])-ex(r[2]));
    const float sx=f32(dx*fraction);
    const E sy=dy*fraction;
    const float sz=f32(ex(dz)*fraction);
    point[0]=f32(ex(sx)+ex(r[0]));
    point[1]=f32(sy+ex(r[1]));
    point[2]=f32(ex(sz)+ex(r[2]));
}

static bool pair_interval_c44c0(const Triangle& t, unsigned k,
                               const FloatVector& d, float p01, float p02,
                               PairInterval& interval) {
    const int selected=pair_interval_pivot(d,p01,p02);
    if (selected<0) return true; // All four original outputs remain unwritten.
    const unsigned r=static_cast<unsigned>(selected);
    const auto other=pair_interval_other(r);
    for (unsigned end=0;end<2;++end) {
        const unsigned w=other[end];
        pair_interval_endpoint(t[r],t[w],k,d[r],d[w],
                               interval.scalar[end],interval.point[end]);
    }
    return false;
}

static std::array<E,3> pair_normal_c4680(const Triangle& t, bool retain_z) {
    const E ax=ex(t[1][0])-ex(t[0][0]);
    const E ay=ex(t[1][1])-ex(t[0][1]);
    const E az=ex(t[1][2])-ex(t[0][2]);
    const float bx=f32(ex(t[2][0])-ex(t[0][0]));
    const float by=f32(ex(t[2][1])-ex(t[0][1]));
    const E bz=ex(t[2][2])-ex(t[0][2]);
    const float nx=f32(bz*ay-ex(by)*az);
    const float ny=f32(ex(bx)*az-bz*ax);
    const E nz=ex(by)*ax-ex(bx)*ay;
    return {ex(nx),ex(ny),retain_z ? nz : ex(f32(nz))};
}

static void pair_snap_distances(FloatVector& d, E epsilon) {
    for (float& v:d) if (std::fabs(ex(v))<epsilon) v=0.0F;
}

static bool pair_same_side(const FloatVector& d, float& p01, float& p02) {
    const E first=ex(d[1])*ex(d[0]);
    p01=f32(first);
    p02=f32(ex(d[2])*ex(d[0]));
    return first>E{0} && p02>0.0F;
}

static unsigned pair_projection_axis(E x, E y, E z) {
    unsigned k=0;
    E maximum=std::fabs(x);
    const float ay=f32(std::fabs(y)),az=f32(std::fabs(z));
    if (ex(ay)>maximum) { k=1;maximum=ex(ay); }
    if (ex(az)>maximum) k=2;
    return k;
}

static PairIntersectionResult pair_intersection(const Triangle& a, const Triangle& b) {
    PairIntersectionResult result{false,false,{},{}};
    const auto na=pair_normal_c4680(a,false);
    const E ha=-((na[1]*ex(a[0][1])+na[2]*ex(a[0][2]))+na[0]*ex(a[0][0]));
    FloatVector db;
    for (unsigned v=0;v<3;++v)
        db[v]=f32(((na[0]*ex(b[v][0])+na[2]*ex(b[v][2]))+na[1]*ex(b[v][1]))+ha);
    pair_snap_distances(db,static_cast<E>(1.0e-6)); // FLD64, not FLD32.
    float b01,b02;
    if (pair_same_side(db,b01,b02)) return result;

    const auto nb=pair_normal_c4680(b,true);
    const E hb=-((nb[0]*ex(b[0][0])+nb[2]*ex(b[0][2]))+nb[1]*ex(b[0][1]));
    FloatVector da;
    for (unsigned v=0;v<2;++v)
        da[v]=f32(((nb[1]*ex(a[v][1])+nb[2]*ex(a[v][2]))+nb[0]*ex(a[v][0]))+hb);
    da[2]=f32(((nb[0]*ex(a[2][0])+nb[2]*ex(a[2][2]))+nb[1]*ex(a[2][1]))+hb);
    pair_snap_distances(da,static_cast<E>(1.0e-6));
    float a01,a02;
    if (pair_same_side(da,a01,a02)) return result;

    const E dx=na[1]*nb[2]-nb[1]*na[2];
    const float dy=f32(nb[0]*na[2]-nb[2]*na[0]);
    const float dz=f32(nb[1]*na[0]-nb[0]*na[1]);
    const unsigned k=pair_projection_axis(dx,ex(dy),ex(dz));
    PairInterval ia,ib;
    result.coplanar=pair_interval_c44c0(a,k,da,a01,a02,ia);
    if (result.coplanar) {
        const FloatVector normal{f32(na[0]),f32(na[1]),f32(na[2])};
        result.hit=pair_coplanar_c37b0(normal,a,b);
        return result;
    }
    if (pair_interval_c44c0(b,k,db,b01,b02,ib))
        throw std::domain_error("c4680 consumes unwritten second coplanar interval stack words");
    const bool sa=ia.scalar[0]>ia.scalar[1],sb=ib.scalar[0]>ib.scalar[1];
    if (sa) std::swap(ia.scalar[0],ia.scalar[1]);
    if (sb) std::swap(ib.scalar[0],ib.scalar[1]);
    if (ia.scalar[1]<ib.scalar[0] || ib.scalar[1]<ia.scalar[0]) return result;
    const bool lower_b=!(ib.scalar[0]<ia.scalar[0]); // GEU
    result.low=lower_b ? ib.point[sb ? 1:0] : ia.point[sa ? 1:0];
    if (lower_b)
        result.high=!(ib.scalar[1]>ia.scalar[1]) ? ib.point[sb ? 0:1]
                                              : ia.point[sa ? 0:1]; // LEU
    else
        result.high=!(ib.scalar[1]<ia.scalar[1]) ? ia.point[sa ? 0:1]
                                              : ib.point[sb ? 0:1]; // GEU
    result.hit=true;
    return result;
}

static FloatVector pair_difference_bc070(const FloatVector& left, const FloatVector& right) {
    const E z=ex(left[2])-ex(right[2]),y=ex(left[1])-ex(right[1]),x=ex(left[0])-ex(right[0]);
    return {f32(x),f32(y),f32(z)};
}

static FloatVector pair_cross_bc0a0(const FloatVector& left, const FloatVector& right) {
    const E z=ex(left[0])*ex(right[1])-ex(left[1])*ex(right[0]);
    const E y=ex(left[2])*ex(right[0])-ex(left[0])*ex(right[2]);
    const E x=ex(left[1])*ex(right[2])-ex(left[2])*ex(right[1]);
    return {f32(x),f32(y),f32(z)};
}

static E pair_plane_d5b30(const FloatVector& n, const FloatVector& p) {
    const float mz=f32(-ex(n[2])),my=f32(-ex(n[1])),mx=f32(-ex(n[0]));
    return (ex(mz)*ex(p[2])+ex(my)*ex(p[1]))+ex(p[0])*ex(mx);
}

// Distinct d5b30 division-free predicate. The caller owns its unconditional
// wrapping uint32 S+0x2c test-counter increment before entering this helper.
static bool pair_triangle_boolean(const Triangle& a, const Triangle& b) {
    const FloatVector ea1=pair_difference_bc070(a[1],a[0]);
    const FloatVector ea2=pair_difference_bc070(a[2],a[0]);
    const FloatVector na=pair_cross_bc0a0(ea1,ea2);
    const E ha=pair_plane_d5b30(na,a[0]);
    FloatVector db;
    db[0]=f32(((ex(na[0])*ex(b[0][0])+ex(na[1])*ex(b[0][1]))+ex(na[2])*ex(b[0][2]))+ha);
    for (unsigned v=1;v<3;++v)
        db[v]=f32(((ex(na[1])*ex(b[v][1])+ex(na[2])*ex(b[v][2]))+ex(na[0])*ex(b[v][0]))+ha);
    pair_snap_distances(db,ex(1.0e-6F));
    float b01,b02;
    if (pair_same_side(db,b01,b02)) return false;

    const FloatVector eb1=pair_difference_bc070(b[1],b[0]);
    const FloatVector eb2=pair_difference_bc070(b[2],b[0]);
    const FloatVector nb=pair_cross_bc0a0(eb1,eb2);
    const E hb=pair_plane_d5b30(nb,b[0]);
    FloatVector da;
    da[0]=f32(((ex(nb[2])*ex(a[0][2])+ex(nb[0])*ex(a[0][0]))+ex(nb[1])*ex(a[0][1]))+hb);
    for (unsigned v=1;v<3;++v)
        da[v]=f32(((ex(nb[1])*ex(a[v][1])+ex(nb[2])*ex(a[v][2]))+ex(nb[0])*ex(a[v][0]))+hb);
    pair_snap_distances(da,ex(1.0e-6F));
    float a01,a02;
    if (pair_same_side(da,a01,a02)) return false;

    const FloatVector direction=pair_cross_bc0a0(na,nb);
    const unsigned k=pair_projection_axis(ex(direction[0]),ex(direction[1]),ex(direction[2]));
    const int ra=pair_interval_pivot(da,a01,a02);
    if (ra<0) return pair_coplanar_d4f00(na,a,b);
    const unsigned ar=static_cast<unsigned>(ra);
    const auto ao=pair_interval_other(ar);
    const float aa=a[ar][k];
    const float ba=f32((ex(a[ao[0]][k])-ex(aa))*ex(da[ar]));
    const float ca=f32((ex(a[ao[1]][k])-ex(aa))*ex(da[ar]));
    const float xa=f32(ex(da[ar])-ex(da[ao[0]]));
    const float ya=f32(ex(da[ar])-ex(da[ao[1]]));

    const int rb=pair_interval_pivot(db,b01,b02);
    if (rb<0) return pair_coplanar_d4f00(na,a,b);
    const unsigned br=static_cast<unsigned>(rb);
    const auto bo=pair_interval_other(br);
    const E ab=ex(b[br][k]);
    const E bb=(ex(b[bo[0]][k])-ab)*ex(db[br]);
    const float cb=f32((ex(b[bo[1]][k])-ab)*ex(db[br]));
    const float xb=f32(ex(db[br])-ex(db[bo[0]]));
    const E yb=ex(db[br])-ex(db[bo[1]]);

    const float x=f32(ex(ya)*ex(xa));
    const E y=ex(xb)*yb;
    const E scale=ex(x)*y;
    const E base_a=ex(aa)*scale;
    float afirst=f32((y*ex(ya))*ex(ba)+base_a);
    float asecond=f32((y*ex(xa))*ex(ca)+base_a);
    const float base_b=f32(scale*ab);
    E bfirst=(ex(x)*yb)*bb+ex(base_b);
    float bsecond=f32((ex(x)*ex(xb))*ex(cb)+ex(base_b));
    if (afirst>asecond) std::swap(afirst,asecond);
    if (bfirst>ex(bsecond)) {
        const float upper=f32(bfirst); // Conditional spill is source-significant.
        bfirst=ex(bsecond);
        bsecond=upper;
    }
    return !(ex(asecond)<bfirst || bsecond<afirst);
}

// Private namespace body; requires <array>, <cmath>, <cstdint>, <stdexcept>
// and collision_numeric.hpp's E, ex, f32; parent provides Triangle and PairMatrix.
// Source clip w lanes are unconsumed; matrix w lanes are explicitly preserved.
struct PairPolygon {
    std::array<FloatVector, 8> vertices;
    int count;
};

PairMatrix pair_current_matrix(const CollisionGeometry& geometry) {
    const auto& basis = *geometry.basis;
    const auto& position = *geometry.position;
    // 100c3510: transpose the active padded-row basis into column-major storage.
    return {basis[0], basis[3], basis[6], 0.0f,
            basis[1], basis[4], basis[7], 0.0f,
            basis[2], basis[5], basis[8], 0.0f,
            position[0], position[1], position[2], 1.0f};
}

PairMatrix pair_inverse(const PairMatrix& m) {
    // 100c3580: full determinant, affine cofactors/forced column; no singular guard.
    E q = (ex(m[10])*ex(m[15]) - ex(m[14])*ex(m[11])) *
          (ex(m[0])*ex(m[5]) - ex(m[4])*ex(m[1]));
    q -= (ex(m[15])*ex(m[9]) - ex(m[11])*ex(m[13])) *
         (ex(m[6])*ex(m[0]) - ex(m[4])*ex(m[2]));
    q += (ex(m[8])*ex(m[15]) - ex(m[12])*ex(m[11])) *
         (ex(m[6])*ex(m[1]) - ex(m[2])*ex(m[5]));
    q += (ex(m[14])*ex(m[9]) - ex(m[10])*ex(m[13])) *
         (ex(m[7])*ex(m[0]) - ex(m[4])*ex(m[3]));
    q -= (ex(m[14])*ex(m[8]) - ex(m[10])*ex(m[12])) *
         (ex(m[7])*ex(m[1]) - ex(m[3])*ex(m[5]));
    q += (ex(m[8])*ex(m[13]) - ex(m[12])*ex(m[9])) *
         (ex(m[7])*ex(m[2]) - ex(m[6])*ex(m[3]));
    const E s = E(1.0) / q;
    PairMatrix out;
    out[0] = f32((ex(m[10])*ex(m[5]) - ex(m[6])*ex(m[9]))*s);
    out[1] = f32((ex(m[2])*ex(m[9]) - ex(m[10])*ex(m[1]))*s);
    out[3] = 0.0f;
    out[2] = f32((ex(m[6])*ex(m[1]) - ex(m[2])*ex(m[5]))*s);
    out[4] = f32((ex(m[8])*ex(m[6]) - ex(m[10])*ex(m[4]))*s);
    out[5] = f32((ex(m[10])*ex(m[0]) - ex(m[8])*ex(m[2]))*s);
    out[7] = 0.0f;
    out[6] = f32((ex(m[4])*ex(m[2]) - ex(m[6])*ex(m[0]))*s);
    out[8] = f32((ex(m[4])*ex(m[9]) - ex(m[8])*ex(m[5]))*s);
    out[9] = f32((ex(m[8])*ex(m[1]) - ex(m[0])*ex(m[9]))*s);
    out[11] = 0.0f;
    out[10] = f32((ex(m[0])*ex(m[5]) - ex(m[4])*ex(m[1]))*s);
    out[12] = f32((((ex(m[12])*ex(m[9]) - ex(m[8])*ex(m[13]))*ex(m[6]) +
                    (ex(m[10])*ex(m[13]) - ex(m[14])*ex(m[9]))*ex(m[4])) +
                   (ex(m[14])*ex(m[8]) - ex(m[10])*ex(m[12]))*ex(m[5]))*s);
    out[13] = f32((((ex(m[14])*ex(m[0]) - ex(m[12])*ex(m[2]))*ex(m[9]) +
                    (ex(m[2])*ex(m[13]) - ex(m[14])*ex(m[1]))*ex(m[8])) +
                   (ex(m[12])*ex(m[1]) - ex(m[0])*ex(m[13]))*ex(m[10]))*s);
    out[15] = 1.0f;
    out[14] = f32((((ex(m[2])*ex(m[5]) - ex(m[6])*ex(m[1]))*ex(m[12]) +
                    (ex(m[6])*ex(m[0]) - ex(m[4])*ex(m[2]))*ex(m[13])) +
                   (ex(m[4])*ex(m[1]) - ex(m[0])*ex(m[5]))*ex(m[14]))*s);
    return out;
}

std::array<float, 4> pair_matrix_vector(const PairMatrix& matrix,
                                        const std::array<float, 4>& vector) {
    // 100caf10(m=n=4,p=1): initial +0, ascending k, all four stored lanes.
    std::array<float, 4> result;
    for (int row = 0; row != 4; ++row) {
        E value = E(0.0) + ex(vector[0])*ex(matrix[row]);
        value += ex(matrix[row + 4])*ex(vector[1]);
        value += ex(matrix[row + 8])*ex(vector[2]);
        value += ex(matrix[row + 12])*ex(vector[3]);
        result[row] = f32(value);
    }
    return result;
}


PairPolygon pair_clip(const PairPolygon& polygon, const FloatVector& normal, float constant) {
    // 100c4c60's two-run traversal, not generic Sutherland-Hodgman clipping.
    PairPolygon result = polygon; // Preserve original untouched trailing vertices.
    const int count = polygon.count;
    if (count <= 0) {
        result.count = 0;
        return result;
    }
    if (count > 8)
        throw std::domain_error("100c4c60 polygon exceeds source record");
    std::array<float, 8> distance;
    const E bias = std::fabs(ex(constant))*E(1e-8);
    int first = -1;
    int outside = 0;
    for (int i = 0; i < count; ++i) {
        const auto& point = polygon.vertices[i];
        const E raw = (((ex(point[0])*ex(normal[0]) + ex(point[2])*ex(normal[2])) +
                        ex(normal[1])*ex(point[1])) - ex(constant)) + bias;
        distance[i] = f32(raw);
        if (raw >= E(0.0)) {
            if (first < 0) first = i;
        } else {
            ++outside; // Negative OR unordered, before reloading rounded distance.
        }
    }
    if (first < 0) {
        result.count = 0;
        return result;
    }
    if (!outside) return result;
    result.count = 0;
    auto append = [&](const FloatVector& point) {
        if (result.count == 8)
            throw std::domain_error("100c4c60 output exceeds source record");
        result.vertices[result.count++] = point;
    };
    auto crossing = [&](int current, int previous) {
        const E fraction = ex(distance[current]) /
                           (ex(distance[current]) - ex(distance[previous]));
        FloatVector point;
        for (int c = 0; c != 3; ++c)
            point[c] = f32((ex(polygon.vertices[previous][c]) -
                            ex(polygon.vertices[current][c]))*fraction +
                           ex(polygon.vertices[current][c]));
        append(point);
    };
    int i = first;
    if (first > 0) {
        crossing(first, first - 1);
        while (i < count && distance[i] >= 0.0f) append(polygon.vertices[i++]);
        if (i == count) crossing(0, count - 1);
        else crossing(i, i - 1);
        return result;
    }
    while (i < count && distance[i] >= 0.0f) append(polygon.vertices[i++]);
    // In this mixed/raw path, signed-zero rounding can consume the whole prefix.
    // The original exit then reads unwritten distance[count], before its count test.
    if (i == count)
        throw std::domain_error("100c4c60 reads unwritten exit distance");
    crossing(i, i - 1);
    while (i < count && distance[i] < 0.0f) ++i; // NaN stops THIS scan.
    if (i == count) {
        crossing(0, count - 1);
    } else {
        crossing(i, i - 1);
        while (i < count && distance[i] >= 0.0f) append(polygon.vertices[i++]);
        // No extra exit for disconnected kept runs in the source.
    }
    return result;
}

bool pair_line(const FloatVector& origin, const FloatVector& direction,
               const Triangle& triangle) {
    // 100c5310 / adapter 100c5630: no line-parameter sign or range restriction.
    FloatVector e1, e2;
    for (int c = 0; c != 3; ++c) e1[c] = f32(ex(triangle[1][c]) - ex(triangle[0][c]));
    e2[0] = f32(ex(triangle[2][0]) - ex(triangle[0][0]));
    e2[1] = f32(ex(triangle[2][1]) - ex(triangle[0][1]));
    const E e2z = ex(triangle[2][2]) - ex(triangle[0][2]);
    e2[2] = f32(e2z);
    const E px = e2z*ex(direction[1]) - ex(e2[1])*ex(direction[2]);
    const E py = ex(e2[0])*ex(direction[2]) - ex(e2[2])*ex(direction[0]);
    const E pz = ex(e2[1])*ex(direction[0]) - ex(e2[0])*ex(direction[1]);
    const E determinant = (ex(e1[2])*pz + py*ex(e1[1])) + px*ex(e1[0]);
    if (determinant > E(-0.001) && determinant < E(0.001)) return false;
    const float inverse = f32(E(1.0)/determinant);
    FloatVector t;
    t[0] = f32(ex(origin[0]) - ex(triangle[0][0]));
    t[1] = f32(ex(origin[1]) - ex(triangle[0][1]));
    const E tz = ex(origin[2]) - ex(triangle[0][2]);
    t[2] = f32(tz);
    const E u_live = ((tz*pz + ex(t[1])*py) + ex(t[0])*px)*ex(inverse);
    const float u = f32(u_live);
    if (u_live < E(0.0) || u_live > E(1.0)) return false;
    FloatVector q;
    q[0] = f32(ex(t[1])*ex(e1[2]) - ex(t[2])*ex(e1[1]));
    q[1] = f32(ex(t[2])*ex(e1[0]) - ex(t[0])*ex(e1[2]));
    q[2] = f32(ex(t[0])*ex(e1[1]) - ex(t[1])*ex(e1[0]));
    const E v_live = ((ex(q[0])*ex(direction[0]) + ex(q[2])*ex(direction[2])) +
                      ex(q[1])*ex(direction[1]))*ex(inverse);
    (void)f32(v_live); // Source v store precedes the live comparison.
    if (v_live < E(0.0) || v_live + ex(u) > E(1.0)) return false;
    (void)f32(((ex(q[2])*ex(e2[2]) + ex(q[1])*ex(e2[1])) +
               ex(q[0])*ex(e2[0]))*ex(inverse)); // Discarded original t output.
    return true; // Unordered determinant/barycentrics deliberately pass.
}

bool pair_vertex_depth(const FloatVector& anchor, const FloatVector& normal,
                       const FloatVector& vertex, const FloatVector& motion,
                       const Triangle& triangle, float& depth) {
    // 100c5670: compare initial distance live, subsequent depth after f32 reload.
    const E r = (((ex(anchor[2]) - ex(vertex[2]))*ex(normal[2]) +
                   (ex(anchor[1]) - ex(vertex[1]))*ex(normal[1])) +
                  (ex(anchor[0]) - ex(vertex[0]))*ex(normal[0]));
    float local_depth = f32(r);
    if (!(r >= E(0.0))) return false;
    const E s = std::fabs((ex(motion[2])*ex(normal[2]) +
                          ex(motion[1])*ex(normal[1])) + ex(motion[0])*ex(normal[0]));
    constexpr float epsilon = 9.99999993922529e-9f; // 101ae288 raw 0x322bcc77.
    if (local_depth == 0.0f)
        local_depth = s > ex(epsilon) ? epsilon : f32(s);
    if (s < E(0.00025) && ex(local_depth) < E(0.001)) local_depth = f32(s);
    if (!(local_depth > 0.0f) || !(ex(local_depth) <= s)) return false;
    if (!pair_line(vertex, normal, triangle)) return false;
    depth = local_depth; // Output remains untouched on every false return.
    return true;
}

void pair_emit(CollisionGeometry& a, CollisionGeometry& b, std::uint32_t capacity,
               CollisionContact* output, int& count, const FloatVector& point,
               const FloatVector& normal, float depth) {
    // 100c54e0: equality capacity gate precedes ALL duplicate updates.
    if (depth < 0.0f || static_cast<std::uint32_t>(count) == (capacity & 0xffffu)) return;
    constexpr float distance_limit = 1.1920928955078125e-7f; // 101ae27c.
    constexpr float alignment_limit = 0.99999988079071044921875f; // 101ae278.
    bool duplicate = false;
    for (int i = 0; i < count; ++i) {
        auto& contact = output[i];
        const E dx = ex(point[0]) - ex(contact.point[0]);
        const E dy = ex(point[1]) - ex(contact.point[1]);
        const E dz = ex(point[2]) - ex(contact.point[2]);
        if (!((dz*dz + dy*dy) + dx*dx < ex(distance_limit))) continue;
        const E alignment = std::fabs((ex(normal[0])*ex(contact.normal[0]) +
                                      ex(contact.normal[1])*ex(normal[1])) +
                                     ex(normal[2])*ex(contact.normal[2]));
        if (!(alignment > ex(alignment_limit))) continue;
        if (depth > contact.depth) {
            contact.depth = depth;
            contact.normal[0] = f32(ex(normal[0])*E(-1.0));
            contact.normal[1] = f32(ex(normal[1])*E(-1.0));
            contact.pad1c = 0;
            contact.normal[2] = f32(ex(normal[2])*E(-1.0));
        }
        duplicate = true; // Keep scanning: every matching slot is eligible.
    }
    if (duplicate) return;
    auto& contact = output[count];
    contact.point = point;
    contact.pad0c = 0;
    contact.normal[0] = f32(ex(normal[0])*E(-1.0));
    contact.normal[1] = f32(ex(normal[1])*E(-1.0));
    contact.pad1c = 0;
    contact.depth = depth;
    contact.normal[2] = f32(ex(normal[2])*E(-1.0));
    contact.a = &a;
    contact.b = &b;
    ++count;
}

// Private pair77 candidate graph. Requires <algorithm>, <array>, <bit>, <cstdint>, <stdexcept>.
// Triangle and pair_triangle_boolean are supplied by the enclosing pair kernel.
using PairMatrix = std::array<float,16>;

PairMatrix pair_body_matrix(const CollisionGeometry& g) {
    if (!g.position || !g.basis)
        throw std::domain_error("pair77 body transform unavailable");
    PairMatrix out{};
    for (unsigned i=0;i<3;++i) {
        for (unsigned j=0;j<3;++j) out[4*j+i]=(*g.basis)[3*i+j];
        out[12+i]=(*g.position)[i];
    }
    out[15]=1.0f;
    return out;
}
PairMatrix pair_rigid_inverse(const PairMatrix& m) {
    PairMatrix out{};
    for (unsigned i=0;i<3;++i)
        for (unsigned j=0;j<3;++j) out[4*j+i]=m[4*i+j];
    // 100e3ca0: translation terms x, y, z, then FCHS and FSTP32.
    for (unsigned i=0;i<3;++i)
        out[12+i]=f32(-((ex(m[12])*ex(m[4*i])+ex(m[4*i+1])*ex(m[13]))+ex(m[14])*ex(m[4*i+2])));
    out[15]=1.0f;
    return out;
}
// 100cfaf0: ECX=l, second argument=r; column-major result is r*l.
PairMatrix pair_matrix_product(const PairMatrix& l,const PairMatrix& r) {
    PairMatrix out;
    const float s7 = f32(((((ex(r[5])*ex(l[9]))+(ex(l[11])*ex(r[13])))+(ex(l[10])*ex(r[9])))+(ex(l[8])*ex(r[1]))));
    const float s6 = f32(((((ex(l[8])*ex(r[0]))+(ex(r[4])*ex(l[9])))+(ex(l[11])*ex(r[12])))+(ex(l[10])*ex(r[8]))));
    const float s5 = f32(((((ex(l[7])*ex(r[15]))+(ex(l[4])*ex(r[3])))+(ex(r[11])*ex(l[6])))+(ex(r[7])*ex(l[5]))));
    const float s4 = f32(((((ex(r[2])*ex(l[4]))+(ex(r[14])*ex(l[7])))+(ex(r[10])*ex(l[6])))+(ex(r[6])*ex(l[5]))));
    const float s3 = f32(((((ex(r[5])*ex(l[5]))+(ex(l[7])*ex(r[13])))+(ex(l[6])*ex(r[9])))+(ex(l[4])*ex(r[1]))));
    const float s2 = f32(((((ex(l[4])*ex(r[0]))+(ex(r[4])*ex(l[5])))+(ex(l[7])*ex(r[12])))+(ex(l[6])*ex(r[8]))));
    const float s1 = f32(((((ex(l[3])*ex(r[15]))+(ex(r[11])*ex(l[2])))+(ex(l[0])*ex(r[3])))+(ex(r[7])*ex(l[1]))));
    const float s0 = f32(((((ex(r[2])*ex(l[0]))+(ex(r[14])*ex(l[3])))+(ex(r[10])*ex(l[2])))+(ex(r[6])*ex(l[1]))));
    const float s10 = f32(((((ex(r[5])*ex(l[1]))+(ex(l[3])*ex(r[13])))+(ex(l[2])*ex(r[9])))+(ex(l[0])*ex(r[1]))));
    out[1] = s10;
    out[2] = s0;
    out[3] = s1;
    out[0] = f32(((((ex(r[4])*ex(l[1]))+(ex(r[0])*ex(l[0])))+(ex(l[3])*ex(r[12])))+(ex(l[2])*ex(r[8]))));
    out[4] = s2;
    out[10] = f32(((((ex(l[8])*ex(r[2]))+(ex(r[14])*ex(l[11])))+(ex(r[10])*ex(l[10])))+(ex(r[6])*ex(l[9]))));
    out[5] = s3;
    out[11] = f32(((((ex(l[11])*ex(r[15]))+(ex(r[11])*ex(l[10])))+(ex(l[8])*ex(r[3])))+(ex(r[7])*ex(l[9]))));
    out[6] = s4;
    out[12] = f32(((((ex(r[12])*ex(l[15]))+(ex(l[13])*ex(r[4])))+(ex(r[8])*ex(l[14])))+(ex(l[12])*ex(r[0]))));
    out[7] = s5;
    out[13] = f32(((((ex(l[12])*ex(r[1]))+(ex(r[9])*ex(l[14])))+(ex(l[13])*ex(r[5])))+(ex(r[13])*ex(l[15]))));
    out[8] = s6;
    out[14] = f32(((((ex(l[13])*ex(r[6]))+(ex(r[10])*ex(l[14])))+(ex(r[14])*ex(l[15])))+(ex(l[12])*ex(r[2]))));
    out[9] = s7;
    out[15] = f32(((((ex(r[11])*ex(l[14]))+(ex(l[13])*ex(r[7])))+(ex(l[12])*ex(r[3])))+(ex(l[15])*ex(r[15]))));
    return out;
}
void pair_setup(CollisionMeshWorkspace& w,const CollisionGeometry& a,const CollisionGeometry& b) {
    auto& q=w.pair_query;
    q.flags &= ~0xcu;
    q.node_tests=q.triangle_tests=q.triangle_bv_tests=0;
    w.mesh_pairs.count=0;
    const auto ma=pair_body_matrix(a),mb=pair_body_matrix(b);
    const auto ia=pair_rigid_inverse(ma),ib=pair_rigid_inverse(mb);
    const auto ab=pair_matrix_product(ma,ib),ba=pair_matrix_product(mb,ia);
    for (unsigned j=0;j<3;++j) for (unsigned i=0;i<3;++i) {
        q.lanes[(0x58+12*j+4*i)/4]=ab[4*j+i];
        q.lanes[(0x7c+12*j+4*i)/4]=ba[4*j+i];
        q.lanes[(0x34+12*j+4*i)/4]=f32(std::fabs(ex(ba[4*j+i]))+ex(std::bit_cast<float>(0x358637bdu)));
    }
    for (unsigned i=0;i<3;++i) {
        q.lanes[0xa0/4+i]=ab[12+i];
        q.lanes[0xac/4+i]=ba[12+i];
    }
}

// Ordered x87-expression schedules; f32 is the only binary32 arithmetic store.
bool pair_bv_sat(CollisionMeshQueryState& q, unsigned mode,
                 const std::array<E,3>& ca, const FloatVector& ea,
                 const FloatVector& cb, const FloatVector& eb, bool full) {
    if(mode!=3) ++q.node_tests; // Mode3 increments during its retained-center decode.
    const bool cross_axes = full || q.node_tests == 1;
    const auto rejects = [](E lhs, E rhs) {
        const float projection = f32(lhs);
        const float radius = f32(rhs);
        return (std::bit_cast<std::uint32_t>(projection) & 0x7fffffffu)
             > std::bit_cast<std::uint32_t>(radius);
    };
    switch (mode) {
    case 0: {
        // A0
        const float t0 = f32((((ex(q.lanes[0x7c / 4])*ex(cb[0])+ex(q.lanes[0x94 / 4])*ex(cb[2]))+ex(q.lanes[0x88 / 4])*ex(cb[1]))+ex(q.lanes[0xac / 4]))-ca[0]);
        if (rejects(ex(t0), ((ex(q.lanes[0x40 / 4])*ex(eb[1])+ex(q.lanes[0x4c / 4])*ex(eb[2]))+ex(q.lanes[0x34 / 4])*ex(eb[0]))+ex(ea[0]))) return false;
        // A1
        const float t1 = f32((((ex(q.lanes[0x8c / 4])*ex(cb[1])+ex(q.lanes[0x80 / 4])*ex(cb[0]))+ex(q.lanes[0x98 / 4])*ex(cb[2]))+ex(q.lanes[0xb0 / 4]))-ca[1]);
        if (rejects(ex(t1), ((ex(q.lanes[0x44 / 4])*ex(eb[1])+ex(q.lanes[0x50 / 4])*ex(eb[2]))+ex(q.lanes[0x38 / 4])*ex(eb[0]))+ex(ea[1]))) return false;
        // A2
        const float t2 = f32((((ex(q.lanes[0x9c / 4])*ex(cb[2])+ex(q.lanes[0x90 / 4])*ex(cb[1]))+ex(q.lanes[0x84 / 4])*ex(cb[0]))+ex(q.lanes[0xb4 / 4]))-ca[2]);
        if (rejects(ex(t2), ((ex(q.lanes[0x3c / 4])*ex(eb[0])+ex(q.lanes[0x54 / 4])*ex(eb[2]))+ex(q.lanes[0x48 / 4])*ex(eb[1]))+ex(ea[2]))) return false;
        // B0
        if (rejects((ex(t2)*ex(q.lanes[0x84 / 4])+ex(t0)*ex(q.lanes[0x7c / 4]))+ex(t1)*ex(q.lanes[0x80 / 4]), ((ex(q.lanes[0x3c / 4])*ex(ea[2])+ex(q.lanes[0x34 / 4])*ex(ea[0]))+ex(q.lanes[0x38 / 4])*ex(ea[1]))+ex(eb[0]))) return false;
        // B1
        if (rejects((ex(t1)*ex(q.lanes[0x8c / 4])+ex(t2)*ex(q.lanes[0x90 / 4]))+ex(t0)*ex(q.lanes[0x88 / 4]), ((ex(q.lanes[0x44 / 4])*ex(ea[1])+ex(q.lanes[0x48 / 4])*ex(ea[2]))+ex(q.lanes[0x40 / 4])*ex(ea[0]))+ex(eb[1]))) return false;
        // B2
        if (rejects((ex(t1)*ex(q.lanes[0x98 / 4])+ex(t2)*ex(q.lanes[0x9c / 4]))+ex(t0)*ex(q.lanes[0x94 / 4]), ((ex(q.lanes[0x50 / 4])*ex(ea[1])+ex(q.lanes[0x54 / 4])*ex(ea[2]))+ex(q.lanes[0x4c / 4])*ex(ea[0]))+ex(eb[2]))) return false;
        if (!cross_axes) return true;
        // A0xB0
        if (rejects(ex(t2)*ex(q.lanes[0x80 / 4])-ex(t1)*ex(q.lanes[0x84 / 4]), ((ex(q.lanes[0x3c / 4])*ex(ea[1])+ex(eb[1])*ex(q.lanes[0x4c / 4]))+ex(ea[2])*ex(q.lanes[0x38 / 4]))+ex(eb[2])*ex(q.lanes[0x40 / 4]))) return false;
        // A0xB1
        if (rejects(ex(t2)*ex(q.lanes[0x8c / 4])-ex(t1)*ex(q.lanes[0x90 / 4]), ((ex(ea[2])*ex(q.lanes[0x44 / 4])+ex(q.lanes[0x34 / 4])*ex(eb[2]))+ex(eb[0])*ex(q.lanes[0x4c / 4]))+ex(q.lanes[0x48 / 4])*ex(ea[1]))) return false;
        // A0xB2
        if (rejects(ex(t2)*ex(q.lanes[0x98 / 4])-ex(t1)*ex(q.lanes[0x9c / 4]), ((ex(ea[2])*ex(q.lanes[0x50 / 4])+ex(eb[0])*ex(q.lanes[0x40 / 4]))+ex(q.lanes[0x54 / 4])*ex(ea[1]))+ex(eb[1])*ex(q.lanes[0x34 / 4]))) return false;
        // A1xB0
        if (rejects(ex(t0)*ex(q.lanes[0x84 / 4])-ex(t2)*ex(q.lanes[0x7c / 4]), ((ex(eb[1])*ex(q.lanes[0x50 / 4])+ex(q.lanes[0x3c / 4])*ex(ea[0]))+ex(q.lanes[0x44 / 4])*ex(eb[2]))+ex(ea[2])*ex(q.lanes[0x34 / 4]))) return false;
        // A1xB1
        if (rejects(ex(t0)*ex(q.lanes[0x90 / 4])-ex(t2)*ex(q.lanes[0x88 / 4]), ((ex(ea[2])*ex(q.lanes[0x40 / 4])+ex(q.lanes[0x38 / 4])*ex(eb[2]))+ex(eb[0])*ex(q.lanes[0x50 / 4]))+ex(q.lanes[0x48 / 4])*ex(ea[0]))) return false;
        // A1xB2
        if (rejects(ex(t0)*ex(q.lanes[0x9c / 4])-ex(t2)*ex(q.lanes[0x94 / 4]), ((ex(eb[0])*ex(q.lanes[0x44 / 4])+ex(ea[2])*ex(q.lanes[0x4c / 4]))+ex(eb[1])*ex(q.lanes[0x38 / 4]))+ex(q.lanes[0x54 / 4])*ex(ea[0]))) return false;
        // A2xB0
        if (rejects(ex(t1)*ex(q.lanes[0x7c / 4])-ex(t0)*ex(q.lanes[0x80 / 4]), ((ex(q.lanes[0x38 / 4])*ex(ea[0])+ex(q.lanes[0x34 / 4])*ex(ea[1]))+ex(q.lanes[0x48 / 4])*ex(eb[2]))+ex(eb[1])*ex(q.lanes[0x54 / 4]))) return false;
        // A2xB1
        if (rejects(ex(t1)*ex(q.lanes[0x88 / 4])-ex(t0)*ex(q.lanes[0x8c / 4]), ((ex(q.lanes[0x44 / 4])*ex(ea[0])+ex(q.lanes[0x3c / 4])*ex(eb[2]))+ex(eb[0])*ex(q.lanes[0x54 / 4]))+ex(ea[1])*ex(q.lanes[0x40 / 4]))) return false;
        // A2xB2
        if (rejects(ex(t1)*ex(q.lanes[0x94 / 4])-ex(t0)*ex(q.lanes[0x98 / 4]), ((ex(eb[1])*ex(q.lanes[0x3c / 4])+ex(q.lanes[0x50 / 4])*ex(ea[0]))+ex(eb[0])*ex(q.lanes[0x48 / 4]))+ex(q.lanes[0x4c / 4])*ex(ea[1]))) return false;
        return true;
    }
    case 1: {
        // A0
        const float t0 = f32((((((ex(q.lanes[0x88 / 4])*ex(cb[1]))+(ex(cb[2])*ex(q.lanes[0x94 / 4])))+(ex(q.lanes[0x7c / 4])*ex(cb[0])))+ex(q.lanes[0xac / 4]))-ca[0]));
        if (rejects(ex(t0), ((((ex(eb[0])*ex(q.lanes[0x34 / 4]))+(ex(eb[2])*ex(q.lanes[0x4c / 4])))+(ex(eb[1])*ex(q.lanes[0x40 / 4])))+ex(ea[0])))) return false;
        // A1
        const float t1 = f32((((((ex(q.lanes[0x98 / 4])*ex(cb[2]))+(ex(q.lanes[0x8c / 4])*ex(cb[1])))+(ex(q.lanes[0x80 / 4])*ex(cb[0])))+ex(q.lanes[0xb0 / 4]))-ca[1]));
        if (rejects(ex(t1), ((((ex(eb[0])*ex(q.lanes[0x38 / 4]))+(ex(eb[2])*ex(q.lanes[0x50 / 4])))+(ex(eb[1])*ex(q.lanes[0x44 / 4])))+ex(ea[1])))) return false;
        // A2
        const float t2 = f32((((((ex(q.lanes[0x84 / 4])*ex(cb[0]))+(ex(cb[2])*ex(q.lanes[0x9c / 4])))+(ex(q.lanes[0x90 / 4])*ex(cb[1])))+ex(q.lanes[0xb4 / 4]))-ca[2]));
        if (rejects(ex(t2), ((((ex(q.lanes[0x48 / 4])*ex(eb[1]))+(ex(eb[0])*ex(q.lanes[0x3c / 4])))+(ex(q.lanes[0x54 / 4])*ex(eb[2])))+ex(ea[2])))) return false;
        // B0
        if (rejects((((ex(t1)*ex(q.lanes[0x80 / 4]))+(ex(t0)*ex(q.lanes[0x7c / 4])))+(ex(t2)*ex(q.lanes[0x84 / 4]))), ((((ex(ea[2])*ex(q.lanes[0x3c / 4]))+(ex(ea[0])*ex(q.lanes[0x34 / 4])))+(ex(ea[1])*ex(q.lanes[0x38 / 4])))+ex(eb[0])))) return false;
        // B1
        if (rejects((((ex(t0)*ex(q.lanes[0x88 / 4]))+(ex(t1)*ex(q.lanes[0x8c / 4])))+(ex(t2)*ex(q.lanes[0x90 / 4]))), ((((ex(ea[1])*ex(q.lanes[0x44 / 4]))+(ex(q.lanes[0x48 / 4])*ex(ea[2])))+(ex(ea[0])*ex(q.lanes[0x40 / 4])))+ex(eb[1])))) return false;
        // B2
        if (rejects((((ex(t1)*ex(q.lanes[0x98 / 4]))+(ex(t2)*ex(q.lanes[0x9c / 4])))+(ex(t0)*ex(q.lanes[0x94 / 4]))), ((((ex(ea[0])*ex(q.lanes[0x4c / 4]))+(ex(ea[1])*ex(q.lanes[0x50 / 4])))+(ex(q.lanes[0x54 / 4])*ex(ea[2])))+ex(eb[2])))) return false;
        if (!cross_axes) return true;
        // A0crossB0
        if (rejects(((ex(t2)*ex(q.lanes[0x80 / 4]))-(ex(t1)*ex(q.lanes[0x84 / 4]))), ((((ex(ea[2])*ex(q.lanes[0x38 / 4]))+(ex(ea[1])*ex(q.lanes[0x3c / 4])))+(ex(q.lanes[0x4c / 4])*ex(eb[1])))+(ex(eb[2])*ex(q.lanes[0x40 / 4]))))) return false;
        // A0crossB1
        if (rejects(((ex(t2)*ex(q.lanes[0x8c / 4]))-(ex(t1)*ex(q.lanes[0x90 / 4]))), ((((ex(q.lanes[0x48 / 4])*ex(ea[1]))+(ex(eb[2])*ex(q.lanes[0x34 / 4])))+(ex(ea[2])*ex(q.lanes[0x44 / 4])))+(ex(q.lanes[0x4c / 4])*ex(eb[0]))))) return false;
        // A0crossB2
        if (rejects(((ex(t2)*ex(q.lanes[0x98 / 4]))-(ex(t1)*ex(q.lanes[0x9c / 4]))), ((((ex(eb[0])*ex(q.lanes[0x40 / 4]))+(ex(q.lanes[0x54 / 4])*ex(ea[1])))+(ex(ea[2])*ex(q.lanes[0x50 / 4])))+(ex(eb[1])*ex(q.lanes[0x34 / 4]))))) return false;
        // A1crossB0
        if (rejects(((ex(t0)*ex(q.lanes[0x84 / 4]))-(ex(t2)*ex(q.lanes[0x7c / 4]))), ((((ex(ea[2])*ex(q.lanes[0x34 / 4]))+(ex(eb[2])*ex(q.lanes[0x44 / 4])))+(ex(ea[0])*ex(q.lanes[0x3c / 4])))+(ex(eb[1])*ex(q.lanes[0x50 / 4]))))) return false;
        // A1crossB1
        if (rejects(((ex(t0)*ex(q.lanes[0x90 / 4]))-(ex(t2)*ex(q.lanes[0x88 / 4]))), ((((ex(ea[2])*ex(q.lanes[0x40 / 4]))+(ex(eb[0])*ex(q.lanes[0x50 / 4])))+(ex(eb[2])*ex(q.lanes[0x38 / 4])))+(ex(q.lanes[0x48 / 4])*ex(ea[0]))))) return false;
        // A1crossB2
        if (rejects(((ex(t0)*ex(q.lanes[0x9c / 4]))-(ex(t2)*ex(q.lanes[0x94 / 4]))), ((((ex(eb[0])*ex(q.lanes[0x44 / 4]))+(ex(eb[1])*ex(q.lanes[0x38 / 4])))+(ex(q.lanes[0x4c / 4])*ex(ea[2])))+(ex(q.lanes[0x54 / 4])*ex(ea[0]))))) return false;
        // A2crossB0
        if (rejects(((ex(t1)*ex(q.lanes[0x7c / 4]))-(ex(t0)*ex(q.lanes[0x80 / 4]))), ((((ex(q.lanes[0x54 / 4])*ex(eb[1]))+(ex(q.lanes[0x48 / 4])*ex(eb[2])))+(ex(ea[0])*ex(q.lanes[0x38 / 4])))+(ex(ea[1])*ex(q.lanes[0x34 / 4]))))) return false;
        // A2crossB1
        if (rejects(((ex(t1)*ex(q.lanes[0x88 / 4]))-(ex(t0)*ex(q.lanes[0x8c / 4]))), ((((ex(eb[2])*ex(q.lanes[0x3c / 4]))+(ex(ea[0])*ex(q.lanes[0x44 / 4])))+(ex(q.lanes[0x54 / 4])*ex(eb[0])))+(ex(ea[1])*ex(q.lanes[0x40 / 4]))))) return false;
        // A2crossB2
        if (rejects(((ex(t1)*ex(q.lanes[0x94 / 4]))-(ex(t0)*ex(q.lanes[0x98 / 4]))), ((((ex(ea[0])*ex(q.lanes[0x50 / 4]))+(ex(q.lanes[0x4c / 4])*ex(ea[1])))+(ex(q.lanes[0x48 / 4])*ex(eb[0])))+(ex(eb[1])*ex(q.lanes[0x3c / 4]))))) return false;
        return true;
    }
    case 2: {
        // A.x
        const float t0 = f32((((((ex(q.lanes[0x88 / 4])*ex(cb[1]))+(ex(cb[2])*ex(q.lanes[0x94 / 4])))+(ex(q.lanes[0x7c / 4])*ex(cb[0])))+ex(q.lanes[0xac / 4]))-ca[0]));
        if (rejects(ex(t0), ((((ex(eb[1])*ex(q.lanes[0x40 / 4]))+(ex(q.lanes[0x34 / 4])*ex(eb[0])))+(ex(eb[2])*ex(q.lanes[0x4c / 4])))+ex(ea[0])))) return false;
        // A.y
        const float t1 = f32((((((ex(cb[2])*ex(q.lanes[0x98 / 4]))+(ex(cb[1])*ex(q.lanes[0x8c / 4])))+(ex(q.lanes[0x80 / 4])*ex(cb[0])))+ex(q.lanes[0xb0 / 4]))-ca[1]));
        if (rejects(ex(t1), ((((ex(eb[2])*ex(q.lanes[0x50 / 4]))+(ex(eb[1])*ex(q.lanes[0x44 / 4])))+(ex(q.lanes[0x38 / 4])*ex(eb[0])))+ex(ea[1])))) return false;
        // A.z
        const float t2 = f32((((((ex(q.lanes[0x84 / 4])*ex(cb[0]))+(ex(cb[2])*ex(q.lanes[0x9c / 4])))+(ex(cb[1])*ex(q.lanes[0x90 / 4])))+ex(q.lanes[0xb4 / 4]))-ca[2]));
        if (rejects(ex(t2), ((((ex(q.lanes[0x54 / 4])*ex(eb[2]))+(ex(q.lanes[0x48 / 4])*ex(eb[1])))+(ex(q.lanes[0x3c / 4])*ex(eb[0])))+ex(ea[2])))) return false;
        // B.x
        if (rejects((((ex(t1)*ex(q.lanes[0x80 / 4]))+(ex(t2)*ex(q.lanes[0x84 / 4])))+(ex(t0)*ex(q.lanes[0x7c / 4]))), ((((ex(q.lanes[0x34 / 4])*ex(ea[0]))+(ex(ea[2])*ex(q.lanes[0x3c / 4])))+(ex(ea[1])*ex(q.lanes[0x38 / 4])))+ex(eb[0])))) return false;
        // B.y
        if (rejects((((ex(t1)*ex(q.lanes[0x8c / 4]))+(ex(t2)*ex(q.lanes[0x90 / 4])))+(ex(t0)*ex(q.lanes[0x88 / 4]))), ((((ex(ea[1])*ex(q.lanes[0x44 / 4]))+(ex(q.lanes[0x48 / 4])*ex(ea[2])))+(ex(ea[0])*ex(q.lanes[0x40 / 4])))+ex(eb[1])))) return false;
        // B.z
        if (rejects((((ex(t1)*ex(q.lanes[0x98 / 4]))+(ex(t2)*ex(q.lanes[0x9c / 4])))+(ex(t0)*ex(q.lanes[0x94 / 4]))), ((((ex(q.lanes[0x4c / 4])*ex(ea[0]))+(ex(ea[1])*ex(q.lanes[0x50 / 4])))+(ex(q.lanes[0x54 / 4])*ex(ea[2])))+ex(eb[2])))) return false;
        if (!cross_axes) return true;
        // A.x_cross_B.x
        if (rejects(((ex(t2)*ex(q.lanes[0x80 / 4]))-(ex(t1)*ex(q.lanes[0x84 / 4]))), ((((ex(eb[1])*ex(q.lanes[0x4c / 4]))+(ex(ea[2])*ex(q.lanes[0x38 / 4])))+(ex(ea[1])*ex(q.lanes[0x3c / 4])))+(ex(eb[2])*ex(q.lanes[0x40 / 4]))))) return false;
        // A.x_cross_B.y
        if (rejects(((ex(t2)*ex(q.lanes[0x8c / 4]))-(ex(t1)*ex(q.lanes[0x90 / 4]))), ((((ex(q.lanes[0x48 / 4])*ex(ea[1]))+(ex(ea[2])*ex(q.lanes[0x44 / 4])))+(ex(q.lanes[0x4c / 4])*ex(eb[0])))+(ex(eb[2])*ex(q.lanes[0x34 / 4]))))) return false;
        // A.x_cross_B.z
        if (rejects(((ex(t2)*ex(q.lanes[0x98 / 4]))-(ex(t1)*ex(q.lanes[0x9c / 4]))), ((((ex(eb[1])*ex(q.lanes[0x34 / 4]))+(ex(q.lanes[0x54 / 4])*ex(ea[1])))+(ex(ea[2])*ex(q.lanes[0x50 / 4])))+(ex(q.lanes[0x40 / 4])*ex(eb[0]))))) return false;
        // A.y_cross_B.x
        if (rejects(((ex(t0)*ex(q.lanes[0x84 / 4]))-(ex(t2)*ex(q.lanes[0x7c / 4]))), ((((ex(ea[2])*ex(q.lanes[0x34 / 4]))+(ex(eb[2])*ex(q.lanes[0x44 / 4])))+(ex(ea[0])*ex(q.lanes[0x3c / 4])))+(ex(eb[1])*ex(q.lanes[0x50 / 4]))))) return false;
        // A.y_cross_B.y
        if (rejects(((ex(t0)*ex(q.lanes[0x90 / 4]))-(ex(t2)*ex(q.lanes[0x88 / 4]))), ((((ex(ea[2])*ex(q.lanes[0x40 / 4]))+(ex(q.lanes[0x48 / 4])*ex(ea[0])))+(ex(eb[2])*ex(q.lanes[0x38 / 4])))+(ex(q.lanes[0x50 / 4])*ex(eb[0]))))) return false;
        // A.y_cross_B.z
        if (rejects(((ex(t0)*ex(q.lanes[0x9c / 4]))-(ex(t2)*ex(q.lanes[0x94 / 4]))), ((((ex(ea[2])*ex(q.lanes[0x4c / 4]))+(ex(eb[1])*ex(q.lanes[0x38 / 4])))+(ex(q.lanes[0x54 / 4])*ex(ea[0])))+(ex(q.lanes[0x44 / 4])*ex(eb[0]))))) return false;
        // A.z_cross_B.x
        if (rejects(((ex(t1)*ex(q.lanes[0x7c / 4]))-(ex(t0)*ex(q.lanes[0x80 / 4]))), ((((ex(q.lanes[0x38 / 4])*ex(ea[0]))+(ex(q.lanes[0x48 / 4])*ex(eb[2])))+(ex(q.lanes[0x54 / 4])*ex(eb[1])))+(ex(ea[1])*ex(q.lanes[0x34 / 4]))))) return false;
        // A.z_cross_B.y
        if (rejects(((ex(t1)*ex(q.lanes[0x88 / 4]))-(ex(t0)*ex(q.lanes[0x8c / 4]))), ((((ex(q.lanes[0x54 / 4])*ex(eb[0]))+(ex(ea[1])*ex(q.lanes[0x40 / 4])))+(ex(eb[2])*ex(q.lanes[0x3c / 4])))+(ex(ea[0])*ex(q.lanes[0x44 / 4]))))) return false;
        // A.z_cross_B.z
        if (rejects(((ex(t1)*ex(q.lanes[0x94 / 4]))-(ex(t0)*ex(q.lanes[0x98 / 4]))), ((((ex(q.lanes[0x48 / 4])*ex(eb[0]))+(ex(ea[0])*ex(q.lanes[0x50 / 4])))+(ex(eb[1])*ex(q.lanes[0x3c / 4])))+(ex(ea[1])*ex(q.lanes[0x4c / 4]))))) return false;
        return true;
    }
    case 3: {
        // A0
        const float t0 = f32((((((ex(cb[0])*ex(q.lanes[0x7c / 4]))+(ex(cb[2])*ex(q.lanes[0x94 / 4])))+(ex(cb[1])*ex(q.lanes[0x88 / 4])))+ex(q.lanes[0xac / 4]))-ca[0]));
        if (rejects(ex(t0), ((((ex(eb[0])*ex(q.lanes[0x34 / 4]))+(ex(eb[2])*ex(q.lanes[0x4c / 4])))+(ex(eb[1])*ex(q.lanes[0x40 / 4])))+ex(ea[0])))) return false;
        // A1
        const float t1 = f32((((((ex(cb[1])*ex(q.lanes[0x8c / 4]))+(ex(cb[0])*ex(q.lanes[0x80 / 4])))+(ex(cb[2])*ex(q.lanes[0x98 / 4])))+ex(q.lanes[0xb0 / 4]))-ca[1]));
        if (rejects(ex(t1), ((((ex(eb[1])*ex(q.lanes[0x44 / 4]))+(ex(eb[0])*ex(q.lanes[0x38 / 4])))+(ex(eb[2])*ex(q.lanes[0x50 / 4])))+ex(ea[1])))) return false;
        // A2
        const float t2 = f32((((((ex(cb[1])*ex(q.lanes[0x90 / 4]))+(ex(cb[0])*ex(q.lanes[0x84 / 4])))+(ex(cb[2])*ex(q.lanes[0x9c / 4])))+ex(q.lanes[0xb4 / 4]))-ca[2]));
        if (rejects(ex(t2), ((((ex(eb[1])*ex(q.lanes[0x48 / 4]))+(ex(eb[0])*ex(q.lanes[0x3c / 4])))+(ex(eb[2])*ex(q.lanes[0x54 / 4])))+ex(ea[2])))) return false;
        // B0
        if (rejects((((ex(t0)*ex(q.lanes[0x7c / 4]))+(ex(t1)*ex(q.lanes[0x80 / 4])))+(ex(t2)*ex(q.lanes[0x84 / 4]))), ((((ex(ea[0])*ex(q.lanes[0x34 / 4]))+(ex(ea[2])*ex(q.lanes[0x3c / 4])))+(ex(ea[1])*ex(q.lanes[0x38 / 4])))+ex(eb[0])))) return false;
        // B1
        if (rejects((((ex(t2)*ex(q.lanes[0x90 / 4]))+(ex(t1)*ex(q.lanes[0x8c / 4])))+(ex(t0)*ex(q.lanes[0x88 / 4]))), ((((ex(ea[2])*ex(q.lanes[0x48 / 4]))+(ex(ea[1])*ex(q.lanes[0x44 / 4])))+(ex(ea[0])*ex(q.lanes[0x40 / 4])))+ex(eb[1])))) return false;
        // B2
        if (rejects((((ex(t0)*ex(q.lanes[0x94 / 4]))+(ex(t1)*ex(q.lanes[0x98 / 4])))+(ex(t2)*ex(q.lanes[0x9c / 4]))), ((((ex(ea[0])*ex(q.lanes[0x4c / 4]))+(ex(ea[2])*ex(q.lanes[0x54 / 4])))+(ex(ea[1])*ex(q.lanes[0x50 / 4])))+ex(eb[2])))) return false;
        if (!cross_axes) return true;
        // A0crossB0
        if (rejects(((ex(t2)*ex(q.lanes[0x80 / 4]))-(ex(t1)*ex(q.lanes[0x84 / 4]))), ((((ex(eb[1])*ex(q.lanes[0x4c / 4]))+(ex(ea[1])*ex(q.lanes[0x3c / 4])))+(ex(eb[2])*ex(q.lanes[0x40 / 4])))+(ex(ea[2])*ex(q.lanes[0x38 / 4]))))) return false;
        // A0crossB1
        if (rejects(((ex(t2)*ex(q.lanes[0x8c / 4]))-(ex(t1)*ex(q.lanes[0x90 / 4]))), ((((ex(eb[0])*ex(q.lanes[0x4c / 4]))+(ex(eb[2])*ex(q.lanes[0x34 / 4])))+(ex(ea[1])*ex(q.lanes[0x48 / 4])))+(ex(ea[2])*ex(q.lanes[0x44 / 4]))))) return false;
        // A0crossB2
        if (rejects(((ex(t2)*ex(q.lanes[0x98 / 4]))-(ex(t1)*ex(q.lanes[0x9c / 4]))), ((((ex(eb[1])*ex(q.lanes[0x34 / 4]))+(ex(ea[1])*ex(q.lanes[0x54 / 4])))+(ex(eb[0])*ex(q.lanes[0x40 / 4])))+(ex(ea[2])*ex(q.lanes[0x50 / 4]))))) return false;
        // A1crossB0
        if (rejects(((ex(t0)*ex(q.lanes[0x84 / 4]))-(ex(t2)*ex(q.lanes[0x7c / 4]))), ((((ex(ea[2])*ex(q.lanes[0x34 / 4]))+(ex(eb[2])*ex(q.lanes[0x44 / 4])))+(ex(ea[0])*ex(q.lanes[0x3c / 4])))+(ex(eb[1])*ex(q.lanes[0x50 / 4]))))) return false;
        // A1crossB1
        if (rejects(((ex(t0)*ex(q.lanes[0x90 / 4]))-(ex(t2)*ex(q.lanes[0x88 / 4]))), ((((ex(ea[0])*ex(q.lanes[0x48 / 4]))+(ex(eb[0])*ex(q.lanes[0x50 / 4])))+(ex(eb[2])*ex(q.lanes[0x38 / 4])))+(ex(ea[2])*ex(q.lanes[0x40 / 4]))))) return false;
        // A1crossB2
        if (rejects(((ex(t0)*ex(q.lanes[0x9c / 4]))-(ex(t2)*ex(q.lanes[0x94 / 4]))), ((((ex(ea[2])*ex(q.lanes[0x4c / 4]))+(ex(eb[0])*ex(q.lanes[0x44 / 4])))+(ex(ea[0])*ex(q.lanes[0x54 / 4])))+(ex(eb[1])*ex(q.lanes[0x38 / 4]))))) return false;
        // A2crossB0
        if (rejects(((ex(t1)*ex(q.lanes[0x7c / 4]))-(ex(t0)*ex(q.lanes[0x80 / 4]))), ((((ex(ea[1])*ex(q.lanes[0x34 / 4]))+(ex(eb[2])*ex(q.lanes[0x48 / 4])))+(ex(eb[1])*ex(q.lanes[0x54 / 4])))+(ex(ea[0])*ex(q.lanes[0x38 / 4]))))) return false;
        // A2crossB1
        if (rejects(((ex(t1)*ex(q.lanes[0x88 / 4]))-(ex(t0)*ex(q.lanes[0x8c / 4]))), ((((ex(eb[0])*ex(q.lanes[0x54 / 4]))+(ex(eb[2])*ex(q.lanes[0x3c / 4])))+(ex(ea[0])*ex(q.lanes[0x44 / 4])))+(ex(ea[1])*ex(q.lanes[0x40 / 4]))))) return false;
        // A2crossB2
        if (rejects(((ex(t1)*ex(q.lanes[0x94 / 4]))-(ex(t0)*ex(q.lanes[0x98 / 4]))), ((((ex(ea[1])*ex(q.lanes[0x4c / 4]))+(ex(eb[0])*ex(q.lanes[0x48 / 4])))+(ex(eb[1])*ex(q.lanes[0x3c / 4])))+(ex(ea[0])*ex(q.lanes[0x50 / 4]))))) return false;
        return true;
    }
    default: return false;
    }
}

std::uint16_t pair_compare(E a,E b) {
    std::uint16_t status;
    asm volatile("fcom %%st(1); fnstsw %%ax" : "=a"(status) : "t"(a), "u"(b));
    return status;
}
bool pair_ogt(E a,E b) { return (pair_compare(a,b)&0x4500u)==0; }
bool pair_oge(E a,E b) { return (pair_compare(a,b)&0x0100u)==0; }
bool pair_ltu(E a,E b) { return (pair_compare(a,b)&0x0100u)!=0; }
FloatVector pair_subtract(const FloatVector& a,const FloatVector& b) {
    const E z=ex(a[2])-ex(b[2]), y=ex(a[1])-ex(b[1]), x=ex(a[0])-ex(b[0]);
    return {f32(x),f32(y),f32(z)};
}
// 100bc0a0 computes z/y/x live, then stores x/y/z; unlike c5750's x/y/z stores.
FloatVector pair_cross_100bc0a0(const FloatVector& a,const FloatVector& b) {
    const E z=ex(a[0])*ex(b[1])-ex(a[1])*ex(b[0]);
    const E y=ex(a[2])*ex(b[0])-ex(b[2])*ex(a[0]);
    const E x=ex(a[1])*ex(b[2])-ex(a[2])*ex(b[1]);
    return {f32(x),f32(y),f32(z)};
}
Triangle pair_cache_triangle(const CollisionMeshQueryState& q) {
    Triangle t;
    for (unsigned v=0;v<3;++v) for(unsigned k=0;k<3;++k) t[v][k]=q.lanes[0xe8/4+3*v+k];
    return t;
}
bool pair_plane_box(const FloatVector& n,float d,const FloatVector& h) {
    std::array<E,3> lo;
    FloatVector hi;
    for (unsigned k=0;k<3;++k) {
        if (pair_ogt(ex(n[k]),0.0L)) { lo[k]=-ex(h[k]);hi[k]=h[k]; }
        else { lo[k]=ex(h[k]);hi[k]=f32(-ex(h[k])); }
    }
    const E low=((lo[0]*ex(n[0])+lo[1]*ex(n[1]))+lo[2]*ex(n[2]))+ex(d);
    if (pair_ogt(low,0.0L)) return false;
    const E high=((ex(hi[0])*ex(n[0])+ex(hi[1])*ex(n[1]))+ex(hi[2])*ex(n[2]))+ex(d);
    return pair_oge(high,0.0L);
}
bool pair_triangle_bv(CollisionMeshWorkspace& w,const FloatVector& center,const FloatVector& h) {
    auto& q=w.pair_query;
    ++q.triangle_bv_tests;
    const Triangle raw=pair_cache_triangle(q);
    Triangle v;
    for (unsigned k=0;k<3;++k) {
        for(unsigned i=0;i<3;++i) v[i][k]=f32(ex(raw[i][k])-ex(center[k]));
        float mn=v[2][k];
        if (pair_oge(ex(mn),ex(v[1][k]))) mn=v[1][k];
        if (pair_oge(ex(mn),ex(v[0][k]))) mn=v[0][k];
        mn=f32(ex(mn));
        if (pair_ogt(ex(mn),ex(h[k]))) return false;
        float mx=v[2][k];
        if (pair_ltu(ex(mx),ex(v[1][k]))) mx=v[1][k];
        if (pair_ltu(ex(mx),ex(v[0][k]))) mx=v[0][k];
        mx=f32(ex(mx));
        if (pair_ogt(-ex(h[k]),ex(mx))) return false;
    }
    const auto e0=pair_subtract(v[1],v[0]),e1=pair_subtract(v[2],v[1]);
    const auto n=pair_cross_100bc0a0(e0,e1);
    const E nz=-ex(n[2]),ny=-ex(n[1]),nx=-ex(n[0]);
    const FloatVector neg{f32(nx),f32(ny),f32(nz)};
    const float d=f32((ex(v[0][2])*ex(neg[2])+ex(v[0][1])*ex(neg[1]))+ex(v[0][0])*ex(neg[0]));
    if (!pair_plane_box(n,d,h)) return false;
    if (!w.triangle_bv_axes) return true;
    const auto projection=[](const FloatVector& e,const FloatVector& p,unsigned axis)->E {
        if (axis==0) return ex(e[2])*ex(p[1])-ex(e[1])*ex(p[2]);
        if (axis==1) return ex(e[0])*ex(p[2])-ex(e[2])*ex(p[0]);
        return ex(e[1])*ex(p[0])-ex(e[0])*ex(p[1]);
    };
    for (unsigned edge=0;edge<3;++edge) {
        const FloatVector e=edge==0?e0:(edge==1?e1:pair_subtract(raw[0],raw[2]));
        float ay=0,az=0,ax=0;
        for(unsigned axis=0;axis<3;++axis) {
            const unsigned pi=(axis==2 && edge!=1)?1:0;
            const unsigned qi=(edge==2 && axis!=2)||(edge==1 && axis==2)?1:2;
            E lo=projection(e,v[pi],axis);
            float hi=f32(projection(e,v[qi],axis));
            if (pair_ogt(lo,ex(hi))) { const float first=f32(lo);lo=ex(hi);hi=first; }
            float r;
            if (axis==0) {
                ay=f32(std::fabs(ex(e[1])));az=f32(std::fabs(ex(e[2])));
                r=f32(ex(az)*ex(h[1])+ex(ay)*ex(h[2]));
            } else if (axis==1) {
                ax=f32(std::fabs(ex(e[0])));
                r=f32(ex(az)*ex(h[0])+ex(ax)*ex(h[2]));
            } else r=f32(ex(ax)*ex(h[1])+ex(ay)*ex(h[0]));
            if (pair_ogt(lo,ex(r)) || pair_ogt(-ex(r),ex(hi))) return false;
        }
    }
    return true;
}

const Triangle& pair_read_triangle(const IndexedCollisionMesh& m,std::uint32_t id,
                                   CollisionMeshWorkspace& w,Triangle& float_storage) {
    if (m.vertices_float) { float_storage=local_triangle(m,id,w); return float_storage; }
    (void)local_triangle(m,id,w);
    return w.double_scratch;
}
void pair_emit(CollisionMeshWorkspace& w,std::uint32_t a,std::uint32_t b) {
    candidate_append(w.mesh_pairs,a);
    candidate_append(w.mesh_pairs,b);
    w.pair_query.flags |= 4;
}
bool pair_stop(const CollisionMeshWorkspace& w) { return (w.pair_query.flags&5u)==5u; }
void pair_direct_leaf(CollisionMeshWorkspace& w,std::uint32_t a,std::uint32_t b) {
    auto& q=w.pair_query;
    Triangle af,bf,transformed;
    const Triangle& av=pair_read_triangle(*q.model,a,w,af);
    const Triangle& bv=pair_read_triangle(*q.model_b,b,w,bf);
    // Both double descriptors point to the same scratch; B has already overwritten A.
    for(unsigned v=0;v<3;++v) for(unsigned axis=0;axis<3;++axis) {
        const E py=ex(q.lanes[(0x88+4*axis)/4])*ex(bv[v][1]);
        const E pz=ex(q.lanes[(0x94+4*axis)/4])*ex(bv[v][2]);
        const E px=ex(q.lanes[(0x7c+4*axis)/4])*ex(bv[v][0]);
        const E sum=(v==0 || axis==0)?((py+pz)+px):((py+px)+pz);
        transformed[v][axis]=f32(sum+ex(q.lanes[0xac/4+axis]));
    }
    ++q.triangle_tests;
    if(pair_triangle_boolean(av,transformed)) pair_emit(w,a,b);
}
void pair_cache_transform(CollisionMeshWorkspace& w,unsigned mode,unsigned site,std::uint32_t id) {
    auto& q=w.pair_query;
    q.lanes[0x10c/4]=std::bit_cast<float>(id);
    const bool from_a=site==0 || site==4;
    Triangle storage;
    const Triangle& t=pair_read_triangle(*(from_a?q.model:q.model_b),id,w,storage);
    switch(mode*6+site) {
    case 12:
        q.lanes[0xe8/4]=f32(((((ex(q.lanes[0x64/4])*ex(t[0][1]))+(ex(q.lanes[0x70/4])*ex(t[0][2])))+(ex(t[0][0])*ex(q.lanes[0x58/4])))+ex(q.lanes[0xa0/4]))); // 100d748f
        q.lanes[0xec/4]=f32(((((ex(q.lanes[0x5c/4])*ex(t[0][0]))+(ex(q.lanes[0x68/4])*ex(t[0][1])))+(ex(q.lanes[0x74/4])*ex(t[0][2])))+ex(q.lanes[0xa4/4]))); // 100d74b0
        q.lanes[0xf0/4]=f32(((((ex(q.lanes[0x60/4])*ex(t[0][0]))+(ex(q.lanes[0x6c/4])*ex(t[0][1])))+(ex(q.lanes[0x78/4])*ex(t[0][2])))+ex(q.lanes[0xa8/4]))); // 100d74d1
        q.lanes[0xf4/4]=f32(((((ex(q.lanes[0x64/4])*ex(t[1][1]))+(ex(q.lanes[0x70/4])*ex(t[1][2])))+(ex(q.lanes[0x58/4])*ex(t[1][0])))+ex(q.lanes[0xa0/4]))); // 100d74f2
        q.lanes[0xf8/4]=f32(((((ex(q.lanes[0x68/4])*ex(t[1][1]))+(ex(q.lanes[0x74/4])*ex(t[1][2])))+(ex(q.lanes[0x5c/4])*ex(t[1][0])))+ex(q.lanes[0xa4/4]))); // 100d7513
        q.lanes[0xfc/4]=f32(((((ex(q.lanes[0x6c/4])*ex(t[1][1]))+(ex(q.lanes[0x78/4])*ex(t[1][2])))+(ex(q.lanes[0x60/4])*ex(t[1][0])))+ex(q.lanes[0xa8/4]))); // 100d7534
        q.lanes[0x100/4]=f32(((((ex(q.lanes[0x64/4])*ex(t[2][1]))+(ex(q.lanes[0x70/4])*ex(t[2][2])))+(ex(t[2][0])*ex(q.lanes[0x58/4])))+ex(q.lanes[0xa0/4]))); // 100d7555
        q.lanes[0x104/4]=f32(((((ex(q.lanes[0x5c/4])*ex(t[2][0]))+(ex(q.lanes[0x68/4])*ex(t[2][1])))+(ex(q.lanes[0x74/4])*ex(t[2][2])))+ex(q.lanes[0xa4/4]))); // 100d7576
        q.lanes[0x108/4]=f32(((((ex(q.lanes[0x60/4])*ex(t[2][0]))+(ex(q.lanes[0x6c/4])*ex(t[2][1])))+(ex(q.lanes[0x78/4])*ex(t[2][2])))+ex(q.lanes[0xa8/4]))); // 100d759d
        return;
    case 13:
        q.lanes[0xe8/4]=f32(((((ex(q.lanes[0x88/4])*ex(t[0][1]))+(ex(q.lanes[0x94/4])*ex(t[0][2])))+(ex(t[0][0])*ex(q.lanes[0x7c/4])))+ex(q.lanes[0xac/4]))); // 100d7a1c
        q.lanes[0xec/4]=f32(((((ex(q.lanes[0x8c/4])*ex(t[0][1]))+(ex(q.lanes[0x80/4])*ex(t[0][0])))+(ex(q.lanes[0x98/4])*ex(t[0][2])))+ex(q.lanes[0xb0/4]))); // 100d7a46
        q.lanes[0xf0/4]=f32(((((ex(q.lanes[0x90/4])*ex(t[0][1]))+(ex(q.lanes[0x84/4])*ex(t[0][0])))+(ex(q.lanes[0x9c/4])*ex(t[0][2])))+ex(q.lanes[0xb4/4]))); // 100d7a74
        q.lanes[0xf4/4]=f32(((((ex(q.lanes[0x88/4])*ex(t[1][1]))+(ex(q.lanes[0x94/4])*ex(t[1][2])))+(ex(q.lanes[0x7c/4])*ex(t[1][0])))+ex(q.lanes[0xac/4]))); // 100d7a9b
        q.lanes[0xf8/4]=f32(((((ex(q.lanes[0x8c/4])*ex(t[1][1]))+(ex(q.lanes[0x80/4])*ex(t[1][0])))+(ex(q.lanes[0x98/4])*ex(t[1][2])))+ex(q.lanes[0xb0/4]))); // 100d7ac5
        q.lanes[0xfc/4]=f32(((((ex(q.lanes[0x90/4])*ex(t[1][1]))+(ex(q.lanes[0x84/4])*ex(t[1][0])))+(ex(q.lanes[0x9c/4])*ex(t[1][2])))+ex(q.lanes[0xb4/4]))); // 100d7aef
        q.lanes[0x100/4]=f32(((((ex(q.lanes[0x88/4])*ex(t[2][1]))+(ex(q.lanes[0x94/4])*ex(t[2][2])))+(ex(t[2][0])*ex(q.lanes[0x7c/4])))+ex(q.lanes[0xac/4]))); // 100d7b16
        q.lanes[0x104/4]=f32(((((ex(q.lanes[0x80/4])*ex(t[2][0]))+(ex(q.lanes[0x8c/4])*ex(t[2][1])))+(ex(q.lanes[0x98/4])*ex(t[2][2])))+ex(q.lanes[0xb0/4]))); // 100d7b40
        q.lanes[0x108/4]=f32(((((ex(q.lanes[0x84/4])*ex(t[2][0]))+(ex(q.lanes[0x90/4])*ex(t[2][1])))+(ex(q.lanes[0x9c/4])*ex(t[2][2])))+ex(q.lanes[0xb4/4]))); // 100d7b6c
        return;
    case 14:
        q.lanes[0xe8/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[0][2]))+(ex(q.lanes[0x88/4])*ex(t[0][1])))+(ex(t[0][0])*ex(q.lanes[0x7c/4])))+ex(q.lanes[0xac/4]))); // 100d7c9e
        q.lanes[0xec/4]=f32(((((ex(q.lanes[0x98/4])*ex(t[0][2]))+(ex(q.lanes[0x80/4])*ex(t[0][0])))+(ex(q.lanes[0x8c/4])*ex(t[0][1])))+ex(q.lanes[0xb0/4]))); // 100d7cc8
        q.lanes[0xf0/4]=f32(((((ex(q.lanes[0x9c/4])*ex(t[0][2]))+(ex(q.lanes[0x84/4])*ex(t[0][0])))+(ex(q.lanes[0x90/4])*ex(t[0][1])))+ex(q.lanes[0xb4/4]))); // 100d7cf6
        q.lanes[0xf4/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[1][2]))+(ex(q.lanes[0x88/4])*ex(t[1][1])))+(ex(q.lanes[0x7c/4])*ex(t[1][0])))+ex(q.lanes[0xac/4]))); // 100d7d1d
        q.lanes[0xf8/4]=f32(((((ex(q.lanes[0x98/4])*ex(t[1][2]))+(ex(q.lanes[0x80/4])*ex(t[1][0])))+(ex(q.lanes[0x8c/4])*ex(t[1][1])))+ex(q.lanes[0xb0/4]))); // 100d7d47
        q.lanes[0xfc/4]=f32(((((ex(q.lanes[0x9c/4])*ex(t[1][2]))+(ex(q.lanes[0x84/4])*ex(t[1][0])))+(ex(q.lanes[0x90/4])*ex(t[1][1])))+ex(q.lanes[0xb4/4]))); // 100d7d71
        q.lanes[0x100/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[2][2]))+(ex(q.lanes[0x88/4])*ex(t[2][1])))+(ex(t[2][0])*ex(q.lanes[0x7c/4])))+ex(q.lanes[0xac/4]))); // 100d7d98
        q.lanes[0x104/4]=f32(((((ex(q.lanes[0x98/4])*ex(t[2][2]))+(ex(q.lanes[0x80/4])*ex(t[2][0])))+(ex(q.lanes[0x8c/4])*ex(t[2][1])))+ex(q.lanes[0xb0/4]))); // 100d7dc2
        q.lanes[0x108/4]=f32(((((ex(q.lanes[0x9c/4])*ex(t[2][2]))+(ex(q.lanes[0x84/4])*ex(t[2][0])))+(ex(q.lanes[0x90/4])*ex(t[2][1])))+ex(q.lanes[0xb4/4]))); // 100d7dee
        return;
    case 15:
        q.lanes[0xe8/4]=f32(((((ex(q.lanes[0x88/4])*ex(t[0][1]))+(ex(q.lanes[0x94/4])*ex(t[0][2])))+(ex(t[0][0])*ex(q.lanes[0x7c/4])))+ex(q.lanes[0xac/4]))); // 100d7eb5
        q.lanes[0xec/4]=f32(((((ex(q.lanes[0x8c/4])*ex(t[0][1]))+(ex(q.lanes[0x80/4])*ex(t[0][0])))+(ex(q.lanes[0x98/4])*ex(t[0][2])))+ex(q.lanes[0xb0/4]))); // 100d7edf
        q.lanes[0xf0/4]=f32(((((ex(q.lanes[0x90/4])*ex(t[0][1]))+(ex(q.lanes[0x84/4])*ex(t[0][0])))+(ex(q.lanes[0x9c/4])*ex(t[0][2])))+ex(q.lanes[0xb4/4]))); // 100d7f0d
        q.lanes[0xf4/4]=f32(((((ex(q.lanes[0x88/4])*ex(t[1][1]))+(ex(q.lanes[0x94/4])*ex(t[1][2])))+(ex(q.lanes[0x7c/4])*ex(t[1][0])))+ex(q.lanes[0xac/4]))); // 100d7f34
        q.lanes[0xf8/4]=f32(((((ex(q.lanes[0x8c/4])*ex(t[1][1]))+(ex(q.lanes[0x80/4])*ex(t[1][0])))+(ex(q.lanes[0x98/4])*ex(t[1][2])))+ex(q.lanes[0xb0/4]))); // 100d7f5e
        q.lanes[0xfc/4]=f32(((((ex(q.lanes[0x90/4])*ex(t[1][1]))+(ex(q.lanes[0x84/4])*ex(t[1][0])))+(ex(q.lanes[0x9c/4])*ex(t[1][2])))+ex(q.lanes[0xb4/4]))); // 100d7f88
        q.lanes[0x100/4]=f32(((((ex(q.lanes[0x88/4])*ex(t[2][1]))+(ex(q.lanes[0x94/4])*ex(t[2][2])))+(ex(q.lanes[0x7c/4])*ex(t[2][0])))+ex(q.lanes[0xac/4]))); // 100d7faf
        q.lanes[0x104/4]=f32(((((ex(q.lanes[0x8c/4])*ex(t[2][1]))+(ex(q.lanes[0x98/4])*ex(t[2][2])))+(ex(q.lanes[0x80/4])*ex(t[2][0])))+ex(q.lanes[0xb0/4]))); // 100d7fd9
        q.lanes[0x108/4]=f32(((((ex(q.lanes[0x90/4])*ex(t[2][1]))+(ex(q.lanes[0x9c/4])*ex(t[2][2])))+(ex(q.lanes[0x84/4])*ex(t[2][0])))+ex(q.lanes[0xb4/4]))); // 100d8005
        return;
    case 16:
        q.lanes[0xe8/4]=f32(((((ex(q.lanes[0x70/4])*ex(t[0][2]))+(ex(q.lanes[0x64/4])*ex(t[0][1])))+(ex(t[0][0])*ex(q.lanes[0x58/4])))+ex(q.lanes[0xa0/4]))); // 100d8137
        q.lanes[0xec/4]=f32(((((ex(q.lanes[0x74/4])*ex(t[0][2]))+(ex(q.lanes[0x5c/4])*ex(t[0][0])))+(ex(q.lanes[0x68/4])*ex(t[0][1])))+ex(q.lanes[0xa4/4]))); // 100d8158
        q.lanes[0xf0/4]=f32(((((ex(q.lanes[0x78/4])*ex(t[0][2]))+(ex(q.lanes[0x60/4])*ex(t[0][0])))+(ex(q.lanes[0x6c/4])*ex(t[0][1])))+ex(q.lanes[0xa8/4]))); // 100d8179
        q.lanes[0xf4/4]=f32(((((ex(q.lanes[0x70/4])*ex(t[1][2]))+(ex(q.lanes[0x64/4])*ex(t[1][1])))+(ex(q.lanes[0x58/4])*ex(t[1][0])))+ex(q.lanes[0xa0/4]))); // 100d819a
        q.lanes[0xf8/4]=f32(((((ex(q.lanes[0x74/4])*ex(t[1][2]))+(ex(q.lanes[0x5c/4])*ex(t[1][0])))+(ex(q.lanes[0x68/4])*ex(t[1][1])))+ex(q.lanes[0xa4/4]))); // 100d81bb
        q.lanes[0xfc/4]=f32(((((ex(q.lanes[0x78/4])*ex(t[1][2]))+(ex(q.lanes[0x60/4])*ex(t[1][0])))+(ex(q.lanes[0x6c/4])*ex(t[1][1])))+ex(q.lanes[0xa8/4]))); // 100d81dc
        q.lanes[0x100/4]=f32(((((ex(q.lanes[0x70/4])*ex(t[2][2]))+(ex(q.lanes[0x64/4])*ex(t[2][1])))+(ex(t[2][0])*ex(q.lanes[0x58/4])))+ex(q.lanes[0xa0/4]))); // 100d81fd
        q.lanes[0x104/4]=f32(((((ex(q.lanes[0x74/4])*ex(t[2][2]))+(ex(q.lanes[0x5c/4])*ex(t[2][0])))+(ex(q.lanes[0x68/4])*ex(t[2][1])))+ex(q.lanes[0xa4/4]))); // 100d821e
        q.lanes[0x108/4]=f32(((((ex(q.lanes[0x78/4])*ex(t[2][2]))+(ex(q.lanes[0x60/4])*ex(t[2][0])))+(ex(q.lanes[0x6c/4])*ex(t[2][1])))+ex(q.lanes[0xa8/4]))); // 100d8245
        return;
    case 17:
        q.lanes[0xe8/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[0][2]))+(ex(q.lanes[0x88/4])*ex(t[0][1])))+(ex(q.lanes[0x7c/4])*ex(t[0][0])))+ex(q.lanes[0xac/4]))); // 100d860d
        q.lanes[0xec/4]=f32(((((ex(q.lanes[0x80/4])*ex(t[0][0]))+(ex(q.lanes[0x98/4])*ex(t[0][2])))+(ex(q.lanes[0x8c/4])*ex(t[0][1])))+ex(q.lanes[0xb0/4]))); // 100d8637
        q.lanes[0xf0/4]=f32(((((ex(q.lanes[0x84/4])*ex(t[0][0]))+(ex(q.lanes[0x9c/4])*ex(t[0][2])))+(ex(q.lanes[0x90/4])*ex(t[0][1])))+ex(q.lanes[0xb4/4]))); // 100d8661
        q.lanes[0xf4/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[1][2]))+(ex(q.lanes[0x88/4])*ex(t[1][1])))+(ex(t[1][0])*ex(q.lanes[0x7c/4])))+ex(q.lanes[0xac/4]))); // 100d8688
        q.lanes[0xf8/4]=f32(((((ex(q.lanes[0x98/4])*ex(t[1][2]))+(ex(q.lanes[0x8c/4])*ex(t[1][1])))+(ex(q.lanes[0x80/4])*ex(t[1][0])))+ex(q.lanes[0xb0/4]))); // 100d86b2
        q.lanes[0xfc/4]=f32(((((ex(q.lanes[0x9c/4])*ex(t[1][2]))+(ex(q.lanes[0x90/4])*ex(t[1][1])))+(ex(q.lanes[0x84/4])*ex(t[1][0])))+ex(q.lanes[0xb4/4]))); // 100d86dc
        q.lanes[0x100/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[2][2]))+(ex(q.lanes[0x88/4])*ex(t[2][1])))+(ex(q.lanes[0x7c/4])*ex(t[2][0])))+ex(q.lanes[0xac/4]))); // 100d8703
        q.lanes[0x104/4]=f32(((((ex(q.lanes[0x98/4])*ex(t[2][2]))+(ex(q.lanes[0x80/4])*ex(t[2][0])))+(ex(q.lanes[0x8c/4])*ex(t[2][1])))+ex(q.lanes[0xb0/4]))); // 100d872d
        q.lanes[0x108/4]=f32(((((ex(q.lanes[0x9c/4])*ex(t[2][2]))+(ex(q.lanes[0x84/4])*ex(t[2][0])))+(ex(q.lanes[0x90/4])*ex(t[2][1])))+ex(q.lanes[0xb4/4]))); // 100d8759
        return;
    case 18:
        q.lanes[0xe8/4]=f32(((((ex(q.lanes[0x64/4])*ex(t[0][1]))+(ex(q.lanes[0x70/4])*ex(t[0][2])))+(ex(t[0][0])*ex(q.lanes[0x58/4])))+ex(q.lanes[0xa0/4]))); // 100d9e02
        q.lanes[0xec/4]=f32(((((ex(q.lanes[0x68/4])*ex(t[0][1]))+(ex(q.lanes[0x5c/4])*ex(t[0][0])))+(ex(q.lanes[0x74/4])*ex(t[0][2])))+ex(q.lanes[0xa4/4]))); // 100d9e23
        q.lanes[0xf0/4]=f32(((((ex(q.lanes[0x6c/4])*ex(t[0][1]))+(ex(q.lanes[0x60/4])*ex(t[0][0])))+(ex(q.lanes[0x78/4])*ex(t[0][2])))+ex(q.lanes[0xa8/4]))); // 100d9e44
        q.lanes[0xf4/4]=f32(((((ex(q.lanes[0x64/4])*ex(t[1][1]))+(ex(q.lanes[0x70/4])*ex(t[1][2])))+(ex(q.lanes[0x58/4])*ex(t[1][0])))+ex(q.lanes[0xa0/4]))); // 100d9e65
        q.lanes[0xf8/4]=f32(((((ex(q.lanes[0x68/4])*ex(t[1][1]))+(ex(q.lanes[0x5c/4])*ex(t[1][0])))+(ex(q.lanes[0x74/4])*ex(t[1][2])))+ex(q.lanes[0xa4/4]))); // 100d9e86
        q.lanes[0xfc/4]=f32(((((ex(q.lanes[0x6c/4])*ex(t[1][1]))+(ex(q.lanes[0x60/4])*ex(t[1][0])))+(ex(q.lanes[0x78/4])*ex(t[1][2])))+ex(q.lanes[0xa8/4]))); // 100d9ea7
        q.lanes[0x100/4]=f32(((((ex(q.lanes[0x64/4])*ex(t[2][1]))+(ex(q.lanes[0x70/4])*ex(t[2][2])))+(ex(t[2][0])*ex(q.lanes[0x58/4])))+ex(q.lanes[0xa0/4]))); // 100d9ec8
        q.lanes[0x104/4]=f32(((((ex(q.lanes[0x5c/4])*ex(t[2][0]))+(ex(q.lanes[0x68/4])*ex(t[2][1])))+(ex(q.lanes[0x74/4])*ex(t[2][2])))+ex(q.lanes[0xa4/4]))); // 100d9ee9
        q.lanes[0x108/4]=f32(((((ex(q.lanes[0x60/4])*ex(t[2][0]))+(ex(q.lanes[0x6c/4])*ex(t[2][1])))+(ex(q.lanes[0x78/4])*ex(t[2][2])))+ex(q.lanes[0xa8/4]))); // 100d9f10
        return;
    case 19:
        q.lanes[0xe8/4]=f32(((((ex(q.lanes[0x88/4])*ex(t[0][1]))+(ex(q.lanes[0x94/4])*ex(t[0][2])))+(ex(t[0][0])*ex(q.lanes[0x7c/4])))+ex(q.lanes[0xac/4]))); // 100da2c0
        q.lanes[0xec/4]=f32(((((ex(q.lanes[0x80/4])*ex(t[0][0]))+(ex(q.lanes[0x8c/4])*ex(t[0][1])))+(ex(q.lanes[0x98/4])*ex(t[0][2])))+ex(q.lanes[0xb0/4]))); // 100da2ea
        q.lanes[0xf0/4]=f32(((((ex(q.lanes[0x84/4])*ex(t[0][0]))+(ex(q.lanes[0x90/4])*ex(t[0][1])))+(ex(q.lanes[0x9c/4])*ex(t[0][2])))+ex(q.lanes[0xb4/4]))); // 100da314
        q.lanes[0xf4/4]=f32(((((ex(q.lanes[0x88/4])*ex(t[1][1]))+(ex(q.lanes[0x94/4])*ex(t[1][2])))+(ex(t[1][0])*ex(q.lanes[0x7c/4])))+ex(q.lanes[0xac/4]))); // 100da33b
        q.lanes[0xf8/4]=f32(((((ex(q.lanes[0x8c/4])*ex(t[1][1]))+(ex(q.lanes[0x98/4])*ex(t[1][2])))+(ex(q.lanes[0x80/4])*ex(t[1][0])))+ex(q.lanes[0xb0/4]))); // 100da365
        q.lanes[0xfc/4]=f32(((((ex(q.lanes[0x90/4])*ex(t[1][1]))+(ex(q.lanes[0x9c/4])*ex(t[1][2])))+(ex(q.lanes[0x84/4])*ex(t[1][0])))+ex(q.lanes[0xb4/4]))); // 100da38f
        q.lanes[0x100/4]=f32(((((ex(q.lanes[0x88/4])*ex(t[2][1]))+(ex(q.lanes[0x94/4])*ex(t[2][2])))+(ex(t[2][0])*ex(q.lanes[0x7c/4])))+ex(q.lanes[0xac/4]))); // 100da3b6
        q.lanes[0x104/4]=f32(((((ex(q.lanes[0x80/4])*ex(t[2][0]))+(ex(q.lanes[0x8c/4])*ex(t[2][1])))+(ex(q.lanes[0x98/4])*ex(t[2][2])))+ex(q.lanes[0xb0/4]))); // 100da3e0
        q.lanes[0x108/4]=f32(((((ex(q.lanes[0x84/4])*ex(t[2][0]))+(ex(q.lanes[0x90/4])*ex(t[2][1])))+(ex(q.lanes[0x9c/4])*ex(t[2][2])))+ex(q.lanes[0xb4/4]))); // 100da40a
        return;
    case 20:
        q.lanes[0xe8/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[0][2]))+(ex(q.lanes[0x88/4])*ex(t[0][1])))+(ex(q.lanes[0x7c/4])*ex(t[0][0])))+ex(q.lanes[0xac/4]))); // 100da52b
        q.lanes[0xec/4]=f32(((((ex(q.lanes[0x98/4])*ex(t[0][2]))+(ex(q.lanes[0x8c/4])*ex(t[0][1])))+(ex(q.lanes[0x80/4])*ex(t[0][0])))+ex(q.lanes[0xb0/4]))); // 100da555
        q.lanes[0xf0/4]=f32(((((ex(q.lanes[0x9c/4])*ex(t[0][2]))+(ex(q.lanes[0x90/4])*ex(t[0][1])))+(ex(q.lanes[0x84/4])*ex(t[0][0])))+ex(q.lanes[0xb4/4]))); // 100da57f
        q.lanes[0xf4/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[1][2]))+(ex(q.lanes[0x88/4])*ex(t[1][1])))+(ex(t[1][0])*ex(q.lanes[0x7c/4])))+ex(q.lanes[0xac/4]))); // 100da5a6
        q.lanes[0xf8/4]=f32(((((ex(q.lanes[0x98/4])*ex(t[1][2]))+(ex(q.lanes[0x8c/4])*ex(t[1][1])))+(ex(q.lanes[0x80/4])*ex(t[1][0])))+ex(q.lanes[0xb0/4]))); // 100da5d0
        q.lanes[0xfc/4]=f32(((((ex(q.lanes[0x9c/4])*ex(t[1][2]))+(ex(q.lanes[0x90/4])*ex(t[1][1])))+(ex(q.lanes[0x84/4])*ex(t[1][0])))+ex(q.lanes[0xb4/4]))); // 100da5fa
        q.lanes[0x100/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[2][2]))+(ex(q.lanes[0x88/4])*ex(t[2][1])))+(ex(t[2][0])*ex(q.lanes[0x7c/4])))+ex(q.lanes[0xac/4]))); // 100da621
        q.lanes[0x104/4]=f32(((((ex(q.lanes[0x98/4])*ex(t[2][2]))+(ex(q.lanes[0x80/4])*ex(t[2][0])))+(ex(q.lanes[0x8c/4])*ex(t[2][1])))+ex(q.lanes[0xb0/4]))); // 100da64b
        q.lanes[0x108/4]=f32(((((ex(q.lanes[0x9c/4])*ex(t[2][2]))+(ex(q.lanes[0x84/4])*ex(t[2][0])))+(ex(q.lanes[0x90/4])*ex(t[2][1])))+ex(q.lanes[0xb4/4]))); // 100da675
        return;
    case 21:
        q.lanes[0xe8/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[0][2]))+(ex(q.lanes[0x88/4])*ex(t[0][1])))+(ex(q.lanes[0x7c/4])*ex(t[0][0])))+ex(q.lanes[0xac/4]))); // 100da7a6
        q.lanes[0xec/4]=f32(((((ex(q.lanes[0x98/4])*ex(t[0][2]))+(ex(q.lanes[0x80/4])*ex(t[0][0])))+(ex(q.lanes[0x8c/4])*ex(t[0][1])))+ex(q.lanes[0xb0/4]))); // 100da7d0
        q.lanes[0xf0/4]=f32(((((ex(q.lanes[0x9c/4])*ex(t[0][2]))+(ex(q.lanes[0x84/4])*ex(t[0][0])))+(ex(q.lanes[0x90/4])*ex(t[0][1])))+ex(q.lanes[0xb4/4]))); // 100da7fa
        q.lanes[0xf4/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[1][2]))+(ex(q.lanes[0x88/4])*ex(t[1][1])))+(ex(q.lanes[0x7c/4])*ex(t[1][0])))+ex(q.lanes[0xac/4]))); // 100da821
        q.lanes[0xf8/4]=f32(((((ex(q.lanes[0x98/4])*ex(t[1][2]))+(ex(q.lanes[0x80/4])*ex(t[1][0])))+(ex(q.lanes[0x8c/4])*ex(t[1][1])))+ex(q.lanes[0xb0/4]))); // 100da84b
        q.lanes[0xfc/4]=f32(((((ex(q.lanes[0x9c/4])*ex(t[1][2]))+(ex(q.lanes[0x84/4])*ex(t[1][0])))+(ex(q.lanes[0x90/4])*ex(t[1][1])))+ex(q.lanes[0xb4/4]))); // 100da875
        q.lanes[0x100/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[2][2]))+(ex(q.lanes[0x88/4])*ex(t[2][1])))+(ex(q.lanes[0x7c/4])*ex(t[2][0])))+ex(q.lanes[0xac/4]))); // 100da89c
        q.lanes[0x104/4]=f32(((((ex(q.lanes[0x98/4])*ex(t[2][2]))+(ex(q.lanes[0x80/4])*ex(t[2][0])))+(ex(q.lanes[0x8c/4])*ex(t[2][1])))+ex(q.lanes[0xb0/4]))); // 100da8c6
        q.lanes[0x108/4]=f32(((((ex(q.lanes[0x9c/4])*ex(t[2][2]))+(ex(q.lanes[0x84/4])*ex(t[2][0])))+(ex(q.lanes[0x90/4])*ex(t[2][1])))+ex(q.lanes[0xb4/4]))); // 100da8f0
        return;
    case 22:
        q.lanes[0xe8/4]=f32(((((ex(q.lanes[0x70/4])*ex(t[0][2]))+(ex(q.lanes[0x64/4])*ex(t[0][1])))+(ex(t[0][0])*ex(q.lanes[0x58/4])))+ex(q.lanes[0xa0/4]))); // 100daa21
        q.lanes[0xec/4]=f32(((((ex(q.lanes[0x74/4])*ex(t[0][2]))+(ex(q.lanes[0x68/4])*ex(t[0][1])))+(ex(q.lanes[0x5c/4])*ex(t[0][0])))+ex(q.lanes[0xa4/4]))); // 100daa42
        q.lanes[0xf0/4]=f32(((((ex(q.lanes[0x78/4])*ex(t[0][2]))+(ex(q.lanes[0x6c/4])*ex(t[0][1])))+(ex(q.lanes[0x60/4])*ex(t[0][0])))+ex(q.lanes[0xa8/4]))); // 100daa63
        q.lanes[0xf4/4]=f32(((((ex(q.lanes[0x70/4])*ex(t[1][2]))+(ex(q.lanes[0x64/4])*ex(t[1][1])))+(ex(t[1][0])*ex(q.lanes[0x58/4])))+ex(q.lanes[0xa0/4]))); // 100daa84
        q.lanes[0xf8/4]=f32(((((ex(q.lanes[0x74/4])*ex(t[1][2]))+(ex(q.lanes[0x68/4])*ex(t[1][1])))+(ex(q.lanes[0x5c/4])*ex(t[1][0])))+ex(q.lanes[0xa4/4]))); // 100daaa5
        q.lanes[0xfc/4]=f32(((((ex(q.lanes[0x78/4])*ex(t[1][2]))+(ex(q.lanes[0x6c/4])*ex(t[1][1])))+(ex(q.lanes[0x60/4])*ex(t[1][0])))+ex(q.lanes[0xa8/4]))); // 100daac6
        q.lanes[0x100/4]=f32(((((ex(q.lanes[0x70/4])*ex(t[2][2]))+(ex(q.lanes[0x64/4])*ex(t[2][1])))+(ex(t[2][0])*ex(q.lanes[0x58/4])))+ex(q.lanes[0xa0/4]))); // 100daae7
        q.lanes[0x104/4]=f32(((((ex(q.lanes[0x74/4])*ex(t[2][2]))+(ex(q.lanes[0x5c/4])*ex(t[2][0])))+(ex(q.lanes[0x68/4])*ex(t[2][1])))+ex(q.lanes[0xa4/4]))); // 100dab08
        q.lanes[0x108/4]=f32(((((ex(q.lanes[0x78/4])*ex(t[2][2]))+(ex(q.lanes[0x60/4])*ex(t[2][0])))+(ex(q.lanes[0x6c/4])*ex(t[2][1])))+ex(q.lanes[0xa8/4]))); // 100dab2f
        return;
    case 23:
        q.lanes[0xe8/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[0][2]))+(ex(q.lanes[0x88/4])*ex(t[0][1])))+(ex(q.lanes[0x7c/4])*ex(t[0][0])))+ex(q.lanes[0xac/4]))); // 100daed9
        q.lanes[0xec/4]=f32(((((ex(q.lanes[0x98/4])*ex(t[0][2]))+(ex(q.lanes[0x80/4])*ex(t[0][0])))+(ex(q.lanes[0x8c/4])*ex(t[0][1])))+ex(q.lanes[0xb0/4]))); // 100daf03
        q.lanes[0xf0/4]=f32(((((ex(q.lanes[0x9c/4])*ex(t[0][2]))+(ex(q.lanes[0x84/4])*ex(t[0][0])))+(ex(q.lanes[0x90/4])*ex(t[0][1])))+ex(q.lanes[0xb4/4]))); // 100daf2d
        q.lanes[0xf4/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[1][2]))+(ex(q.lanes[0x88/4])*ex(t[1][1])))+(ex(t[1][0])*ex(q.lanes[0x7c/4])))+ex(q.lanes[0xac/4]))); // 100daf54
        q.lanes[0xf8/4]=f32(((((ex(q.lanes[0x98/4])*ex(t[1][2]))+(ex(q.lanes[0x80/4])*ex(t[1][0])))+(ex(q.lanes[0x8c/4])*ex(t[1][1])))+ex(q.lanes[0xb0/4]))); // 100daf7e
        q.lanes[0xfc/4]=f32(((((ex(q.lanes[0x9c/4])*ex(t[1][2]))+(ex(q.lanes[0x84/4])*ex(t[1][0])))+(ex(q.lanes[0x90/4])*ex(t[1][1])))+ex(q.lanes[0xb4/4]))); // 100dafa8
        q.lanes[0x100/4]=f32(((((ex(q.lanes[0x94/4])*ex(t[2][2]))+(ex(q.lanes[0x88/4])*ex(t[2][1])))+(ex(q.lanes[0x7c/4])*ex(t[2][0])))+ex(q.lanes[0xac/4]))); // 100dafcf
        q.lanes[0x104/4]=f32(((((ex(q.lanes[0x98/4])*ex(t[2][2]))+(ex(q.lanes[0x80/4])*ex(t[2][0])))+(ex(q.lanes[0x8c/4])*ex(t[2][1])))+ex(q.lanes[0xb0/4]))); // 100daff9
        q.lanes[0x108/4]=f32(((((ex(q.lanes[0x9c/4])*ex(t[2][2]))+(ex(q.lanes[0x84/4])*ex(t[2][0])))+(ex(q.lanes[0x90/4])*ex(t[2][1])))+ex(q.lanes[0xb4/4]))); // 100db023
        return;
    default: throw std::domain_error("pair77 cache transform site unavailable");
    }
}
void pair_cached_leaf(CollisionMeshWorkspace& w,std::uint32_t id,bool tree_a) {
    auto& q=w.pair_query;
    Triangle storage;
    const Triangle& t=pair_read_triangle(*(tree_a?q.model:q.model_b),id,w,storage);
    const Triangle cached=pair_cache_triangle(q);
    ++q.triangle_tests;
    if(!pair_triangle_boolean(cached,t)) return;
    if (tree_a) {
        candidate_append(w.mesh_pairs,id);
        candidate_append(w.mesh_pairs,std::bit_cast<std::uint32_t>(q.lanes[0x10c/4]));
    } else {
        const auto cached_id=std::bit_cast<std::uint32_t>(q.lanes[0x10c/4]);
        candidate_append(w.mesh_pairs,cached_id);
        candidate_append(w.mesh_pairs,id);
    }
    q.flags|=4u;
}
const CollisionMeshNode& pair_node(const IndexedCollisionMesh& m,CollisionMeshRef ref) {
    if(ref.null || ref.primitive || ref.index>=m.nodes.size())
        throw std::domain_error("pair77 original hierarchy node unavailable");
    return m.nodes[ref.index];
}
struct PairBounds { std::array<E,3> center; FloatVector extent; };
PairBounds pair_decode(const CollisionMeshWorkspace& w,const CollisionMeshNode& n,
                       bool tree_a,bool retain_x=false) {
    const auto& q=w.pair_query;
    PairBounds b;
    const unsigned cs=tree_a?0xb8:0xd0,es=tree_a?0xc4:0xdc;
    for(unsigned k=0;k<3;++k) {
        const E value=static_cast<E>(n.quantized_center[k])*ex(q.lanes[cs/4+k]);
        b.center[k]=retain_x && k==0?value:ex(f32(value));
    }
    for(unsigned k=0;k<3;++k)
        b.extent[k]=f32(static_cast<E>(n.quantized_extent[k])*ex(q.lanes[es/4+k]));
    return b;
}
PairBounds pair_decode1(const CollisionMeshWorkspace& w,const CollisionMeshNode& n,
                        bool tree_a,bool root=false) {
    const auto& q=w.pair_query;
    PairBounds b;
    const unsigned cs=tree_a?0xb8:0xd0,es=tree_a?0xc4:0xdc;
    const auto center=[&] {
        const E z=static_cast<E>(n.quantized_center[2])*ex(q.lanes[cs/4+2]);
        const E y=static_cast<E>(n.quantized_center[1])*ex(q.lanes[cs/4+1]);
        const E x=static_cast<E>(n.quantized_center[0])*ex(q.lanes[cs/4]);
        b.center={ex(f32(x)),ex(f32(y)),ex(f32(z))};
    };
    const auto extent=[&] {
        const E z=static_cast<E>(n.quantized_extent[2])*ex(q.lanes[es/4+2]);
        const E y=static_cast<E>(n.quantized_extent[1])*ex(q.lanes[es/4+1]);
        const E x=static_cast<E>(n.quantized_extent[0])*ex(q.lanes[es/4]);
        b.extent={f32(x),f32(y),f32(z)};
    };
    if(root) {extent();center();} else {center();extent();}
    return b;
}
void pair_decode3(CollisionMeshWorkspace& w,const CollisionMeshNode& a,const CollisionMeshNode& b,
                   PairBounds& ab,FloatVector& bc,FloatVector& be) {
    auto& q=w.pair_query;
    ab=pair_decode(w,a,true,true);
    for(unsigned k=0;k<3;++k)
        bc[k]=f32(static_cast<E>(b.quantized_center[k])*ex(q.lanes[0xd0/4+k]));
    const E bx=static_cast<E>(b.quantized_extent[0]);
    ++q.node_tests; //100d979f; retained A center.x survives through B decode.
    be[0]=f32(bx*ex(q.lanes[0xdc/4]));
    be[1]=f32(static_cast<E>(b.quantized_extent[1])*ex(q.lanes[0xe0/4]));
    be[2]=f32(static_cast<E>(b.quantized_extent[2])*ex(q.lanes[0xe4/4]));
}
FloatVector pair_float_center(const PairBounds& b) {
    return {static_cast<float>(b.center[0]),static_cast<float>(b.center[1]),static_cast<float>(b.center[2])};
}
void pair_one_sided(CollisionMeshWorkspace& w,unsigned mode,CollisionMeshRef ref,bool tree_a) {
    for(;;) {
        if(mode==2 && ref.null) return;
        const auto& m=*(tree_a?w.pair_query.model:w.pair_query.model_b);
        const auto& n=pair_node(m,ref);
        FloatVector center=n.center,extent=n.extent;
        if(mode==3) {
            const auto decoded=pair_decode(w,n,tree_a);
            center=pair_float_center(decoded);extent=decoded.extent;
        }
        if(!pair_triangle_bv(w,center,extent)) return;
        const auto first=n.children[0];
        if(first.primitive) pair_cached_leaf(w,first.index,tree_a);
        else pair_one_sided(w,mode,first,tree_a);
        if(pair_stop(w)) return;
        const auto second=n.children[1];
        if(second.primitive) { pair_cached_leaf(w,second.index,tree_a);return; }
        ref=second;
    }
}
void pair_visit0(CollisionMeshWorkspace& w,CollisionMeshRef ar,CollisionMeshRef br) {
    for(;;) {
        const auto& a=pair_node(*w.pair_query.model,ar);
        const auto& b=pair_node(*w.pair_query.model_b,br);
        const std::array<E,3> ca{ex(a.center[0]),ex(a.center[1]),ex(a.center[2])};
        if(!pair_bv_sat(w.pair_query,0,ca,a.extent,b.center,b.extent,w.full_box_sat)) return;
        if(a.leaf && b.leaf) { pair_direct_leaf(w,a.triangle,b.triangle);return; }
        if(!a.leaf && !b.leaf) {
            pair_visit0(w,a.children[1],b.children[1]);if(pair_stop(w))return;
            pair_visit0(w,a.children[1],b.children[0]);if(pair_stop(w))return;
            pair_visit0(w,a.children[0],b.children[1]);if(pair_stop(w))return;
            ar=a.children[0];br=b.children[0];
        } else if(!a.leaf) {
            pair_visit0(w,a.children[1],br);if(pair_stop(w))return;ar=a.children[0];
        } else {
            pair_visit0(w,ar,b.children[1]);if(pair_stop(w))return;br=b.children[0];
        }
    }
}
void pair_visit1(CollisionMeshWorkspace& w,CollisionMeshRef ar,CollisionMeshRef br,
                 const PairBounds& ab,const PairBounds& bb) {
    const auto& a=pair_node(*w.pair_query.model,ar);
    const auto& b=pair_node(*w.pair_query.model_b,br);
    const auto bc=pair_float_center(bb);
    if(!pair_bv_sat(w.pair_query,1,ab.center,ab.extent,bc,bb.extent,w.full_box_sat)) return;
    if(a.leaf && b.leaf) {pair_direct_leaf(w,a.triangle,b.triangle);return;}
    const auto raw_max=[](const CollisionMeshNode& n) {
        return std::max(n.quantized_extent[0],std::max(n.quantized_extent[1],n.quantized_extent[2]));
    };
    const bool split_a=b.leaf || (!a.leaf && raw_max(a)>raw_max(b));
    if(split_a) {
        const auto first=a.children[1];
        const auto child=pair_decode1(w,pair_node(*w.pair_query.model,first),true);
        pair_visit1(w,first,br,child,bb);if(pair_stop(w))return;
        const auto second=a.children[0];
        const auto next=pair_decode1(w,pair_node(*w.pair_query.model,second),true);
        pair_visit1(w,second,br,next,bb);
    } else {
        const auto first=b.children[1];
        const auto child=pair_decode1(w,pair_node(*w.pair_query.model_b,first),false);
        pair_visit1(w,ar,first,ab,child);if(pair_stop(w))return;
        const auto second=b.children[0];
        const auto next=pair_decode1(w,pair_node(*w.pair_query.model_b,second),false);
        pair_visit1(w,ar,second,ab,next);
    }
}
void pair_visit_noleaf(CollisionMeshWorkspace& w,unsigned mode,CollisionMeshRef ar,CollisionMeshRef br) {
    for(;;) {
        if(mode==2 && (ar.null || br.null)) return;
        const auto& a=pair_node(*w.pair_query.model,ar);
        const auto& b=pair_node(*w.pair_query.model_b,br);
        PairBounds ab;
        FloatVector bc,be;
        if(mode==3) {
            pair_decode3(w,a,b,ab,bc,be);
        } else {
            ab.center={ex(a.center[0]),ex(a.center[1]),ex(a.center[2])};ab.extent=a.extent;
            bc=b.center;be=b.extent;
        }
        if(!pair_bv_sat(w.pair_query,mode,ab.center,ab.extent,bc,be,w.full_box_sat)) return;
        const std::array<CollisionMeshRef,2> bchild=b.children;
        bool tail=false;
        for(unsigned row=0;row<2;++row) {
            const auto ac=a.children[row];
            if(ac.primitive) pair_cache_transform(w,mode,row==0?0:4,ac.index);
            for(unsigned col=0;col<2;++col) {
                const auto bc_ref=bchild[col];
                if(ac.primitive) {
                    if(bc_ref.primitive) pair_cached_leaf(w,bc_ref.index,false);
                    else pair_one_sided(w,mode,bc_ref,false);
                } else if(bc_ref.primitive) {
                    const unsigned site=row==0?(col==0?1:2):(col==0?3:5);
                    pair_cache_transform(w,mode,site,bc_ref.index);
                    pair_one_sided(w,mode,ac,true);
                } else if(row==1 && col==1) {
                    ar=ac;br=bc_ref;tail=true;
                } else pair_visit_noleaf(w,mode,ac,bc_ref);
                if(!(row==1 && col==1) && pair_stop(w)) return;
            }
        }
        if(!tail) return;
    }
}

bool pair_candidates(CollisionGeometry& a,CollisionGeometry& b) {
    auto& w=*a.mesh->workspace;
    auto& q=w.pair_query;
    // c5750 initializes the cache once, then installs the descriptors on every call.
    if(!w.pair_cache_initialized) {
        w.pair_cached_a=0;w.pair_cached_b=1;w.pair_cache_initialized=true;
    }
    w.pair_cached_model_a=a.mesh->mesh;w.pair_cached_model_b=b.mesh->mesh;
    const auto* ma=a.mesh->mesh;const auto* mb=b.mesh->mesh;
    if(!ma || !mb) return false;
    const unsigned mode=unsigned(ma->quantized)|(unsigned(ma->no_leaf)<<1);
    const unsigned other=unsigned(mb->quantized)|(unsigned(mb->no_leaf)<<1);
    if(mode!=other) return false; // No reset: source stale flags/list remain, but query is invalid.
    q.model=ma;q.model_b=mb;q.candidates=&w.mesh_pairs;
    pair_setup(w,a,b);
    if((q.flags&3u)==3u) {
        pair_direct_leaf(w,w.pair_cached_a,w.pair_cached_b);
        if(q.flags&4u) return true;
    }
    if(mode&1u) for(unsigned k=0;k<3;++k) {
        q.lanes[0xb8/4+k]=ma->center_scale[k];q.lanes[0xc4/4+k]=ma->extent_scale[k];
        q.lanes[0xd0/4+k]=mb->center_scale[k];q.lanes[0xdc/4+k]=mb->extent_scale[k];
    }
    if(mode==2 && (ma->root.null || mb->root.null)) return true;
    if(ma->nodes.empty() || mb->nodes.empty() || ma->root.primitive || mb->root.primitive)
        throw std::domain_error("pair77 original hierarchy root unavailable");
    if(mode==0) pair_visit0(w,ma->root,mb->root);
    else if(mode==1) {
        const auto ab=pair_decode1(w,pair_node(*ma,ma->root),true,true);
        const auto bb=pair_decode1(w,pair_node(*mb,mb->root),false,true);
        pair_visit1(w,ma->root,mb->root,ab,bb);
    } else pair_visit_noleaf(w,mode,ma->root,mb->root);
    if(q.flags&4u) {
        w.pair_cached_a=w.mesh_pairs.data[0];w.pair_cached_b=w.mesh_pairs.data[1];
    }
    return true;
}

E pair_dot_zyx(const FloatVector& a,const FloatVector& b) {
    return (ex(a[2])*ex(b[2])+ex(a[1])*ex(b[1]))+ex(a[0])*ex(b[0]);
}
E pair_dot_zxy(const FloatVector& a,const FloatVector& b) {
    return (ex(a[2])*ex(b[2])+ex(a[0])*ex(b[0]))+ex(a[1])*ex(b[1]);
}
E pair_difference_dot_zxy(const FloatVector& a,const FloatVector& b,const FloatVector& n) {
    return ((ex(a[2])-ex(b[2]))*ex(n[2])+(ex(a[0])-ex(b[0]))*ex(n[0]))+
           (ex(a[1])-ex(b[1]))*ex(n[1]);
}
E pair_dot_yzx(const FloatVector& a,const FloatVector& b) {
    return (ex(a[1])*ex(b[1])+ex(a[2])*ex(b[2]))+ex(a[0])*ex(b[0]);
}
E pair_difference_dot(const FloatVector& a,const FloatVector& b,const FloatVector& n) {
    return ((ex(a[2])-ex(b[2]))*ex(n[2])+(ex(a[1])-ex(b[1]))*ex(n[1]))+
           (ex(a[0])-ex(b[0]))*ex(n[0]);
}
FloatVector pair_difference(const FloatVector& a,const FloatVector& b) {
    return {f32(ex(a[0])-ex(b[0])),f32(ex(a[1])-ex(b[1])),f32(ex(a[2])-ex(b[2]))};
}
FloatVector pair_negative(FloatVector a) {
    for(auto& x:a) x=f32(ex(x)*E(-1.0));
    return a;
}
FloatVector pair_cross(const FloatVector& a,const FloatVector& b) {
    return {f32(ex(a[1])*ex(b[2])-ex(b[1])*ex(a[2])),
            f32(ex(b[0])*ex(a[2])-ex(b[2])*ex(a[0])),
            f32(ex(b[1])*ex(a[0])-ex(b[0])*ex(a[1]))};
}
FloatVector pair_normal(const CollisionGeometry& geometry,std::uint32_t id,const Triangle& t) {
    const auto& mesh=*geometry.mesh->mesh;
    if(!mesh.triangle_normals.empty()) {
        const auto& n=mesh.triangle_normals[id]; FloatVector result;
        for(int r=0;r<3;++r) {
            E value=E(0.0);
            for(int k=0;k<3;++k) value+=ex((*geometry.basis)[3*r+k])*ex(n[k]);
            result[r]=f32(value);
        }
        return result;
    }
    const auto e1=pair_difference(t[1],t[0]);
    const float e2x=f32(ex(t[2][0])-ex(t[0][0]));
    const float e2y=f32(ex(t[2][1])-ex(t[0][1]));
    const E e2z=ex(t[2][2])-ex(t[0][2]);
    const float e2z_stored=f32(e2z);
    FloatVector n{f32(ex(e1[1])*e2z-ex(e2y)*ex(e1[2])),
                  f32(ex(e2x)*ex(e1[2])-ex(e2z_stored)*ex(e1[0])),
                  f32(ex(e2y)*ex(e1[0])-ex(e2x)*ex(e1[1]))};
    helper_cb200(n); return n;
}
FloatVector pair_previous_point(const PairMatrix& inverse,const PairMatrix& previous,
                                const FloatVector& point) {
    const auto local=pair_matrix_vector(inverse,{point[0],point[1],point[2],1.0f});
    const auto old=pair_matrix_vector(previous,local);
    return {old[0],old[1],old[2]};
}
FloatVector pair_relative_motion(const FloatVector& point,const PairMatrix& inverse,
                                 const PairMatrix& previous,const FloatVector& opposite_delta) {
    const auto old=pair_previous_point(inverse,previous,point); FloatVector result;
    for(int k=0;k<3;++k) result[k]=f32((ex(point[k])-ex(old[k]))-ex(opposite_delta[k]));
    return result;
}
PairPolygon pair_clipped_triangle(const Triangle& reference,const Triangle& candidate,
                                  const FloatVector& normal) {
    PairPolygon polygon{}; polygon.count=3; // Unconsumed tail lanes never read source scratch.
    for(int i=0;i<3;++i) polygon.vertices[i]=candidate[i];
    constexpr int starts[3]={0,2,1}, ends[3]={1,0,2};
    std::array<FloatVector,3> planes;
    std::array<float,3> constants;
    for(int i=0;i<3;++i) {
        const auto& a=reference[starts[i]]; const auto& b=reference[ends[i]];
        auto q=pair_cross(pair_difference(b,a),normal); helper_cb200(q); q=pair_negative(q);
        // c5750 stores midpoint.x and sum.z, but leaves midpoint.y live.
        const float mx=f32((ex(a[0])+ex(b[0]))*E(0.5));
        const E my=(ex(a[1])+ex(b[1]))*E(0.5);
        const float sz=f32(ex(a[2])+ex(b[2]));
        const float constant=f32((ex(sz)*E(0.5)*ex(q[2])+my*ex(q[1]))+ex(mx)*ex(q[0]));
        planes[i]=q; constants[i]=constant;
    }
    for(int i=0;i<3;++i) polygon=pair_clip(polygon,planes[i],constants[i]);
    return polygon;
}
struct PairMotionPolygon {
    PairPolygon polygon;
    // The original allocates 16*count bytes, including count=0; RAII releases on every exit.
    std::unique_ptr<std::array<float,4>[]> motion;
};
void pair_narrow(CollisionGeometry& a,CollisionGeometry& b,std::uint32_t id_a,std::uint32_t id_b,
                 const PairMatrix& inv_a,const PairMatrix& inv_b,std::uint32_t capacity,
                 CollisionContact* output,int& count,float& carried_bound) {
    const Triangle ta=world_triangle(a,id_a),tb=world_triangle(b,id_b);
    const auto intersection=pair_intersection(ta,tb);
    if(!intersection.hit) return;
    const FloatVector na=pair_normal(a,id_a,ta),nb=pair_normal(b,id_b,tb);
    auto emit=[&](const FloatVector& p,const FloatVector& n,float depth) {
        pair_emit(a,b,capacity,output,count,p,n,depth);
    };
    if(intersection.coplanar) {
        if(!(std::fabs(pair_dot_zyx(na,nb))>E(0.999))) return;
        FloatVector centroid;
        for(int k=0;k<3;++k) {
            E sum=ex(ta[2][k])+ex(ta[1][k]);
            sum+=ex(tb[1][k]); sum+=ex(tb[2][k]); sum+=ex(tb[0][k]); sum+=ex(ta[0][k]);
            centroid[k]=f32(sum*E(1.0/6.0));
        }
        const E live_depth=pair_difference_dot(ta[1],tb[1],nb);
        float depth=f32(live_depth);
        if(live_depth<E(0.0)) depth=f32(ex(depth)*E(-1.0));
        emit(centroid,nb,depth); return;
    }
    FloatVector midpoint;
    for(int k=0;k<3;++k) midpoint[k]=f32((ex(intersection.low[k])+ex(intersection.high[k]))*E(0.5));
    const auto& previous_a=a.mesh->mesh->previous_matrix;
    const auto& previous_b=b.mesh->mesh->previous_matrix;
    const FloatVector da=pair_difference(midpoint,pair_previous_point(inv_a,previous_a,midpoint));
    const FloatVector db=pair_difference(midpoint,pair_previous_point(inv_b,previous_b,midpoint));
    const FloatVector displacement=pair_difference(da,db);
    Triangle motion_a,motion_b; float sa=0,sb=0;
    for(int i=0;i<3;++i) {
        motion_a[i]=pair_relative_motion(ta[i],inv_a,previous_a,db);
        sa=f32(std::fabs(pair_dot_yzx(nb,motion_a[i]))+ex(sa));
    }
    for(int i=0;i<3;++i) {
        motion_b[i]=pair_relative_motion(tb[i],inv_b,previous_b,da);
        sb=f32(std::fabs(pair_dot_yzx(na,motion_b[i]))+ex(sb));
    }
    bool initial_reference_a;
    if(ex(sa)>E(1e-8)||ex(sb)>E(1e-8)) initial_reference_a=sb>sa;
    else initial_reference_a=x87_sqrt(pair_dot_zyx(da,da))<x87_sqrt(pair_dot_zyx(db,db));
    auto vertices=[&](bool reference_a) {
        const auto& reference=reference_a?ta:tb; const auto& candidate=reference_a?tb:ta;
        const auto& motion=reference_a?motion_b:motion_a; const auto& normal=reference_a?na:nb;
        bool handled=false;
        for(int i=0;i<3;++i) {
            float depth;
            if(pair_vertex_depth(midpoint,normal,candidate[i],motion[i],reference,depth)) {
                emit(candidate[i],normal,depth); handled=true;
            }
        }
        return handled;
    };
    if(vertices(initial_reference_a)||vertices(!initial_reference_a)) return;
    std::array<PairMotionPolygon,2> clips;
    float& last_bound=carried_bound;
    for(int pass=0;pass<2;++pass) {
        const bool reference_a=pass==0?!initial_reference_a:initial_reference_a;
        const auto& reference=reference_a?ta:tb; const auto& candidate=reference_a?tb:ta;
        const auto& normal=reference_a?na:nb;
        auto& clip=clips[pass]; clip.polygon=pair_clipped_triangle(reference,candidate,normal);
        clip.motion=std::make_unique_for_overwrite<std::array<float,4>[]>(clip.polygon.count);
        bool handled=false;
        for(int i=0;i<clip.polygon.count;++i) {
            const auto& p=clip.polygon.vertices[i];
            const auto m=pair_relative_motion(p,reference_a?inv_b:inv_a,
                                             reference_a?previous_b:previous_a,reference_a?da:db);
            clip.motion[i]={m[0],m[1],m[2],1.0f};
            const float z=f32(pair_difference_dot(midpoint,p,normal));
            const float h=f32(std::fabs(pair_dot_zxy(m,normal))); last_bound=h;
            if(z>=0) {
                float depth=z;
                if(z==0) { depth=h; if(h>1e-8f) depth=1e-8f; }
                if(ex(h)<E(0.00025)&&ex(depth)<E(0.001)) depth=h;
                if(depth<=h) { emit(p,normal,depth); handled=true; }
            }
        }
        if(handled) return;
    }
    // Fallback restores the second vertex pass/first clip orientation.
    const bool reference_a=!initial_reference_a;
    const auto& reference=reference_a?ta:tb; const auto& candidate=reference_a?tb:ta;
    const auto& candidate_motion=reference_a?motion_b:motion_a;
    const auto& reference_normal=reference_a?na:nb;
    FloatVector active_normal=reference_normal;
    const E length=x87_sqrt(pair_dot_zyx(displacement,displacement));
    if(std::fabs(pair_dot_zyx(na,nb))<E(0.01)) {
        if(length<E(1e-8)) {
            const E live_depth=std::fabs(pair_dot_zyx(displacement,reference_normal));
            if(live_depth>E(1e-12)) { helper_cb200(active_normal); emit(midpoint,active_normal,f32(live_depth)); }
            return;
        }
        auto axis=pair_cross(na,nb); helper_cb200(axis); active_normal=axis;
        float best=std::numeric_limits<float>::max(); E bound=ex(last_bound);
        FloatVector point; bool written=false;
        for(int i=0;i<3;++i) for(int j=0;j<3;++j) {
            const E d=pair_difference_dot(reference[j],candidate[i],axis);
            if(std::fabs(d)<std::fabs(ex(best))) {
                best=f32(d); point=candidate[i]; written=true;
                bound=std::fabs(pair_dot_zyx(candidate_motion[i],axis));
            }
        }
        const float stored_bound=f32(bound); last_bound=stored_bound;
        if(best<0) { axis=pair_negative(axis); best=f32(ex(best)*E(-1.0)); active_normal=axis; }
        if(best>0&&best<=stored_bound) {
            if(!written) throw std::domain_error("77 cross-axis consumes unwritten saved vertex");
            emit(point,axis,best); return;
        }
    }
    FloatVector direction=reference_a?displacement:pair_negative(displacement);
    helper_cb200(direction);
    float best=std::numeric_limits<float>::max(),bound=last_bound;
    FloatVector point; bool written=false;
    for(int i=0;i<3;++i) for(int j=0;j<3;++j) {
        const bool accepts=pair_line(candidate[i],direction,reference);
        const E dx=ex(reference[j][0])-ex(candidate[i][0]);
        const E dy=ex(reference[j][1])-ex(candidate[i][1]);
        const E dz=ex(reference[j][2])-ex(candidate[i][2]);
        const float d=f32((dx*ex(direction[0])+dz*ex(direction[2]))+dy*ex(direction[1]));
        if(accepts&&std::fabs(d)<std::fabs(best)) {
            best=d; point=candidate[i]; written=true;
            bound=f32(std::fabs(pair_dot_zyx(candidate_motion[i],direction))); last_bound=bound;
        }
    }
    if(best>0&&best<=bound) {
        if(!written) throw std::domain_error("77 line fallback consumes unwritten saved vertex");
        emit(point,direction,best); return;
    }
    if(std::fabs(pair_dot_zyx(displacement,na))<E(0.01)&&
       std::fabs(pair_dot_zyx(displacement,nb))<E(0.01)) {
        // The source normalizes displacement afresh for this stage.
        auto tangent=reference_a?displacement:pair_negative(displacement); helper_cb200(tangent);
        for(auto& clip:clips) {
            bool handled=false;
            for(int i=0;i<clip.polygon.count;++i) {
                const auto& p=clip.polygon.vertices[i];
                const FloatVector m{clip.motion[i][0],clip.motion[i][1],clip.motion[i][2]};
                const E live_z=pair_difference_dot(midpoint,p,tangent);
                const float z=f32(live_z);
                if(live_z>=E(0.0)) {
                    const float h=f32(std::fabs(pair_dot_zxy(m,tangent))); last_bound=h;
                    float depth=z; if(ex(h)<E(0.00025)&&live_z<E(0.001)) depth=h;
                    if(depth<=h) { emit(p,tangent,depth); handled=true; }
                }
            }
            if(handled) return;
        }
    }
    if(length<E(1e-5)) {
        for(int pass=0;pass<2;++pass) {
            const auto& triangle=pass==0?candidate:reference;
            const auto normal=pass==0?active_normal:(reference_a?nb:na);
            bool handled=false;
            for(const auto& p:triangle) {
                const E live_depth=pair_difference_dot_zxy(midpoint,p,normal);
                float depth=f32(live_depth);
                if(live_depth==E(0.0)) depth=5e-6f;
                if(depth>0&&ex(depth)<=E(0.00025)) { emit(p,normal,depth); handled=true; }
            }
            if(handled) return;
        }
    }
    float nearest=std::numeric_limits<float>::max(),saved_depth=0;
    FloatVector saved_normal;
    for(int i=0;i<count;++i) {
        const E dx=ex(output[i].point[0])-ex(midpoint[0]);
        const E dy=ex(output[i].point[1])-ex(midpoint[1]);
        const E dz=ex(output[i].point[2])-ex(midpoint[2]);
        const E distance=(dz*dz+dy*dy)+dx*dx;
        if(distance<ex(nearest)) { nearest=f32(distance); saved_depth=output[i].depth; saved_normal=pair_negative(output[i].normal); }
    }
    if(saved_depth>0) emit(midpoint,saved_normal,saved_depth);
    else {
        const auto& normal=-pair_dot_zyx(displacement,nb)<-pair_dot_zyx(displacement,na)?na:nb;
        emit(midpoint,normal,5e-6f);
    }
}

} // namespace

int kernel_100c5750(CollisionGeometry& a,CollisionGeometry& b,std::int32_t flags_capacity,
                    CollisionContact* output) {
    const bool valid=pair_candidates(a,b);
    auto& workspace=*a.mesh->workspace;
    if(!valid || !(workspace.pair_query.flags&4u)) return 0;
    const std::uint32_t pairs=workspace.mesh_pairs.count>>1;
    if(static_cast<std::int32_t>(pairs)<=0) return 0;
    const auto inverse_a=pair_inverse(pair_current_matrix(a));
    const auto inverse_b=pair_inverse(pair_current_matrix(b));
    const std::uint32_t capacity=static_cast<std::uint32_t>(flags_capacity)&0xffffu;
    int count=0;
    float carried_bound=0.00025f;
    for(std::uint32_t i=0;i<pairs;++i) {
        if(static_cast<std::uint32_t>(count)<capacity)
            pair_narrow(a,b,workspace.mesh_pairs.data[2*i],workspace.mesh_pairs.data[2*i+1],
                        inverse_a,inverse_b,capacity,output,count,carried_bound);
    }
    return count;
}
} // namespace supercan::collision_mesh_detail
