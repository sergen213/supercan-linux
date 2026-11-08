#pragma once

#include "assets/model.hpp"
#include "game/numeric.hpp"

namespace supercan {
// Recovered single-operation kernels shared with the canonical runtime-G
// skeleton (game/actor_canonical.cpp): D3DXMatrixMultiply, the 10059c80 matrix
// scale/blend stores, D3DXVec3TransformCoord/Normal and the Q10 percent factor.
namespace skeletal_kernel {
using Matrix = std::array<float,16>;
using Vector = std::array<float,3>;
float stored(double value);
float percentage(GameValue raw);
Matrix multiply(const Matrix& a, const Matrix& b);
Matrix scaled(const Matrix& matrix, float weight);
void mix(Matrix& destination, float old_weight, const Matrix& source, float source_weight);
Vector transform_coord(const Vector& source, const Matrix& matrix);
Vector transform_normal(const Vector& source, const Matrix& matrix);
} // namespace skeletal_kernel

struct ModelBonePoseEntry {
    std::uint8_t status{};
    std::array<float,3> bind_point{};
    std::array<float,16> derived{}, local{};
};
struct ModelRuntimeBinding {
    std::array<float,4> weights{};
    std::array<std::int32_t,4> bones{};
};
struct ModelSkeletalPose {
    std::array<std::vector<ModelBonePoseEntry>,4> slots;
    std::vector<std::vector<ModelRuntimeBinding>> bindings;
    GameValue selected_pose{};
    GameValue mutation_cache{};
    std::uint8_t influence_count{};
    bool hierarchy_dirty{};
};
ModelSkeletalPose make_model_skeletal_pose(const Model& model, GameValue max_bones_raw=4096,
                                         bool weighted_binding=true);
void reset_model_bones(const Model& model, ModelSkeletalPose& pose);
void animate_model_bones(const Model& model, ModelSkeletalPose& pose, ModelAnimationState state,
                         GameValue retained_old_weight_raw=0, std::uint32_t flags=0);
void blend_model_bone_poses(const Model& model, ModelSkeletalPose& pose,
                           GameValue destination_pose_raw, GameValue source_pose_raw,
                           GameValue percent_raw);
void update_model_bone_hierarchy(const Model& model, ModelSkeletalPose& pose);
enum class ModelBoneMutation : std::uint8_t { rotate, rotate_parent, scale, move, reset, reset_branch };
void mutate_model_bone(const Model& model, ModelSkeletalPose& pose, std::uint32_t bone,
                       ModelBoneMutation mutation, const std::array<GameValue,3>* argument=nullptr);
struct ModelBoneEntityTransform {
    std::array<GameValue,3> position{}, angles{};
    std::array<GameValue,3> scale{1024,1024,1024};
    bool zero_basis_angles{};
};
struct ModelBoneAttachment {
    std::array<GameValue,3> position{}, angles{};
};
ModelBoneAttachment query_model_bone_attachment(const Model& model, ModelSkeletalPose& pose,
                                               std::uint32_t bone, const ModelBoneEntityTransform& entity);
void sample_skinned_model_mesh(const Model& model, const ModelSkeletalPose& pose,
                              std::size_t mesh_index, std::span<Vertex> output);
// Samples all retained group-local ordinals in base xyz order, without render-axis
// conversion or normal normalization. Requires exact-size output and an actual
// primary pose with its hierarchy already updated; no mesh/material/UV dependency.
// Errors preserve completed vertices as in sample_skinned_model_mesh.
void sample_skinned_model_group(const Model& model, const ModelSkeletalPose& pose,
                               std::size_t group_index, std::span<ModelMorphVertex> output);
} // namespace supercan
