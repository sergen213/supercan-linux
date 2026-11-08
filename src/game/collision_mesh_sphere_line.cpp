#include "game/collision_mesh.hpp"
#include "game/collision_numeric.hpp"

#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace supercan::collision_mesh_detail {
namespace {
std::uint32_t word(float x) { return std::bit_cast<std::uint32_t>(x); }
float real(std::uint32_t x) { return std::bit_cast<float>(x); }
bool unordered(E a, E b) { return std::isunordered(a,b); }
bool lt_u(E a, E b) { return a<b || unordered(a,b); }
bool ge_u(E a, E b) { return !(a<b); }
bool gt_u(E a, E b) { return !(a<=b); }
bool le_u(E a, E b) { return !(a>b); }
float& lane(CollisionMeshQueryState& q, unsigned offset) { return q.lanes[offset/4]; }
FloatVector vector_at(const CollisionMeshQueryState& q, unsigned offset) {
    return {q.lanes[offset/4],q.lanes[offset/4+1],q.lanes[offset/4+2]};
}
void vector_at(CollisionMeshQueryState& q, unsigned offset, const FloatVector& v) {
    for(unsigned j=0;j<3;++j) lane(q,offset+4*j)=v[j];
}
FloatVector subtract(const FloatVector& a,const FloatVector& b) {
    return {f32(ex(a[0])-ex(b[0])),f32(ex(a[1])-ex(b[1])),f32(ex(a[2])-ex(b[2]))};
}
E dot(const FloatVector& a,const FloatVector& b) {
    return (ex(a[2])*ex(b[2])+ex(a[1])*ex(b[1]))+ex(a[0])*ex(b[0]);
}
FloatVector cross(const FloatVector& a,const FloatVector& b) {
    return {f32(ex(a[1])*ex(b[2])-ex(a[2])*ex(b[1])),
            f32(ex(a[2])*ex(b[0])-ex(a[0])*ex(b[2])),
            f32(ex(a[0])*ex(b[1])-ex(a[1])*ex(b[0]))};
}
const CollisionMeshNode& node_at(const IndexedCollisionMesh& m,CollisionMeshRef r) {
    if(r.null || r.primitive || r.index>=m.nodes.size())
        throw std::domain_error("collision tree reads an unavailable node");
    return m.nodes[r.index];
}
// bb1e0's copied/transposed matrix, followed by e3ca0's rigid inverse. These
// formulas intentionally remain valid for supplied nonorthogonal bases too.
FloatVector inverse_origin(const FloatVector& p,const FloatVector& origin,const FloatBasis& b,
                           bool sphere_recipe) {
    const float tx=f32(-((ex(origin[0])*ex(b[0])+ex(b[3])*ex(origin[1]))+ex(origin[2])*ex(b[6])));
    const float ty=f32(-((ex(origin[2])*ex(b[7])+ex(b[1])*ex(origin[0]))+ex(origin[1])*ex(b[4])));
    const float tz=f32(-((ex(origin[2])*ex(b[8])+ex(b[2])*ex(origin[0]))+ex(origin[1])*ex(b[5])));
    if(sphere_recipe)
        return {f32(((ex(b[3])*ex(p[1])+ex(b[0])*ex(p[0]))+ex(b[6])*ex(p[2]))+ex(tx)),
                f32(((ex(b[4])*ex(p[1])+ex(b[1])*ex(p[0]))+ex(b[7])*ex(p[2]))+ex(ty)),
                f32(((ex(b[5])*ex(p[1])+ex(b[2])*ex(p[0]))+ex(b[8])*ex(p[2]))+ex(tz))};
    return {f32(((ex(b[6])*ex(p[2])+ex(b[3])*ex(p[1]))+ex(b[0])*ex(p[0]))+ex(tx)),
            f32(((ex(b[7])*ex(p[2])+ex(b[1])*ex(p[0]))+ex(b[4])*ex(p[1]))+ex(ty)),
            f32(((ex(b[8])*ex(p[2])+ex(b[2])*ex(p[0]))+ex(b[5])*ex(p[1]))+ex(tz))};
}
FloatVector inverse_direction(const FloatVector& d,const FloatBasis& b) {
    return {f32((ex(b[6])*ex(d[2])+ex(b[3])*ex(d[1]))+ex(b[0])*ex(d[0])),
            f32((ex(b[7])*ex(d[2])+ex(b[4])*ex(d[1]))+ex(b[1])*ex(d[0])),
            f32((ex(b[8])*ex(d[2])+ex(b[5])*ex(d[1]))+ex(b[2])*ex(d[0]))};
}

// d1e80: vertex <= tests precede the seven-region strict-distance terminal.
bool sphere_triangle(CollisionMeshQueryState& q,const std::array<FloatVector,3>& v) {
    ++q.triangle_tests;
    const auto center=vector_at(q,0x34); const E radius2=ex(lane(q,0x40));
    auto d2=subtract(v[2],center); if(dot(d2,d2)<=radius2) return true;
    auto d1=subtract(v[1],center); if(dot(d1,d1)<=radius2) return true;
    auto d0=subtract(v[0],center); const E initial=dot(d0,d0); const float f=f32(initial);
    if(initial<=radius2) return true;
    auto e0=subtract(v[1],v[0]), e1=subtract(v[2],v[0]);
    const float a=f32(dot(e0,e0)),b=f32(dot(e1,e0)),c=f32(dot(e1,e1));
    const float d=f32(dot(e0,d0)),e=f32(dot(e1,d0));
    const float det=f32(std::fabs(ex(c)*ex(a)-ex(b)*ex(b)));
    float s=f32(ex(e)*ex(b)-ex(d)*ex(c)); const E t=ex(d)*ex(b)-ex(e)*ex(a);
    E distance;
    const auto v1=[&]{return ((ex(d)+ex(d))+ex(a))+ex(f);};
    const auto v2=[&]{return ((ex(e)+ex(e))+ex(c))+ex(f);};
    const auto edge0=[&]{return ((-E(1)/ex(a))*ex(d))*ex(d)+ex(f);};
    const auto edge1=[&]{return ((-E(1)/ex(c))*ex(e))*ex(e)+ex(f);};
    const auto quadratic=[&](E sx,E tx) {
        E qt=(((ex(c)*tx+sx*ex(b))+(ex(e)+ex(e)))*tx);
        E qs=(((tx*ex(b)+sx*ex(a))+(ex(d)+ex(d)))*sx);
        return (qt+qs)+ex(f);
    };
    if(!gt_u(ex(s)+t,ex(det))) {
        if(ge_u(ex(s),0)) {
            if(ge_u(t,0)) {
                if(det==0) distance=ex(std::numeric_limits<float>::max());
                else {const E inv=E(1)/ex(det);s=f32(ex(s)*inv);distance=quadratic(ex(s),t*inv);}
            } else if(lt_u(ex(d),0)) distance=lt_u(-ex(d),ex(a))?edge0():v1();
            else distance=ex(f);
        } else if(ge_u(t,0)||ge_u(ex(d),0)) {
            distance=lt_u(ex(e),0)?(lt_u(-ex(e),ex(c))?edge1():v2()):ex(f);
        } else distance=lt_u(-ex(d),ex(a))?edge0():v1();
    } else if(!ge_u(ex(s),0)) {
        const float u=f32(ex(d)+ex(b)); const E vv=ex(e)+ex(c);
        if(le_u(vv,ex(u))) distance=gt_u(vv,0)?(lt_u(ex(e),0)?edge1():ex(f)):v2();
        else {const E w=vv-ex(u),h=(ex(a)-(ex(b)+ex(b)))+ex(c);
              if(lt_u(w,h)){const E r=w/h;distance=quadratic(r,E(1)-r);}else distance=v1();}
    } else if(!ge_u(t,0)) {
        const float u=f32(ex(e)+ex(b)); const E vv=ex(d)+ex(a);
        if(le_u(vv,ex(u))) distance=gt_u(vv,0)?(lt_u(ex(d),0)?edge0():ex(f)):v1();
        else {const E w=vv-ex(u),h=(ex(a)-(ex(b)+ex(b)))+ex(c);
              if(lt_u(w,h)){const E r=w/h;distance=quadratic(E(1)-r,r);}else distance=v2();}
    } else {
        const E w=((ex(e)+ex(c))-ex(b))-ex(d); const float wf=f32(w);
        if(!gt_u(w,0)) distance=v2();
        else {const E h=(ex(a)-(ex(b)+ex(b)))+ex(c);
              if(lt_u(ex(wf),h)){const E r=ex(wf)/h;distance=quadratic(r,E(1)-r);}else distance=v1();}
    }
    return std::fabs(distance)<radius2;
}

bool sphere_overlap(CollisionMeshQueryState& q,const FloatVector& c,const FloatVector& e) {
    ++q.node_tests; E sum=0; const E radius2=ex(lane(q,0x40));
    for(unsigned j=0;j<3;++j) {
        const E d=ex(lane(q,0x34+4*j))-ex(c[j]); const E plus=d+ex(e[j]);
        const float pf=f32(plus);
        if(plus<0) {const E gap=ex(pf);if(j==0)sum=gap*gap;else sum+=gap*gap;}
        else {const E minus=d-ex(e[j]); const E gap=j==0?ex(f32(minus)):minus;
              if(minus>0) {if(j==0)sum=gap*gap;else sum+=gap*gap;}}
        if(sum>radius2) return false;
    }
    return sum<=radius2;
}
bool sphere_contains(CollisionMeshQueryState& q,const FloatVector& c,const FloatVector& e) {
    const auto inside=[&](E x,float y,float z) {
        const E dz=ex(lane(q,0x3c))-ex(z),dy=ex(lane(q,0x38))-ex(y),dx=ex(lane(q,0x34))-x;
        return lt_u((dx*dx+dy*dy)+dz*dz,ex(lane(q,0x40)));
    };
    const E px=ex(c[0])+ex(e[0]);const float pxf=f32(px);
    const float py=f32(ex(e[1])+ex(c[1])),pz=f32(ex(e[2])+ex(c[2]));
    if(!inside(px,py,pz))return false;
    const E mx=ex(c[0])-ex(e[0]);const float mxf=f32(mx);
    if(!inside(mx,py,pz))return false;
    const float my=f32(ex(c[1])-ex(e[1]));
    if(!inside(ex(pxf),my,pz)||!inside(ex(mxf),my,pz))return false;
    const float mz=f32(ex(c[2])-ex(e[2]));
    return inside(ex(pxf),py,mz)&&inside(ex(mxf),py,mz)&&
           inside(ex(pxf),my,mz)&&inside(ex(mxf),my,mz);
}
void sphere_bounds(const IndexedCollisionMesh& m,const CollisionMeshNode& n,FloatVector& c,FloatVector& e) {
    c=n.center;e=n.extent;
    if(m.quantized) {
        for(unsigned j=0;j<3;++j)c[j]=f32(E(n.quantized_center[j])*ex(m.center_scale[j]));
        for(unsigned j=0;j<3;++j)e[j]=f32(E(n.quantized_extent[j])*ex(m.extent_scale[j]));
    }
}
void sphere_emit(CollisionMeshQueryState& q,std::uint32_t id) {
    if(!q.candidates) throw std::domain_error("sphere terminal reads a null candidate buffer");
    candidate_append(*q.candidates,id);
}
void sphere_bulk(CollisionMeshQueryState& q,const IndexedCollisionMesh& m,CollisionMeshRef ref) {
    if(ref.primitive) {sphere_emit(q,ref.index);return;}
    const auto& n=node_at(m,ref);
    if(!m.no_leaf && n.leaf) {sphere_emit(q,n.triangle);return;}
    sphere_bulk(q,m,n.children[0]);if((q.flags&5)==5) return;
    sphere_bulk(q,m,n.children[1]);
}
void sphere_walk(CollisionMeshWorkspace& ws,const IndexedCollisionMesh& m,CollisionMeshRef ref) {
    auto& q=ws.sphere_query;
    if(ref.null && !m.quantized && m.no_leaf && !(q.flags&0x10)) return;
    if(ref.primitive) {
        if((q.flags&0x10)||sphere_triangle(q,local_triangle(m,ref.index,ws))) {
            q.flags|=4;sphere_emit(q,ref.index);
        } return;
    }
    const auto& n=node_at(m,ref); FloatVector c,e;sphere_bounds(m,n,c,e);
    if(!sphere_overlap(q,c,e)) return;
    if(sphere_contains(q,c,e)) {q.flags|=4;sphere_bulk(q,m,ref);return;}
    if(!m.no_leaf && n.leaf) {sphere_walk(ws,m,{n.triangle,true});return;}
    sphere_walk(ws,m,n.children[0]);if((q.flags&5)==5) return;
    sphere_walk(ws,m,n.children[1]);
}
void sphere_query(CollisionMeshWorkspace& ws,const IndexedCollisionMesh& m,CollisionSphereCache& cache,
                  const FloatVector& c,float radius,const FloatVector& position,const FloatBasis& basis) {
    auto& q=ws.sphere_query;q.model=&m;q.node_tests=q.triangle_tests=0;q.flags&=~0xcU;
    vector_at(q,0x34,inverse_origin(c,position,basis,true));lane(q,0x40)=f32(ex(radius)*ex(radius));
    q.candidates=&cache.candidates;
    if(m.singleton && !(q.flags&0x10)) {
        cache.candidates.count=0;
        if(sphere_triangle(q,local_triangle(m,0,ws))) {q.flags|=4;sphere_emit(q,0);}return;
    }
    if(!(q.flags&2)) cache.candidates.count=0;
    else if(q.flags&1) {
        if(cache.candidates.count) {
            if(cache.candidates.data.empty())
                throw std::domain_error("sphere cache reads an unavailable first ID");
            auto id=cache.candidates.data[0];cache.candidates.count=0;
            if(sphere_triangle(q,local_triangle(m,id,ws))) {q.flags|=0xc;sphere_emit(q,id);return;}
        }
    } else {
        const E slack=x87_sqrt(ex(cache.radius_squared))-ex(radius);
        auto center=vector_at(q,0x34);
        const E dx=ex(cache.center[0])-ex(center[0]),dy=ex(cache.center[1])-ex(center[1]),dz=ex(cache.center[2])-ex(center[2]);
        if(cache.model==&m && (dx*dx+dy*dy)+dz*dz<slack*slack) {
            if(cache.candidates.count) q.flags|=0xc;
            return;
        }
        cache.model=&m;cache.candidates.count=0;
        lane(q,0x40)=f32(ex(cache.inflation)*ex(lane(q,0x40)));
        cache.center=center;cache.radius_squared=lane(q,0x40);
    }
    if(m.quantized) {vector_at(q,0x14,m.center_scale);vector_at(q,0x20,m.extent_scale);}
    sphere_walk(ws,m,m.root);
}

// bb250 uses different dot orders, unrounded D, and rounded barycentric outputs
// from d1e80. Do not fold the two routines into a generic closest-point helper.
bool sphere_contact(const FloatVector& center,float radius,const FloatVector& v0,
                    const FloatVector& e1,const FloatVector& e2,float& depth,float& s,float& t) {
    auto normal=cross(e1,e2);helper_cb200(normal);
    const float h=f32(dot(normal,center)-((ex(normal[0])*ex(v0[0])+ex(normal[2])*ex(v0[2]))+ex(normal[1])*ex(v0[1])));
    if(h<0 || h>radius) return false;
    const E dx=ex(v0[0])-ex(center[0]),dy=ex(v0[1])-ex(center[1]),dz=ex(v0[2])-ex(center[2]);
    const float a=f32((ex(e1[1])*ex(e1[1])+ex(e1[2])*ex(e1[2]))+ex(e1[0])*ex(e1[0]));
    const float b=f32((ex(e1[0])*ex(e2[0])+ex(e1[2])*ex(e2[2]))+ex(e1[1])*ex(e2[1]));
    const float c=f32((ex(e2[1])*ex(e2[1])+ex(e2[2])*ex(e2[2]))+ex(e2[0])*ex(e2[0]));
    const float d=f32((dz*ex(e1[2])+dx*ex(e1[0]))+dy*ex(e1[1]));
    const float e=f32((dx*ex(e2[0])+dz*ex(e2[2]))+dy*ex(e2[1]));
    const E f=(dz*dz+dy*dy)+dx*dx;
    const float det=f32(std::fabs(ex(c)*ex(a)-ex(b)*ex(b)));
    s=f32(ex(e)*ex(b)-ex(d)*ex(c));const E initial_t=ex(d)*ex(b)-ex(e)*ex(a);t=f32(initial_t);
    E distance=f;
    const auto v1=[&]{s=1;t=0;return (ex(d)+ex(d)+f)+ex(a);};
    const auto v2=[&]{s=0;t=1;return (ex(e)+ex(e)+f)+ex(c);};
    const auto edge0=[&] {
        t=0;
        if(!lt_u(ex(d),0)) {s=0;return f;}
        if(!lt_u(-ex(d),ex(a))) return v1();
        const E sx=-(ex(d)/ex(a));
        s=f32(sx);
        return sx*ex(d)+f;
    };
    const auto edge1=[&] {
        s=0;
        if(!lt_u(ex(e),0)) {t=0;return f;}
        if(!lt_u(-ex(e),ex(c))) return v2();
        const E tx=-(ex(e)/ex(c));
        t=f32(tx);
        return tx*ex(e)+f;
    };
    const auto quadratic_s=[&](E tx) {
        // bb776/7a3: s products reload s32; t remains an x87 register.
        const E qs=(((ex(b)*tx+ex(a)*ex(s))+(ex(d)+ex(d)))*ex(s));
        const E qt=(((ex(c)*tx+ex(b)*ex(s))+(ex(e)+ex(e)))*tx);
        return (qt+qs)+f;
    };
    const auto quadratic_t=[&](E sx) {
        // bb663..7a3: t products reload t32; s remains an x87 register.
        const E qt=(((ex(b)*sx+ex(c)*ex(t))+(ex(e)+ex(e)))*ex(t));
        const E qs=(((ex(a)*sx+ex(b)*ex(t))+(ex(d)+ex(d)))*sx);
        return (qs+qt)+f;
    };
    if(!gt_u(ex(s)+initial_t,ex(det))) {
        if(ge_u(ex(s),0)) {
            if(ge_u(initial_t,0)) {
                if(det==0) {s=t=0;distance=ex(std::numeric_limits<float>::max());}
                else {const E inv=E(1)/ex(det);s=f32(inv*ex(s));const E tx=inv*ex(t);t=f32(tx);distance=quadratic_s(tx);}
            } else distance=edge0();
        } else if(ge_u(initial_t,0)||ge_u(ex(d),0)) distance=edge1();
        else {t=0;if(!lt_u(-ex(d),ex(a)))distance=v1();
              else {const E sx=-(ex(d)/ex(a));s=f32(sx);distance=sx*ex(d)+f;}}
    } else if(!ge_u(ex(s),0)) {
        const float tmp1=f32(ex(d)+ex(b));const E tmp0=ex(e)+ex(c);
        if(le_u(tmp0,ex(tmp1))) {if(!gt_u(tmp0,0))distance=v2();else distance=edge1();}
        else {const E n=tmp0-ex(tmp1),l=(ex(a)-(ex(b)+ex(b)))+ex(c);
              if(!lt_u(n,l))distance=v1();else {const E sx=n/l;s=f32(sx);const E tx=1-sx;t=f32(tx);distance=quadratic_s(tx);}}
    } else if(!ge_u(initial_t,0)) {
        const float tmp1=f32(ex(e)+ex(b));const E tmp0=ex(d)+ex(a);
        if(le_u(tmp0,ex(tmp1))) {if(!gt_u(tmp0,0))distance=v1();else distance=edge0();}
        else {const E n=tmp0-ex(tmp1),l=(ex(a)-(ex(b)+ex(b)))+ex(c);
              if(!lt_u(n,l))distance=v2();else {const E tx=n/l;t=f32(tx);const E sx=1-tx;s=f32(sx);distance=quadratic_t(sx);}}
    } else {
        const E n=((ex(e)+ex(c))-ex(b))-ex(d);const float nf=f32(n);
        if(!gt_u(n,0))distance=v2();
        else {const E l=(ex(a)-(ex(b)+ex(b)))+ex(c);
              if(!lt_u(ex(nf),l))distance=v1();else {const E sx=ex(nf)/l;s=f32(sx);const E tx=1-sx;t=f32(tx);distance=quadratic_s(tx);}}
    }
    const E result=x87_sqrt(std::fabs(distance));depth=f32(result);
    if(!(result<=ex(radius))) return false;
    depth=f32(ex(radius)-ex(h));return true;
}

bool line_triangle(CollisionMeshQueryState& q, bool culling,const std::array<FloatVector,3>& v) {
    ++q.triangle_tests;
    const auto direction=vector_at(q,0x1c), origin=vector_at(q,0x10);
    const auto e1=subtract(v[1],v[0]),e2=subtract(v[2],v[0]),p=cross(direction,e2);
    const float det=f32(dot(p,e1));constexpr float eps=std::bit_cast<float>(0x358637bdU);
    if(culling) {if(det<eps)return false;}
    else if(!le_u(ex(det),-ex(eps)) && det<eps) return false;
    auto delta=subtract(origin,v[0]);const E inv=culling?E(1):ex(f32(E(1)/ex(det)));
    const E ux=dot(delta,p)*(culling?E(1):inv);const float u=f32(ux);lane(q,0x54)=u;
    if((word(u)&0x80000000U)||word(u)>(culling?word(det):0x3f800000U))return false;
    const auto cv=cross(delta,e1);
    const E vx=((ex(cv[1])*ex(direction[1])+ex(cv[2])*ex(direction[2]))+ex(cv[0])*ex(direction[0]))*(culling?E(1):inv);
    const float vv=f32(vx);lane(q,0x58)=vv;
    if((word(vv)&0x80000000U)||ex(u)+vx>(culling?ex(det):E(1)))return false;
    const E tx=culling?((ex(e2[1])*ex(cv[1])+ex(e2[2])*ex(cv[2]))+ex(e2[0])*ex(cv[0])):dot(cv,e2)*inv;
    const float tf=f32(tx);lane(q,0x50)=tf;if(word(tf)&0x80000000U)return false;
    if(culling) {const E reciprocal=E(1)/ex(det);lane(q,0x50)=f32(tx*reciprocal);
        lane(q,0x54)=f32(ex(u)*reciprocal);lane(q,0x58)=f32(reciprocal*ex(vv));}
    return true;
}
void line_collect(CollisionMeshWorkspace& ws,std::uint32_t id) {
    auto& q=ws.line_query;q.flags|=4;
    lane(q,0x68)=real(word(lane(q,0x68))+1);lane(q,0x4c)=real(id);
    auto* b=q.candidates;if(!b)return;
    if(ws.line_nearest && (b->count&0xfffffffcU)) {
        if(b->data.size()<4) throw std::domain_error("nearest collector reads an incomplete record");
        if(!(lane(q,0x50)<real(b->data[1])))return;
        b->data[0]=id;b->data[1]=word(lane(q,0x50));b->data[2]=word(lane(q,0x54));b->data[3]=word(lane(q,0x58));return;
    }
    candidate_append(*b,id);candidate_append(*b,word(lane(q,0x50)));
    candidate_append(*b,word(lane(q,0x54)));candidate_append(*b,word(lane(q,0x58)));
}
bool line_bounds(CollisionMeshQueryState& q,const IndexedCollisionMesh& m,const CollisionMeshNode& n,bool bounded) {
    ++q.node_tests; E cx=ex(n.center[0]);FloatVector c=n.center,e=n.extent;
    if(m.quantized) {
        cx=E(n.quantized_center[0])*ex(lane(q,0x6c));
        for(unsigned j=1;j<3;++j)c[j]=f32(E(n.quantized_center[j])*ex(lane(q,0x6c+4*j)));
        for(unsigned j=0;j<3;++j)e[j]=f32(E(n.quantized_extent[j])*ex(lane(q,0x78+4*j)));
    }
    const auto p=vector_at(q,bounded?0x40:0x10),a=vector_at(q,0x28),d=vector_at(q,bounded?0x34:0x1c);
    E dx=ex(p[0])-cx;const float xf=f32(dx);
    if(!bounded || m.quantized)dx=ex(xf);
    if(bounded) {if(ex(a[0])+ex(e[0])<std::fabs(dx))return false;}
    else if((word(xf)&0x7fffffffU)>word(e[0])&&dx*ex(d[0])>=0)return false;
    E dy=ex(p[1])-ex(c[1]);const float yf=f32(dy);
    if(!bounded)dy=ex(yf);
    if(bounded) {if(ex(e[1])+ex(a[1])<std::fabs(dy))return false;}
    else if((word(yf)&0x7fffffffU)>word(e[1])&&dy*ex(d[1])>=0)return false;
    E dz=ex(p[2])-ex(c[2]);
    if(bounded) {if(ex(a[2])+ex(e[2])<std::fabs(dz))return false;}
    else {
        const float zf=f32(dz);dz=ex(zf);
        if((word(zf)&0x7fffffffU)>word(e[2])&&dz*ex(d[2])>=0)return false;
    }
    dx=ex(xf);dy=ex(yf);
    const E yz=std::fabs(dz*ex(d[1])-dy*ex(d[2]));
    // Product orders differ among the packed/full/explicit instruction schedules.
    const bool float_full=bounded&&!m.quantized&&!m.no_leaf;
    const E ryz=float_full?(ex(a[2])*ex(e[1])+ex(e[2])*ex(a[1])):
                (!bounded&&!m.quantized?(ex(e[1])*ex(a[2])+ex(a[1])*ex(e[2])):
                 (bounded&&m.quantized&&m.no_leaf?(ex(e[1])*ex(a[2])+ex(e[2])*ex(a[1])):
                  ex(e[2])*ex(a[1])+ex(e[1])*ex(a[2])));
    if(ryz<yz)return false;
    const E xz=std::fabs(dx*ex(d[2])-dz*ex(d[0]));
    const E rxz=float_full?(ex(a[0])*ex(e[2])+ex(a[2])*ex(e[0])):
                (bounded&&m.quantized&&m.no_leaf?(ex(e[2])*ex(a[0])+ex(e[0])*ex(a[2])):
                 ex(e[0])*ex(a[2])+ex(e[2])*ex(a[0]));
    if(rxz<xz)return false;
    const E xy=std::fabs(dy*ex(d[0])-dx*ex(d[1]));
    const E rxy=float_full?(ex(a[0])*ex(e[1])+ex(e[0])*ex(a[1])):
                (!bounded&&m.quantized?(ex(e[0])*ex(a[1])+ex(e[1])*ex(a[0])):
                 ex(e[1])*ex(a[0])+ex(e[0])*ex(a[1]));
    return !(rxy<xy);
}
void line_walk(CollisionMeshWorkspace& ws,const IndexedCollisionMesh& m,CollisionMeshRef ref,bool bounded) {
    auto& q=ws.line_query;
    if(ref.null && bounded && !m.quantized && m.no_leaf) return;
    if(ref.primitive) {
        if(line_triangle(q,ws.line_culling,local_triangle(m,ref.index,ws)) &&
           (!bounded || word(lane(q,0x50))<word(lane(q,0x84))))line_collect(ws,ref.index);
        return;
    }
    const auto& n=node_at(m,ref);if(!line_bounds(q,m,n,bounded))return;
    if(!m.no_leaf&&n.leaf) {line_walk(ws,m,{n.triangle,true},bounded);return;}
    line_walk(ws,m,n.children[0],bounded);if((q.flags&5)==5)return;
    line_walk(ws,m,n.children[1],bounded);
}
void line_query(CollisionMeshWorkspace& ws,const IndexedCollisionMesh& m,const FloatVector& o,
                const FloatVector& d,const FloatVector& position,const FloatBasis& basis) {
    auto& q=ws.line_query;q.model=&m;q.flags&=~0xcU;q.node_tests=q.triangle_tests=0;lane(q,0x68)=real(0);
    if(q.candidates) q.candidates->count=0;
    vector_at(q,0x10,inverse_origin(o,position,basis,false));vector_at(q,0x1c,inverse_direction(d,basis));
    if(m.singleton && !(q.flags&0x10)) {
        if(line_triangle(q,ws.line_culling,local_triangle(m,0,ws))&&word(lane(q,0x50))<word(lane(q,0x84)))line_collect(ws,0);
        return;
    }
    const bool bounded=word(lane(q,0x84))!=0x7f7fffffU;
    if(bounded) for(unsigned j=0;j<3;++j) {
        const float half=f32(E(.5)*ex(lane(q,0x1c+4*j)));
        const float h=f32(ex(lane(q,0x84))*ex(half));
        lane(q,0x34+4*j)=h;lane(q,0x40+4*j)=f32(ex(h)+ex(lane(q,0x10+4*j)));lane(q,0x28+4*j)=f32(std::fabs(ex(h)));
    } else for(unsigned j=0;j<3;++j)lane(q,0x28+4*j)=f32(std::fabs(ex(lane(q,0x1c+4*j))));
    if(m.quantized) {vector_at(q,0x6c,m.center_scale);vector_at(q,0x78,m.extent_scale);}
    line_walk(ws,m,m.root,bounded);
}

// A callback may mutate the bytes behind a retained pointer. Reallocation is
// different: the original then reads freed memory, an explicit input-state edge.
void retained_buffer(CollisionMeshState& state,CollisionMeshWorkspace& ws,
                     bool cached,const std::uint32_t* data,std::uint32_t required) {
    if(cached) {
        // Outer-array relocation does not relocate the independently owned IDs.
        for(const auto& record:state.sphere_caches)
            if(record.candidates.data.data()==data && record.candidates.data.size()>=required) return;
    } else if(ws.sphere_scratch.candidates.data.data()==data &&
              ws.sphere_scratch.candidates.data.size()>=required) return;
    throw std::domain_error("callback invalidates retained candidate pointer");
}
} // namespace

int kernel_100bb900(CollisionGeometry& a,CollisionGeometry& b,std::int32_t capacity,CollisionContact* out) {
    if(!a.mesh||!a.mesh->mesh||!a.mesh->workspace||!a.position||!a.basis||!b.position)
        throw std::domain_error("sphere mesh query reads unavailable supplied state");
    auto& state=*a.mesh;auto& ws=*state.workspace;const auto& m=*state.mesh;
    validate_collision_mesh(state);
    const auto* position=a.position;const auto* basis=a.basis;const auto* center=b.position;const float radius=b.parameters[0];
    auto& q=ws.sphere_query;CollisionSphereCache* cache=&ws.sphere_scratch;std::size_t cache_index=0;
    const bool cached=state.sphere_cache_enabled;
    if(cached) {
        for(;cache_index<state.sphere_caches.size();++cache_index)if(state.sphere_caches[cache_index].key==&b)break;
        if(cache_index==state.sphere_caches.size()) {
            if(state.sphere_caches.size()==state.sphere_caches.capacity()) {
                std::size_t grown=1;
                while(grown<state.sphere_caches.size()+1)grown*=2;
                state.sphere_caches.reserve(grown);
            }
            state.sphere_caches.emplace_back();state.sphere_caches.back().key=&b;
        }
        cache=&state.sphere_caches[cache_index];q.flags|=2;
    } else q.flags&=~2U;
    sphere_query(ws,m,*cache,*center,radius,*position,*basis);
    if(!(q.flags&4)||!q.candidates)return 0;
    auto* buffer=q.candidates;const auto count=buffer->count;const auto* ids=buffer->data.data();
    if(count && state.bulk)state.bulk(a,b,const_cast<std::uint32_t*>(ids),static_cast<std::int32_t>(count));
    unsigned written=0;const unsigned k=static_cast<std::uint32_t>(capacity)&0xffffU;
    for(std::uint32_t i=0;i<count && static_cast<std::int32_t>(i)<static_cast<std::int32_t>(count);++i) {
        if(written==k)break;
        retained_buffer(state,ws,cached,ids,i+1);
        CollisionGeometry extraction;extraction.mesh=a.mesh;extraction.position=position;extraction.basis=basis;
        const auto v=world_triangle(extraction,ids[i]);const auto e1=subtract(v[1],v[0]),e2=subtract(v[2],v[0]);
        float depth,s,t;if(!sphere_contact(*center,radius,v[0],e1,e2,depth,s,t))continue;
        if(depth<0)depth=0;
        if(!out)throw std::domain_error("sphere writes an unavailable contact record");
        auto& result=out[written++];const E w=(E(1)-ex(s))-ex(t);
        for(unsigned j=0;j<2;++j)result.point[j]=f32((ex(v[2][j])*ex(t)+ex(v[0][j])*w)+ex(v[1][j])*ex(s));
        result.point[2]=f32((ex(v[0][2])*w+ex(v[2][2])*ex(t))+ex(v[1][2])*ex(s));result.pad0c=0;
        const E nx=ex(e2[1])*ex(e1[2])-ex(e2[2])*ex(e1[1]);
        const float ny=f32(ex(e2[2])*ex(e1[0])-ex(e2[0])*ex(e1[2]));
        const E nz=ex(e2[0])*ex(e1[1])-ex(e2[1])*ex(e1[0]);const float nzf=f32(nz);
        const float inv=f32(E(1)/x87_sqrt((nz*ex(nzf)+ex(ny)*ex(ny))+nx*nx));
        result.normal={f32(nx*ex(inv)),f32(ex(ny)*ex(inv)),f32(ex(nzf)*ex(inv))};result.pad1c=0;result.depth=depth;
    }
    if(!written)return 0;
    if(written>1) {
        auto& first=out[0];for(unsigned j=0;j<3;++j)first.normal[j]=f32(ex(first.normal[j])*ex(first.depth));
        for(unsigned i=1;i<written;++i) for(unsigned j=0;j<3;++j) {
            first.point[j]=f32(ex(first.point[j])+ex(out[i].point[j]));
            first.normal[j]=f32(ex(out[i].normal[j])*ex(out[i].depth)+ex(first.normal[j]));
        }
        const E invcount=E(1)/E(written);for(unsigned j=0;j<3;++j)first.point[j]=f32(ex(first.point[j])*invcount);
        const E length=x87_sqrt((ex(first.normal[2])*ex(first.normal[2])+ex(first.normal[1])*ex(first.normal[1]))+ex(first.normal[0])*ex(first.normal[0]));
        first.depth=f32(length);const E inv=E(1)/ex(first.depth);
        first.normal[0]=f32(ex(first.normal[0])/length);first.normal[1]=f32(ex(first.normal[1])*inv);first.normal[2]=f32(ex(first.normal[2])*inv);
        first.pad0c=0;first.pad1c=0;first.depth=f32(invcount*ex(first.depth));
    }
    out[0].a=&a;out[0].b=&b;return 1;
}

int kernel_100c8100(CollisionGeometry& a,CollisionGeometry& b,std::int32_t capacity,CollisionContact* out) {
    if(!a.mesh||!a.mesh->mesh||!a.mesh->workspace||!a.position||!a.basis||!b.position||!b.basis)
        throw std::domain_error("line mesh query reads unavailable supplied state");
    auto& state=*a.mesh;auto& ws=*state.workspace;const auto& m=*state.mesh;validate_collision_mesh(state);
    const auto* position=a.position;const auto* basis=a.basis;const FloatVector origin=*b.position;
    const FloatVector direction{(*b.basis)[2],(*b.basis)[5],(*b.basis)[8]};
    auto& q=ws.line_query;q.flags=(q.flags&~1U)|((b.flags>>16)&1U);
    ws.line_nearest=((b.flags>>18)&1U)!=0;ws.line_culling=((b.flags>>17)&1U)!=0;lane(q,0x84)=b.parameters[0];
    line_query(ws,m,origin,direction,*position,*basis);
    auto& hits=ws.line_hits;const auto count=hits.count>>2;const auto* data=hits.data.data();
    unsigned written=0;const unsigned k=static_cast<std::uint32_t>(capacity)&0xffffU;
    for(std::uint32_t i=0;i<count&&static_cast<std::int32_t>(i)<static_cast<std::int32_t>(count);++i) {
        if(written==k)break;
        if(hits.data.data()!=data||hits.data.size()<4*i+4)throw std::domain_error("line callback invalidates retained hit pointer");
        const auto* hit=data+4*i;
        if(!a.mesh)throw std::domain_error("line reads an unavailable callback state");
        if(a.mesh->line&&!a.mesh->line(a,b,hit[0],hit[2],hit[3]))continue;
        if(hits.data.data()!=data||hits.data.size()<4*i+4)throw std::domain_error("line callback invalidates retained hit pointer");
        const auto id=hit[0];
        if(!a.mesh)throw std::domain_error("line reads an unavailable callback state");
        if(a.mesh->accept&&!a.mesh->accept(a,b,id))continue;
        if(hits.data.data()!=data||hits.data.size()<4*i+2)throw std::domain_error("line callback invalidates retained hit pointer");
        CollisionGeometry extraction;extraction.mesh=a.mesh;extraction.position=position;extraction.basis=basis;
        const auto v=world_triangle(extraction,id);const float t=real(hit[1]);
        if(!out)throw std::domain_error("line writes an unavailable contact record");
        auto& result=out[written++];
        for(unsigned j=0;j<3;++j) {
            result.point[j]=f32(ex(t)*ex(direction[j])+ex(origin[j]));
        }
        result.pad0c=0;
        const E exx=ex(v[1][0])-ex(v[0][0]),ey=ex(v[1][1])-ex(v[0][1]),ez=ex(v[1][2])-ex(v[0][2]);
        const float fx=f32(ex(v[2][0])-ex(v[0][0])),fy=f32(ex(v[2][1])-ex(v[0][1]));const E fz=ex(v[2][2])-ex(v[0][2]);
        result.normal={f32(ex(fy)*ez-fz*ey),f32(fz*exx-ex(fx)*ez),f32(ex(fx)*ey-ex(fy)*exx)};
        helper_cb200(result.normal);result.depth=t;result.a=id;result.b=id;
    }
    return static_cast<int>(written);
}
} // namespace supercan::collision_mesh_detail
