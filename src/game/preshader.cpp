#include "game/preshader.hpp"

#include <bit>
#include <cstring>
#include <limits>

#if !defined(__linux__) || !(defined(__x86_64__) || defined(__i386__)) || !defined(__GNUC__)
#error "Native preshader execution requires Linux GNU-compatible x87 inline assembly"
#endif
static_assert(std::numeric_limits<long double>::digits == 64 &&
              std::numeric_limits<long double>::max_exponent == 16384,
              "Preshader callbacks require x87 extended precision, not binary64 long double");
static_assert(std::endian::native == std::endian::little);
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);

namespace supercan {
NumericEnvironment capture_pres_numeric_environment(std::uint32_t selector) noexcept {
    NumericEnvironment e; e.conversion_capability_selector = selector;
    asm volatile("fnstcw %0; fnstsw %1; stmxcsr %2"
                 : "=m"(e.control_word), "=m"(e.status_word), "=m"(e.mxcsr));
    return e;
}
namespace {
// All arithmetic uses the source instruction sequence under LIVE PC/RC/masks.
// Memory copies only transport raw words; they never perform arithmetic loads.
// Reserve both x87 stack slots in every two-push sequence (including comparisons).
// Checked raw-byte addresses are read by x87 at the actual instruction, not
// snapshotted into C++ doubles. x87 supports these unaligned little-endian loads;
// no misaligned/aliasing double lvalue is ever formed.
long double loaded(const std::uint8_t* x, bool absolute = false) noexcept {
    long double y;
    if (absolute) asm volatile("fldl (%1); fabs; fstpt %0" : "=m"(y) : "r"(x) : "st", "memory");
    else asm volatile("fldl (%1); fstpt %0" : "=m"(y) : "r"(x) : "st", "memory");
    return y;
}
void stored(long double x, std::uint8_t* out) noexcept {
    asm volatile("fldt %0; fstpl (%1)" : : "m"(x), "r"(out) : "st", "memory");
}
void spill64(const std::uint8_t* x, std::uint8_t* out) noexcept {
    asm volatile("fldl (%0); fstpl (%1)" : : "r"(x), "r"(out) : "st", "memory");
}
void discard_constant() noexcept {
    // Source dispatch/cleanup FSTP of retained constants clears C1, not sticky
    // exceptions. Keep the C++/x87 ABI stack balanced rather than hiding a live
    // stack entry from the compiler across separate asm blocks/callbacks.
    asm volatile("fld1; fstp %%st(0)" : : : "st");
}
void zero(std::uint8_t* out) noexcept {
    asm volatile("fldz; fstpl (%0)" : : "r"(out) : "st", "memory");
}
void negated(const std::uint8_t* x, std::uint8_t* out) noexcept {
    asm volatile("fldl (%0); fchs; fstpl (%1)" : : "r"(x), "r"(out) : "st", "memory");
}
void reciprocal(const std::uint8_t* x, std::uint8_t* out) noexcept {
    asm volatile("fld1; fdivl (%0); fstpl (%1)" : : "r"(x), "r"(out) : "st", "memory");
}
void reciprocal_wide(long double x, std::uint8_t* out) noexcept {
    asm volatile("fldt %0; fld1; .byte 0xde, 0xf1; fstpl (%1)"
                 : : "m"(x), "r"(out) : "st", "st(1)", "memory"); // Original FDIVRP.
}
void fraction(const std::uint8_t* source, long double floor_result, std::uint8_t* out) noexcept {
    asm volatile("fldt %1; fsubrl (%0); fstpl (%2)"
                 : : "r"(source), "m"(floor_result), "r"(out) : "st", "memory");
}
void sum(const std::uint8_t* first, const std::uint8_t* second, std::uint8_t* out) noexcept {
    asm volatile("fldl (%1); faddl (%0); fstpl (%2)"
                 : : "r"(first), "r"(second), "r"(out) : "st", "memory");
}
void product(const std::uint8_t* first, const std::uint8_t* second, std::uint8_t* out) noexcept {
    asm volatile("fldl (%1); fmull (%0); fstpl (%2)"
                 : : "r"(first), "r"(second), "r"(out) : "st", "memory");
}
void dot_term(const std::uint8_t* first, const std::uint8_t* second, std::uint8_t* out) noexcept {
    asm volatile("fldl (%1); fmull (%0); faddl (%2); fstpl (%2)"
                 : : "r"(first), "r"(second), "r"(out) : "st", "memory");
}
bool max_first(const std::uint8_t* first, const std::uint8_t* second) noexcept {
    std::uint16_t status;
    asm volatile("fldl (%2); fcompl (%1); fnstsw %0"
                 : "=m"(status) : "r"(first), "r"(second) : "st", "memory");
    return (status & 0x0500u) == 0x0100u;
}
bool cmp_first(const std::uint8_t* condition) noexcept {
    std::uint16_t status;
    asm volatile("fldz; fcoml (%1); fnstsw %0; fstp %%st(0)"
                 : "=m"(status) : "r"(condition) : "st", "memory");
    const auto bits = status & 0x4100u;
    return bits == 0x0100u || bits == 0x4000u;
}
std::uint32_t source_integer_651f(const std::uint8_t* x) noexcept {
    // Exact 101a651f FST32 sign-copy, live-CW FISTP64/FILD64, residual
    // FST32 and carry correction. Neither CVTTSD2SI nor a C++ cast is this helper.
    std::uint64_t integer;
    float sign, residual;
    asm volatile(
        "fldl (%[source]); fld %%st(0); fsts %[sign]; fistpq (%[integer_address]); fildq (%[integer_address]);\n"
        "cmpl $0, (%[integer_address]); jne 1f; movl 4(%[integer_address]), %%eax; andl $0x7fffffff, %%eax; jne 1f;\n"
        "fstps %[sign]; fstps %[sign]; jmp 2f;\n"
        "1: .byte 0xde, 0xe9; fstps %[residual];\n"
        "2:"
        : [integer] "=m"(integer), [sign] "=m"(sign), [residual] "=m"(residual)
        : [source] "r"(x), [integer_address] "r"(&integer)
        : "eax", "cc", "st", "st(1)", "memory");
    const auto low = static_cast<std::uint32_t>(integer);
    if ((integer & 0x7fffffffffffffffull) == 0) return low;
    auto bits = std::bit_cast<std::uint32_t>(residual);
    const bool negative = (std::bit_cast<std::uint32_t>(sign) & 0x80000000u) != 0;
    if (negative) bits ^= 0x80000000u;
    const auto carry = static_cast<std::uint32_t>((std::uint64_t(bits) + 0x7fffffffu) >> 32);
    return negative ? low + carry : low - carry;
}
struct Pointer {
    const std::uint8_t* base{};
    std::size_t extent{}, offset{};
    std::uint32_t table{};
};
struct Execution {
    const D3d9LiteralTable& literals;
    const PresMappedTables& tables;
    PresWorkspace& workspace;
    std::span<const D3d9PresRegister> relative_registers;
    PresResult result;
    bool fail(PresError error, std::string_view detail, std::uint32_t table = 0) noexcept {
        result.error = error; result.detail = detail; result.table = table; return false;
    }
    bool resolve(std::uint32_t table, std::uint32_t q, Pointer& p, bool destination = false,
                 bool relative = false) noexcept {
        p.table = table;
        if ((destination && table != 7 && table != 4 && table != 5 && table != 6) ||
            (relative && table == 9))
            return fail(PresError::unsupported_table, "table not permitted in this operand role", table);
        if (table == 1) {
            if (literals.declared_count == 0)
                return fail(PresError::zero_literal_count, "used CLIT has zero declared count", table);
            const auto extent = std::uint64_t(literals.declared_count) * 8;
            if (extent > literals.literal_words.bytes.size())
                return fail(PresError::range, "declared CLIT exceeds borrowed literal bytes", table);
            p.base = literals.literal_words.bytes.data(); p.extent = static_cast<std::size_t>(extent);
            p.offset = std::size_t(q % literals.declared_count) * 8;
        } else if (table == 7) {
            p.base = reinterpret_cast<const std::uint8_t*>(workspace.temporary_words.data());
            p.extent = sizeof(workspace.temporary_words); p.offset = std::size_t(q & 255u) * 8;
        } else if ((table >= 2 && table <= 6) || table == 9) {
            const auto& mapped = tables[table];
            if (!mapped.mapped) return fail(PresError::unmapped_table, "caller has not mapped table", table);
            p.base = mapped.bytes.data(); p.extent = mapped.bytes.size();
            const auto offset = std::uint64_t(q & mapped.mask) * (table == 9 ? 4 : 8);
            if (offset > std::numeric_limits<std::size_t>::max())
                return fail(PresError::range, "resolved byte offset exceeds address space", table);
            p.offset = static_cast<std::size_t>(offset);
        } else return fail(PresError::unsupported_table, "unsupported original register table", table);
        return true;
    }
    bool range(const Pointer& p, std::size_t count) noexcept {
        if (p.offset > p.extent || count > (p.extent - p.offset) / 8)
            return fail(PresError::range, "unmasked component span exceeds mapped table", p.table);
        return true;
    }
    bool initialized(const Pointer& p, std::size_t component = 0) noexcept {
        if (p.table == 7 && !workspace.written.test(p.offset / 8 + component))
            return fail(PresError::uninitialized_read, "temporary word not written in this entry", 7);
        return true;
    }
    const std::uint8_t* address(const Pointer& p, std::size_t component = 0) const noexcept {
        return p.base + p.offset + 8 * component;
    }
    void mark(const Pointer& p, std::size_t component = 0) noexcept {
        if (p.table == 7) workspace.written.set(p.offset / 8 + component);
    }
    bool operand(const D3d9PresOperand& o, Pointer& p, bool destination = false) noexcept {
        std::uint32_t accumulator = 0;
        if (!o.raw.bytes.empty()) {
            // Consume the stable IR's retained descriptor, not a second FXLC parser.
            // Each pair is exactly the source-proved table/index order.
            if (o.raw.bytes.size() % 4 != 0 || o.raw.size() < 3)
                return fail(PresError::invalid_program, "incomplete borrowed operand descriptor");
            const auto steps = o.raw[0];
            if (std::uint64_t(steps) * 2 + 3 != o.raw.size() || (destination && steps != 0))
                return fail(PresError::invalid_program, "invalid ordered relative descriptor extent");
            for (std::size_t i = 0; i != steps; ++i) {
                Pointer step;
                const auto q = o.raw[2 + 2 * i] + 4u * accumulator;
                if (!resolve(o.raw[1 + 2 * i], q, step, false, true) || !range(step, 1) ||
                    !initialized(step)) return false;
                accumulator = source_integer_651f(address(step));
            }
            return resolve(o.raw[1 + 2 * std::size_t(steps)],
                           o.raw[2 + 2 * std::size_t(steps)] + 4u * accumulator, p, destination);
        }
        if ((destination && o.relative_count != 0) || o.relative_begin > relative_registers.size() ||
            o.relative_count > relative_registers.size() - o.relative_begin)
            return fail(PresError::invalid_program, "typed relative descriptor span is not source-valid");
        for (std::size_t i = 0; i != o.relative_count; ++i) {
            const auto& reg = relative_registers[o.relative_begin + i];
            Pointer step;
            if (!resolve(reg.table, reg.encoded_component_offset + 4u * accumulator, step, false, true) ||
                !range(step, 1) || !initialized(step)) return false;
            accumulator = source_integer_651f(address(step));
        }
        return resolve(o.reg.table, o.reg.encoded_component_offset + 4u * accumulator, p, destination);
    }
};
unsigned source_count(std::uint32_t op) noexcept {
    switch (op) {
    case 0x100: case 0x101: case 0x103: case 0x104: case 0x105:
    case 0x107: case 0x108: case 0x109: return 1;
    case 0x201: case 0x204: case 0x205: case 0x500: return 2;
    case 0x300: return 3;
    default: return 0;
    }
}
std::string_view missing(std::uint32_t op, const PresNumericProvider& p) noexcept {
    if (op == 0x104 && !p.floor) return "floor(double) numeric provider is unavailable";
    if (op == 0x105 && !p.pow) return "pow(2,x) numeric provider is unavailable";
    if (op == 0x107 && !p.sqrt) return "sqrt(abs(x)) numeric provider is unavailable";
    if (op == 0x108 && !p.sin) return "sin(x) numeric provider is unavailable";
    if (op == 0x109 && !p.cos) return "cos(x) numeric provider is unavailable";
    return {};
}
} // namespace
std::uint64_t pres_signed_word_to_double(std::uint32_t raw, NumericEnvironment& environment) noexcept {
    std::uint64_t result;
    asm volatile("fildl %1; fstpl %0" : "=m"(result) : "m"(raw) : "st");
    environment = capture_pres_numeric_environment(environment.conversion_capability_selector);
    return result;
}
std::uint64_t pres_float_word_to_double(std::uint32_t raw, NumericEnvironment& environment) noexcept {
    std::uint64_t result;
    asm volatile("flds %1; fstpl %0" : "=m"(result) : "m"(raw) : "st");
    environment = capture_pres_numeric_environment(environment.conversion_capability_selector);
    return result;
}
std::uint32_t pres_double_to_float_word(std::uint64_t raw, NumericEnvironment& environment) noexcept {
    std::uint32_t result;
    asm volatile("fldl %1; fstps %0" : "=m"(result) : "m"(raw) : "st");
    environment = capture_pres_numeric_environment(environment.conversion_capability_selector);
    return result;
}
std::uint32_t pres_double_to_integer_word(std::uint64_t raw, NumericEnvironment& environment) noexcept {
    std::uint32_t result;
    if (environment.conversion_capability_selector == 0) {
        result = source_integer_651f(reinterpret_cast<const std::uint8_t*>(&raw));
    } else {
        // 101a6507 consumes x87 ST0 through a binary64 spill, then converts to
        // signed32 with SIMD truncation. x87 and MXCSR exceptions stay separate.
        std::uint64_t spilled;
        asm volatile("fldl %[source]; fstpl %[spilled]; cvttsd2si %[spilled], %[result]"
                     : [spilled] "=m"(spilled), [result] "=r"(result)
                     : [source] "m"(raw) : "st");
    }
    environment = capture_pres_numeric_environment(environment.conversion_capability_selector);
    return result;
}
PresResult evaluate_preshader(const D3d9PresProgram& program, const D3d9LiteralTable& literals,
                             const PresMappedTables& tables, PresWorkspace& workspace,
                             const PresNumericProvider& provider, NumericEnvironment& environment) noexcept {
    workspace.written.reset();
    Execution e{literals, tables, workspace, program.relative_registers, {}};
    auto capture = [&]() { environment = capture_pres_numeric_environment(environment.conversion_capability_selector); };
    auto finish = [&]() { capture(); return e.result; };
    capture();
    if (program.declared_instruction_count > program.instructions.size()) {
        e.result.instruction_offset = program.offset;
        e.fail(PresError::invalid_program, "declared instruction count exceeds retained instructions");
        return finish();
    }
    for (std::size_t entry = 0; entry != program.declared_instruction_count; ++entry) {
        const auto& ins = program.instructions[entry]; e.result.instruction_offset = ins.offset;
        const auto op = (ins.token >> 20) & 0x7ffu;
        const auto n = std::size_t(ins.token & 0xfffffu); // Actual full twenty-bit wire count.
        const bool scalar = (ins.token & 0x80000000u) != 0;
        const auto count = source_count(op);
        if (count == 0 || (scalar && op != 0x201 && op != 0x204 && op != 0x205 && op != 0x500)) {
            e.fail(PresError::unsupported_opcode, "opcode/scalar dispatch is not an authored execution path");
            return finish();
        }
        if (ins.input_count < count || ins.input_begin > program.inputs.size() ||
            ins.input_count > program.inputs.size() - ins.input_begin) {
            e.fail(PresError::invalid_program, "instruction has missing source descriptors"); return finish();
        }
        // Source FLD1/FLDZ at instruction entry are waiting instructions, even
        // for raw MOV. Do not suppress a pending unmasked architectural trap.
        asm volatile("fwait" : : : "memory");
        std::array<Pointer, 3> sources;
        Pointer destination;
        // Complete ALL declared source pointer resolution, even unused descriptors.
        // Authored opcodes only use the first 1/2/3 pointers; no arbitrary arity
        // ceiling or pointless copy of the unused addresses is imposed here.
        for (std::size_t i = 0; i != ins.input_count; ++i) {
            Pointer resolved;
            if (!e.operand(program.inputs[ins.input_begin + i], resolved)) return finish();
            if (i < count) sources[i] = resolved;
        }
        if (!e.operand(ins.output, destination, true)) return finish();
        for (unsigned i = 0; i != count; ++i)
            if (!e.range(sources[i], scalar && i == 0 ? (n != 0 ? 1 : 0) : n)) return finish();
        if (!e.range(destination, op == 0x500 ? 1 : n)) return finish();
        if (n != 0) {
            const auto requirement = missing(op, provider);
            if (!requirement.empty()) {
                e.fail(PresError::missing_numeric_provider, requirement); return finish();
            }
        }
        if (op == 0x100 || n == 0) discard_constant();
        if (op == 0x100) {
            const auto bytes = n * 8;
            if (bytes == 0) continue;
            const auto* src = sources[0].base + sources[0].offset;
            auto* dst = const_cast<std::uint8_t*>(destination.base) + destination.offset;
            const auto a = reinterpret_cast<std::uintptr_t>(src), b = reinterpret_cast<std::uintptr_t>(dst);
            if ((a <= b ? b - a : a - b) < bytes) {
                e.fail(PresError::unproved_memcpy_overlap, "actual imported memcpy overlap semantics are not proved");
                return finish();
            }
            for (std::size_t i = 0; i != n; ++i)
                if (!e.initialized(sources[0], i)) return finish();
            std::memcpy(dst, src, bytes); // Not memmove; no arithmetic loads or NaN quieting.
            if (destination.table == 7)
                for (std::size_t i = 0; i != n; ++i) workspace.written.set(destination.offset / 8 + i);
            continue;
        }
        if (op == 0x500) {
            zero(const_cast<std::uint8_t*>(e.address(destination))); e.mark(destination);
        } // Zero BEFORE source-value reads, AFTER complete pointer resolution.
        for (std::size_t i = 0; i != n; ++i) {
            const auto first = scalar ? 0 : i;
            const auto output_component = op == 0x500 ? 0 : i;
            auto* out = const_cast<std::uint8_t*>(e.address(destination, output_component));
            if (op == 0x300) {
                if (!e.initialized(sources[0], i)) return finish();
                const auto selected = cmp_first(e.address(sources[0], i)) ? 1u : 2u;
                if (!e.initialized(sources[selected], i)) return finish();
                spill64(e.address(sources[selected], i), out);
            } else if (count == 2) {
                if (!e.initialized(sources[1], i) || !e.initialized(sources[0], first)) return finish();
                const auto* first_address = e.address(sources[0], first);
                const auto* second_address = e.address(sources[1], i);
                if (op == 0x201) {
                    const auto selected = max_first(first_address, second_address) ? 0u : 1u;
                    spill64(e.address(sources[selected], selected == 0 ? first : i), out);
                } else if (op == 0x204) sum(first_address, second_address, out);
                else if (op == 0x205) product(first_address, second_address, out);
                else dot_term(first_address, second_address, out);
            } else {
                if (!e.initialized(sources[0], i)) return finish();
                const auto* source = e.address(sources[0], i);
                switch (op) {
                case 0x101: negated(source, out); break;
                case 0x103: reciprocal(source, out); break;
                case 0x104: {
                    double argument;
                    asm volatile("fldl (%1); fstpl %0" : "=m"(argument) : "r"(source) : "st", "memory");
                    capture();
                    const long double returned = provider.floor(argument, environment);
                    fraction(source, returned, out); break; // FSUBR rereads source AFTER callback.
                }
                case 0x105: {
                    const double two = 2.0;
                    const long double base = loaded(reinterpret_cast<const std::uint8_t*>(&two));
                    const long double exponent = loaded(source); capture();
                    stored(provider.pow(base, exponent, environment), out); break;
                }
                case 0x107: {
                    const long double input = loaded(source, true); capture();
                    reciprocal_wide(provider.sqrt(input, environment), out); break;
                }
                case 0x108: {
                    const long double input = loaded(source); capture();
                    stored(provider.sin(input, environment), out); break;
                }
                case 0x109: {
                    const long double input = loaded(source); capture();
                    stored(provider.cos(input, environment), out); break;
                }
                default:
                    e.fail(PresError::unsupported_opcode, "unsupported unary execution path");
                    return finish();
                }
            }
            e.mark(destination, output_component);
        }
        if (op == 0x103) discard_constant(); // Source consumes retained1 after RCP loop.
    }
    return finish();
}
} // namespace supercan
