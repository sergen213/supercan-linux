#pragma once

#include "d3d9_shader.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace supercan {
inline constexpr std::uint32_t effect_no_index = 0xffffffffu;

enum class EffectParameterType : std::uint32_t {
    void_type, boolean, integer, floating, string, texture, texture1d, texture2d,
    texture3d, texture_cube, sampler, sampler1d, sampler2d, sampler3d, sampler_cube,
    pixel_shader, vertex_shader, pixel_fragment, vertex_fragment, unsupported
};
enum class EffectParameterClass : std::uint32_t {
    scalar, vector, matrix_rows, matrix_columns, object, structure
};
struct EffectName {
    std::size_t offset{};
    std::span<const std::uint8_t> raw; // Complete declared bytes, including NUL and any tail.
    std::string_view text; // Original byte encoding, not UTF-8 conversion.
};
struct EffectType {
    std::size_t offset{}, end_offset{}, storage_bytes{}, element_storage_bytes{};
    EffectParameterType type{};
    EffectParameterClass class_id{};
    EffectName name, semantic;
    std::uint32_t elements{}, rows{}, columns{};
    std::vector<std::uint32_t> members; // Type arena IDs, in declaration order.
    std::span<const std::uint8_t> raw;
};
enum class EffectValueKind { numeric, array, structure, sampler, object };
struct EffectValue {
    std::size_t offset{};
    std::uint32_t type{}, object_id{effect_no_index};
    EffectValueKind kind{};
    std::span<const std::uint8_t> raw; // Numeric words/object ID or consumed sampler record bytes.
    std::vector<std::uint32_t> children; // Value arena IDs, ordered array elements/struct members.
    std::vector<std::uint32_t> states; // State arena IDs, ordered sampler assignments.
};
struct EffectParameter {
    std::size_t offset{};
    std::uint32_t type{}, value{}, flags{};
    std::vector<std::uint32_t> annotations; // Parameter arena IDs; annotation records have no flags.
};
struct EffectState {
    std::size_t offset{};
    std::uint32_t operation{}, index{}, type{}, value{};
    std::string_view operation_name; // Empty for a bounded unknown operation; numeric ID/raw are retained.
    std::span<const std::uint8_t> raw;
    std::vector<std::uint32_t> resources; // All ordered replacements, not only the final binding.
};
struct EffectPass {
    std::size_t offset{};
    EffectName name;
    std::vector<std::uint32_t> annotations, states;
};
struct EffectTechnique {
    std::size_t offset{};
    EffectName name;
    std::vector<std::uint32_t> annotations;
    std::vector<EffectPass> passes;
};
enum class EffectObjectSource { object_record, resource };
struct EffectObject {
    std::size_t record_offset{}, offset{}; // Size word and unpadded payload, respectively.
    std::uint32_t object_id{}, source_index{}, program{effect_no_index};
    EffectObjectSource source{};
    std::span<const std::uint8_t> raw, padding;
};
enum class EffectResourceUsage : std::uint32_t { shader_or_expression, parameter, array_selector };
struct EffectResource {
    std::size_t offset{};
    std::uint32_t technique_index{}, index{}, element_index{}, state_index{}, state{}, object{};
    EffectResourceUsage usage{};
    EffectName parameter_name;
    std::vector<std::uint32_t> matching_symbols; // All matching declarations in original order.
    std::uint32_t selector_program{effect_no_index};
    std::size_t selector_program_offset{}; // Absolute FX offset, valid when selector_program is present.
    std::span<const std::uint8_t> raw; // Five target/usage words, preserving unused operands too.
};
struct EffectObjectReference { std::uint32_t object_id{}, type{}, value{}; };
struct EffectSymbol { std::string name; std::uint32_t type{}, value{}; };
struct Effect {
    // Every span/string_view (including nested D3d9Shader views) borrows the immutable input.
    // Caller must keep input storage alive and unchanged for the entire Effect lifetime.
    std::span<const std::uint8_t> raw, trailing_bytes;
    std::size_t metadata_offset{}, metadata_end_offset{};
    std::uint32_t shader_bookkeeping_count{}, object_count{};
    std::vector<EffectType> types;
    std::vector<EffectValue> values;
    std::vector<EffectParameter> parameter_records;
    std::vector<std::uint32_t> parameters;
    std::vector<EffectTechnique> techniques;
    std::vector<EffectState> states;
    std::vector<EffectObject> objects; // Every assignment, including repeated object IDs.
    std::vector<std::uint32_t> object_slots; // Final assignment ID per declared slot, or effect_no_index.
    std::vector<EffectObjectReference> object_references;
    std::vector<EffectResource> resources;
    std::vector<EffectSymbol> symbols; // Derived lookup paths; duplicate declarations remain distinct.
    std::vector<D3d9Shader> programs; // Internal offsets are program-span relative; payload/selector stores FX base.
};
Effect load_effect(std::span<const std::uint8_t> bytes);
} // namespace supercan
