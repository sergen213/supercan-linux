// Independent coordinates and expected words from pair_77 probe definitions.
void mesh_pair_checks() {
    using namespace supercan;
    std::array<FloatVector, 6> vertices{{{0,0,0},{2,0,0},{0,2,0},
                                       {100,100,0},{102,100,0},{100,102,0}}};
    std::array<std::array<std::uint32_t,3>,2> indices{{{0,1,2},{3,4,5}}};
    IndexedCollisionMesh ma;
    ma.no_leaf=true; // Explicit supplied mode2 hierarchy, independent of factory defaults.
    ma.vertices=std::as_bytes(std::span(vertices));
    ma.indices=std::as_bytes(std::span(indices));
    ma.vertex_stride=sizeof(FloatVector); ma.index_stride=sizeof(indices[0]);
    ma.vertex_count=6; ma.triangle_count=2;
    ma.previous_matrix={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    std::array<CollisionMeshNode,1> nodes{};
    nodes[0].center={51,51,0}; nodes[0].extent={51,51,0};
    nodes[0].children={CollisionMeshRef{0,true},CollisionMeshRef{1,true}};
    ma.nodes=nodes; ma.root={0,false};
    auto mb=ma;
    auto indices_b=indices; mb.indices=std::as_bytes(std::span(indices_b));
    CollisionMeshWorkspace workspace;
    CollisionMeshState sa,sb; sa.mesh=&ma; sb.mesh=&mb;
    sa.workspace=&workspace; sb.workspace=&workspace;
    FloatVector position{}; FloatBasis basis{1,0,0,0,1,0,0,0,1};
    CollisionGeometry a,b; a.type=b.type=7; a.mesh=&sa; b.mesh=&sb;
    a.position=b.position=&position; a.basis=b.basis=&basis;
    std::array<CollisionContact,4> contacts{};
    int count=dispatch_collision(a,b,4,contacts);
    check(count==2,"77 coplanar N=2 count");
    check(contacts[0].point[0]==static_cast<float>(2.0L/3.0L),"77 source centroid x");
    check(contacts[0].point[1]==static_cast<float>(2.0L/3.0L),"77 source centroid y");
    check(contacts[0].normal[2]==-1 && contacts[0].depth==0,"77 source zero depth");
    check(std::get<const CollisionGeometry*>(contacts[0].a)==&a,"77 pointer A slot");
    check(std::get<const CollisionGeometry*>(contacts[0].b)==&b,"77 pointer B slot");
    check(workspace.mesh_pairs.count==4,"77 candidates not contact capacity");
    // Reversed B winding changes only the source B normal orientation.
    std::swap(indices_b[0][1],indices_b[0][2]);
    count=dispatch_collision(a,b,4,contacts);
    check(count==2 && contacts[0].normal[2]==1 && contacts[0].depth==0,"77 reversed B winding");
    check(dispatch_collision(a,b,65536,contacts)==0,"77 low16 capacity");
    // A singleton lacks the original 77 query root; it is not a fake leaf tree.
    auto single=ma; single.triangle_count=1; single.singleton=true; single.nodes={};
    sa.mesh=&single;
    bool unavailable=false;
    try { (void)dispatch_collision(a,b,4,contacts); }
    catch (const std::domain_error&) { unavailable=true; }
    check(unavailable && a.mesh==&sa && sa.mesh==&single && b.mesh==&sb,"77 unavailable singleton preserves borrowed inputs");
    // Actual c4680 ignored second-selector boundary, exposed by source double alias.
    std::array<std::array<double,3>,6> da{{{1,1,-1},{1,1,1},{1,1,0},
                                         {100,100,0},{102,100,0},{100,102,0}}};
    std::array<std::array<double,3>,6> db{{{0,0,0},{4,0,0},{0,4,0},
                                         {100,100,0},{102,100,0},{100,102,0}}};
    std::array<CollisionMeshNode,3> leaves{};
    for(auto& node:leaves) { node.center={51,51,0}; node.extent={52,52,2}; }
    leaves[0].children={CollisionMeshRef{1,false},CollisionMeshRef{2,false}};
    leaves[1].leaf=leaves[2].leaf=true; leaves[1].triangle=0; leaves[2].triangle=1;
    auto degenerate_a=ma,degenerate_b=ma;
    degenerate_a.no_leaf=degenerate_b.no_leaf=false;
    degenerate_a.vertices_float=degenerate_b.vertices_float=false;
    degenerate_a.vertex_stride=degenerate_b.vertex_stride=24;
    degenerate_a.vertices=std::as_bytes(std::span(da));
    degenerate_b.vertices=std::as_bytes(std::span(db));
    degenerate_a.nodes=degenerate_b.nodes=leaves;
    sa.mesh=&degenerate_a; sb.mesh=&degenerate_b; unavailable=false;
    try { (void)dispatch_collision(a,b,4,contacts); }
    catch(const std::domain_error&) { unavailable=true; }
    check(unavailable,"77 ignored coplanar second interval is unavailable input state");
    check(sa.mesh==&degenerate_a && sb.mesh==&degenerate_b && a.mesh==&sa && b.mesh==&sb,
          "77 undefined interval preserves borrowed state");
    // N=2 independent tagged trees, identical triangles: all four pairs pass.
    std::array<std::array<std::uint32_t,3>,2> repeated{{{0,1,2},{0,1,2}}};
    constexpr std::array<std::array<std::uint32_t,8>,4> expected{{
        {1,1,1,0,0,1,0,0}, {1,1,0,1,1,0,0,0},
        {0,0,0,1,1,0,1,1}, {0,0,0,1,1,0,1,1}}};
    for(unsigned mode=0;mode<4;++mode) {
        std::array<CollisionMeshNode,3> tree_nodes{};
        for(auto& node:tree_nodes) {
            node.extent={10,10,10}; node.quantized_extent={10,10,10};
        }
        const bool no_leaf=(mode&2)!=0;
        tree_nodes[0].children=no_leaf?
            std::array<CollisionMeshRef,2>{CollisionMeshRef{0,true},CollisionMeshRef{1,true}}:
            std::array<CollisionMeshRef,2>{CollisionMeshRef{1,false},CollisionMeshRef{2,false}};
        tree_nodes[1].leaf=tree_nodes[2].leaf=true;
        tree_nodes[1].triangle=0; tree_nodes[2].triangle=1;
        auto mode_a=ma; mode_a.indices=std::as_bytes(std::span(repeated));
        mode_a.quantized=(mode&1)!=0; mode_a.no_leaf=no_leaf;
        mode_a.center_scale=mode_a.extent_scale={1,1,1};
        mode_a.nodes=std::span(tree_nodes).first(no_leaf?1:3);
        auto mode_b=mode_a; sa.mesh=&mode_a; sb.mesh=&mode_b;
        check(dispatch_collision(a,b,1,contacts)==1,"77 mode contact limit");
        check(workspace.mesh_pairs.count==8,"77 NA*NB candidates independent of K");
        for(unsigned i=0;i<8;++i)
            check(workspace.mesh_pairs.data[i]==expected[mode][i],"77 exact mode candidate word order");
    }
}
