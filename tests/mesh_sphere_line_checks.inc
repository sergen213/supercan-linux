// Independent inputs: pairs_7_queries.probe_definitions (bb250 plane equality,
// bb900 low16/physical writes, c8100 sentinel) and positive-before-negative nodes.
void sl_check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
struct SlFixture {
    std::array<supercan::FloatVector, 6> vertices{{{0,0,0},{1,0,0},{0,1,0},
                                                {0,0,1},{1,0,1},{0,1,1}}};
    std::array<std::uint32_t, 6> indices{0,1,2,3,4,5};
    std::array<supercan::CollisionMeshNode, 3> nodes{};
    supercan::IndexedCollisionMesh descriptor;
    supercan::CollisionMeshWorkspace workspace;
    supercan::CollisionMeshState state;
    supercan::FloatVector origin{0,0,0};
    supercan::FloatBasis identity{1,0,0,0,1,0,0,0,1};
    supercan::CollisionGeometry mesh;
    SlFixture() {
        descriptor.indices=std::as_bytes(std::span(indices));
        descriptor.vertices=std::as_bytes(std::span(vertices));
        descriptor.triangle_count=2; descriptor.vertex_count=6;
        descriptor.no_leaf=true; // Fixture supplies explicit positive/negative tagged children.
        descriptor.vertex_stride=sizeof(supercan::FloatVector);
        descriptor.nodes=std::span(nodes).first(1); descriptor.root={0,false};
        nodes[0].center={.5f,.5f,.5f}; nodes[0].extent={.5f,.5f,.5f};
        nodes[0].children={supercan::CollisionMeshRef{0,true},supercan::CollisionMeshRef{1,true}};
        nodes[1].center={.5f,.5f,0}; nodes[1].extent={.5f,.5f,0};
        nodes[1].leaf=true; nodes[1].triangle=0;
        nodes[2].center={.5f,.5f,1}; nodes[2].extent={.5f,.5f,0};
        nodes[2].leaf=true; nodes[2].triangle=1;
        state.mesh=&descriptor; state.workspace=&workspace;
        mesh.type=7; mesh.position=&origin; mesh.basis=&identity; mesh.mesh=&state;
    }
    void mode(unsigned value) {
        descriptor.quantized=(value&1)!=0; descriptor.no_leaf=(value&2)!=0;
        descriptor.nodes=std::span(nodes).first(descriptor.no_leaf?1:3);
        descriptor.center_scale={.5f,.5f,.5f}; descriptor.extent_scale={.5f,.5f,.5f};
        for (auto& n:nodes) for (unsigned j=0;j<3;++j) {
            n.quantized_center[j]=static_cast<std::int16_t>(n.center[j]*2);
            n.quantized_extent[j]=static_cast<std::uint16_t>(n.extent[j]*2);
        }
        if (descriptor.no_leaf)
            nodes[0].children={supercan::CollisionMeshRef{0,true},supercan::CollisionMeshRef{1,true}};
        else
            nodes[0].children={supercan::CollisionMeshRef{1,false},supercan::CollisionMeshRef{2,false}};
    }
};
int sl_bulk_calls=0, sl_bulk_count=0, sl_detail_calls=0, sl_accept_calls=0;
int sl_bulk(supercan::CollisionGeometry&,supercan::CollisionGeometry&,std::uint32_t*,std::int32_t n) {
    ++sl_bulk_calls; sl_bulk_count=n; return 0;
}
int sl_detail_reject(supercan::CollisionGeometry&,supercan::CollisionGeometry&,std::uint32_t,
                     std::uint32_t,std::uint32_t) { ++sl_detail_calls; return 0; }
int sl_accept(supercan::CollisionGeometry&,supercan::CollisionGeometry&,std::uint32_t) {
    ++sl_accept_calls; return 1;
}
int sl_detail_change(supercan::CollisionGeometry& a,supercan::CollisionGeometry&,std::uint32_t,
                     std::uint32_t,std::uint32_t) {
    a.mesh->workspace->line_hits.data[0]=1; return 1;
}
int sl_accept_change(supercan::CollisionGeometry& a,supercan::CollisionGeometry&,std::uint32_t id) {
    sl_check(id==1,"acceptance reloads ID after detailed callback");
    auto& data=a.mesh->workspace->line_hits.data;
    data[0]=0; data[1]=std::bit_cast<std::uint32_t>(.5f); return 1;
}
int sl_bulk_mutate(supercan::CollisionGeometry& a,supercan::CollisionGeometry&,
                   std::uint32_t* ids,std::int32_t count) {
    sl_check(count==2,"bulk count snapshot");
    const auto first=ids[0];ids[0]=ids[1];ids[1]=first;
    a.mesh->sphere_caches[0].candidates.count=0;
    // Moving the outer records must not invalidate their independent ID buffers.
    a.mesh->sphere_caches.reserve(a.mesh->sphere_caches.capacity()+1);
    static const supercan::FloatVector moved{100,100,100};
    a.position=&moved;
    return 0;
}
void mesh_sphere_line_checks() {
    using namespace supercan;
    using namespace supercan::collision_mesh_detail;
    for (unsigned mode=0;mode<4;++mode) for (unsigned box=0;box<2;++box) {
        SlFixture f; f.mode(mode);
        f.workspace.sphere_query.flags=box?0x12U:0x2U;
        FloatVector p{.25f,.25f,1.5f};
        CollisionGeometry sphere; sphere.type=0; sphere.position=&p; sphere.basis=&f.identity;
        sphere.parameters[0]=2;
        f.state.bulk=sl_bulk; sl_bulk_calls=0;
        std::array<CollisionContact,3> out{};
        for(auto& c:out) { c.pad0c=0x13579bdf; c.pad1c=0x2468ace0;
                           c.a=std::uint32_t{91}; c.b=std::uint32_t{93}; c.depth=41; }
        sl_check(kernel_100bb900(f.mesh,sphere,65536,out.data())==0,"sphere low16 zero");
        sl_check(sl_bulk_calls==1 && sl_bulk_count==2,"sphere bulk sees N rather than K");
        sl_check(out[0].depth==41 && out[0].pad0c==0x13579bdf,"sphere K0 untouched");
        sl_check(kernel_100bb900(f.mesh,sphere,2,out.data())==1,"sphere aggregate return");
        sl_check(out[1].depth==1.5f && out[1].pad0c==0 && out[1].pad1c==0,
                 "sphere second physical contact written");
        sl_check(std::get<std::uint32_t>(out[1].a)==91 && std::get<std::uint32_t>(out[1].b)==93,
                 "sphere later metadata untouched");
        sl_check(out[0].normal[2]==-1 && out[0].depth==1.f,"sphere weighted aggregate");
        f.state.sphere_cache_enabled=true;
        kernel_100bb900(f.mesh,sphere,0,out.data());
        auto tests=f.workspace.sphere_query.node_tests;
        sl_check(tests>0 && f.state.sphere_caches.size()==1,"sphere persistent cache constructed");
        kernel_100bb900(f.mesh,sphere,0,out.data());
        sl_check(f.workspace.sphere_query.node_tests==0 && f.state.sphere_caches.size()==1,
                 "sphere transformed containment reuses first cache");
        f.state.sphere_caches.emplace_back();f.state.sphere_caches.back().key=&sphere;
        f.state.sphere_caches.back().radius_squared=17;
        kernel_100bb900(f.mesh,sphere,0,out.data());
        sl_check(f.state.sphere_caches.size()==2 && f.state.sphere_caches.back().radius_squared==17,
                 "sphere cache selects first matching key without eviction");
    }
    for (unsigned mode=0;mode<4;++mode) for (float bound:{3.f,std::numeric_limits<float>::max()}) {
        SlFixture f; f.mode(mode);
        FloatVector p{.25f,.25f,2}; FloatBasis down{1,0,0,0,1,0,0,0,-1};
        CollisionGeometry line; line.type=5; line.position=&p; line.basis=&down;
        line.parameters[0]=bound; line.flags=1U<<18;
        std::array<CollisionContact,2> out{}; out[0].pad1c=0x2468ace0;
        f.state.bulk=sl_bulk; sl_bulk_calls=0;
        sl_check(kernel_100c8100(f.mesh,line,2,out.data())==1,"line nearest preselection");
        sl_check(out[0].depth==1 && out[0].point[2]==1 && out[0].normal[2]==-1,
                 "line machine hit and negative cross");
        sl_check(std::get<std::uint32_t>(out[0].a)==1 && std::get<std::uint32_t>(out[0].b)==1,
                 "line triangle ID occupies both slots");
        sl_check(out[0].pad0c==0 && out[0].pad1c==0x2468ace0,"line normal pad untouched");
        f.state.line=sl_detail_reject; f.state.accept=sl_accept;
        sl_detail_calls=sl_accept_calls=0;
        sl_check(kernel_100c8100(f.mesh,line,2,out.data())==0,"rejected nearest no retraverse");
        sl_check(sl_detail_calls==1 && sl_accept_calls==0 && sl_bulk_calls==0,
                 "line detailed filter precedes acceptance and no bulk");
        f.state.line=nullptr; f.state.accept=nullptr; line.flags=1U<<16;
        sl_check(kernel_100c8100(f.mesh,line,2,out.data())==1 && out[0].depth==2,
                 "line first hit retains tree order not nearest");
        f.state.line=sl_detail_change; f.state.accept=sl_accept_change;
        sl_check(kernel_100c8100(f.mesh,line,1,out.data())==1 &&
                 std::get<std::uint32_t>(out[0].a)==1 && out[0].depth==.5f,
                 "line saves ID before acceptance and reloads t afterwards");
    }
    {
        SlFixture f;
        FloatVector p{.25f,.25f,1.5f};
        CollisionGeometry sphere;sphere.type=0;sphere.position=&p;sphere.basis=&f.identity;
        sphere.parameters[0]=2;
        f.state.sphere_cache_enabled=true;f.state.bulk=sl_bulk_mutate;
        std::array<CollisionContact,2> out{};
        sl_check(kernel_100bb900(f.mesh,sphere,2,out.data())==1 && out[1].depth==.5f,
                 "sphere bulk precedes contacts, retained count and transform pointers survive");
    }
    {
        SlFixture f;
        FloatVector p{.25f,.25f,.25f};
        CollisionGeometry sphere; sphere.type=0;sphere.position=&p;sphere.basis=&f.identity;
        sphere.parameters[0]=.25f;
        CollisionContact out{};out.depth=41;
        sl_check(kernel_100bb900(f.mesh,sphere,1,&out)==1 && out.depth==0 && out.normal[2]==-1,
                 "bb250 plane and distance tangency survive equality");
        p[2]=-.25f;out.depth=41;
        sl_check(kernel_100bb900(f.mesh,sphere,1,&out)==0 && out.depth==41,
                 "bb250 negative plane rejects before contact writes");
        for(auto& v:f.vertices)v={0,0,0};
        p={0,0,0};sphere.parameters[0]=std::numeric_limits<float>::max();
        sl_check(kernel_100bb900(f.mesh,sphere,1,&out)==1 && std::isnan(out.normal[2]),
                 "bb250 FLT_MAX determinant sentinel is not a fake degenerate miss");
    }
    {
        SlFixture f;
        FloatVector p{.25f,.25f,0};
        CollisionGeometry line;line.type=5;line.position=&p;line.basis=&f.identity;
        line.parameters[0]=.5f;
        CollisionContact out{};out.depth=41;
        sl_check(kernel_100c8100(f.mesh,line,1,&out)==0 && out.depth==41,
                 "line t sign-bit gate rejects negative zero");
    }
    {
        // e0dd0: upward ray gives det=-1 for the independent +Z triangles;
        // bit17 culling rejects, double-sided accepts. Bounded walkers require
        // unsigned tBits<boundBits, so t=1 needs the next bound word to survive.
        SlFixture f;
        FloatVector p{.25f,.25f,-1};
        CollisionGeometry line;line.type=5;line.position=&p;line.basis=&f.identity;
        line.parameters[0]=3;line.flags=1U<<17;
        std::array<CollisionContact,2> out{};out[0].depth=41;
        sl_check(kernel_100c8100(f.mesh,line,2,out.data())==0 && out[0].depth==41,
                 "line culling rejects the actual backface without output");
        line.flags=0;
        sl_check(kernel_100c8100(f.mesh,line,2,out.data())==2 &&
                 out[0].depth==1 && out[1].depth==2,
                 "double-sided line accepts both actual backfaces in source order");
        line.parameters[0]=1;
        sl_check(kernel_100c8100(f.mesh,line,2,out.data())==0,
                 "line strict upper parameter rejects equality");
        line.parameters[0]=0x1.000002p0f;
        sl_check(kernel_100c8100(f.mesh,line,2,out.data())==1 && out[0].depth==1,
                 "line next upper parameter word accepts the boundary hit");
        p[2]=2;FloatBasis down{1,0,0,0,1,0,0,0,-1};
        line.basis=&down;line.parameters[0]=3;line.flags=(1U<<17)|(1U<<18);
        sl_check(kernel_100c8100(f.mesh,line,2,out.data())==1 &&
                 out[0].depth==1 && std::get<std::uint32_t>(out[0].a)==1,
                 "line culling accepts the frontface and nearest preselection");
    }
}
