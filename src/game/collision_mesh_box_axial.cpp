#include "game/collision_mesh.hpp"
#include "game/collision_numeric.hpp"

#include <bit>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

namespace supercan::collision_mesh_detail {
namespace {
using V = FloatVector;
using M = std::array<float,16>;
constexpr float maximum = std::numeric_limits<float>::max();
constexpr float eps = std::bit_cast<float>(0x3727c5acU);
constexpr float axis_eps = std::bit_cast<float>(0x358637bdU);
float& lane(CollisionMeshKernelState& s, unsigned offset) { return s.lanes[offset/4]; }
V vector(const CollisionMeshKernelState& s, unsigned offset) {
    return {s.lanes[offset/4],s.lanes[offset/4+1],s.lanes[offset/4+2]};
}
void vector(CollisionMeshKernelState& s, unsigned offset, const V& v) {
    for (unsigned i=0;i<3;++i) lane(s,offset+4*i)=v[i];
}
V difference(const V& a,const V& b) {
    return {f32(ex(a[0])-b[0]),f32(ex(a[1])-b[1]),f32(ex(a[2])-b[2])};
}
V negative(const V& v) { return {f32(-ex(v[0])),f32(-ex(v[1])),f32(-ex(v[2]))}; }
V cross(const V& a,const V& b) {
    return {f32(ex(a[1])*b[2]-ex(a[2])*b[1]),
            f32(ex(a[2])*b[0]-ex(a[0])*b[2]),
            f32(ex(a[0])*b[1]-ex(a[1])*b[0])};
}
E dot_zyx(const V& a,const V& b) { return (ex(a[2])*b[2]+ex(a[1])*b[1])+ex(a[0])*b[0]; }
E dot_xyz(const V& a,const V& b) { return (ex(a[0])*b[0]+ex(a[1])*b[1])+ex(a[2])*b[2]; }
V box_axis(const CollisionMeshKernelState& s,unsigned i) {
    return {s.lanes[(0x14+4*i)/4],s.lanes[(0x24+4*i)/4],s.lanes[(0x34+4*i)/4]};
}
void select_box(CollisionMeshKernelState& s,unsigned id,const V& n,E depth) {
    vector(s,0xa0,n); lane(s,0xc4)=f32(depth); lane(s,0xc8)=std::bit_cast<float>(id);
}
bool box_plane(CollisionMeshKernelState& s,const V& n,float d,float r) {
    const E gap=ex(d)+r;
    const float stored=f32(gap);
    if (gap<0) return false;
    const E len=x87_sqrt(dot_xyz(n,n));
    if (len>0) {
        const float inv=f32(1/len);
        const E depth=ex(inv)*stored;
        if (depth<lane(s,0xc4)) {
            V normal;
            for (unsigned i=0;i<3;++i) normal[i]=f32(-(ex(inv)*n[i]));
            select_box(s,1,normal,depth);
        }
    }
    return true;
}
bool box_interval(CollisionMeshKernelState& s,V n,float lo,float hi,float r,
                  unsigned id,bool crossed) {
    const float plus=f32(ex(r)-lo),minus=f32(ex(hi)+r);
    if (plus<0 || minus<0) return false;
    float gap=plus;
    if (plus>minus) { n=negative(n); gap=minus; }
    if (!crossed) {
        if (gap<lane(s,0xc4)) select_box(s,id,n,ex(gap));
    } else {
        const E len=x87_sqrt(dot_zyx(n,n));
        if (len>0) {
            const float inv=f32(1/len);
            const E depth=ex(gap)*inv;
            if (1.5L*depth<lane(s,0xc4)) {
                for (auto& component:n) component=f32(ex(component)*inv);
                select_box(s,id,n,depth);
            }
        }
    }
    return true;
}
float ordered_min3(float a,float b,float c) { return a<b ? (a<c?a:c) : (b<c?b:c); }
float ordered_max3(float a,float b,float c) { return a>b ? (a>c?a:c) : (b>c?b:c); }
bool box_sat(CollisionMeshKernelState& s,const std::array<V,3>& t) {
    lane(s,0xc8)=std::bit_cast<float>(0U); lane(s,0xcc)=std::bit_cast<float>(~0U);
    lane(s,0xc4)=maximum;
    const V e1=difference(t[1],t[0]),e2=difference(t[2],t[0]),e3=difference(e2,e1);
    const V n=cross(e1,e2),r=difference(t[0],vector(s,4)),h=vector(s,0x80);
    vector(s,0x4c,e1);vector(s,0xb0,e2);vector(s,0x6c,e3);vector(s,0x5c,n);
    std::array<V,3> u{box_axis(s,0),box_axis(s,1),box_axis(s,2)};
    V q,p,a,b,c;
    for (unsigned i=0;i<3;++i) q[i]=f32(dot_zyx(u[i],n));
    const float radius=f32((ex(std::fabs(q[2]))*h[2]+ex(std::fabs(q[0]))*h[0])+
                          ex(std::fabs(q[1]))*h[1]);
    unsigned id=1;
    auto separated=[&] { lane(s,0xcc)=std::bit_cast<float>(id);return false; };
    if (!box_plane(s,n,f32(dot_zyx(n,r)),radius)) return separated();
    // Original dead reciprocal evaluations occur after the plane acceptance.
    const float normal_length=f32(x87_sqrt(dot_zyx(n,n)));
    const float reciprocal=f32(1/ex(normal_length));
    for (unsigned i=0;i<3;++i) { const volatile float dead=f32(ex(q[i])*reciprocal); (void)dead; }
    for (unsigned i=0;i<3;++i) {
        p[i]=f32(dot_zyx(u[i],r)); a[i]=f32(dot_zyx(u[i],e1));
        b[i]=f32(dot_zyx(u[i],e2)); c[i]=f32(std::fabs(dot_zyx(u[i],e3)));
        const float p1=f32(ex(a[i])+p[i]),p2=f32(ex(b[i])+p[i]); id=2+i;
        if (!box_interval(s,u[i],ordered_min3(p[i],p1,p2),ordered_max3(p[i],p1,p2),h[i],id,false))
            return separated();
    }
    const std::array<V,3> edges{e1,e2,e3};
    for (unsigned i=0;i<3;++i) for (unsigned j=0;j<3;++j) {
        const V axis=cross(u[i],edges[j]);
        const float d=f32(dot_zyx(axis,r));
        const float end=f32(ex(d)+(j==0?ex(q[i]):-ex(q[i])));
        const V projections=j==0?a:(j==1?b:c);
        const unsigned k=(i==0?1:0),l=(i==2?1:2);
        const float rad=f32(ex(std::fabs(projections[k]))*h[l]+ex(std::fabs(projections[l]))*h[k]);
        id=5+3*i+j;
        if (!box_interval(s,axis,d<end?d:end,d<end?end:d,rad,id,true)) return separated();
    }
    return true;
}
void box_emit(CollisionMeshKernelState& s,const V& point,const V& normal,float depth) {
    if (s.count==(s.capacity&0xffffU)) return;
    bool matched=false;
    for (std::uint32_t i=0;i<s.count;++i) {
        auto& r=s.output[i];
        const E dx=ex(point[0])-r.point[0],dy=ex(point[1])-r.point[1],dz=ex(point[2])-r.point[2];
        if ((dy*dy+dx*dx)+dz*dz<0x1p-23L &&
            std::fabs((ex(r.normal[2])*normal[2]+ex(r.normal[0])*normal[0])+
                      ex(normal[1])*r.normal[1])>1-0x1p-23L) {
            if (depth>r.depth) r.depth=depth;
            matched=true;
        }
    }
    if (matched) return;
    auto& r=s.output[s.count];
    r.point=point;r.pad0c=0;r.normal[0]=normal[0];r.normal[1]=normal[1];r.pad1c=0;
    r.depth=depth;r.a=s.a;r.normal[2]=normal[2];r.b=s.b;++s.count;
}
struct Plane { V n; float d; };
using Polygon=std::array<V,9>;
unsigned polygon_clip(const Polygon& input,unsigned count,Polygon& output,const Plane& plane) {
    unsigned written=0;
    auto append=[&](const V& v) {
        if (written==output.size()) throw std::domain_error("100c8520 exceeded original nine-vector scratch");
        output[written++]=v;
    };
    if (!count) return 0;
    for (unsigned i=0;i<count;++i) {
        const V& a=input[i?i-1:count-1]; const V& b=input[i];
        const float da=f32(((ex(a[1])*plane.n[1]+ex(a[2])*plane.n[2])+ex(plane.n[0])*a[0])+plane.d);
        const float db=f32(((ex(b[1])*plane.n[1]+ex(b[0])*plane.n[0])+ex(plane.n[2])*b[2])+plane.d);
        if (da>=0) append(a);
        if ((da>0 && db<0)||(da<0 && db>0)) {
            const E denominator=ex(da)-db;
            V v;
            const E x=ex(a[0])-((ex(a[0])-b[0])*da)/denominator;
            const E y=ex(a[1])-((ex(a[1])-b[1])*da)/denominator;
            v[2]=f32(ex(a[2])-((ex(a[2])-b[2])*da)/denominator);
            v[0]=f32(x);v[1]=f32(y);append(v);
        }
    }
    return written;
}
V normalized_edge_plane(const V& g,const V& a,const V& b) {
    const E x=ex(b[0])-a[0],y=ex(b[1])-a[1],z=ex(b[2])-a[2];
    V n{f32(ex(g[1])*z-y*g[2]),f32(x*g[2]-z*g[0]),f32(y*g[0]-x*g[1])};
    helper_cb200(n);return n;
}
void line_parameters(const V& p,const V& u,const V& q,const V& v,float& t,float& s) {
    const E x=ex(p[0])-q[0],y=ex(p[1])-q[1],z=ex(p[2])-q[2];
    const float c=f32((ex(v[2])*u[2]+ex(u[1])*v[1])+ex(v[0])*u[0]);
    const float a=f32((z*v[2]+x*v[0])+y*v[1]);
    const E b=-((y*u[1]+x*u[0])+z*u[2]);
    const E determinant=1-ex(c)*c;
    if (!(determinant>0)) {t=0;s=0;return;}
    const E reciprocal=1/determinant;
    t=f32((b*c+a)*reciprocal);s=f32((ex(a)*c+b)*reciprocal);
}
void box_manifold(CollisionMeshKernelState& s,const std::array<V,3>& t) {
    const unsigned winner=std::bit_cast<std::uint32_t>(lane(s,0xc8));
    const V n=vector(s,0xa0),center=vector(s,4),h=vector(s,0x80);
    const std::array<V,3> u{box_axis(s,0),box_axis(s,1),box_axis(s,2)};
    if (winner>4) {
        V p=center;
        E z=ex(center[2]);
        for (unsigned k=0;k<3;++k) {
            const E sign_extent=(dot_zyx(u[k],n)>0?ex(h[k]):-ex(h[k]));
            p[0]=f32(ex(p[0])+ex(u[k][0])*sign_extent);
            p[1]=f32(ex(p[1])+ex(u[k][1])*sign_extent);
            z=z+ex(u[k][2])*sign_extent;
        }
        p[2]=f32(z);
        const unsigned edge=(winner-5)%3,axis=(winner-5)/3;
        const V q=t[edge==0?0:(edge==1?2:1)];
        V v=vector(s,edge==0?0x4c:(edge==1?0xb0:0x6c)); helper_cb200(v);
        float box_parameter,triangle_parameter;
        line_parameters(q,v,p,u[axis],box_parameter,triangle_parameter);
        const E px=ex(p[0])+ex(box_parameter)*u[axis][0];
        const E py=ex(p[1])+ex(box_parameter)*u[axis][1];
        const float pz=f32(ex(p[2])+ex(box_parameter)*u[axis][2]);
        const E qx=ex(q[0])+ex(triangle_parameter)*v[0];
        const float qy=f32(ex(q[1])+ex(triangle_parameter)*v[1]);
        const float qz=f32(ex(q[2])+ex(triangle_parameter)*v[2]);
        const V point{f32(ex(f32(px+qx))*.5L),f32((py+qy)*.5L),f32((ex(pz)+qz)*.5L)};
        box_emit(s,point,n,lane(s,0xc4));return;
    }
    Polygon a{},b{},initial{};
    unsigned count;
    V depth_normal=n,origin=center;
    unsigned axis=winner-2;
    if (winner==1) {
        depth_normal=negative(n); origin=t[0];
        V q;
        for (unsigned i=0;i<3;++i) q[i]=f32(dot_zyx(u[i],depth_normal));
        if (std::fabs(q[1])>std::fabs(q[0])) axis=std::fabs(q[1])>std::fabs(q[2])?1:2;
        else axis=std::fabs(q[0])>std::fabs(q[2])?0:2;
        const unsigned side0=axis==0?1:0,side1=axis==2?1:2;
        for (unsigned j=0;j<3;++j) {
            E d=(ex(center[j])-t[0][j])+(q[axis]>0?-ex(u[axis][j])*h[axis]:ex(u[axis][j])*h[axis]);
            if (j==2) d=ex(f32(d));
            const E x=ex(u[side0][j])*h[side0],y=ex(u[side1][j])*h[side1];
            initial[0][j]=f32((d+x)-y);initial[1][j]=f32((d-x)-y);
            initial[2][j]=f32((j==0?ex(f32(d-x)):d-x)+y);initial[3][j]=f32((d+y)+x);
        }
        V g=vector(s,0x5c),plane=negative(g);helper_cb200(plane);
        count=polygon_clip(initial,4,a,{plane,0});
        plane=normalized_edge_plane(g,t[0],t[1]);count=polygon_clip(a,count,b,{plane,0});
        plane=normalized_edge_plane(g,t[1],t[2]);
        const float d=f32(((ex(t[0][2])-t[2][2])*plane[2]+(ex(t[0][1])-t[2][1])*plane[1])+
                          (ex(t[0][0])-t[2][0])*plane[0]);
        count=polygon_clip(b,count,a,{plane,d});
        plane=normalized_edge_plane(g,t[2],t[0]);count=polygon_clip(a,count,b,{plane,0});
    } else {
        const unsigned side0=axis==0?1:0,side1=axis==2?1:2;
        for (unsigned i=0;i<3;++i) initial[i]=difference(t[i],center);
        count=polygon_clip(initial,3,a,{negative(n),h[axis]});
        count=polygon_clip(a,count,b,{u[side0],h[side0]});
        count=polygon_clip(b,count,a,{negative(u[side0]),h[side0]});
        count=polygon_clip(a,count,b,{u[side1],h[side1]});
        count=polygon_clip(b,count,a,{negative(u[side1]),h[side1]});
    }
    const auto& polygon=winner==1?b:a;
    for (unsigned i=0;i<count;++i) {
        const V& v=polygon[i];
        E separation=(ex(depth_normal[2])*v[2]+ex(depth_normal[0])*v[0])+ex(depth_normal[1])*v[1];
        if (winner!=1) separation=separation-h[axis];
        if (separation>0) separation=0;
        V p;for (unsigned j=0;j<3;++j) p[j]=f32(ex(v[j])+origin[j]);
        box_emit(s,p,n,f32(-separation));
    }
}

struct AxialContact {
    V point; std::uint32_t pad0c;
    V normal; std::uint32_t pad1c;
    float depth; std::uint32_t active;
};
static_assert(sizeof(AxialContact)==40);
// Axial source offsets relative to 105bf3ec.
bool axial_axis(CollisionMeshKernelState& s,V axis,unsigned id,bool preserve) {
    const E length=x87_sqrt(dot_xyz(axis,axis));
    if (length<ex(eps)) return true;
    helper_cb200(axis);
    const V u=vector(s,0x9c);
    const E h=ex(lane(s,0xac))*.5L-lane(s,0x78);
    const E support=std::fabs(dot_xyz(u,axis))*h+lane(s,0x78);
    const std::array<V,3> v{vector(s,0x8c),vector(s,0x7c),vector(s,0xb0)};
    float lo=maximum,hi=-maximum;
    for (const auto& vertex:v) {
        const float p=f32(dot_xyz(vertex,axis));
        if (p<lo) lo=p;
        if (p>hi) hi=p;
    }
    const float center=f32((ex(lo)+hi)*.5L),half=f32((ex(hi)-lo)*.5L);
    const E total=support+half,absolute=ex(f32(std::fabs(ex(center))));
    if (absolute>total) return false;
    const E gap=absolute-total;
    if (gap>lane(s,0x124)) {
        lane(s,0x124)=f32(gap);vector(s,0xc0,axis);lane(s,0x128)=center;
        lane(s,0x64)=half;lane(s,0x12c)=std::bit_cast<float>(id);
        if (center<0 && !preserve) {vector(s,0xc0,negative(axis));lane(s,0x128)=f32(-ex(center));}
    }
    return true;
}
V double_cross(const V& a,const V& b,const V& u,const V& v) {
    const E x=ex(a[0])-b[0],y=ex(a[1])-b[1],z=ex(a[2])-b[2];
    const float cx=f32(y*u[2]-z*u[1]),cy=f32(z*u[0]-x*u[2]);
    const E cz=x*u[1]-y*u[0];
    return {f32(ex(cy)*v[2]-cz*v[1]),f32(cz*v[0]-ex(cx)*v[2]),f32(ex(cx)*v[1]-ex(cy)*v[0])};
}
bool axial_sat(CollisionMeshKernelState& s,const std::array<V,3>& t,std::uint8_t mask) {
    lane(s,0x12c)=std::bit_cast<float>(0U);lane(s,0x124)=-maximum;
    const V center=vector(s,0xd0),u=vector(s,0x9c);
    const E h=ex(lane(s,0xac))*.5L-lane(s,0x78);
    const E dx=ex(u[0])*h,dy=h*u[1],dz=h*u[2];
    const float sy=f32(dy),sz=f32(dz);
    const V plus{f32(ex(center[0])+dx),f32(dy+center[1]),f32(dz+center[2])};
    const V minus{f32(ex(center[0])-dx),f32(ex(center[1])-sy),f32(ex(center[2])-sz)};
    vector(s,0x8c,difference(t[0],center));vector(s,0x7c,difference(t[1],center));
    vector(s,0xb0,difference(t[2],center));
    if (!axial_axis(s,negative(vector(s,0x134)),1,true)) return false;
    const std::array<V,3> edges{vector(s,0x24),vector(s,0x110),vector(s,0x68)};
    for (unsigned id=2;id<=19;++id) {
        const unsigned index=(id-2)%3;
        const bool edge=id<=10;
        if (!(mask&(1U<<(index+(edge?0:3))))) continue;
        V axis;E norm;
        if (id<=4) {
            const V& e=edges[index];
            axis[0]=f32(ex(e[2])*u[1]-ex(e[1])*u[2]);
            axis[1]=f32(ex(e[0])*u[2]-ex(e[2])*u[0]);
            const E z=ex(e[1])*u[0]-ex(e[0])*u[1];axis[2]=f32(z);
            norm=(z*axis[2]+ex(axis[1])*axis[1])+ex(axis[0])*axis[0];
        } else if (id<=10) {
            axis=double_cross(id<=7?plus:minus,t[index],edges[index],edges[index]);
            norm=dot_zyx(axis,axis);
        } else if (id<=13) {
            axis=double_cross(t[index],plus,u,u);norm=dot_zyx(axis,axis);
        } else {
            const V& endpoint=id<=16?plus:minus;
            axis=difference(t[index],endpoint);
            norm=id==14?((ex(t[index][2])-endpoint[2])*axis[2]+ex(axis[1])*axis[1])+ex(axis[0])*axis[0]
                       :dot_xyz(axis,axis);
        }
        if (norm>ex(axis_eps) && !axial_axis(s,axis,id,false)) return false;
    }
    return true;
}
bool segment_clip(V& p,V& q,const Plane& plane) {
    const float dp=f32((ex(p[1])*plane.n[1]+ex(p[0])*plane.n[0])+ex(plane.n[2])*p[2]+plane.d);
    const float dq=f32((ex(q[1])*plane.n[1]+ex(q[0])*plane.n[0])+ex(q[2])*plane.n[2]+plane.d);
    if (dp<0 && dq<0) return false;
    if (!((dp>0 && dq<0)||(dp<0 && dq>0))) return true;
    const float denominator=f32(ex(dp)-dq);
    V intersection;
    const E x=ex(p[0])-((ex(p[0])-q[0])*dp)/denominator;
    intersection[1]=f32(ex(p[1])-((ex(p[1])-q[1])*dp)/denominator);
    intersection[2]=f32(ex(p[2])-((ex(p[2])-q[2])*dp)/denominator);
    intersection[0]=f32(x);
    (dp>=0?q:p)=intersection;return true;
}
void axial_triangle(CollisionMeshKernelState& s,const std::array<V,3>& t,std::uint8_t mask) {
    const V e1=difference(t[1],t[0]),e2=difference(t[2],t[1]),e3=difference(t[0],t[2]);
    vector(s,0x24,e1);vector(s,0x110,e2);vector(s,0x68,e3);
    const E x=ex(t[0][0])-t[1][0],y=ex(t[0][1])-t[1][1],z=ex(t[0][2])-t[1][2];
    V triangle_normal{f32(ex(e2[1])*z-ex(e2[2])*y),f32(ex(e2[2])*x-ex(e2[0])*z),
                      f32(ex(e2[0])*y-ex(e2[1])*x)};
    helper_cb200(triangle_normal);vector(s,0x134,triangle_normal);
    const V center=vector(s,0xd0);
    const E side=dot_zyx(center,triangle_normal)-
        ((ex(t[0][1])*triangle_normal[1]+ex(t[0][0])*triangle_normal[0])+ex(t[0][2])*triangle_normal[2]);
    if (side<0 || !axial_sat(s,t,mask) || std::bit_cast<std::uint32_t>(lane(s,0x12c))==0) return;
    const V normal=vector(s,0xc0),u=vector(s,0x9c);
    const float radius=lane(s,0x78);
    const E h=ex(lane(s,0xac))*.5L-radius;
    const E dx=ex(center[0])+ex(radius)*normal[0],dy=ex(center[1])+ex(radius)*normal[1];
    const float dz=f32(ex(center[2])+ex(radius)*normal[2]);
    const E qx=h*u[0],qy=h*u[1],qz=h*u[2];
    const float sy=f32(qy),sz=f32(qz);
    V p{f32(ex(f32(dx+qx))-t[0][0]),f32(ex(f32(dy+qy))-t[0][1]),f32(ex(f32(ex(dz)+qz))-t[0][2])};
    V q{f32(ex(f32(dx-qx))-t[0][0]),f32((dy-sy)-t[0][1]),f32((ex(dz)-sz)-t[0][2])};
    if (!segment_clip(p,q,{negative(triangle_normal),0})) return;
    for (unsigned edge=0;edge<3;++edge) {
        const V& e=edge==0?e1:(edge==1?e2:e3);
        const E nx=ex(triangle_normal[1])*e[2]-ex(triangle_normal[2])*e[1];
        const E ny=ex(triangle_normal[2])*e[0]-ex(triangle_normal[0])*e[2];
        const E nz=ex(triangle_normal[0])*e[1]-ex(triangle_normal[1])*e[0];
        const float d=edge==1?f32(-(((nz*e1[2]+ny*e1[1])+nx*e1[0])-eps)):eps;
        if (!segment_clip(p,q,{{f32(nx),f32(ny),f32(nz)},d})) return;
    }
    const E first_x=ex(p[0])+t[0][0];
    p[1]=f32(ex(p[1])+t[0][1]);p[2]=f32(ex(p[2])+t[0][2]);
    for (unsigned i=0;i<3;++i) q[i]=f32(ex(q[i])+t[0][i]);
    const float k=f32(ex(lane(s,0x128))-lane(s,0x64));
    E first_depth=((ex(p[2])-center[2])*normal[2]+(ex(p[1])-center[1])*normal[1])+
                    (first_x-center[0])*normal[0]-k;
    float second_depth=f32(((ex(q[2])-center[2])*normal[2]+(ex(q[1])-center[1])*normal[1])+
                            (ex(q[0])-center[0])*normal[0]-k);
    if (first_depth<0) first_depth=0;
    if (second_depth<0) second_depth=0;
    p[0]=f32(first_x);
    auto append=[&](const V& point,float depth) {
        if (s.temporary_count>=(s.capacity&0xffffU)) return;
        if (s.temporary_count>=s.temporary_capacity)
            throw std::domain_error("100c29f0 writes beyond source axial allocation");
        if (!s.temporary) throw std::domain_error("100c29f0 reads released shared axial allocation");
        auto& record=static_cast<AxialContact*>(s.temporary)[s.temporary_count++];
        record.point=point;record.normal=normal;record.depth=depth;record.active=1;
    };
    append(p,f32(first_depth));append(q,second_depth);
}
bool axial_equal(const AxialContact& a,const AxialContact& b) {
    constexpr float tolerance=std::bit_cast<float>(0x38d1b717U);
    for (const auto pair:{std::pair{&a.point,&b.point},std::pair{&a.normal,&b.normal}}) {
        if (!(std::fabs(ex((*pair.first)[0])-(*pair.second)[0])<ex(tolerance))) return false;
        for (unsigned i=1;i<3;++i)
            if (!(std::fabs(ex(f32(ex((*pair.first)[i])-(*pair.second)[i])))<ex(tolerance))) return false;
    }
    return true;
}
int axial_emit(CollisionMeshKernelState& s) {
    if (s.temporary_count && !s.temporary) throw std::domain_error("100c1c10 reads released axial allocation");
    auto* contacts=static_cast<AxialContact*>(s.temporary);
    for (std::uint32_t i=0;i+1<s.temporary_count;++i)
        for (std::uint32_t j=i+1;j<s.temporary_count;++j)
            if (axial_equal(contacts[i],contacts[j]))
                (contacts[j].depth>contacts[i].depth?contacts[i]:contacts[j]).active=0;
    s.count=0;
    for (std::uint32_t i=0;i<s.temporary_count && s.count<(s.capacity&0xffffU);++i) {
        const auto& c=contacts[i];if (c.active!=1) continue;
        auto& out=s.output[s.count++];
        out.depth=c.depth;out.normal=c.normal;out.point=c.point;out.a=s.b;out.b=s.a;
    }
    return static_cast<int>(s.count);
}
float& qlane(CollisionMeshQueryState& q,unsigned offset) { return q.lanes[offset/4]; }
float qlane(const CollisionMeshQueryState& q,unsigned offset) { return q.lanes[offset/4]; }
V qvector(const CollisionMeshQueryState& q,unsigned offset) {
    return {qlane(q,offset),qlane(q,offset+4),qlane(q,offset+8)};
}
void qvector(CollisionMeshQueryState& q,unsigned offset,const V& v) {
    for (unsigned i=0;i<3;++i) qlane(q,offset+4*i)=v[i];
}
template<class Term> E sum3(unsigned order,Term term) {
    const unsigned a=order/100,b=(order/10)%10,c=order%10;
    const E first=term(a),second=term(b);
    const E partial=first+second;
    return partial+term(c);
}
M affine(const V& position,const FloatBasis& basis) {
    M m{};
    for (unsigned i=0;i<3;++i) for (unsigned j=0;j<3;++j) m[4*i+j]=basis[3*j+i];
    for (unsigned j=0;j<3;++j) m[12+j]=position[j];
    m[15]=1;return m;
}
M rigid_inverse(const M& m) {
    M out{};
    for (unsigned i=0;i<3;++i) for (unsigned j=0;j<3;++j) out[4*i+j]=m[4*j+i];
    out[12]=f32(-((ex(m[12])*m[0]+ex(m[1])*m[13])+ex(m[14])*m[2]));
    out[13]=f32(-((ex(m[14])*m[6]+ex(m[4])*m[12])+ex(m[13])*m[5]));
    out[14]=f32(-((ex(m[14])*m[10]+ex(m[8])*m[12])+ex(m[13])*m[9]));
    out[15]=1;return out;
}
M matrix_product(const M& a,const M& b) {
    // 100cfaf0: preserve all four terms, including explicit affine zero lanes.
    constexpr unsigned orders[16][4]{
        {1,0,3,2},{1,3,2,0},{0,3,2,1},{3,2,0,1},
        {0,1,3,2},{1,3,2,0},{0,3,2,1},{3,0,2,1},
        {0,1,3,2},{1,3,2,0},{0,3,2,1},{3,2,0,1},
        {3,1,2,0},{0,2,1,3},{1,2,3,0},{2,1,0,3}};
    M out;
    for (unsigned i=0;i<4;++i) for (unsigned j=0;j<4;++j) {
        const auto* order=orders[4*i+j];
        auto term=[&](unsigned k) {return ex(a[4*i+k])*b[4*k+j];};
        const E x=term(order[0]),y=term(order[1]);
        out[4*i+j]=f32(((x+y)+term(order[2]))+term(order[3]));
    }
    return out;
}
FloatBasis compact_product(const FloatBasis& a,const FloatBasis& b) {
    constexpr unsigned order[9]{21,210,120,21,210,102,21,210,102};
    FloatBasis out;
    for (unsigned i=0;i<3;++i) for (unsigned j=0;j<3;++j)
        out[3*i+j]=f32(sum3(order[3*i+j],[&](unsigned k){return ex(a[3*i+k])*b[3*k+j];}));
    return out;
}
FloatBasis rotation(const M& m) {
    FloatBasis r;for (unsigned i=0;i<3;++i) for (unsigned j=0;j<3;++j) r[3*i+j]=m[4*i+j];
    return r;
}
std::array<V,3> captured_world_triangle(CollisionGeometry& a,std::uint32_t id,
                                      const V& center,const FloatBasis& basis) {
    if (!a.mesh || !a.mesh->mesh || !a.mesh->workspace)
        throw std::domain_error("100bafe0 dereferences callback-invalidated mesh");
    auto vertices=local_triangle(*a.mesh->mesh,id,*a.mesh->workspace);
    for (auto& vertex:vertices) {
        const V source=vertex;
        for (unsigned j=0;j<3;++j) {
            const float rotated=f32((ex(source[2])*basis[3*j+2]+
                                     ex(source[1])*basis[3*j+1])+ex(source[0])*basis[3*j]);
            vertex[j]=f32(ex(rotated)+center[j]);
        }
    }
    return vertices;
}
V transform_point(const V& p,const M& m) {
    V out;
    for (unsigned j=0;j<3;++j)
        out[j]=f32(sum3(j==0?210:201,[&](unsigned i){return ex(m[4*i+j])*p[i];})+m[12+j]);
    return out;
}
bool cache_contains(const V& center,const V& extent,const FloatBasis& basis,const CollisionBoxCache& cache) {
    const M inverse=rigid_inverse([&] {
        M result{};
        for (unsigned i=0;i<3;++i) for (unsigned j=0;j<3;++j) result[4*i+j]=cache.basis[3*i+j];
        for (unsigned j=0;j<3;++j) result[12+j]=cache.center[j];
        result[15]=1;return result;
    }());
    const V d=transform_point(center,inverse);
    const FloatBasis h=compact_product(basis,rotation(inverse));
    for (unsigned j=0;j<3;++j) {
        const E r=(std::fabs(ex(h[3+j])*extent[1])+std::fabs(ex(h[6+j])*extent[2]))+
                  std::fabs(ex(h[j])*extent[0])-cache.extent[j];
        if (r>d[j] || -r<d[j]) return false;
    }
    return true;
}
bool triangle_filter(CollisionMeshQueryState& q) {
    ++q.triangle_tests;
    const std::array<V,3> v{qvector(q,0x10c),qvector(q,0x118),qvector(q,0x124)};
    const V h=qvector(q,0xb8);
    for (unsigned j=0;j<3;++j) {
        float minimum=v[2][j],maximum_value=v[2][j];
        if (minimum>=v[1][j]) minimum=v[1][j];
        if (minimum>=v[0][j]) minimum=v[0][j];
        if (!(maximum_value>=v[1][j])) maximum_value=v[1][j];
        if (!(maximum_value>=v[0][j])) maximum_value=v[0][j];
        if (minimum>h[j] || -ex(h[j])>maximum_value) return false;
    }
    std::array<V,3> edges{difference(v[1],v[0]),difference(v[2],v[1]),{}};
    const V n=cross(edges[0],edges[1]),minus=negative(n);
    const float d=f32((ex(minus[1])*v[0][1]+ex(minus[2])*v[0][2])+ex(minus[0])*v[0][0]);
    V far;std::array<E,3> near;
    for (unsigned j=0;j<3;++j) {
        if (n[j]>0) {near[j]=-ex(h[j]);far[j]=h[j];}
        else {near[j]=ex(h[j]);far[j]=f32(-ex(h[j]));}
    }
    const E distance_near=((near[0]*n[0]+near[1]*n[1])+near[2]*n[2])+d;
    if (distance_near>0) return false;
    const E distance_far=dot_xyz(far,n)+d;
    if (!(distance_far>=0)) return false;
    constexpr unsigned first[3][3]{{0,0,1},{0,0,0},{0,0,1}};
    constexpr unsigned second[3][3]{{2,2,2},{2,2,1},{1,1,2}};
    for (unsigned edge=0;edge<3;++edge) {
        if (edge==2) edges[2]=difference(v[0],v[2]);
        const V& e=edges[edge];
        for (unsigned axis=0;axis<3;++axis) {
            auto projection=[&](unsigned vertex)->E {
                const V& p=v[vertex];
                if (axis==0) return ex(e[2])*p[1]-ex(e[1])*p[2];
                if (axis==1) return ex(e[0])*p[2]-ex(e[2])*p[0];
                return ex(e[1])*p[0]-ex(e[0])*p[1];
            };
            E lo=projection(first[edge][axis]);
            float hi=f32(projection(second[edge][axis]));
            if (lo>hi) {const float spill=f32(lo);lo=ex(hi);hi=spill;}
            float radius;
            if (axis==0) radius=f32(ex(std::fabs(e[2]))*h[1]+ex(std::fabs(e[1]))*h[2]);
            else if (axis==1) radius=f32(ex(std::fabs(e[0]))*h[2]+ex(std::fabs(e[2]))*h[0]);
            else radius=f32(ex(std::fabs(e[0]))*h[1]+ex(std::fabs(e[1]))*h[0]);
            if (lo>radius || -ex(radius)>hi) return false;
        }
    }
    return true;
}
enum class LeafSite { first_float, second_float, first_quantized, second_quantized, singleton, cache };
bool transformed_triangle(CollisionMeshWorkspace& w,std::uint32_t id,LeafSite site) {
    auto& q=w.box_query;
    if (!q.model) throw std::domain_error("100dbcf0 reads unavailable model");
    const auto source=local_triangle(*q.model,id,w);
    constexpr unsigned order[6][9]{
        {120,120,120,120,102,102,120,120,120},
        {210,210,210,210,201,201,210,201,201},
        {210,201,201,210,201,201,210,201,201},
        {120,102,102,120,102,102,120,120,120},
        {210,210,210,210,201,201,210,201,201},
        {120,102,102,120,120,120,120,120,120}};
    for (unsigned v=0;v<3;++v) for (unsigned j=0;j<3;++j) {
        const unsigned association=order[static_cast<unsigned>(site)][3*v+j];
        qlane(q,0x10c+12*v+4*j)=f32(sum3(association,[&](unsigned i) {
            return ex(qlane(q,0x58+4*(3*i+j)))*source[v][i];
        })+qlane(q,0xa0+4*j));
    }
    return triangle_filter(q);
}
void candidate(CollisionMeshQueryState& q,std::uint32_t id) {
    if (!q.candidates) throw std::domain_error("box walker reads unavailable candidate vector");
    q.flags|=4;candidate_append(*q.candidates,id);
}
unsigned walker_id(const IndexedCollisionMesh& m,const CollisionMeshQueryState& q) {
    return (m.quantized?4U:0U)+(m.no_leaf?2U:0U)+((q.flags&0x10)?1U:0U);
}
bool stop(const CollisionMeshQueryState& q) {return (q.flags&5U)==5U;}
void enumerate(CollisionMeshQueryState& q,const IndexedCollisionMesh& m,CollisionMeshRef ref) {
    if (ref.null) throw std::domain_error("box enumeration dereferences source null branch");
    if (ref.primitive) {candidate_append(*q.candidates,ref.index);return;}
    if (ref.index>=m.nodes.size()) throw std::domain_error("enumeration dereferences missing source node");
    const auto& node=m.nodes[ref.index];
    if (!m.no_leaf && node.leaf) {candidate_append(*q.candidates,node.triangle);return;}
    enumerate(q,m,node.children[0]);if (stop(q)) return;enumerate(q,m,node.children[1]);
}
bool bit_separation(float left,float right) {
    return (std::bit_cast<std::uint32_t>(left)&0x7fffffffU)>std::bit_cast<std::uint32_t>(right);
}
bool node_overlap(CollisionMeshQueryState& q,const V& c,const V& h,unsigned variant,bool full) {
    ++q.node_tests;
    const V e=qvector(q,0xb8);
    V d;
    for (unsigned i=0;i<3;++i) {
        d[i]=f32(ex(qlane(q,0xac+4*i))-c[i]);
        if (bit_separation(d[i],f32(ex(qlane(q,0xdc+4*i))+h[i]))) return false;
    }
    constexpr unsigned left_order[8][3]{
        {210,21,21},{210,21,21},{210,21,21},{210,21,21},
        {210,21,21},{210,21,21},{120,201,201},{210,21,21}};
    constexpr unsigned right_order[8][3]{
        {210,210,210},{21,21,21},{210,21,21},{21,21,21},
        {210,210,210},{210,210,210},{21,210,210},{210,210,210}};
    auto r=[&](unsigned j,unsigned i){return qlane(q,0x7c+4*(3*j+i));};
    auto a=[&](unsigned j,unsigned i){return qlane(q,0x34+4*(3*j+i));};
    for (unsigned j=0;j<3;++j) {
        const float left=f32(sum3(left_order[variant][j],[&](unsigned i){return ex(d[i])*r(j,i);}));
        const float right=f32(sum3(right_order[variant][j],[&](unsigned i){return ex(h[i])*a(j,i);})+e[j]);
        if (bit_separation(left,right)) return false;
    }
    if (!(full || q.node_tests==1)) return true;
    constexpr bool reversed[8][3][3]{
        {{false,false,false},{false,true,true},{false,true,true}},
        {{false,false,true},{true,true,true},{true,true,true}},
        {{false,false,false},{false,true,true},{false,true,true}},
        {{false,false,true},{true,true,true},{true,true,true}},
        {{true,true,true},{true,false,false},{true,false,false}},
        {{true,true,true},{false,false,false},{false,false,false}},
        {{true,true,true},{true,false,false},{true,false,false}},
        {{true,true,true},{false,false,false},{false,false,false}}};
    for (unsigned axis=0;axis<3;++axis) for (unsigned j=0;j<3;++j) {
        E left,term0,term1;
        if (axis==0) {
            left=ex(d[2])*r(j,1)-ex(d[1])*r(j,2);
            term0=ex(h[1])*a(j,2);term1=ex(h[2])*a(j,1);
        } else if (axis==1) {
            left=ex(d[0])*r(j,2)-ex(d[2])*r(j,0);
            term0=ex(h[0])*a(j,2);term1=ex(h[2])*a(j,0);
        } else {
            left=ex(d[1])*r(j,0)-ex(d[0])*r(j,1);
            term0=ex(h[0])*a(j,1);term1=ex(h[1])*a(j,0);
        }
        const float left_stored=f32(left);
        const E sum=reversed[variant][axis][j]?term1+term0:term0+term1;
        const float right=f32(sum+qlane(q,0xe8+4*(3*axis+j)));
        if (bit_separation(left_stored,right)) return false;
    }
    return true;
}
bool contained(CollisionMeshQueryState& q,const V& c,const V& h,unsigned variant) {
    for (unsigned j=0;j<3;++j) {
        const unsigned point_order=variant==6 && j!=1?21:210;
        const unsigned radius_order=variant<4 && j!=1?120:210;
        const E p=sum3(point_order,[&](unsigned i){return ex(c[i])*qlane(q,0x58+4*(3*i+j));});
        const E r=sum3(radius_order,[&](unsigned i){return std::fabs(ex(h[i])*qlane(q,0x58+4*(3*i+j)));});
        if (r+p>qlane(q,0xc4+4*j) || qlane(q,0xd0+4*j)>p-r) return false;
    }
    return true;
}
void walk(CollisionMeshWorkspace& w,const IndexedCollisionMesh& m,CollisionMeshRef ref,
          unsigned variant,unsigned slot=0) {
    auto& q=w.box_query;
    auto primitive=[&](std::uint32_t id,unsigned child) {
        const LeafSite site=m.quantized?(child?LeafSite::second_quantized:LeafSite::first_quantized)
                                      :(child?LeafSite::second_float:LeafSite::first_float);
        if ((q.flags&0x10) || transformed_triangle(w,id,site)) candidate(q,id);
    };
    if (ref.null) throw std::domain_error("box walker dereferences source null branch");
    if (ref.primitive) {primitive(ref.index,slot);return;}
    if (ref.index>=m.nodes.size()) throw std::domain_error("box walker dereferences missing source node");
    const auto& node=m.nodes[ref.index];
    V center=node.center,extent=node.extent;
    if (m.quantized) for (unsigned i=0;i<3;++i) {
        center[i]=f32(static_cast<E>(node.quantized_center[i])*qlane(q,0x14+4*i));
        extent[i]=f32(static_cast<E>(node.quantized_extent[i])*qlane(q,0x20+4*i));
    }
    if (!node_overlap(q,center,extent,variant,w.full_box_sat)) return;
    if (contained(q,center,extent,variant)) {
        q.flags|=4;enumerate(q,m,ref);return;
    }
    if (!m.no_leaf && node.leaf) {primitive(node.triangle,0);return;}
    walk(w,m,node.children[0],variant,0);if (stop(q)) return;
    walk(w,m,node.children[1],variant,1);
}
void precompute(CollisionMeshQueryState& q) {
    for (unsigned i=0;i<9;++i) qlane(q,0x34+4*i)=f32(std::fabs(ex(qlane(q,0x7c+4*i)))+axis_eps);
    const V e=qvector(q,0xb8),t=qvector(q,0xa0);
    V hi,lo;
    for (unsigned i=0;i<3;++i) {hi[i]=f32(ex(e[i])-t[i]);lo[i]=f32(-ex(e[i])-t[i]);}
    qvector(q,0xc4,hi);qvector(q,0xd0,lo);
    auto a=[&](unsigned i,unsigned j){return qlane(q,0x34+4*(3*i+j));};
    qlane(q,0xdc)=f32((ex(a(0,0))*e[0]+ex(a(1,0))*e[1])+ex(a(2,0))*e[2]);
    qlane(q,0xe0)=f32((ex(a(2,1))*e[2]+ex(a(0,1))*e[0])+ex(a(1,1))*e[1]);
    qlane(q,0xe4)=f32((ex(a(2,2))*e[2]+ex(a(0,2))*e[0])+ex(a(1,2))*e[1]);
    qlane(q,0xe8)=f32(ex(e[1])*a(2,0)+ex(e[2])*a(1,0));
    qlane(q,0xec)=f32(ex(e[0])*a(2,0)+ex(e[2])*a(0,0));
    qlane(q,0xf0)=f32(ex(a(0,0))*e[1]+ex(e[0])*a(1,0));
    qlane(q,0xf4)=f32(ex(e[2])*a(1,1)+ex(a(2,1))*e[1]);
    qlane(q,0xf8)=f32(ex(a(0,1))*e[2]+ex(a(2,1))*e[0]);
    qlane(q,0xfc)=f32(ex(a(0,1))*e[1]+ex(a(1,1))*e[0]);
    qlane(q,0x100)=f32(ex(e[2])*a(1,2)+ex(a(2,2))*e[1]);
    qlane(q,0x104)=f32(ex(a(0,2))*e[2]+ex(a(2,2))*e[0]);
    qlane(q,0x108)=f32(ex(a(0,2))*e[1]+ex(a(1,2))*e[0]);
}
void box_query(CollisionMeshWorkspace& w,CollisionBoxCache& cache,const IndexedCollisionMesh& mesh,
               const M& box_world,const M& mesh_world,const V& extent) {
    auto& q=w.box_query;q.model=&mesh;q.candidates=&cache.candidates;
    q.flags&=~12U;q.node_tests=0;q.triangle_tests=0;qvector(q,0xb8,extent);
    const M mesh_to_box=matrix_product(mesh_world,rigid_inverse(box_world));
    const M box_to_mesh=matrix_product(box_world,rigid_inverse(mesh_world));
    for (unsigned i=0;i<3;++i) for (unsigned j=0;j<3;++j) {
        qlane(q,0x58+4*(3*i+j))=mesh_to_box[4*i+j];
        qlane(q,0x7c+4*(3*i+j))=box_to_mesh[4*i+j];
    }
    qvector(q,0xa0,{mesh_to_box[12],mesh_to_box[13],mesh_to_box[14]});
    const V center{box_to_mesh[12],box_to_mesh[13],box_to_mesh[14]};
    qvector(q,0xac,center);
    if (mesh.singleton && !(q.flags&0x10)) {
        cache.candidates.count=0;
        if (transformed_triangle(w,0,LeafSite::singleton)) candidate(q,0);
        return;
    }
    if (!(q.flags&2)) cache.candidates.count=0;
    else if (q.flags&1) {
        if (cache.candidates.count) {
            if (cache.candidates.data.empty()) throw std::domain_error("first box cache ID is unavailable");
            const auto first=cache.candidates.data[0];cache.candidates.count=0;
            if (transformed_triangle(w,first,LeafSite::cache)) {
                q.flags|=12;candidate_append(cache.candidates,first);return;
            }
        }
    } else {
        const FloatBasis basis=rotation(box_to_mesh);
        if (cache.model==&mesh && cache_contains(center,extent,basis,cache)) {
            if (cache.candidates.count) q.flags|=12;
            return;
        }
        cache.model=&mesh;cache.candidates.count=0;cache.center=center;cache.basis=basis;
        V inflated;
        for (unsigned i=0;i<3;++i) inflated[i]=f32(ex(extent[i])*cache.inflation);
        cache.extent=inflated;qvector(q,0xb8,inflated);
    }
    if (mesh.quantized) {qvector(q,0x14,mesh.center_scale);qvector(q,0x20,mesh.extent_scale);}
    precompute(q);
    walk(w,mesh,mesh.root,walker_id(mesh,q));
}
CollisionBoxCache& select_cache(CollisionGeometry& a,CollisionGeometry& b,bool axial) {
    auto& state=*a.mesh;auto& w=*state.workspace;
    if (!state.box_cache_enabled) {w.box_query.flags&=~2U;return w.box_scratch;}
    w.box_query.flags|=2;
    for (auto& cache:state.box_caches) if (cache.key==&b) return cache;
    if (state.box_caches.size()==state.box_caches.capacity()) {
        const auto old=state.box_caches.capacity();state.box_caches.reserve(old?old*2:1);
    }
    state.box_caches.emplace_back();
    auto& cache=state.box_caches.back();cache.key=&b;if (axial) cache.inflation=1;
    return cache;
}
void check_candidate_snapshot(const CollisionMeshState& state,const CollisionMeshWorkspace& w,
                              const std::uint32_t* ids,std::uint32_t count) {
    auto live=[&](const CollisionCandidateBuffer& buffer) {
        return buffer.data.data()==ids && count<=buffer.data.size();
    };
    if (live(w.box_scratch.candidates)) return;
    for (const auto& cache:state.box_caches) if (live(cache.candidates)) return;
    throw std::domain_error("callback invalidated source candidate allocation");
}
} // namespace

int kernel_100ca970(CollisionGeometry& a,CollisionGeometry& b,std::int32_t capacity,CollisionContact* out) {
    auto& w=*a.mesh->workspace;auto& s=w.box_kernel;
    s.a=&a;s.b=&b;s.output=out;s.capacity=static_cast<std::uint32_t>(capacity);s.count=0;
    vector(s,4,*b.position);
    for (unsigned i=0;i<3;++i) for (unsigned j=0;j<3;++j) lane(s,0x14+0x10*i+4*j)=(*b.basis)[3*i+j];
    V extent;for (unsigned j=0;j<3;++j) extent[j]=f32(ex(b.parameters[j])*.5L);
    vector(s,0x80,extent);vector(s,0x90,*a.position);vector(s,0xa0,{0,0,0});lane(s,0xc4)=maximum;
    const V* const center_a=a.position;
    const FloatBasis* const basis_a=a.basis;
    const M box_world=affine(*b.position,*b.basis),mesh_world=affine(*a.position,*a.basis);
    auto& cache=select_cache(a,b,false);
    box_query(w,cache,*a.mesh->mesh,box_world,mesh_world,extent);
    if (!(w.box_query.flags&4)) return 0;
    const auto* buffer=w.box_query.candidates;
    const auto count=buffer?buffer->count:0;
    auto* ids=buffer?const_cast<std::uint32_t*>(buffer->data.data()):nullptr;
    if (count && a.mesh->bulk) a.mesh->bulk(a,b,ids,static_cast<std::int32_t>(count));
    for (std::uint32_t i=0;static_cast<std::int32_t>(i)<static_cast<std::int32_t>(count);++i) {
        check_candidate_snapshot(*a.mesh,w,ids,count);
        const auto id=ids[i];
        if (a.mesh->accept && !a.mesh->accept(a,b,id)) continue;
        check_candidate_snapshot(*a.mesh,w,ids,count);
        const auto triangle=captured_world_triangle(a,ids[i],*center_a,*basis_a);
        if (box_sat(s,triangle) && std::bit_cast<std::uint32_t>(lane(s,0xc8)))
            box_manifold(s,triangle);
    }
    return static_cast<int>(s.count);
}

int kernel_100c3100(CollisionGeometry& a,CollisionGeometry& b,std::int32_t capacity,CollisionContact* out) {
    auto& w=*a.mesh->workspace;auto& s=w.axial_kernel;
    s.a=&a;s.b=&b;s.output=out;s.capacity=static_cast<std::uint32_t>(capacity);
    vector(s,0x10,*a.position);
    for (unsigned i=0;i<3;++i) for (unsigned j=0;j<3;++j)
        lane(s,0x34+16*i+4*j)=(*a.basis)[3*i+j];
    vector(s,0xd0,*b.position);
    vector(s,0x9c,{(*b.basis)[2],(*b.basis)[5],(*b.basis)[8]});
    lane(s,0x78)=b.parameters[0];lane(s,0xac)=f32((ex(b.parameters[0])+b.parameters[0])+b.parameters[1]);
    s.temporary_capacity=s.capacity&0xffffU;
    // 100c33ea query-miss leaked the source K*40 allocation. RAII changes only lifetime.
    std::unique_ptr<AxialContact[]> allocation(new AxialContact[s.temporary_capacity]);
    s.temporary=allocation.get();
    s.temporary_count=0;
    struct Release {
        CollisionMeshKernelState& state;const void* owned;
        ~Release() {if (state.temporary==owned) state.temporary=nullptr;}
    } release{s,allocation.get()};
    lane(s,0x124)=-maximum;lane(s,0x128)=0;lane(s,0x64)=0;vector(s,0xc0,{0,0,0});
    const V extent{b.parameters[0],b.parameters[0],f32(ex(lane(s,0xac))*.5L)};
    const M box_world=affine(*b.position,*b.basis),mesh_world=affine(*a.position,*a.basis);
    auto& cache=select_cache(a,b,true);
    box_query(w,cache,*a.mesh->mesh,box_world,mesh_world,extent);
    if (!(w.box_query.flags&4)) return 0;
    const auto* buffer=w.box_query.candidates;
    const auto count=buffer?buffer->count:0;
    auto* ids=buffer?const_cast<std::uint32_t*>(buffer->data.data()):nullptr;
    if (count && a.mesh->bulk) a.mesh->bulk(a,b,ids,static_cast<std::int32_t>(count));
    const auto feature_bytes=a.mesh->mesh->features; // 100c3447 loads this pointer after bulk, before filters.
    for (std::uint32_t i=0;static_cast<std::int32_t>(i)<static_cast<std::int32_t>(count);++i) {
        if (s.temporary_count>=(s.capacity&0xffffU)) break;
        check_candidate_snapshot(*a.mesh,w,ids,count);
        const auto id=ids[i];
        if (a.mesh->accept) {
            if (!s.b) throw std::domain_error("axial callback reads unavailable shared B identity");
            if (!a.mesh->accept(a,*s.b,id)) continue;
        }
        if (s.temporary!=allocation.get()) throw std::domain_error("axial callback reused released source scratch");
        check_candidate_snapshot(*a.mesh,w,ids,count);
        const auto fetched_id=ids[i]; // 100c3498 reloads the candidate after acceptance.
        FloatBasis basis_a;
        for (unsigned row=0;row<3;++row) for (unsigned column=0;column<3;++column)
            basis_a[3*row+column]=lane(s,0x34+16*row+4*column);
        const auto triangle=captured_world_triangle(a,fetched_id,vector(s,0x10),basis_a);
        if (!feature_bytes.empty() && fetched_id>=feature_bytes.size())
            throw std::domain_error("axial feature byte unavailable");
        axial_triangle(s,triangle,feature_bytes.empty()?0xff:feature_bytes[fetched_id]);
    }
    if (s.temporary!=allocation.get()) throw std::domain_error("axial emission reads released reentrant scratch");
    return axial_emit(s);
}
} // namespace supercan::collision_mesh_detail
