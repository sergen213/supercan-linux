#pragma once

#include "assets/d3d9_shader.hpp"

#include <array>
#include <bitset>
#include <cstdint>
#include <span>
#include <string_view>

namespace supercan {
// Raw architectural words, NOT the abstract MS _controlfp DWORD encoding.
// Reports live ambient state; the core never installs/resets an FP environment.
// The selector is explicit caller provenance for 101c05c8; relative indexing
// always uses 101a651f, irrespective of this typed-output conversion selector.
struct NumericEnvironment {
    std::uint16_t control_word{}, status_word{};
    std::uint32_t mxcsr{}, conversion_capability_selector{};
};
NumericEnvironment capture_pres_numeric_environment(std::uint32_t conversion_capability_selector) noexcept;
// Typed input/scatter operations use live ambient x87/SIMD state and capture it
// after conversion. BOOL/INT words are signed, never normalized to true/false.
// Integer selector0 uses 101a651f low32; nonzero uses 101a6507 signed32 CVTT.
std::uint64_t pres_signed_word_to_double(std::uint32_t raw, NumericEnvironment&) noexcept;
std::uint64_t pres_float_word_to_double(std::uint32_t raw, NumericEnvironment&) noexcept;
std::uint32_t pres_double_to_float_word(std::uint64_t raw, NumericEnvironment&) noexcept;
std::uint32_t pres_double_to_integer_word(std::uint64_t raw, NumericEnvironment&) noexcept;

// Required whenever their respective opcodes actually call them (n>0); no libm defaults.
// Providers receive FLD-quieted wide inputs and must honor ambient RC, masks,
// sticky flags and traps. Numeric/import-provider fidelity is caller-qualified.
// A callback changing ambient state changes subsequent instructions, as in source.
struct PresNumericProvider {
    long double (*sin)(long double, NumericEnvironment&){};
    long double (*cos)(long double, NumericEnvironment&){};
    long double (*pow)(long double base, long double exponent, NumericEnvironment&){};
    long double (*sqrt)(long double absolute_input, NumericEnvironment&){};
    long double (*floor)(double spilled_argument, NumericEnvironment&){};
};
struct PresMappedTable {
    // Starts at the actual table base and covers the owning arena's remaining
    // physical bytes, NOT a logical register-family count. Tables may overlap;
    // unmasked lane advance can legitimately enter the next bank in that arena.
    std::span<std::uint8_t> bytes;
    std::uint32_t mask{}; // Applied ONLY when resolving the initial pointer.
    bool mapped{};        // No implicit bank/default/fallback for absent mappings.
};
using PresMappedTables = std::array<PresMappedTable, 10>; // Indexed by original table ID.
struct PresWorkspace {
    std::array<std::uint64_t, 256> temporary_words; // Values deliberately not initialized.
    std::bitset<256> written;
};
enum class PresError {
    none, unsupported_opcode, unsupported_table, unmapped_table, range,
    uninitialized_read, zero_literal_count, missing_numeric_provider,
    unproved_memcpy_overlap, invalid_program
};
struct PresResult {
    PresError error{PresError::none};
    std::size_t instruction_offset{};
    std::uint32_t table{};
    std::string_view detail;
    explicit operator bool() const noexcept { return error == PresError::none; }
};
// Execute exactly declared_instruction_count, never unexecuted_tail. Stream/PRES
// selection, source bank gathering and FP entry/restore belong to the caller.
// The validated borrowed operand raw span is authoritative (including complete
// ordered relative descriptors); empty raw permits explicitly authored typed IR.
// Execution indices are raw encoded_component_offset words, never display units.
// Mutations/status preceding an error remain visible. Unmasked hardware traps
// are not caught or translated. No allocation, input snapshot, or live defaults.
PresResult evaluate_preshader(const D3d9PresProgram&, const D3d9LiteralTable&,
                             const PresMappedTables&, PresWorkspace&,
                             const PresNumericProvider&, NumericEnvironment&) noexcept;
} // namespace supercan
