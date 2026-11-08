template<class Function>
void builder_rejects(Function&& function, const char* message) {
    try { function(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error(message);
}

void mesh_builder_checks() {
    using namespace supercan;
    std::array<std::array<float, 4>, 5> vertices{{
        {0,0,0,99}, {3,0,0,99}, {1,0,0,99}, {2,0,0,99}, {100,0,0,99}}};
    std::array<std::array<std::uint32_t, 3>, 4> indices{{
        {0,0,0}, {1,1,1}, {2,2,2}, {3,3,3}}};
    IndexedCollisionMesh mesh;
    mesh.vertices = std::as_bytes(std::span(vertices));
    mesh.indices = std::as_bytes(std::span(indices));
    mesh.vertex_count = 5;
    mesh.triangle_count = 4;
    auto tree = build_collision_mesh_tree(mesh);
    check(tree.nodes.size() == 3, "selected builder internal node count");
    check(tree.nodes[0].children[0].index == 1 && !tree.nodes[0].children[0].primitive
          && tree.nodes[0].children[1].index == 2 && !tree.nodes[0].children[1].primitive,
          "selected builder positive DFS packing");
    check(tree.nodes[1].children[0].primitive && tree.nodes[1].children[0].index == 1
          && tree.nodes[1].children[1].primitive && tree.nodes[1].children[1].index == 3
          && tree.nodes[2].children[0].primitive && tree.nodes[2].children[0].index == 2
          && tree.nodes[2].children[1].primitive && tree.nodes[2].children[1].index == 0,
          "selected builder unstable suffix retains original ordinal DFS order");
    check(tree.nodes[0].center == FloatVector{1.5f,0,0}
          && tree.nodes[0].extent == FloatVector{1.5f,10,10},
          "selected indexed bounds and packed zero extent replacement");
    check(tree.center == FloatVector{50,0,0} && tree.extent == FloatVector{50,0,0},
          "binder bounds include unreferenced global vertices without packed inflation");
    tree.bind(mesh);
    check(!mesh.quantized && mesh.no_leaf && mesh.nodes.size() == 3
          && mesh.center == tree.center && mesh.extent == tree.extent,
          "tree binding selects float no-leaf and separate global bounds");
    CollisionMeshWorkspace workspace;
    CollisionMeshState state;
    state.mesh = &mesh;
    state.workspace = &workspace;
    validate_collision_mesh(state);
    check(mesh.previous_matrix == std::array<float,16>{}, "terrain previous matrix remains zero");

    auto bad = mesh;
    bad.indices = bad.indices.first(11);
    state.mesh = &bad;
    builder_rejects([&] { validate_collision_mesh(state); }, "short triangle records accepted");
    bad = mesh;
    bad.vertex_stride = -16;
    builder_rejects([&] { validate_collision_mesh(state); }, "negative descriptor stride accepted");
    bad = mesh;
    bad.vertex_stride = 8;
    builder_rejects([&] { validate_collision_mesh(state); }, "undersized descriptor stride accepted");
    bad = mesh;
    bad.vertices = bad.vertices.first(12);
    builder_rejects([&] { validate_collision_mesh(state); }, "short global vertex records accepted");
    bad = mesh;
    bad.vertex_count = 3;
    builder_rejects([&] { validate_collision_mesh(state); }, "out of range original vertex index accepted");
    auto broken_nodes = tree.nodes;
    bad = mesh;
    bad.nodes = broken_nodes;
    broken_nodes[0].children[0] = {0,false};
    builder_rejects([&] { validate_collision_mesh(state); }, "hierarchy cycle accepted");
    broken_nodes = tree.nodes;
    broken_nodes[1].children[1] = broken_nodes[1].children[0];
    builder_rejects([&] { validate_collision_mesh(state); }, "repeated primitive ordinal accepted");
    broken_nodes = tree.nodes;
    broken_nodes[0].children[0] = {7,false};
    builder_rejects([&] { validate_collision_mesh(state); }, "out of range hierarchy node accepted");
    broken_nodes = tree.nodes;
    broken_nodes[1].leaf = true;
    builder_rejects([&] { validate_collision_mesh(state); }, "no-leaf hierarchy contains leaf node");
    broken_nodes = tree.nodes;
    broken_nodes[0].children[0].null = true;
    validate_collision_mesh(state); // Mode2 source explicitly permits a supplied null branch.
    broken_nodes[0].children[0].primitive = true;
    builder_rejects([&] { validate_collision_mesh(state); }, "null primitive reference accepted");
    bad = mesh;
    std::array<CollisionMeshNode,7> with_leaves{};
    for (std::size_t i = 0; i < 3; ++i) with_leaves[i] = tree.nodes[i];
    with_leaves[1].children = {{{3,false},{4,false}}};
    with_leaves[2].children = {{{5,false},{6,false}}};
    for (std::size_t i = 0; i < 4; ++i) {
        with_leaves[i+3].leaf = true;
        with_leaves[i+3].triangle = tree.nodes[1+i/2].children[i%2].index;
    }
    for (unsigned mode = 0; mode < 4; ++mode) {
        bad.quantized = (mode & 1) != 0;
        bad.no_leaf = (mode & 2) != 0;
        bad.nodes = bad.no_leaf ? std::span<const CollisionMeshNode>(tree.nodes)
                               : std::span<const CollisionMeshNode>(with_leaves);
        validate_collision_mesh(state);
    }
    bad = mesh;
    bad.root.null = true;
    bad.nodes = {};
    validate_collision_mesh(state);
    bad.quantized = true;
    bool unavailable = false;
    try { validate_collision_mesh(state); }
    catch (const std::domain_error&) { unavailable = true; }
    check(unavailable, "quantized null source read fabricated a safe node");
    bad = mesh;
    std::array<std::uint8_t,1> short_features{};
    bad.features = short_features;
    builder_rejects([&] { validate_collision_mesh(state); }, "truncated feature table accepted");
    std::array<std::array<float,4>,2> precision_vertices{{{-1,-1,1,0},{1,1,-1,0}}};
    std::array<std::array<std::uint32_t,3>,2> precision_indices{{{0,0,0},{1,1,1}}};
    IndexedCollisionMesh precision_mesh;
    precision_mesh.vertices = std::as_bytes(std::span(precision_vertices));
    precision_mesh.indices = std::as_bytes(std::span(precision_indices));
    precision_mesh.triangle_count = precision_mesh.vertex_count = 2;
    const auto precision_tree = build_collision_mesh_tree(precision_mesh);
    check(precision_tree.nodes[0].children[0].primitive
          && precision_tree.nodes[0].children[0].index == 0,
          "PC64 selected variance lost unspilled Z or rounded-third callback precision");

    mesh = {};
    mesh.vertices = std::as_bytes(std::span(vertices));
    mesh.indices = std::as_bytes(std::span(indices)).first(12);
    mesh.vertex_count = 5;
    mesh.triangle_count = 1;
    auto single = build_collision_mesh_tree(mesh);
    check(single.singleton && single.nodes.empty(), "singleton constructed fabricated nodes");
    single.bind(mesh);
    check(mesh.singleton && !mesh.quantized && !mesh.no_leaf,
          "fresh singleton fabricated quantized or no-leaf factory flags");
    state.mesh = &mesh;
    validate_collision_mesh(state);
    mesh.triangle_count = 0;
    builder_rejects([&] { build_collision_mesh_tree(mesh); }, "empty descriptor built a fake tree");

    mesh.triangle_count = 4;
    mesh.indices = std::as_bytes(std::span(indices));
    for (auto& triplet : indices) triplet = {0,0,0};
    auto coincident = build_collision_mesh_tree(mesh);
    check(coincident.nodes.size() == 3
          && coincident.nodes[0].children[0].index == 1
          && coincident.nodes[0].children[1].index == 2
          && coincident.nodes[1].children[0].primitive && coincident.nodes[1].children[0].index == 0
          && coincident.nodes[1].children[1].primitive && coincident.nodes[1].children[1].index == 1
          && coincident.nodes[2].children[0].primitive && coincident.nodes[2].children[0].index == 2
          && coincident.nodes[2].children[1].primitive && coincident.nodes[2].children[1].index == 3,
          "coincident triangles must force floor-half subdivision");
    for (const auto& node : coincident.nodes)
        check(node.extent == FloatVector{10,10,10}, "coincident packed extent replacement");
    coincident.bind(mesh);
    check(mesh.singleton, "rebind silently cleared source singleton bit");
    state.mesh = &mesh;
    validate_collision_mesh(state);

    CollisionCandidateBuffer candidates;
    collision_mesh_detail::candidate_append(candidates, 11);
    check(candidates.count == 1 && candidates.data.size() == 2, "candidate initial capacity");
    candidates.data[1] = 77;
    candidates.count = 0;
    collision_mesh_detail::candidate_append(candidates, 22);
    check(candidates.data.size() == 2 && candidates.data[1] == 77,
          "candidate count reset discarded retained spare words");
    collision_mesh_detail::candidate_append(candidates, 33);
    collision_mesh_detail::candidate_append(candidates, 44);
    check(candidates.count == 3 && candidates.data.size() == 4
          && candidates.data[0] == 22 && candidates.data[1] == 33 && candidates.data[2] == 44,
          "candidate multiplicative growth changed live words");

    std::array<std::array<double,3>, 1> doubles{{{1.0+0x1p-25,2,3}}};
    std::array<std::uint32_t,3> triple{0,0,0};
    IndexedCollisionMesh double_mesh;
    double_mesh.indices = std::as_bytes(std::span(triple));
    double_mesh.vertices = std::as_bytes(std::span(doubles));
    double_mesh.triangle_count = double_mesh.vertex_count = 1;
    double_mesh.vertices_float = false;
    double_mesh.vertex_stride = 24;
    const auto local = collision_mesh_detail::local_triangle(double_mesh, 0, workspace);
    check(local[0] == FloatVector{1,2,3} && workspace.double_scratch == local,
          "double triangle does not narrow through shared float scratch");
    doubles[0] = {4,5,6};
    collision_mesh_detail::local_triangle(double_mesh, 0, workspace);
    check(workspace.double_scratch[0] == FloatVector{4,5,6} && local[0] == FloatVector{1,2,3},
          "double scratch overwrite and by-value return contract");
    doubles[0] = {4,5,1.0+0x1p-25};
    auto double_tree = build_collision_mesh_tree(double_mesh);
    check(double_tree.center[2] == 1 && double_tree.extent[2] == -0x1p-26f,
          "binder double Z minimum lost retained precision or negative extent");
    doubles[0] = {0,1,1};
    CollisionMeshState world_state;
    world_state.mesh = &double_mesh;
    world_state.workspace = &workspace;
    const FloatVector translation{-16777216,0,0};
    const FloatBasis transform{0,1,16777216, 0,1,0, 0,0,1};
    CollisionGeometry world_geometry;
    world_geometry.mesh = &world_state;
    world_geometry.position = &translation;
    world_geometry.basis = &transform;
    check(collision_mesh_detail::world_triangle(world_geometry, 0)[0] == FloatVector{0,1,1},
          "world triangle fused rotation with translation or changed matrix layout");
}
