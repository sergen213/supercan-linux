#include "game/skeleton.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace supercan {
namespace {
using Matrix = std::array<float,16>;
using Vector = std::array<float,3>;

float stored(double value) {
    volatile float result=static_cast<float>(value);
    return result;
}
float sum_products(float a, float b, float c, float d) {
    const volatile double first=static_cast<double>(a)*b;
    const volatile double second=static_cast<double>(c)*d;
    return stored(first+second);
}
Matrix identity() {
    Matrix result{};
    result[0]=result[5]=result[10]=result[15]=1;
    return result;
}
float dot4(float a, float b, float c, float d, float e, float f, float g, float h) {
    const float first=stored(static_cast<double>(a)*b);
    const float second=stored(static_cast<double>(c)*d);
    const float third=stored(static_cast<double>(e)*f);
    const float fourth=stored(static_cast<double>(g)*h);
    const auto pair=stored(static_cast<double>(first)+second);
    const auto triple=stored(static_cast<double>(pair)+third);
    return stored(static_cast<double>(triple)+fourth);
}
Matrix multiply(const Matrix& a, const Matrix& b) {
    Matrix result{};
    for (std::size_t row=0; row<4; ++row)
        for (std::size_t column=0; column<4; ++column)
            result[row*4+column]=dot4(a[row*4],b[column],a[row*4+1],b[4+column],
                                    a[row*4+2],b[8+column],a[row*4+3],b[12+column]);
    return result;
}
Matrix scaled(const Matrix& matrix, float weight) {
    Matrix result{};
    for (std::size_t i=0; i<16; ++i) result[i]=stored(static_cast<double>(matrix[i])*weight);
    return result;
}
void mix(Matrix& destination, float old_weight, const Matrix& source, float source_weight) {
    // Both scaled matrices are stored to binary32 temporaries before their sum
    // in 10059c80/1005ab20; weighted vector accumulation has different stores.
    for (std::size_t i=0; i<16; ++i) {
        const auto old_term=stored(static_cast<double>(destination[i])*old_weight);
        const auto source_term=stored(static_cast<double>(source[i])*source_weight);
        destination[i]=stored(static_cast<double>(old_term)+source_term);
    }
}
std::size_t pose_index(GameValue raw) {
    return static_cast<std::size_t>(std::clamp((raw>>10)-1,0,3));
}
void require_skeleton(const Model& model) {
    if (model.bones.empty()) throw std::runtime_error("skeletal pose requires retained model bones");
}
void require_slot(const Model& model, const std::vector<ModelBonePoseEntry>& slot) {
    require_skeleton(model);
    if (slot.size()!=model.bones.size()) throw std::runtime_error("skeletal pose bone count mismatch");
}
std::int32_t parent_of(const Model& model, std::size_t bone) {
    if (bone>=model.bones.size()) throw std::runtime_error("skeletal bone index out of bounds");
    const auto parent=model.bones[bone].parent;
    if (parent < -1 || (parent>=0 && static_cast<std::size_t>(parent)>=model.bones.size()))
        throw std::runtime_error("skeletal parent index out of bounds");
    return parent;
}
std::vector<ModelBonePoseEntry> allocate_slot(const Model& model) {
    require_skeleton(model);
    std::vector<ModelBonePoseEntry> slot(model.bones.size());
    for (std::size_t bone=0; bone<model.bones.size(); ++bone) {
        auto& point=slot[bone].bind_point;
        point=model.bones[bone].position;
        auto ancestor=parent_of(model,bone);
        std::size_t depth=1;
        while (ancestor>=0) {
            if (depth++>=model.bones.size()) throw std::runtime_error("skeletal parent cycle");
            for (std::size_t axis=0; axis<3; ++axis)
                point[axis]=stored(static_cast<double>(point[axis])+model.bones[ancestor].position[axis]);
            ancestor=parent_of(model,static_cast<std::size_t>(ancestor));
        }
    }
    return slot;
}
std::vector<ModelBonePoseEntry>& selected_slot(const Model& model, ModelSkeletalPose& pose) {
    const auto index=pose.selected_pose==0 ? 0 : pose_index(pose.selected_pose);
    auto& slot=pose.slots[index];
    if (index!=0 && slot.empty()) slot=allocate_slot(model);
    require_slot(model,slot);
    return slot;
}
void validate_model(const Model& model) {
    require_skeleton(model);
    if (model.bones.size()>static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()))
        throw std::runtime_error("skeletal bone count exceeds signed index domain");
    if (model.animation_groups.size()!=1)
        throw std::runtime_error("skeletal cross-group matrix aliasing is unsupported");
    for (const auto& bone:model.bones)
        for (float value:bone.position)
            if (!std::isfinite(value)) throw std::runtime_error("nonfinite skeletal bind point");
    for (const auto& group:model.animation_groups) {
        if (group.rigid_bones.size()!=group.base.size())
            throw std::runtime_error("skeletal source rigid binding count mismatch");
        for (const auto& frame:group.frames)
            if (!frame.vertices.empty()) throw std::runtime_error("mixed skeletal and vertex animation is unsupported");
        for (std::size_t source=0; source<group.base.size(); ++source) {
            const auto bone=group.rigid_bones[source];
            if (bone < -1 || (bone>=0 && static_cast<std::size_t>(bone)>=model.bones.size()))
                throw std::runtime_error("skeletal source rigid bone out of bounds");
            for (float value:group.base[source].position)
                if (!std::isfinite(value)) throw std::runtime_error("nonfinite skeletal source position");
            for (float value:group.base[source].normal)
                if (!std::isfinite(value)) throw std::runtime_error("nonfinite skeletal source normal");
        }
    }
    for (const auto& weight:model.authored_weights) {
        if (weight.bone>=model.bones.size() || weight.source.group>=model.animation_groups.size() ||
            weight.source.vertex>=model.animation_groups[weight.source.group].base.size())
            throw std::runtime_error("skeletal authored binding index out of bounds");
        if (!std::isfinite(weight.weight) || weight.weight<0 || weight.weight>1)
            throw std::runtime_error("skeletal authored weight out of bounds");
    }
}
const ModelBoneFrame& frame_at(const Model& model, GameValue raw) {
    const auto frame=(raw>>10)-1;
    if (frame<0 || static_cast<std::size_t>(frame)>=model.bone_frames.size())
        throw std::runtime_error("skeletal animation frame out of bounds");
    const auto& result=model.bone_frames[frame];
    for (const auto& entry:result.matrices) {
        if (entry.bone>=model.bones.size()) throw std::runtime_error("skeletal frame bone out of bounds");
        for (float value:entry.matrix)
            if (!std::isfinite(value)) throw std::runtime_error("nonfinite skeletal frame matrix");
    }
    return result;
}
float percentage(GameValue raw) {
    return stored(static_cast<double>(fixed_to_float(raw))*.009999999776482582);
}
void derive_bone(const Model& model, std::vector<ModelBonePoseEntry>& slot,
                 std::size_t bone, std::size_t depth) {
    if (depth>=model.bones.size()) throw std::runtime_error("skeletal parent cycle");
    auto& entry=slot[bone];
    if (entry.status==2) return;
    const auto parent=parent_of(model,bone);
    if (parent>=0) derive_bone(model,slot,static_cast<std::size_t>(parent),depth+1);
    if (parent>=0 && slot[parent].status==2) {
        entry.derived=entry.status==1 ? multiply(entry.local,slot[parent].derived) : slot[parent].derived;
        entry.status=2;
    } else if (entry.status==1) {
        entry.derived=entry.local;
        entry.status=2;
    }
}
Vector transform_normal(const Vector& source, const Matrix& matrix) {
    Vector result{};
    for (std::size_t axis=0; axis<3; ++axis)
        result[axis]=dot4(source[0],matrix[axis],source[1],matrix[4+axis],source[2],matrix[8+axis],0,0);
    return result;
}
Vector transform_coord(const Vector& source, const Matrix& matrix) {
    Vector result{};
    const auto w=dot4(source[0],matrix[3],source[1],matrix[7],source[2],matrix[11],1,matrix[15]);
    for (std::size_t axis=0; axis<3; ++axis)
        result[axis]=stored(static_cast<double>(dot4(source[0],matrix[axis],source[1],matrix[4+axis],
                                                   source[2],matrix[8+axis],1,matrix[12+axis]))/w);
    return result;
}
const ModelBonePoseEntry& skin_bone(const Model& model, const ModelSkeletalPose& pose, std::int32_t bone) {
    if (bone<0 || static_cast<std::size_t>(bone)>=model.bones.size())
        throw std::runtime_error("skeletal runtime binding bone out of bounds");
    return pose.slots[0][bone];
}
void require_finite(const Matrix& matrix) {
    for (float value:matrix)
        if (!std::isfinite(value)) throw std::runtime_error("nonfinite skeletal pose matrix");
}
void require_finite(const Vector& vector) {
    for (float value:vector)
        if (!std::isfinite(value)) throw std::runtime_error("nonfinite skeletal pose point");
}
Matrix translation(const Vector& point) {
    auto result=identity();
    for (std::size_t axis=0; axis<3; ++axis) result[12+axis]=point[axis];
    return result;
}
Matrix rotation(std::size_t axis, float degrees) {
    const auto radians=stored(static_cast<double>(degrees)*.01745329238474369);
    const auto sine=stored(std::sin(static_cast<double>(radians)));
    const auto cosine=stored(std::cos(static_cast<double>(radians)));
    auto result=identity();
    const auto first=(axis+1)%3, second=(axis+2)%3;
    result[first*4+first]=result[second*4+second]=cosine;
    result[first*4+second]=sine;
    result[second*4+first]=-sine;
    return result;
}
using Basis = std::array<float,9>;
Basis multiply_basis(const Matrix& matrix, const Basis& basis) {
    Basis result{};
    // 1004b980 sums the first two wide products before the third; only
    // element zero starts with k=0 rather than k=1. No product float stores.
    for (std::size_t row=0; row<3; ++row) {
        for (std::size_t column=0; column<3; ++column) {
            const volatile double first=static_cast<double>(matrix[row*4+1])*basis[3+column];
            const volatile double second=static_cast<double>(matrix[row*4])*basis[column];
            const volatile double third=static_cast<double>(matrix[row*4+2])*basis[6+column];
            const double pair=row==0 && column==0 ? second+first : first+second;
            result[row*3+column]=stored(pair+third);
        }
    }
    return result;
}
Vector basis_angles(const Basis& basis) {
    constexpr double degrees_per_radian=57.29577951308232;
    Vector angles{};
    // Original 1004af80 stores atan2, pitch squared length, and sqrt to
    // binary32 before degrees conversion/next call (immutable machine bytes).
    const auto roll=stored(std::atan2(static_cast<double>(basis[5]),static_cast<double>(basis[8])));
    angles[2]=stored(static_cast<double>(roll)*degrees_per_radian);
    const auto squared=stored(static_cast<double>(basis[0])*basis[0]+
                              static_cast<double>(basis[1])*basis[1]);
    const auto horizontal=stored(std::sqrt(static_cast<double>(squared)));
    const auto tilt=stored(std::atan2(static_cast<double>(basis[2]),static_cast<double>(horizontal)));
    angles[1]=stored(static_cast<double>(tilt)*degrees_per_radian);
    const auto pan=stored(std::atan2(static_cast<double>(basis[1]),static_cast<double>(basis[0])));
    angles[0]=stored(static_cast<double>(pan)*degrees_per_radian);
    return angles;
}
void require_skin_bindings(const Model& model, const ModelSkeletalPose& pose) {
    if (pose.influence_count==0 || pose.influence_count>4 || pose.bindings.size()!=model.animation_groups.size())
        throw std::runtime_error("skeletal runtime binding layout mismatch");
}
ModelMorphVertex sample_skinned_vertex(const Model& model, const ModelSkeletalPose& pose,
                                       std::size_t group_index, std::size_t vertex) {
    const auto& group=model.animation_groups[group_index];
    if (vertex>=group.base.size() || vertex>=group.rigid_bones.size() ||
        vertex>=pose.bindings[group_index].size())
        throw std::runtime_error("skeletal source vertex out of bounds");
    const auto& base=group.base[vertex];
    const auto rigid=group.rigid_bones[vertex];
    ModelMorphVertex result{base.position,base.normal};
    if (rigid>=0) {
        if (pose.influence_count<=1) {
            const auto& bone=skin_bone(model,pose,rigid);
            if (bone.status==1) {
                result.position=transform_coord(base.position,bone.derived);
                result.normal=transform_normal(base.normal,bone.derived);
            }
        } else {
            result.position={}; result.normal={};
            const auto& binding=pose.bindings[group_index][vertex];
            for (std::size_t lane=0; lane<pose.influence_count; ++lane) {
                const auto weight=binding.weights[lane];
                if (weight==0) continue;
                if (!std::isfinite(weight) || weight<0) throw std::runtime_error("invalid skeletal runtime weight");
                const auto& matrix=skin_bone(model,pose,binding.bones[lane]).derived;
                const auto position=transform_coord(base.position,matrix);
                const auto normal=transform_normal(base.normal,matrix);
                for (std::size_t axis=0; axis<3; ++axis) {
                    result.position[axis]=sum_products(result.position[axis],1,position[axis],weight);
                    result.normal[axis]=sum_products(result.normal[axis],1,normal[axis],weight);
                }
            }
        }
    }
    return result;
}
} // namespace

float skeletal_kernel::stored(double value) { return supercan::stored(value); }
float skeletal_kernel::percentage(GameValue raw) { return supercan::percentage(raw); }
skeletal_kernel::Matrix skeletal_kernel::multiply(const Matrix& a, const Matrix& b) {
    return supercan::multiply(a,b);
}
skeletal_kernel::Matrix skeletal_kernel::scaled(const Matrix& matrix, float weight) {
    return supercan::scaled(matrix,weight);
}
void skeletal_kernel::mix(Matrix& destination, float old_weight, const Matrix& source, float source_weight) {
    supercan::mix(destination,old_weight,source,source_weight);
}
skeletal_kernel::Vector skeletal_kernel::transform_coord(const Vector& source, const Matrix& matrix) {
    return supercan::transform_coord(source,matrix);
}
skeletal_kernel::Vector skeletal_kernel::transform_normal(const Vector& source, const Matrix& matrix) {
    return supercan::transform_normal(source,matrix);
}

ModelSkeletalPose make_model_skeletal_pose(const Model& model, GameValue max_bones_raw, bool weighted_binding) {
    validate_model(model);
    ModelSkeletalPose pose;
    pose.slots[0]=allocate_slot(model);
    reset_model_bones(model,pose);
    auto count=model.authored_influence_count==0 ? std::uint8_t{1} : model.authored_influence_count;
    const auto configured=max_bones_raw>>10;
    if (static_cast<std::int32_t>(count)>configured) count=static_cast<std::uint8_t>(configured);
    count=std::min(count,std::uint8_t{4});
    pose.influence_count=weighted_binding && count>1 ? count : std::uint8_t{1};
    pose.bindings.resize(model.animation_groups.size());
    for (std::size_t group=0; group<model.animation_groups.size(); ++group)
        pose.bindings[group].resize(model.animation_groups[group].base.size());
    if (pose.influence_count>1) {
        for (std::size_t bone=0; bone<model.bones.size(); ++bone) {
            for (const auto& authored:model.authored_weights) {
                if (authored.bone!=bone || authored.weight==0) continue;
                auto& binding=pose.bindings[authored.source.group][authored.source.vertex];
                for (std::size_t lane=0; lane<4; ++lane) {
                    if (authored.weight<binding.weights[lane]) continue;
                    for (std::size_t moved=3; moved>lane; --moved) {
                        binding.weights[moved]=binding.weights[moved-1];
                        binding.bones[moved]=binding.bones[moved-1];
                    }
                    binding.weights[lane]=authored.weight;
                    binding.bones[lane]=static_cast<std::int32_t>(bone);
                    break;
                }
            }
        }
    }
    for (std::size_t group=0; group<pose.bindings.size(); ++group) {
        for (std::size_t source=0; source<pose.bindings[group].size(); ++source) {
            auto& binding=pose.bindings[group][source];
            float sum=0;
            for (std::size_t lane=0; lane<pose.influence_count; ++lane)
                sum=stored(static_cast<double>(sum)+binding.weights[lane]);
            if (sum>9.999999747378752e-05) {
                for (std::size_t lane=0; lane<pose.influence_count; ++lane)
                    binding.weights[lane]=stored(static_cast<double>(binding.weights[lane])/sum);
                for (std::size_t lane=pose.influence_count; lane<4; ++lane) binding.weights[lane]=0;
            } else {
                binding.weights[0]=1;
                binding.bones[0]=model.animation_groups[group].rigid_bones[source];
            }
        }
    }
    return pose;
}

void reset_model_bones(const Model& model, ModelSkeletalPose& pose) {
    for (auto& entry:selected_slot(model,pose)) {
        entry.status=0;
        entry.local=entry.derived=identity();
    }
}

void animate_model_bones(const Model& model, ModelSkeletalPose& pose, ModelAnimationState state,
                         GameValue retained_old_weight_raw, std::uint32_t flags) {
    require_slot(model,pose.slots[0]);
    const auto& first=frame_at(model,state.frame_raw);
    const float fraction=stored(static_cast<double>(state.frame_raw&1023)/1024);
    const ModelBoneFrame* second=nullptr;
    if (fraction>.009999999776482582f) {
        if (state.next_frame_raw==0 && state.frame_raw>std::numeric_limits<GameValue>::max()-1024)
            throw std::runtime_error("skeletal adjacent frame overflow");
        second=&frame_at(model,state.next_frame_raw!=0 ? state.next_frame_raw : state.frame_raw+1024);
    }
    auto& slot=selected_slot(model,pose);
    const auto retained=retained_old_weight_raw<=0 ? 0.f : percentage(retained_old_weight_raw);
    const auto new_weight=stored(1.0-retained);
    const auto first_weight=stored(1.0-fraction);
    for (const auto& authored:first.matrices) {
        auto& entry=slot[authored.bone];
        if (retained==0) {
            if ((flags&2)==0) entry.local=authored.matrix;
            else { entry.derived=entry.local; entry.local=multiply(entry.local,authored.matrix); }
        } else {
            const auto weight=second==nullptr ? new_weight : stored(static_cast<double>(first_weight)*new_weight);
            mix(entry.local,retained,authored.matrix,weight);
        }
        entry.status=1;
    }
    if (second!=nullptr) {
        for (const auto& authored:second->matrices) {
            auto& entry=slot[authored.bone];
            if (retained!=0) mix(entry.local,1,authored.matrix,stored(static_cast<double>(new_weight)*fraction));
            else if ((flags&2)==0) mix(entry.local,first_weight,authored.matrix,fraction);
            else {
                const auto contribution=multiply(scaled(entry.derived,fraction),authored.matrix);
                mix(entry.local,first_weight,contribution,1);
            }
            entry.status=1;
        }
    }
    pose.hierarchy_dirty=true;
}

void blend_model_bone_poses(const Model& model, ModelSkeletalPose& pose,
                           GameValue destination_pose_raw, GameValue source_pose_raw, GameValue percent_raw) {
    if (percent_raw<=0) return;
    require_skeleton(model);
    auto& destination=pose.slots[pose_index(destination_pose_raw)];
    const auto& source=pose.slots[pose_index(source_pose_raw)];
    if (destination.empty() || source.empty()) return;
    require_slot(model,destination); require_slot(model,source);
    const auto weight=std::clamp(percentage(percent_raw),0.f,1.f);
    const auto old_weight=stored(1.0-weight);
    for (std::size_t bone=0; bone<model.bones.size(); ++bone) {
        destination[bone].status|=source[bone].status;
        if (weight<.9990000128746033) mix(destination[bone].local,old_weight,source[bone].local,weight);
        else destination[bone].local=source[bone].local;
    }
    pose.hierarchy_dirty=true;
}

void update_model_bone_hierarchy(const Model& model, ModelSkeletalPose& pose) {
    require_slot(model,pose.slots[0]);
    if (!pose.hierarchy_dirty) return;
    for (std::size_t bone=0; bone<model.bones.size(); ++bone) derive_bone(model,pose.slots[0],bone,0);
    for (auto& entry:pose.slots[0]) if (entry.status==2) entry.status=1;
    pose.hierarchy_dirty=false;
}

void mutate_model_bone(const Model& model, ModelSkeletalPose& pose, std::uint32_t bone,
                       ModelBoneMutation mutation, const std::array<GameValue,3>* argument) {
    const auto mode=static_cast<std::uint8_t>(mutation);
    if (mode>5) throw std::runtime_error("invalid skeletal mutation mode");
    const auto parent=parent_of(model,bone);
    if (mode<4 && argument==nullptr) throw std::runtime_error("skeletal mutation requires argument");
    auto& slot=selected_slot(model,pose);
    auto& entry=slot[bone];
    require_finite(entry.bind_point);
    Vector values{};
    if (argument!=nullptr)
        for (std::size_t axis=0; axis<3; ++axis) values[axis]=fixed_to_float((*argument)[axis]);
    if (mode<4) {
        require_finite(entry.local);
        Matrix operation;
        if (mutation==ModelBoneMutation::move) operation=translation(values);
        else {
            auto pivot=entry.bind_point;
            if (mutation==ModelBoneMutation::rotate_parent) {
                pivot=parent<0 ? Vector{} : slot[parent].bind_point;
                require_finite(pivot);
            }
            operation=translation({-pivot[0],-pivot[1],-pivot[2]});
            if (mutation==ModelBoneMutation::scale) {
                auto scale=identity();
                scale[0]=values[0]; scale[5]=values[1]; scale[10]=values[2];
                operation=multiply(operation,scale);
            } else {
                if (values[2]!=0) operation=multiply(operation,rotation(0,values[2]));
                if (values[1]!=0) operation=multiply(operation,rotation(1,-values[1]));
                if (values[0]!=0) operation=multiply(operation,rotation(2,values[0]));
            }
            // 1005b1ec/1005b355 restore the positive saved pivot, not C's pseudoarguments.
            operation=multiply(operation,translation(pivot));
        }
        entry.local=multiply(entry.local,operation);
        entry.status=1;
    } else {
        if (mutation==ModelBoneMutation::reset_branch) {
            for (std::size_t candidate=0; candidate<slot.size(); ++candidate) {
                auto ancestor=static_cast<std::int32_t>(candidate);
                std::size_t depth=0;
                while (ancestor>=0) {
                    if (depth++>=slot.size()) throw std::runtime_error("skeletal parent cycle");
                    if (static_cast<std::uint32_t>(ancestor)==bone) {
                        slot[candidate].local=identity();
                        slot[candidate].status=1;
                        break;
                    }
                    ancestor=parent_of(model,static_cast<std::size_t>(ancestor));
                }
            }
        }
        entry.local=identity();
        entry.status=1;
    }
    pose.mutation_cache=fixed_add(pose.mutation_cache,mode);
    pose.hierarchy_dirty=true;
    if (argument!=nullptr) {
        // FLD y; FADD x; FADD z; FIADD signed cache; double store; CVTTSD2SI.
        const double sum=(static_cast<double>(values[1])+values[0])+values[2];
        pose.mutation_cache=truncate_game_integer(sum+pose.mutation_cache);
    }
}

ModelBoneAttachment query_model_bone_attachment(const Model& model, ModelSkeletalPose& pose,
                                               std::uint32_t bone, const ModelBoneEntityTransform& entity) {
    parent_of(model,bone);
    auto& selected=selected_slot(model,pose);
    auto point=selected[bone].bind_point;
    require_finite(point);
    require_slot(model,pose.slots[0]);
    if (pose.hierarchy_dirty)
        for (const auto& entry:pose.slots[0]) require_finite(entry.local);
    update_model_bone_hierarchy(model,pose);
    const auto& primary=pose.slots[0][bone];
    require_finite(primary.derived);
    require_finite(selected[bone].derived);
    // Bindpoint is selected; rigid deformation and hierarchy evaluation are
    // PRIMARY, regardless of weighted mesh bindings or selected secondary.
    if (primary.status==1) point=transform_coord(point,primary.derived);
    for (std::size_t axis=0; axis<3; ++axis)
        point[axis]=stored(static_cast<double>(fixed_to_float(entity.scale[axis]))*point[axis]);
    const auto basis=float_basis_from_fixed_angles(entity.zero_basis_angles ? FixedVector{} : entity.angles);
    point=float_apply_basis(point,basis);
    for (std::size_t axis=0; axis<3; ++axis)
        point[axis]=stored(static_cast<double>(fixed_to_float(entity.position[axis]))+point[axis]);
    const auto angles=basis_angles(multiply_basis(selected[bone].derived,basis));
    ModelBoneAttachment result;
    for (std::size_t axis=0; axis<3; ++axis) {
        result.position[axis]=float_to_fixed_truncated(point[axis]);
        result.angles[axis]=float_to_fixed_truncated(angles[axis]);
    }
    return result;
}

void sample_skinned_model_mesh(const Model& model, const ModelSkeletalPose& pose,
                              std::size_t mesh_index, std::span<Vertex> output) {
    require_slot(model,pose.slots[0]);
    if (pose.hierarchy_dirty) throw std::runtime_error("skeletal hierarchy must be updated before sampling");
    if (mesh_index>=model.meshes.size()) throw std::runtime_error("skeletal mesh index out of bounds");
    const auto& mesh=model.meshes[mesh_index];
    if (output.size()!=mesh.vertices.size() || mesh.source_vertices.size()!=mesh.vertices.size())
        throw std::runtime_error("skeletal mesh output/source count mismatch");
    require_skin_bindings(model,pose);
    for (std::size_t vertex=0; vertex<output.size(); ++vertex) {
        const auto source=mesh.source_vertices[vertex];
        if (source.group>=model.animation_groups.size()) throw std::runtime_error("skeletal source group out of bounds");
        const auto result=sample_skinned_vertex(model,pose,source.group,source.vertex);
        output[vertex]={result.position,result.normal,mesh.vertices[vertex].uv};
    }
}
void sample_skinned_model_group(const Model& model, const ModelSkeletalPose& pose,
                               std::size_t group_index, std::span<ModelMorphVertex> output) {
    require_slot(model,pose.slots[0]);
    if (pose.hierarchy_dirty) throw std::runtime_error("skeletal hierarchy must be updated before sampling");
    if (group_index>=model.animation_groups.size()) throw std::runtime_error("skeletal source group out of bounds");
    if (output.size()!=model.animation_groups[group_index].base.size())
        throw std::runtime_error("skeletal group output count mismatch");
    require_skin_bindings(model,pose);
    for (std::size_t vertex=0; vertex<output.size(); ++vertex)
        output[vertex]=sample_skinned_vertex(model,pose,group_index,vertex);
}
} // namespace supercan
