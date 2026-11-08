#include "game/skeleton.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace supercan;
using Matrix = std::array<float,16>;
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
void near(float actual, float expected, const char* message) {
    check(std::abs(actual-expected)<.00001f,message);
}
template<class Function> void rejects(Function function) {
    bool rejected=false;
    try { function(); } catch (const std::runtime_error&) { rejected=true; }
    check(rejected,"invalid skeletal input accepted");
}
Matrix identity() {
    Matrix result{};
    result[0]=result[5]=result[10]=result[15]=1;
    return result;
}
Matrix translation(float x) { auto result=identity(); result[12]=x; return result; }
Model fixture() {
    Model model;
    model.bones.resize(5);
    model.authored_influence_count=7;
    model.frame_names={"A","B"};
    model.bone_frames={{{{0,translation(10)},{1,translation(20)}}},
                       {{{1,translation(40)},{2,translation(60)}}}};
    ModelAnimationGroup group;
    group.base={{{2,3,4},{-2,-3,-4}},{{5,6,7},{-5,-6,-7}}};
    group.rigid_bones={0,-1};
    model.animation_groups.push_back(group);
    Mesh mesh;
    mesh.vertices={{{99,99,99},{1,0,0},{.1f,.2f}},
                   {{99,99,99},{1,0,0},{.8f,.9f}},
                   {{99,99,99},{1,0,0},{.3f,.4f}}};
    mesh.source_vertices={{0,0},{0,0},{0,1}};
    model.meshes.push_back(mesh);
    return model;
}
void sparse_and_retained() {
    auto model=fixture();
    auto pose=make_model_skeletal_pose(model);
    check(pose.slots[0][0].local==identity() && pose.slots[1].empty(),"primary identity/lazy lifetime");
    animate_model_bones(model,pose,{1536,0});
    near(pose.slots[0][0].local[12],10,"first-only bone is not dense interpolated");
    near(pose.slots[0][1].local[12],30,"shared bone interpolation");
    near(pose.slots[0][2].local[12],30,"second-only interpolates old local");
    check(pose.slots[0][3].status==0 && pose.hierarchy_dirty,"sparse status/dirty");
    reset_model_bones(model,pose);
    check(pose.hierarchy_dirty && pose.slots[0][1].status==0,"reset does not clear dirty");
    animate_model_bones(model,pose,{1536,0},25600,2);
    near(pose.slots[0][0].local[0],.625f,"retained first-only diagonal");
    near(pose.slots[0][0].local[12],3.75f,"retained first-only translation");
    near(pose.slots[0][1].local[12],22.5f,"retained shared addition");
    near(pose.slots[0][2].local[0],1.375f,"retained second-only adds to untouched old");
    near(pose.slots[0][2].local[12],22.5f,"retained second-only translation");
    reset_model_bones(model,pose);
    animate_model_bones(model,pose,{1024,0},25600,2);
    near(pose.slots[0][0].local[12],7.5f,"retained without second ignores additive");
    near(pose.slots[0][0].local[0],1,"retained without second diagonal");
    reset_model_bones(model,pose);
    pose.slots[0][0].local=translation(2);
    pose.slots[0][1].local=translation(3);
    pose.slots[0][2].local=translation(4);
    pose.slots[0][2].derived=translation(8);
    animate_model_bones(model,pose,{1536,0},0,2);
    near(pose.slots[0][0].local[12],12,"additive first-only");
    near(pose.slots[0][1].local[12],33,"additive saved old shared");
    near(pose.slots[0][2].local[12],36,"additive second-only uses existing derived scratch");
    reset_model_bones(model,pose);
    animate_model_bones(model,pose,{1034,999999});
    check(pose.slots[0][2].status==0,"fraction ten does not dereference second");
    reset_model_bones(model,pose);
    animate_model_bones(model,pose,{1035,2048});
    check(pose.slots[0][2].status==1,"fraction eleven evaluates explicit second");
    reset_model_bones(model,pose);
    animate_model_bones(model,pose,{2560,1024});
    near(pose.slots[0][0].local[12],5,"explicit next overrides adjacent out of bounds");
    rejects([&] { animate_model_bones(model,pose,{2560,0}); });
    rejects([&] { animate_model_bones(model,pose,{0,0}); });
    auto bad=model; bad.bone_frames[0].matrices[0].bone=99;
    rejects([&] { animate_model_bones(bad,pose,{1024,0}); });
}
void matrix_product_store_boundaries() {
    auto model=fixture();
    model.bone_frames[0].matrices={{0,translation(-50331656.f)}};
    model.bone_frames[1].matrices={{0,translation(16777218.f)}};
    auto pose=make_model_skeletal_pose(model);
    // Original scaled-product float stores give -12582914 + 12582914 = 0.
    // Widening both products through the addition would instead give -.5.
    animate_model_bones(model,pose,{1792,0});
    check(pose.slots[0][0].local[12]==0,"fractional matrix products store before addition");

    pose.slots[0][0].local=translation(-50331656.f);
    animate_model_bones(model,pose,{2048,0},25600);
    check(pose.slots[0][0].local[12]==0,"retained matrix products store before addition");

    pose.selected_pose=2048;
    reset_model_bones(model,pose);
    pose.slots[1][0].local=translation(16777218.f);
    pose.slots[0][0].local=translation(-50331656.f);
    blend_model_bone_poses(model,pose,1024,2048,76800);
    check(pose.slots[0][0].local[12]==0,"pose blend matrix products store before addition");
}
void slots_and_hierarchy() {
    auto model=fixture(); auto pose=make_model_skeletal_pose(model);
    pose.selected_pose=2048;
    animate_model_bones(model,pose,{1024,0});
    check(pose.slots[1].size()==5 && pose.slots[1][2].local==Matrix{},"secondary allocation starts zero");
    check(pose.slots[0][0].local==identity(),"selected secondary does not overwrite primary");
    update_model_bone_hierarchy(model,pose);
    check(!pose.hierarchy_dirty && pose.slots[1][0].derived==Matrix{},"hierarchy updates primary only");
    reset_model_bones(model,pose);
    check(pose.slots[1][2].local==identity() && !pose.hierarchy_dirty,"reset selected only/no invented dirty");
    pose.selected_pose=999999;
    animate_model_bones(model,pose,{1024,0});
    check(pose.slots[3].size()==5 && pose.slots[2].empty(),"fourth slot upper clamp");
    blend_model_bone_poses(model,pose,3072,4096,102400);
    check(pose.slots[2].empty(),"blend does not allocate missing destination");
    pose.selected_pose=-1024;
    animate_model_bones(model,pose,{1024,0});
    check(pose.slots[0][0].local[12]==10,"negative selected pose clamps primary");
    pose.slots[3][0].local=translation(1000);
    pose.slots[0][0].local=identity(); pose.slots[0][0].status=0;
    blend_model_bone_poses(model,pose,1024,4096,102297);
    check(pose.slots[0][0].local[12]<1000 && pose.slots[0][0].status==1,"blend below original copy threshold/status OR");
    blend_model_bone_poses(model,pose,1024,4096,102298);
    check(pose.slots[0][0].local==translation(1000),"blend threshold below one copies");
    pose.hierarchy_dirty=false;
    blend_model_bone_poses(model,pose,1024,4096,0);
    check(!pose.hierarchy_dirty,"nonpositive blend skipped");

    // At +2^24 the next float is +2^24+2: own 1 plus parent rounds before root.
    // The opposite signs would give -2^24+1 exactly and would not test the store.
    model.bones[0].position={-16777216,0,0};
    model.bones[1].position={16777216,0,0}; model.bones[1].parent=0;
    model.bones[2].position={1,0,0}; model.bones[2].parent=1;
    pose=make_model_skeletal_pose(model,1024);
    check(pose.slots[0][2].bind_point[0]==0,"bind point own-to-root float store order");
    pose.slots[0][0].local=identity(); pose.slots[0][0].local[0]=2; pose.slots[0][0].status=1;
    pose.slots[0][1].local=translation(3); pose.slots[0][1].status=1;
    pose.hierarchy_dirty=true;
    update_model_bone_hierarchy(model,pose);
    near(pose.slots[0][1].derived[12],6,"local times parent noncommutative order");
    check(pose.slots[0][2].derived==pose.slots[0][1].derived,"unchanged child inherits changed parent");
    check(pose.slots[0][0].status==1 && pose.slots[0][2].status==1 && pose.slots[0][3].status==0,"processed two returns to one");
    auto bad=model; bad.bones[0].parent=2;
    rejects([&] { make_model_skeletal_pose(bad); });
    bad=model; bad.bones[0].parent=99;
    rejects([&] { make_model_skeletal_pose(bad); });
}
void binding_and_sampling() {
    auto model=fixture();
    // Deliberately reverse authored order: the original outer loop is bone order.
    for (unsigned bone=5; bone-- >0;) model.authored_weights.push_back({{0,0},bone,.2f});
    const auto authored=model.authored_weights;
    auto pose=make_model_skeletal_pose(model);
    check(pose.influence_count==4 && pose.bindings[0][0].bones==std::array<std::int32_t,4>{4,3,2,1},"strongest four reverse equal-bone ties");
    for (float value:pose.bindings[0][0].weights) near(value,.25f,"strongest normalization");
    check(model.authored_weights.size()==authored.size() && model.authored_weights[0].bone==4,"authored IDs/order retained");
    auto capped=make_model_skeletal_pose(model,2048);
    check(capped.influence_count==2 && capped.bindings[0][0].weights[2]==0 && capped.bindings[0][0].weights[0]==.5f,"configured cap and unused lanes");
    check(make_model_skeletal_pose(model,-1024).influence_count==4,"signed negative setting converts low byte before cap");
    check(make_model_skeletal_pose(model,-255*1024).influence_count==1,"signed setting low byte one rigid branch");
    check(make_model_skeletal_pose(model,0).influence_count==1,"zero setting selects rigid route");
    check(make_model_skeletal_pose(model,4096,false).influence_count==1,"explicit weighted feature disable");
    auto no_weights=model; no_weights.authored_influence_count=0;
    check(make_model_skeletal_pose(no_weights).influence_count==1,"reader zero count falls back to one");
    auto reader_limited=model; reader_limited.authored_influence_count=3;
    check(make_model_skeletal_pose(reader_limited).influence_count==3,"reader cap precedes runtime cap");
    auto strongest=model;
    strongest.authored_weights={{{0,0},4,.1f},{{0,0},0,.3f},{{0,0},3,.2f},{{0,0},1,.4f},{{0,0},2,.5f}};
    const auto ranked=make_model_skeletal_pose(strongest);
    check(ranked.bindings[0][0].bones==std::array<std::int32_t,4>{2,1,0,3},"strongest selection is not first authored four");
    near(ranked.bindings[0][0].weights[0],.5f/1.4f,"unequal weight normalization");
    auto low=model; low.authored_weights={{{0,0},1,.00001f},{{0,0},2,.00002f}};
    auto low_pose=make_model_skeletal_pose(low);
    check(low_pose.bindings[0][0].weights[0]==1 && low_pose.bindings[0][0].bones[0]==0,"low sum uses base rigid bone");
    check(low_pose.bindings[0][0].weights[1]==.00001f,"low sum leaves other lanes untouched");
    low.authored_weights={{{0,0},1,.0001f}};
    check(make_model_skeletal_pose(low).bindings[0][0].bones[0]==0,"sum exactly original threshold uses rigid fallback");
    low.authored_weights[0].weight=.00010001f;
    check(make_model_skeletal_pose(low).bindings[0][0].bones[0]==1,"sum strictly above threshold normalizes retained bone");
    for (std::size_t bone=0; bone<pose.slots[0].size(); ++bone)
        pose.slots[0][bone].derived=translation(static_cast<float>(bone*10));
    sample_skinned_model_mesh(model,pose,0,model.meshes[0].vertices);
    near(model.meshes[0].vertices[0].position[0],27,"weighted different derived matrices even with status zero");
    model.meshes.push_back(model.meshes[0]);
    model.meshes[1].material=1;
    model.meshes[1].vertices[0].uv={.6f,.7f};
    sample_skinned_model_mesh(model,pose,1,model.meshes[1].vertices);
    check(model.meshes[1].vertices[0].position==model.meshes[0].vertices[0].position &&
          model.meshes[1].vertices[0].uv==std::array<float,2>{.6f,.7f},"material duplicate source mapping and UV");
    std::array<ModelMorphVertex,2> source_output{};
    sample_skinned_model_group(model,pose,0,source_output);
    check(source_output[0].position==std::array<float,3>{27,3,4} &&
          source_output[0].normal==std::array<float,3>{-2,-3,-4},"weighted source sample uses actual derived matrices");

    // Non-affine coordinate transform divides by w; normals do not divide or normalize.
    for (auto& bone:pose.slots[0]) { bone.derived=identity(); bone.derived[0]=2; bone.derived[5]=3; bone.derived[10]=4; bone.derived[12]=10; bone.derived[3]=.5f; bone.status=0; }
    sample_skinned_model_mesh(model,pose,0,model.meshes[0].vertices);
    const auto& vertices=model.meshes[0].vertices;
    check(vertices[0].position==std::array<float,3>{7,4.5f,8},"weighted TransformCoord perspective");
    check(vertices[0].normal==std::array<float,3>{-4,-9,-16},"raw negative normal TransformNormal/no normalization");
    sample_skinned_model_group(model,pose,0,source_output);
    check(source_output[0].position==std::array<float,3>{7,4.5f,8} &&
          source_output[0].normal==std::array<float,3>{-4,-9,-16},"weighted group perspective and unnormalized retained normals");
    check(vertices[1].position==vertices[0].position && vertices[1].normal==vertices[0].normal,"source UV duplicate deformation");
    check(vertices[0].uv==std::array<float,2>{.1f,.2f} && vertices[1].uv==std::array<float,2>{.8f,.9f},"in-place independent UVs preserved");
    check(vertices[2].position==model.animation_groups[0].base[1].position,"negative base rigid copy before weighted path");
    auto rigid=make_model_skeletal_pose(model,1024);
    rigid.slots[0][0].derived=translation(100);
    sample_skinned_model_mesh(model,rigid,0,model.meshes[0].vertices);
    check(model.meshes[0].vertices[0].position[0]==2,"rigid unchanged status copies source not inspector mesh");
    rigid.slots[0][0].status=1;
    sample_skinned_model_mesh(model,rigid,0,model.meshes[0].vertices);
    check(model.meshes[0].vertices[0].position[0]==102,"rigid changed status transforms");
    check(model.meshes[0].vertices[0].normal==std::array<float,3>{-2,-3,-4},"rigid raw base normals");
    pose.bindings[0][0].weights={};
    pose.bindings[0][0].bones={-1,-1,-1,-1};
    sample_skinned_model_mesh(model,pose,0,model.meshes[0].vertices);
    check(model.meshes[0].vertices[0].position==std::array<float,3>{},"weighted zero accumulator/no fake residual");
    rejects([&] { sample_skinned_model_mesh(model,rigid,99,model.meshes[0].vertices); });
    rejects([&] { sample_skinned_model_mesh(model,rigid,0,std::span<Vertex>{}); });
    auto bad=model; bad.meshes[0].source_vertices[0]={99,0};
    rejects([&] { sample_skinned_model_mesh(bad,rigid,0,bad.meshes[0].vertices); });
    bad=model; bad.animation_groups[0].frames={{{{{1,2,3},{4,5,6}}}}};
    rejects([&] { make_model_skeletal_pose(bad); });
    bad=model; bad.authored_weights[0].weight=std::numeric_limits<float>::quiet_NaN();
    rejects([&] { make_model_skeletal_pose(bad); });
    bad=model; bad.authored_weights[0].source.vertex=99;
    rejects([&] { make_model_skeletal_pose(bad); });
    bad=model; bad.animation_groups[0].rigid_bones[0]=99;
    rejects([&] { make_model_skeletal_pose(bad); });
    bad=model; bad.authored_weights[0].weight=-.1f;
    rejects([&] { make_model_skeletal_pose(bad); });
    bad=model; bad.authored_weights[0].bone=99;
    rejects([&] { make_model_skeletal_pose(bad); });
    bad=model; bad.bone_frames[0].matrices[0].matrix[0]=std::numeric_limits<float>::infinity();
    rejects([&] { animate_model_bones(bad,rigid,{1024,0}); });
    rigid.hierarchy_dirty=true;
    rejects([&] { sample_skinned_model_mesh(model,rigid,0,model.meshes[0].vertices); });
    const Model empty;
    rejects([&] { make_model_skeletal_pose(empty); });
}
void source_group_sampling() {
    auto model=fixture();
    model.bones[1].parent=0;
    model.animation_groups[0].base.push_back({{8,9,10},{-1,-2,-3}});
    model.animation_groups[0].rigid_bones.push_back(1); // Not referenced by any render mesh.
    auto pose=make_model_skeletal_pose(model,1024,false);
    std::array<ModelMorphVertex,3> output{};
    sample_skinned_model_group(model,pose,0,output);
    check(output[2].position==std::array<float,3>{8,9,10},"unchanged unused rigid vertex copies source");
    const std::array<GameValue,3> move{1024,2048,3072};
    mutate_model_bone(model,pose,0,ModelBoneMutation::move,&move);
    rejects([&] { sample_skinned_model_group(model,pose,0,output); });
    update_model_bone_hierarchy(model,pose);
    sample_skinned_model_group(model,pose,0,output);
    check(output[0].position==std::array<float,3>{3,5,7} &&
          output[2].position==std::array<float,3>{9,11,13},"mutable parent hierarchy reaches unused source vertex");
    check(output[1].position==model.animation_groups[0].base[1].position &&
          output[2].normal==std::array<float,3>{-1,-2,-3},"negative rigid binding copy and unnormalized normal");
    for (auto& mesh:model.meshes) {
        sample_skinned_model_mesh(model,pose,0,mesh.vertices);
        for (std::size_t vertex=0; vertex<mesh.vertices.size(); ++vertex)
            check(mesh.vertices[vertex].position==output[mesh.source_vertices[vertex].vertex].position &&
                  mesh.vertices[vertex].normal==output[mesh.source_vertices[vertex].vertex].normal,
                  "render UV duplicates match group deformation");
    }
    model.meshes.clear();
    const std::array<GameValue,3> scale{2048,3072,4096};
    mutate_model_bone(model,pose,0,ModelBoneMutation::scale,&scale);
    update_model_bone_hierarchy(model,pose);
    sample_skinned_model_group(model,pose,0,output);
    check(output[2].position==std::array<float,3>{18,33,52} &&
          output[2].normal==std::array<float,3>{-2,-6,-12},"source axes after actual mutation without render meshes");
    rejects([&] { sample_skinned_model_group(model,pose,1,output); });
    rejects([&] { sample_skinned_model_group(model,pose,0,std::span<ModelMorphVertex>(output).first(2)); });
    auto bad_pose=pose; bad_pose.slots[0].pop_back();
    rejects([&] { sample_skinned_model_group(model,bad_pose,0,output); });
    bad_pose=pose; bad_pose.influence_count=0;
    rejects([&] { sample_skinned_model_group(model,bad_pose,0,output); });
    bad_pose=pose; bad_pose.bindings[0].pop_back();
    for (auto& vertex:output) vertex={{99,99,99},{99,99,99}};
    rejects([&] { sample_skinned_model_group(model,bad_pose,0,output); });
    check(output[0].position==std::array<float,3>{6,15,28} &&
          output[1].position==model.animation_groups[0].base[1].position &&
          output[2].position==std::array<float,3>{99,99,99},"skeletal failure commits only completed source vertices");
    model.animation_groups.clear();
    rejects([&] { sample_skinned_model_group(model,pose,0,output); });
}
void bone_operation_validation() {
    auto model=fixture();
    auto pose=make_model_skeletal_pose(model);
    const std::array<GameValue,3> argument{1024,2048,3072};
    rejects([&] { mutate_model_bone(model,pose,99,ModelBoneMutation::move,&argument); });
    rejects([&] { mutate_model_bone(model,pose,0,ModelBoneMutation::rotate); });
    rejects([&] { mutate_model_bone(model,pose,0,static_cast<ModelBoneMutation>(255),&argument); });
    rejects([&] { query_model_bone_attachment(model,pose,99,{}); });
    pose.slots[0][0].derived[0]=std::numeric_limits<float>::infinity();
    rejects([&] { query_model_bone_attachment(model,pose,0,{}); });
    pose.slots[0][0].local[0]=std::numeric_limits<float>::quiet_NaN();
    rejects([&] { mutate_model_bone(model,pose,0,ModelBoneMutation::scale,&argument); });
}
void bone_mutations() {
    auto model=fixture();
    model.bones[0].position={10,20,30};
    model.bones[1].position={2,3,4}; model.bones[1].parent=0;
    model.bones[2].position={1,0,0}; model.bones[2].parent=1;
    auto pose=make_model_skeletal_pose(model);
    const std::array<GameValue,3> scale{2048,3072,4096};
    mutate_model_bone(model,pose,1,ModelBoneMutation::scale,&scale);
    near(pose.slots[0][1].local[12],-12,"scale positive x pivot restoration");
    near(pose.slots[0][1].local[13],-46,"scale positive y pivot restoration");
    near(pose.slots[0][1].local[14],-102,"scale positive z pivot restoration");
    check(query_model_bone_attachment(model,pose,1,{}).position==
          std::array<GameValue,3>{12*1024,23*1024,34*1024},"scale returns own bind pivot");
    check(pose.mutation_cache==11,"scale cache adds mode plus unscaled component sum");
    mutate_model_bone(model,pose,1,ModelBoneMutation::reset);
    const std::array<GameValue,3> pan{90*1024,0,0};
    mutate_model_bone(model,pose,1,ModelBoneMutation::rotate,&pan);
    auto attachment=query_model_bone_attachment(model,pose,1,{});
    for (std::size_t axis=0; axis<3; ++axis)
        check(std::abs(attachment.position[axis]-std::array<GameValue,3>{12288,23552,34816}[axis])<=1,
              "rotate returns own bind pivot");
    mutate_model_bone(model,pose,1,ModelBoneMutation::reset);
    mutate_model_bone(model,pose,1,ModelBoneMutation::rotate_parent,&pan);
    attachment=query_model_bone_attachment(model,pose,1,{});
    check(std::abs(attachment.position[0]-7*1024)<=1 &&
          std::abs(attachment.position[1]-22*1024)<=1 &&
          std::abs(attachment.position[2]-34*1024)<=1,"parent pivot differs from own pivot");
    const auto derived=pose.slots[0][1].derived;
    const std::array<GameValue,3> move{1024,-2048,3072};
    mutate_model_bone(model,pose,2,ModelBoneMutation::move,&move);
    mutate_model_bone(model,pose,3,ModelBoneMutation::move,&move);
    mutate_model_bone(model,pose,1,ModelBoneMutation::reset_branch);
    check(pose.slots[0][1].local==identity() && pose.slots[0][2].local==identity() &&
          pose.slots[0][1].status==1 && pose.slots[0][2].status==1 &&
          pose.slots[0][1].derived==derived && pose.slots[0][3].local[12]==1 &&
          pose.hierarchy_dirty,"branch resets descendants only/local only/status dirty");
    pose.selected_pose=2048;
    mutate_model_bone(model,pose,1,ModelBoneMutation::move,&move);
    check(pose.slots[1][1].local==Matrix{} && pose.slots[1][1].status==1,
          "lazy secondary mutation preserves zero local instead of invented identity");
    mutate_model_bone(model,pose,1,ModelBoneMutation::reset);
    mutate_model_bone(model,pose,1,ModelBoneMutation::move,&move);
    check(pose.slots[1][1].local[12]==1 && pose.slots[0][1].local==identity() &&
          pose.slots[2].empty(),"mutation targets selected slot only");
    pose.selected_pose=0;
    pose.mutation_cache=std::numeric_limits<GameValue>::max();
    mutate_model_bone(model,pose,0,ModelBoneMutation::reset);
    check(pose.mutation_cache==std::numeric_limits<GameValue>::min()+3,"cache mode add wraps raw32");
    pose.mutation_cache=16777216;
    const std::array<GameValue,3> fractional{512,256,256};
    mutate_model_bone(model,pose,0,ModelBoneMutation::move,&fractional);
    check(pose.mutation_cache==16777220,"cache does not round integer through float32");
    pose.mutation_cache=-10;
    mutate_model_bone(model,pose,0,ModelBoneMutation::move,&fractional);
    check(pose.mutation_cache==-6,"cache component sum truncates toward zero");

    model=fixture(); pose=make_model_skeletal_pose(model);
    const std::array<GameValue,3> rotations{90*1024,90*1024,90*1024};
    mutate_model_bone(model,pose,0,ModelBoneMutation::rotate,&rotations);
    const auto& matrix=pose.slots[0][0].local;
    near(matrix[2],1,"rotation z-argument uses positive X first");
    near(matrix[5],-1,"rotation y-argument uses negative Y second");
    near(matrix[8],1,"rotation x-argument uses positive Z last");
    near(matrix[1],0,"rotation noncommuting axis order");
    // Own old local is the left operand, not operation * local.
    mutate_model_bone(model,pose,0,ModelBoneMutation::reset);
    mutate_model_bone(model,pose,0,ModelBoneMutation::move,&move);
    mutate_model_bone(model,pose,0,ModelBoneMutation::rotate,&pan);
    near(pose.slots[0][0].local[12],2,"move then rotate local-times-operation x");
    near(pose.slots[0][0].local[13],1,"move then rotate local-times-operation y");
    model.bones[0].position={10,20,30}; pose=make_model_skeletal_pose(model);
    mutate_model_bone(model,pose,0,ModelBoneMutation::rotate_parent,&pan);
    attachment=query_model_bone_attachment(model,pose,0,{});
    check(std::abs(attachment.position[0]+20*1024)<=1 &&
          std::abs(attachment.position[1]-10*1024)<=1,"root parent rotation uses original zero pivot");
}
void bone_attachments() {
    auto model=fixture();
    model.bones[0].position={2,3,4};
    auto pose=make_model_skeletal_pose(model);
    ModelBoneEntityTransform entity;
    entity.position={10*1024,20*1024,30*1024};
    entity.scale={2048,3072,512};
    entity.angles={90*1024,0,0};
    auto attachment=query_model_bone_attachment(model,pose,0,entity);
    check(std::abs(attachment.position[0]-1024)<=1 &&
          std::abs(attachment.position[1]-24*1024)<=1 &&
          attachment.position[2]==32*1024,"scaled SDK-basis rotated world attachment");
    check(std::abs(attachment.angles[0]-90*1024)<=1 && attachment.angles[1]==0 &&
          attachment.angles[2]==0,"attachment entity angular basis");
    entity.zero_basis_angles=true;
    attachment=query_model_bone_attachment(model,pose,0,entity);
    check(attachment.position==std::array<GameValue,3>{14*1024,29*1024,32*1024} &&
          attachment.angles==std::array<GameValue,3>{},"descriptor bit zeroes angular basis only");
    entity={}; entity.angles={30*1024,20*1024,10*1024};
    attachment=query_model_bone_attachment(model,pose,0,entity);
    for (std::size_t axis=0; axis<3; ++axis)
        check(std::abs(attachment.angles[axis]-entity.angles[axis])<=1,
              "SDK pan tilt roll equations retain signed angles");

    // The queried point belongs to selected slot; only primary local is derived.
    pose.selected_pose=2048;
    reset_model_bones(model,pose);
    pose.slots[1][0].bind_point={9,8,7};
    auto secondary=identity();
    secondary[0]=secondary[5]=0; secondary[1]=1; secondary[4]=-1;
    pose.slots[1][0].derived=secondary;
    pose.slots[1][0].local=translation(999);
    pose.slots[0][0].local=translation(10); pose.slots[0][0].status=1;
    pose.hierarchy_dirty=true;
    // Mesh weighted bindings are not consulted by rigid attachment queries.
    pose.bindings[0][0].weights={}; pose.bindings[0][0].bones={-1,-1,-1,-1};
    attachment=query_model_bone_attachment(model,pose,0,{});
    check(attachment.position==std::array<GameValue,3>{19*1024,8*1024,7*1024} &&
          attachment.angles==std::array<GameValue,3>{90*1024,0,0},
          "selected bind point and angle basis use primary rigid deformation");
    check(!pose.hierarchy_dirty && pose.slots[1][0].derived==secondary &&
          pose.slots[1][0].local[12]==999,"query flushes primary only/no secondary update");
    entity={}; entity.angles[0]=-45*1024;
    attachment=query_model_bone_attachment(model,pose,0,entity);
    check(std::abs(attachment.angles[0]-45*1024)<=1,
          "selected bone basis times entity basis angular composition");

    model.bones[0].position={-.0015f,.0015f,0}; pose=make_model_skeletal_pose(model);
    attachment=query_model_bone_attachment(model,pose,0,{});
    check(attachment.position==std::array<GameValue,3>{-1,1,0},
          "positive and negative world Q10 truncate instead of rounding");
    auto boundary=identity();
    boundary[0]=-1; boundary[1]=-.0f; boundary[2]=0;
    boundary[4]=boundary[5]=boundary[6]=-.0f;
    boundary[8]=boundary[9]=-.0f; boundary[10]=-1;
    pose.slots[0][0].derived=boundary;
    attachment=query_model_bone_attachment(model,pose,0,{});
    check(attachment.angles==std::array<GameValue,3>{-180*1024,0,-180*1024},
          "signed atan2 negative-zero boundary is not normalized to positive 180");
    boundary=identity(); boundary[0]=boundary[1]=0; boundary[2]=1;
    pose.slots[0][0].derived=boundary;
    check(query_model_bone_attachment(model,pose,0,{}).angles[1]==90*1024,
          "pitch singularity uses atan2 with original sqrt not clamping");
    boundary=identity(); boundary[0]=boundary[1]=boundary[2]=3e38f;
    pose.slots[0][0].derived=boundary;
    check(query_model_bone_attachment(model,pose,0,{}).angles[1]==0,
          "pitch squared length float store overflows before sqrt/no hypot substitution");
}
}
int main() {
    sparse_and_retained();
    matrix_product_store_boundaries();
    slots_and_hierarchy();
    binding_and_sampling();
    source_group_sampling();
    bone_operation_validation();
    bone_mutations();
    bone_attachments();
    std::cout << "skeletal pose consumer regressions passed\n";
}
