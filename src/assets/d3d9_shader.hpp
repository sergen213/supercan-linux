#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace supercan {
// All byte/string views borrow the immutable load input, which must outlive this IR.
// Offsets are bytes from that input's start; words are read little-endian, unaligned.
struct D3d9Words {
    std::size_t offset{};
    std::span<const std::uint8_t> bytes;
    std::size_t size() const noexcept { return bytes.size() / 4; }
    std::uint32_t operator[](std::size_t index) const;
};
struct D3d9String {
    std::size_t offset{};
    std::string_view text;
    bool present{};
};
enum class D3d9Stage { vertex, pixel, expression, preshader };
enum class D3d9OperandRole { destination, source, predicate, declaration, boolean_literal, integer_literal, float_literal };
struct D3d9Register {
    std::size_t offset{};
    std::uint32_t token{}, index{}, constant_index{};
    std::uint8_t type{}, write_mask{}, destination_modifier{}, destination_shift_bits{}, swizzle_bits{}, source_modifier{};
    std::int8_t destination_shift{};
    bool relative{}, parameter_bit{}, is_constant{};
    std::array<std::uint8_t, 4> swizzle{};
};
struct D3d9Operand {
    D3d9OperandRole role{};
    std::size_t offset{};
    std::uint32_t token{}; // Also the exact literal bits, including nonfinite floats.
    D3d9Register reg{}, relative_register{};
    bool has_relative_register{}, implicit_relative_register{};
    std::uint8_t usage{}, usage_index{}, texture_type{};
};
struct D3d9Instruction {
    std::size_t offset{}, end_offset{}, stream{};
    std::uint32_t token{};
    std::uint16_t opcode{};
    std::string_view name;
    std::uint8_t control_bits{}, operand_count{};
    bool predicated{}, coissue{}, texture_project{}, texture_bias{};
    std::array<D3d9Operand, 6> operands{};
    D3d9Words raw;
};
struct D3d9CtabLayout {
    std::uint64_t element_register_stride{}, element_default_word_stride{}, register_span{}, default_word_span{};
    bool supported{};
};
struct D3d9CtabMember {
    std::size_t offset{}, type{};
    D3d9String name;
    std::array<std::uint64_t, 4> register_offset{}, default_word_offset{};
};
struct D3d9CtabType {
    std::size_t offset{}, member_begin{}, member_count{};
    std::uint16_t type_class{}, type{}, rows{}, columns{}, elements{};
    std::size_t member_info_offset{};
    D3d9Words raw;
    std::array<D3d9CtabLayout, 4> layouts{};
};
struct D3d9Constant {
    std::size_t offset{}, type{};
    D3d9String name;
    std::uint16_t register_set{}, register_index{}, register_count{}, reserved{};
    D3d9Words raw, defaults;
    bool has_defaults{};
};
struct D3d9ConstantTable {
    std::size_t offset{}, stream{}, constant_info_offset{};
    std::uint32_t header_size{}, version{}, flags{};
    D3d9String creator, target;
    std::vector<D3d9Constant> constants;
    std::vector<D3d9CtabType> types;
    std::vector<D3d9CtabMember> members;
};
struct D3d9PresRegister {
    std::size_t offset{};
    std::uint32_t table{}, encoded_component_offset{};
};
struct D3d9PresOperand {
    std::size_t offset{};
    std::size_t relative_begin{};
    std::uint32_t relative_count{};
    D3d9PresRegister reg{};
    D3d9Words raw;
};
struct D3d9PresInstruction {
    std::size_t offset{}, end_offset{}, input_begin{}, input_count{};
    std::uint32_t token{};
    std::uint16_t opcode{};
    std::uint32_t component_count{};
    std::string_view name;
    bool scalar_first_input{}, all_components_reduction{};
    std::uint8_t dotswiz_dimension{};
    D3d9PresOperand output;
    D3d9Words raw;
};
struct D3d9PresProgram {
    std::size_t offset{}, end_offset{}, stream{};
    std::uint32_t declared_instruction_count{};
    std::vector<D3d9PresInstruction> instructions;
    std::vector<D3d9PresOperand> inputs;
    std::vector<D3d9PresRegister> relative_registers; // Ordered source-relative chains.
    D3d9Words unexecuted_tail; // Outside declared count; semantics unassigned.
};
struct D3d9LiteralTable {
    std::size_t offset{}, stream{};
    std::uint32_t declared_count{};
    D3d9Words literal_words, unassigned_tail;
    std::uint64_t bits(std::size_t index) const;
};
enum class D3d9PrsiRegisterSet { float4, boolean, int4 };
// Wire order is float4, bool, int4; the original application order differs.
inline constexpr std::array<D3d9PrsiRegisterSet, 3> d3d9_prsi_apply_order{
    D3d9PrsiRegisterSet::float4, D3d9PrsiRegisterSet::int4, D3d9PrsiRegisterSet::boolean};
struct D3d9PrsiRange {
    std::size_t offset{};
    std::uint32_t register_start{}, register_count{};
    std::uint64_t source_double_start{}, source_double_count{}, source_double_stride{};
    std::uint64_t destination_word_start{}, destination_word_count{};
};
struct D3d9PrsiMap {
    D3d9PrsiRegisterSet register_set{};
    std::array<std::uint32_t, 2> raw_window_tokens{};
    bool output_enabled{};
    std::size_t count_offset{}, end_offset{};
    std::uint32_t range_count{};
    std::vector<D3d9PrsiRange> output_ranges;
};
struct D3d9Prsi {
    std::size_t offset{}, end_offset{}, stream{};
    D3d9Words raw, header, unassigned_tail;
    std::array<D3d9PrsiMap, 3> output_maps;
    bool structure_complete{}, mapping_complete{}; // Operational layout, not numeric parity.
};
enum class D3d9CommentKind { unknown, ctab, pres, clit, fxlc, prsi };
struct D3d9Comment {
    std::size_t offset{}, end_offset{}, stream{}, decoded_index{};
    std::uint32_t token{}, fourcc{};
    D3d9CommentKind kind{};
    bool empty_pres{};
    D3d9Words raw; // Comment payload, including FourCC.
};
enum class D3d9RecordKind { instruction, comment, end };
struct D3d9Record {
    std::size_t offset{}, stream{}, index{};
    D3d9RecordKind kind{};
};
struct D3d9Stream {
    std::size_t offset{}, end_offset{}, parent_comment{};
    std::uint32_t version_token{};
    std::uint8_t major{}, minor{};
    D3d9Stage stage{};
    bool has_parent{}, ended{}, mapping_complete{true};
    D3d9Words raw, trailing_words;
};
struct D3d9PresBinding {
    std::size_t stream{}, constant_table{}, constant{};
    std::uint32_t table{}, register_start{}, register_count{}, components_per_register{};
    bool supported{};
};
struct D3d9UnknownRecord {
    std::size_t offset{}, stream{};
    std::string_view reason;
    D3d9Words raw;
};
struct D3d9Shader {
    std::span<const std::uint8_t> source;
    std::vector<D3d9Stream> streams; // Root index 0; PRES children refer to parent comment.
    std::vector<D3d9Record> records; // Original traversal order; filter by stream.
    std::vector<D3d9Instruction> instructions;
    std::vector<D3d9Comment> comments;
    std::vector<D3d9ConstantTable> constant_tables;
    std::vector<D3d9PresProgram> programs;
    std::vector<D3d9LiteralTable> literal_tables;
    std::vector<D3d9Prsi> prsi_records;
    std::vector<D3d9PresBinding> bindings;
    std::vector<D3d9UnknownRecord> unknown_records;
};
// Also accepts expressions 0x46580200/0x46580201 and preshader 0x54580100.
// Malformed grammar/unsupported GPU instructions throw std::runtime_error.
// Structurally valid FXLC with unproved execution semantics retains unknown_records.
D3d9Shader load_d3d9_shader(std::span<const std::uint8_t> bytes);
} // namespace supercan
