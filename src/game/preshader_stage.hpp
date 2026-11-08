#pragma once

#include "preshader.hpp"
#include "assets/effect.hpp"
#include "assets/resource.hpp"

#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace supercan {
inline constexpr std::size_t pres_stage_no_index = std::numeric_limits<std::size_t>::max();

// Explicit runtime metadata, NOT wire reflection rows/columns. Offsets preserve
// the source packed cursor: structure children at +24, numeric leaves at +28.
struct PresMaterialType {
    std::size_t metadata_offset{};
    EffectParameterType type{EffectParameterType::unsupported};
    EffectParameterClass type_class{EffectParameterClass::object};
    std::uint32_t elements{}, dim_a{}, dim_b{}; // structure: dim_a is member count
};
struct PresSamplerState {
    std::uint32_t source_material_index{};
    std::uint16_t source_register_count{};
};
struct PresMaterial {
    std::string name;
    std::vector<std::uint32_t> words;
    std::vector<PresMaterialType> metadata;
    std::size_t root_metadata_offset{};
    std::uint32_t flags{}, generation{};
    // Caller-supplied identities of actual initial/current words and stamp.
    std::string word_provenance, generation_provenance;
    std::optional<PresSamplerState> sampler; // actual descriptor+4c/+4e, never a texture guess
};
enum class PresStageError { none, input_range, metadata_range, invalid_metadata, execution, scatter_range };
struct PresStageResult {
    PresStageError error{PresStageError::none};
    std::size_t child{}, binding{}, source_offset{};
    PresResult execution;
    std::string_view detail;
    explicit operator bool() const noexcept { return error == PresStageError::none; }
};
struct PresInputResult {
    PresStageError error{PresStageError::none};
    std::size_t metadata_offset{}, source_word{}, destination_byte{};
    std::uint32_t remaining_budget{}, produced_registers{};
    bool unsupported_leaf{}; // source no-write; cursor does NOT advance
    explicit operator bool() const noexcept { return error == PresStageError::none; }
};
// Physical destination remainder is required, including scalar FLOAT's four
// stores beyond its one-double logical advance. No allocation or lane clearing.
PresInputResult convert_pres_material(const PresMaterial&, std::span<std::uint8_t> destination,
                                     bool scalar_registers, std::uint32_t budget,
                                     const D3d9ConstantTable*, std::size_t ctab_type,
                                     NumericEnvironment&) noexcept;
struct PresStageBinding {
    std::size_t material{}, constant_table{}, constant{}, stage_index{}, child_index{};
};
struct PresStageCpuRecord {
    std::array<std::uint32_t, 3> spans{}, masks{}; // float, bool, int
    std::array<std::size_t, 3> intermediate_offsets{}, raw_offsets{}, input_offsets{};
    std::uint32_t input_mask{};
    std::array<std::uint32_t, 6> header{};
    std::array<std::size_t, 3> map_offsets{}; // relative to separate CPU record, +68 stream
    std::size_t storage_byte_size{};
    std::span<const std::uint8_t> source_stream; // immutable owner below; no copied FXO
    // Source +58 is unused/unwritten: deliberately no synthetic field/value.
};
struct PresStageChild {
    std::size_t stream{}, parent_comment{}, constant_table{pres_stage_no_index};
    std::size_t program{pres_stage_no_index}, literals{pres_stage_no_index}, prsi{pres_stage_no_index};
    PresStageCpuRecord cpu;
    D3d9LiteralTable runtime_literals; // borrowed words; source validator count0->1 projection
    std::vector<PresStageBinding> bindings; // original CTAB declaration order
};
struct PresStageRawChild {
    std::size_t child_index{}, constant_table{}, constant{}, material{pres_stage_no_index};
    std::size_t raw_offset{};
    std::uint16_t register_set{}, register_index{}, register_count{};
    bool excluded{};
};
struct PresStageFlatDescriptor {
    std::size_t byte_size{}, capacity{}, suffix_offset{};
    std::uint16_t suffix_count{}, child_count{};
};
struct PresStageIdentity {
    std::size_t binding_index{pres_stage_no_index}; // source effect+4c record ordinal
    std::uint32_t selected_object_id{effect_no_index}; // supplied selection, not object_slots guess
};
// Shader/Effect borrow immutable ResourceData bytes. All THREE caller objects
// must outlive this stage and must not move/mutate their storage. Authored IR can
// use a null source_owner/effect; that is not an original-asset provenance claim.
// One selected shader-binding descriptor from effect+4c (stride6c), not a
// whole-effect arena and not one independent arena per PRES comment. Source
// chooses the FIRST API-found PRES and rebuilds this binding's children.
class PreshaderStage {
public:
    PreshaderStage(const D3d9Shader&, std::vector<PresMaterial>,
                   const ResourceData* source_owner = nullptr, const Effect* effect = nullptr,
                   std::size_t stage_index = pres_stage_no_index,
                   std::uint32_t selected_object_id = effect_no_index);
    PreshaderStage(const PreshaderStage&) = delete;
    PreshaderStage& operator=(const PreshaderStage&) = delete;
    PreshaderStage(PreshaderStage&&) noexcept = default;
    PreshaderStage& operator=(PreshaderStage&&) noexcept = default;
    const D3d9Shader& shader() const noexcept { return *shader_; }
    const ResourceData* source_owner() const noexcept { return source_owner_; }
    const Effect* effect() const noexcept { return effect_; }
    D3d9Stage gpu_stage() const noexcept { return gpu_stage_; }
    const PresStageIdentity& identity() const noexcept { return identity_; }
    const PresStageFlatDescriptor& descriptor() const noexcept { return descriptor_; }
    const std::vector<PresStageChild>& children() const noexcept { return children_; }
    const std::vector<PresStageRawChild>& raw_children() const noexcept { return raw_children_; }
    // Records/order remain stable; caller may update their actual words,
    // metadata and generation. No registration identity is inferred anew.
    std::span<PresMaterial> materials() noexcept { return materials_; }
    std::span<const PresMaterial> materials() const noexcept { return materials_; }
    std::span<std::uint8_t> arena() noexcept { return arena_; }
    std::span<const std::uint8_t> arena() const noexcept { return arena_; }
    std::span<const std::uint8_t> raw_registers(D3d9PrsiRegisterSet) const noexcept;
    // source_effect_threshold is the actual effect stamp, never a last-seen
    // cache counter. Explicit scratch mappings remain absent unless supplied.
    PresStageResult evaluate(std::uint32_t source_effect_threshold, PresWorkspace&,
                             const PresNumericProvider&, NumericEnvironment&,
                             PresMappedTable table3 = {}, PresMappedTable table9 = {},
                             PresMappedTable absent_ctab_table2 = {}) noexcept;
private:
    const D3d9Shader* shader_;
    const ResourceData* source_owner_;
    const Effect* effect_;
    D3d9Stage gpu_stage_;
    PresStageIdentity identity_;
    PresStageFlatDescriptor descriptor_;
    std::array<std::size_t, 3> raw_offsets_{}, raw_sizes_{};
    std::vector<PresMaterial> materials_;
    std::vector<PresStageChild> children_;
    std::vector<PresStageRawChild> raw_children_;
    std::vector<std::uint8_t> arena_;
};
} // namespace supercan
