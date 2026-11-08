#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace supercan {
struct Vertex { std::array<float,3> position{}, normal{}; std::array<float,2> uv{}; };
struct Image { unsigned width{}, height{}; std::vector<std::uint8_t> rgba; };
struct Material { std::string texture; Image embedded; float opacity{1.f}; };
struct ModelVertexSource { std::uint32_t group{}, vertex{}; };
struct ModelBone { std::array<float,3> position{}; std::int32_t parent{-1}; std::string name; };
struct ModelBoneMatrix { std::uint32_t bone{}; std::array<float,16> matrix{}; };
struct ModelBoneFrame { std::vector<ModelBoneMatrix> matrices; };
struct ModelAuthoredWeight { ModelVertexSource source; std::uint32_t bone{}; float weight{}; };
struct ModelMorphVertex { std::array<float,3> position{}, normal{}; };
struct ModelVertexFrame { std::vector<ModelMorphVertex> vertices; }; // Empty uses immutable base.
struct ModelAnimationGroup {
    // Owned source-order MDL7 base: file xyz positions and componentwise-negated
    // authored xyz normals, without normalization or axis conversion. Retained
    // even for static zero-frame groups; frames stays empty (no synthetic pose).
    std::vector<ModelMorphVertex> base;
    std::vector<ModelVertexFrame> frames;
    std::vector<std::int32_t> rigid_bones; // Per source vertex; -1 copies without skinning.
};
struct ModelSourceSkinSet {
    std::array<std::uint16_t,3> uv{};
    std::int32_t material{-1}; // Raw global skin ordinal, even when UVs are inactive.
};
struct ModelSourceTriangle {
    std::array<std::uint16_t,3> vertex{};
    std::array<ModelSourceSkinSet,2> skinsets{};
};
struct ModelSourceGroup {
    // Vector ordinals are original group-local vertex, UV and triangle IDs.
    std::vector<std::array<float,3>> base_positions; // Owned file xyz, also for zero-frame MDL7.
    std::vector<std::array<float,2>> uvs;
    std::vector<ModelSourceTriangle> triangles;
    std::uint32_t first_skin{}, skin_count{};
    std::uint8_t skinset_count{};
};
struct ModelSourceSkin {
    std::uint32_t type{}, width{}, height{};
    std::array<std::uint8_t,16> name{};
    std::vector<std::uint8_t> payload; // Full authored image/mips or NUL-terminated external filename.
    std::optional<std::array<std::uint8_t,68>> material_record;
    std::vector<std::uint8_t> effect; // Raw bytes; type flags distinguish absent from empty.
};
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::size_t material{};
    std::vector<ModelVertexSource> source_vertices; // Opt-in; includes every UV/material duplicate.
};
struct Model {
    std::vector<Mesh> meshes;
    std::vector<Material> materials;
    std::vector<std::string> frame_names;
    std::vector<ModelAnimationGroup> animation_groups;
    std::vector<ModelBone> bones;
    std::vector<ModelBoneFrame> bone_frames; // Authored frames; immutable source base is separate.
    std::vector<ModelAuthoredWeight> authored_weights;
    std::uint8_t authored_influence_count{}; // Maximum group byte+2; reader query falls back to 1 for bones.
    std::vector<ModelSourceGroup> source_groups; // Opt-in MDL7 source order, independent of render meshes.
    std::vector<ModelSourceSkin> source_skins; // Original global skin IDs; excludes generated defaults.
};
struct ModelAnimationState { std::int32_t frame_raw{1024}; std::int32_t next_frame_raw{}; };
// retain_animation retains the MDL7 base as well as any real frames; static
// bones=0/frame-count=0 groups are valid. With retain_source, group topology and
// skin payloads are owned too; retained data does not borrow the input bytes.
Model load_model(std::span<const std::uint8_t> bytes,
                 const std::array<std::uint8_t,768>* palette = nullptr,
                 bool retain_animation = false, bool retain_source = false);
std::int32_t select_model_animation(const Model& model, ModelAnimationState& state,
                                   std::string_view name, std::int32_t percent_raw,
                                   std::uint32_t flags = 0);
std::int32_t blend_model_animation(const Model& model, ModelAnimationState& state,
                                  std::string_view name, std::int32_t percent_raw,
                                  std::int32_t blend_raw);
// Both samplers require actual nonempty retained frame_names; static consumers
// use animation_groups[group].base directly instead of sampling a fake frame.
void sample_model_mesh(const Model& model, std::size_t mesh_index,
                       ModelAnimationState state, std::span<Vertex> output);
// One output per animation_groups[group_index].base ordinal, including unused vertices.
// MDL7 positions retain file xyz order; normals are componentwise-negated authored
// xyz, without normalization or axis conversion. No material/UV duplication or
// canonical 64-byte record layout is implied.
// Requires retained animation and an exact-size output; errors preserve completed
// vertices/components as in sample_model_mesh. Does not require render meshes.
void sample_model_group(const Model& model, std::size_t group_index,
                        ModelAnimationState state, std::span<ModelMorphVertex> output);
Image load_image(std::span<const std::uint8_t> bytes, std::string_view logical_name);
} // namespace supercan
