// Independent contracts: c8780 full-capacity precedes duplicate scanning;
// c3100/c1c10 preserve pads and emit B,A; c20b0 feature mask 0 keeps plane ID1.
int mesh_box_accept_count = 0;
int mesh_box_deepen(supercan::CollisionGeometry& a,supercan::CollisionGeometry&,std::uint32_t) {
    if (++mesh_box_accept_count == 2) (*const_cast<supercan::FloatVector*>(a.position))[2] = 0x1p-12f;
    return 1;
}
void mesh_box_axial_checks() {
    using namespace supercan;
    const std::array<std::array<float,4>,3> vertices{{{-4,-4,0,0},{4,-4,0,0},{0,4,0,0}}};
    const std::array<std::uint32_t,6> indices{{0,1,2,0,1,2}};
    IndexedCollisionMesh mesh;
    mesh.vertices = std::as_bytes(std::span(vertices));
    mesh.indices = std::as_bytes(std::span(indices));
    mesh.vertex_count = 3;
    mesh.triangle_count = 2;
    auto tree = build_collision_mesh_tree(mesh);
    tree.bind(mesh);
    CollisionMeshWorkspace workspace;
    workspace.box_query.flags |= 0x10U;
    CollisionMeshState state;
    state.mesh = &mesh;
    state.workspace = &workspace;
    FloatVector mesh_position{0,0,0}, body_position{0,0,0.5f};
    FloatBasis basis{1,0,0,0,1,0,0,0,1};
    CollisionGeometry a;
    a.type = 7; a.position = &mesh_position; a.basis = &basis; a.mesh = &state;
    CollisionGeometry b;
    b.type = 1; b.position = &body_position; b.basis = &basis;
    b.parameters = {2,2,2,0};
    std::array<CollisionContact,8> out;
    auto fill = [&] {
        for (auto& c : out) c = {{17,19,23},0x13579bdfU,{29,31,37},0x2468ace0U,
                                41,std::uint32_t{7},std::uint32_t{9}};
    };
    fill();
    const auto n = dispatch_collision(a,b,1,out);
    check(n == 1, "box capacity-one manifold");
    check(out[0].pad0c == 0 && out[0].pad1c == 0, "box zero pads");
    check(std::get<const CollisionGeometry*>(out[0].a) == &a &&
          std::get<const CollisionGeometry*>(out[0].b) == &b, "box A/B metadata");
    check(out[1].point == FloatVector{17,19,23}, "box full capacity write bound");
    check(workspace.box_query.candidates->count == 2, "candidate N is not contact K");
    fill();
    check(dispatch_collision(a,b,0,out) == 0 && out[0].depth == 41,
          "box capacity zero still performs candidates without writes");
    state.accept = mesh_box_deepen;
    mesh_box_accept_count = 0;
    fill();
    check(dispatch_collision(a,b,1,out) == 1 && out[0].depth == .5f &&
          mesh_box_accept_count == 2, "box full capacity blocks deeper duplicate but not callback");
    mesh_position[2] = 0;
    mesh_box_accept_count = 0;
    fill();
    check(dispatch_collision(a,b,8,out) == 4 && out[0].depth == .5f + 0x1p-12f,
          "box deeper duplicate updates depth and observes saved transform pointee");
    mesh_position[2] = 0;
    state.accept = nullptr;
    state.box_cache_enabled = true;
    fill();
    dispatch_collision(a,b,8,out);
    check(state.box_caches.size() == 1 && state.box_caches[0].inflation == 1.1f,
          "box cache constructs source inflation and B identity");
    fill();
    dispatch_collision(a,b,8,out);
    check(state.box_caches.size() == 1 && (workspace.box_query.flags&12U) == 12U,
          "persistent first-B containment cache preserves candidates");
    state.box_cache_enabled = false;
    const std::array<std::uint8_t,2> features{{0,0}};
    mesh.features = features;
    b.type = 2; b.parameters = {1,0,0,0};
    fill();
    check(dispatch_collision(a,b,8,out) == 1, "axial coincident endpoints deduplicate");
    check(out[0].pad0c == 0x13579bdfU && out[0].pad1c == 0x2468ace0U,
          "axial pad words untouched");
    check(std::get<const CollisionGeometry*>(out[0].a) == &b &&
          std::get<const CollisionGeometry*>(out[0].b) == &a, "axial B/A metadata");
    check(out[1].point == FloatVector{17,19,23}, "axial inactive records not emitted");
    check(workspace.axial_kernel.temporary == nullptr, "axial temporary released");
    state.box_cache_enabled = true;
    auto other_axial = b;
    fill();
    dispatch_collision(a,other_axial,8,out);
    check(state.box_caches.size() == 2 && state.box_caches[1].inflation == 1 &&
          state.box_caches[1].key == &other_axial, "new axial cache overrides constructor inflation to one");
    state.box_cache_enabled = false;
    const auto selected_nodes = mesh.nodes;
    const auto selected_root = mesh.root;
    const bool selected_no_leaf = mesh.no_leaf;
    // Supplied no-filter mode bypasses leaf predicates; clearing it exercises exact singleton.
    workspace.box_query.flags &= ~0x10U;
    mesh.singleton = true;
    mesh.triangle_count = 1;
    mesh.nodes = {};
    mesh.root = {};
    mesh.no_leaf = false;
    mesh.features = std::span(features).first(1);
    fill();
    check(dispatch_collision(a,b,1,out) == 1 && workspace.box_query.triangle_tests == 1,
          "exact singleton axial feature-zero plane schedule");
    check(std::bit_cast<std::uint32_t>(workspace.axial_kernel.lanes[0x12c/4]) == 1,
          "feature-zero retains only unconditional axis one");
    FloatVector far{0,0,100};
    b.position = &far;
    fill();
    check(dispatch_collision(a,b,8,out) == 0 && out[0].depth == 41 &&
          workspace.axial_kernel.temporary == nullptr, "axial query miss RAII release");
    b.position = &body_position;
    mesh.singleton = false;
    mesh.triangle_count = 2;
    mesh.features = features;
    mesh.nodes = selected_nodes;
    mesh.root = selected_root;
    mesh.no_leaf = selected_no_leaf;
    workspace.box_query.flags |= 0x10U;
    std::array<CollisionMeshNode,1> partial;
    partial[0].center = {0,0,0};
    partial[0].extent = {0,0,0};
    partial[0].children[0] = {0,true,false};
    partial[0].children[1] = {0,false,true};
    const auto original_nodes = mesh.nodes;
    const bool original_quantized = mesh.quantized, original_no_leaf = mesh.no_leaf;
    mesh.quantized = false;
    mesh.no_leaf = true;
    mesh.nodes = partial;
    mesh.root = {0,false,false};
    bool unavailable = false;
    try { dispatch_collision(a,b,8,out); }
    catch (const std::domain_error&) { unavailable = true; }
    check(unavailable && a.mesh == &state && a.position == &mesh_position && a.basis == &basis,
          "source null read throws rather than fake miss and preserves borrowed state");
    mesh.nodes = original_nodes;
    mesh.quantized = original_quantized;
    mesh.no_leaf = original_no_leaf;
    mesh.triangle_count = 3;
    fill();
    bool rejected = false;
    try { dispatch_collision(a,b,8,out); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected && a.mesh == &state && a.position == &mesh_position && a.basis == &basis,
          "descriptor boundary preserves borrowed state");
}
