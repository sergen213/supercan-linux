#pragma once

#include "d3d9_shader.hpp"
#include <span>
#include <string>
#include <vector>

namespace supercan {
enum class D3d9SamplerDimension { texture1d = 1, texture2d = 2, cube = 3, volume = 4 };
struct D3d9GlslSamplerMapping { std::uint32_t index{}; D3d9SamplerDimension dimension{}; };
// Register type/index identifies the original interface register. Semantic usage
// uses D3DDECLUSAGE values. Locations apply only to vertex attributes.
struct D3d9GlslSemanticMapping {
    std::uint8_t register_type{}, usage{}, usage_index{};
    std::uint32_t register_index{}, location{};
    bool centroid{};
    std::uint8_t mask{15}; // Original register channels; disjoint SM3 semantics may share a register.
};
struct D3d9GlslBankDomain {
    std::uint16_t register_set{}; // CTAB: BOOL=0, INT4=1, FLOAT4=2.
    std::uint32_t first{}, count{};
};
enum class D3d9GlslClipConvention { unspecified, d3d_zero_to_one, gl_negative_one_to_one };
enum class D3d9GlslFragmentConvention { unspecified, gl_lower_left, d3d_upper_left };
struct D3d9GlslContext {
    std::span<const D3d9GlslSamplerMapping> samplers;
    std::span<const D3d9GlslSemanticMapping> semantics;
    std::span<const D3d9GlslBankDomain> relative_banks;
    D3d9GlslClipConvention clip{D3d9GlslClipConvention::unspecified};
    D3d9GlslFragmentConvention fragment{D3d9GlslFragmentConvention::unspecified};
};
struct D3d9GlslConstantRequirement {
    std::uint16_t register_set{};
    std::uint32_t first{}, count{};
    std::size_t source_offset{};
    std::string uniform;
    bool relative{};
};
struct D3d9GlslSamplerRequirement {
    std::uint32_t index{};
    D3d9SamplerDimension dimension{};
    std::size_t source_offset{};
    std::string uniform;
};
struct D3d9GlslInterfaceRequirement {
    std::uint8_t register_type{}, usage{}, usage_index{}, mask{};
    std::uint32_t register_index{}, location{};
    std::size_t source_offset{};
    std::string name;
    bool input{}, attribute{}, centroid{};
};
struct D3d9GlslLiteral {
    std::uint16_t register_set{};
    std::uint32_t index{};
    std::size_t source_offset{};
    std::array<std::uint32_t, 4> bits{};
};
struct D3d9Glsl {
    D3d9Stage stage{};
    std::string source;
    std::vector<D3d9GlslConstantRequirement> constants;
    std::vector<D3d9GlslSamplerRequirement> samplers;
    std::vector<D3d9GlslInterfaceRequirement> interfaces;
    std::vector<D3d9GlslLiteral> literals; // DEF bits; not live uniform uploads.
    std::vector<D3d9GlslLiteral> required_values; // SM2 SINCOS mandated coefficient bindings.
    bool partial_precision{};
    // GLSL arithmetic is not original D3D hardware precision/NaN/denormal parity.
};
// Pure root-stream lowering. Throws with original stream byte offset if a
// profile/control/interface prerequisite is unavailable. Owns no GL objects.
D3d9Glsl lower_d3d9_glsl(const D3d9Shader& shader, const D3d9GlslContext& context);
} // namespace supercan
