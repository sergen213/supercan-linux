#include "game/preshader.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <bit>
#include <cmath>
#include <cstring>
#include <deque>
#include <iostream>
#include <limits>
#include <utility>
#include <vector>

namespace {
using namespace supercan;
using Bytes = std::vector<std::uint8_t>;
void word(Bytes& b, std::uint32_t x) {
    for (unsigned i = 0; i != 4; ++i) b.push_back(static_cast<std::uint8_t>(x >> (8 * i)));
}
D3d9PresOperand operand(std::uint32_t table, std::uint32_t index) {
    D3d9PresOperand o; o.reg.table = table; o.reg.encoded_component_offset = index; return o;
}
struct Program {
    D3d9PresProgram ir;
    std::deque<Bytes> descriptors;
    D3d9PresOperand relative(std::initializer_list<std::uint32_t> words) {
        descriptors.emplace_back(); for (auto x : words) word(descriptors.back(), x);
        D3d9PresOperand o; o.raw.bytes = descriptors.back(); return o;
    }
    void add(std::uint32_t op, unsigned n, D3d9PresOperand dst,
             std::initializer_list<D3d9PresOperand> src, bool scalar = false) {
        D3d9PresInstruction i; i.offset = 100 + ir.instructions.size() * 40;
        i.token = (op << 20) | n | (scalar ? 0x80000000u : 0);
        i.opcode = static_cast<std::uint16_t>(op); i.component_count = n;
        i.input_begin = ir.inputs.size(); i.input_count = src.size(); i.output = dst;
        i.scalar_first_input = scalar;
        ir.inputs.insert(ir.inputs.end(), src); ir.instructions.push_back(i);
        ++ir.declared_instruction_count;
    }
};
struct Bank {
    // Deliberately byte-unaligned; no native double pointer accesses.
    std::array<std::uint8_t, 1 + 8 * 260> storage{};
    std::span<std::uint8_t> bytes{storage.data() + 1, storage.size() - 1};
    void bits(unsigned i, std::uint64_t v) { std::memcpy(bytes.data() + 8 * i, &v, 8); }
    void set(unsigned i, double v) { bits(i, std::bit_cast<std::uint64_t>(v)); }
    std::uint64_t bits(unsigned i) const { std::uint64_t v; std::memcpy(&v, bytes.data() + 8 * i, 8); return v; }
    double get(unsigned i) const { return std::bit_cast<double>(bits(i)); }
};
// Qualified Linux extended-libm providers only: these are NOT MSVCRT numeric parity.
long double sine(long double x, NumericEnvironment&) { return std::sin(x); }
long double cosine(long double x, NumericEnvironment&) { return std::cos(x); }
long double power(long double a, long double b, NumericEnvironment&) { return std::pow(a, b); }
long double root(long double x, NumericEnvironment&) { return std::sqrt(x); }
long double flooring(double x, NumericEnvironment&) { return std::floor(static_cast<long double>(x)); }
const PresNumericProvider libm{sine, cosine, power, root, flooring};
// Deliberately non-CRT wide-return ABI stress provider, not a floor algorithm claim.
// A real nextafterl computation produces a low bit lost by an accidental double callback.
long double wide_return(double x, NumericEnvironment&) {
    return std::nextafter(std::floor(static_cast<long double>(x)), -std::numeric_limits<long double>::infinity());
}
long double checked_sine(long double x, NumericEnvironment& e) {
    std::uint64_t significand; std::memcpy(&significand, &x, 8);
    assert((significand & (1ull << 62)) != 0); // FLD already quieted binary80 NaN.
    assert((e.status_word & 1u) != 0);         // Invalid already visible BEFORE provider call.
    return std::sin(x);
}
std::uint8_t* floor_source;
long double rereading_floor(double x, NumericEnvironment&) {
    const long double result = std::floor(static_cast<long double>(x));
    const double changed = 4.25;
    std::memcpy(floor_source, &changed, 8); // Authored provider side effect, not original CRT behavior.
    return result;
}
struct Fixture {
    Bank bank;
    PresMappedTables tables{};
    PresWorkspace workspace;
    NumericEnvironment env = capture_pres_numeric_environment(0);
    D3d9LiteralTable literals;
    Fixture() {
        for (auto id : {2u, 3u, 4u, 5u, 6u, 9u}) tables[id] = {bank.bytes, 255, true};
    }
    PresResult run(const Program& p, const PresNumericProvider& provider = libm) {
        return evaluate_preshader(p.ir, literals, tables, workspace, provider, env);
    }
};
void all_thirteen() {
    Fixture f; f.bank.set(0, 2); f.bank.set(1, 3); f.bank.set(2, -4); f.bank.set(3, 1.25);
    Program p;
    p.add(0x204, 1, operand(4, 16), {operand(2, 0), operand(3, 1)});
    p.add(0x205, 1, operand(4, 17), {operand(2, 0), operand(3, 1)});
    p.add(0x201, 1, operand(4, 18), {operand(2, 0), operand(3, 1)});
    p.add(0x300, 1, operand(4, 19), {operand(2, 2), operand(3, 0), operand(3, 1)});
    p.add(0x500, 2, operand(4, 20), {operand(2, 0), operand(3, 0)});
    p.add(0x100, 1, operand(5, 21), {operand(2, 2)});
    p.add(0x101, 1, operand(6, 22), {operand(2, 2)});
    p.add(0x103, 1, operand(4, 23), {operand(2, 0)});
    p.add(0x104, 1, operand(4, 24), {operand(2, 3)});
    p.add(0x105, 1, operand(4, 25), {operand(2, 1)});
    p.add(0x107, 1, operand(4, 26), {operand(2, 2)});
    p.add(0x108, 1, operand(4, 27), {operand(2, 0)});
    p.add(0x109, 1, operand(4, 28), {operand(2, 0)});
    assert(f.run(p));
    const std::array<double, 11> expected{5, 6, 3, 3, 13, -4, 4, .5, .25, 8, .5};
    for (unsigned i = 0; i != expected.size(); ++i) assert(f.bank.get(16 + i) == expected[i]);
    assert(f.bank.get(27) == static_cast<double>(std::sin(2.L)));
    assert(f.bank.get(28) == static_cast<double>(std::cos(2.L)));
    assert(f.env.control_word == capture_pres_numeric_environment(0).control_word);
    std::cout << "authored Linux-libm-qualified all13: 5 6 3 3 13 -4 4 .5 .25 8 .5 sinl(2) cosl(2)\n";
}
void alias_and_temporaries() {
    Fixture f; f.bank.set(0, 2); f.bank.set(10, 3); f.bank.set(11, 4);
    Program scalar; scalar.add(0x204, 2, operand(4, 0), {operand(2, 0), operand(3, 10)}, true);
    assert(f.run(scalar)); assert(f.bank.get(0) == 5 && f.bank.get(1) == 9);
    Program dot; dot.add(0x500, 1, operand(7, 0), {operand(7, 0), operand(7, 0)});
    dot.add(0x100, 1, operand(4, 2), {operand(7, 0)});
    assert(f.run(dot)); assert(f.bank.bits(2) == 0);
    Program bad; bad.add(0x101, 1, operand(4, 2), {operand(7, 0)});
    assert(f.run(bad).error == PresError::uninitialized_read); // Reset on every entry.
    Program relative; relative.add(0x500, 1, operand(7, 0),
        {relative.relative({1, 7, 0, 7, 0}), operand(2, 0)});
    assert(f.run(relative).error == PresError::uninitialized_read); // Relative loads precede DOT's zero.
    Program partial; partial.add(0x100, 1, operand(7, 0), {operand(2, 0)});
    partial.add(0x500, 2, operand(4, 8), {operand(7, 0), operand(2, 0)});
    assert(f.run(partial).error == PresError::uninitialized_read);
    assert(f.bank.get(8) == 25); // First DOT term committed before second uninitialized read.
    Program scalar_dot; f.bank.set(0, 7); f.bank.set(10, 2); f.bank.set(11, 3);
    scalar_dot.add(0x500, 2, operand(4, 0), {operand(2, 0), operand(3, 10)}, true);
    assert(f.run(scalar_dot)); assert(f.bank.bits(0) == 0);
    f.bank.set(0, 2); f.bank.set(10, 3); f.bank.set(11, 4);
    Program scalar_mul; scalar_mul.add(0x205, 2, operand(4, 0), {operand(2, 0), operand(3, 10)}, true);
    assert(f.run(scalar_mul)); assert(f.bank.get(0) == 6 && f.bank.get(1) == 24);
    f.bank.set(0, 2); f.bank.set(11, 1);
    Program scalar_max; scalar_max.add(0x201, 2, operand(4, 0), {operand(2, 0), operand(3, 10)}, true);
    assert(f.run(scalar_max)); assert(f.bank.get(0) == 3 && f.bank.get(1) == 3);
    Program selected; f.bank.set(0, 1); f.bank.set(10, 17);
    selected.add(0x300, 1, operand(4, 2), {operand(2, 0), operand(3, 10), operand(7, 19)});
    assert(f.run(selected)); assert(f.bank.get(2) == 17); // Never read/snapshot the unselected temp.
    Program extra;
    extra.add(0x204, 1, operand(4, 2),
        {operand(2, 0), operand(3, 10), operand(2, 0), extra.relative({1, 7, 0, 2, 0})});
    assert(f.run(extra).error == PresError::uninitialized_read);
    assert(f.bank.get(2) == 17); // ALL declared pointer descriptors resolve before any arithmetic.
    f.bank.set(0, 0x1p53); f.bank.set(1, 1); f.bank.set(2, -0x1p53);
    f.bank.set(10, 1); f.bank.set(11, 1); f.bank.set(12, 1);
    Program spills; spills.add(0x500, 3, operand(4, 20), {operand(2, 0), operand(3, 10)});
    assert(f.run(spills)); assert(f.bank.bits(20) == 0); // Binary64 accumulator spill EACH term, not wide sum.
    f.bank.set(0, 1); f.bank.set(4, 3); f.bank.set(10, 2);
    Program before_zero;
    before_zero.add(0x500, 1, operand(4, 0), {operand(2, 10), before_zero.relative({1, 2, 0, 3, 0})});
    assert(f.run(before_zero)); assert(f.bank.get(0) == 6); // Resolve second pointer BEFORE zeroing bank0.
}
void addressing() {
    Fixture f; f.bank.set(0, 10); f.bank.set(1, 11); f.bank.set(2, 12);
    f.tables[2].mask = 1;
    Program mask; mask.add(0x101, 2, operand(4, 10), {operand(2, 3)});
    assert(f.run(mask)); assert(f.bank.get(10) == -11 && f.bank.get(11) == -12);
    f.tables[2].bytes = f.bank.bytes.first(16);
    assert(f.run(mask).error == PresError::range);
    Program temp; temp.add(0x101, 2, operand(7, 255), {operand(3, 0)});
    assert(f.run(temp).error == PresError::range);
    f.tables[2] = {f.bank.bytes, 255, true};
    f.bank.set(0, 1.75); f.bank.set(4, -1.75); f.bank.set(252, 37);
    Program chain;
    chain.add(0x100, 1, operand(4, 20), {chain.relative({2, 2, 0, 3, 0, 2, 0})});
    assert(f.run(chain)); assert(f.bank.get(20) == 37); // 1 -> -1 -> wrapped q=-4 -> masked252.
    std::array<std::uint8_t, 25> literal_bytes{};
    const std::array<double, 3> values{101, 102, 103};
    std::memcpy(literal_bytes.data() + 1, values.data(), 24);
    f.literals.declared_count = 3; f.literals.literal_words.bytes = std::span(literal_bytes).subspan(1);
    Program literal; literal.add(0x100, 1, operand(4, 21), {operand(1, 0xffffffffu)});
    assert(f.run(literal)); assert(f.bank.get(21) == 101); // UNSIGNED modulo, not signed remainder.
    literal.add(0x100, 1, operand(4, 22), {operand(1, 2)});
    assert(f.run(literal)); assert(f.bank.get(22) == 103);
    Program litrange; litrange.add(0x100, 2, operand(4, 23), {operand(1, 2)});
    assert(f.run(litrange).error == PresError::range); // No modulo per component or tail use.
    f.literals.declared_count = 2;
    Program declared; declared.add(0x100, 2, operand(4, 23), {operand(1, 1)});
    assert(f.run(declared).error == PresError::range); // Borrowed extra bytes never extend declared CLIT.
    f.literals.declared_count = 3; f.bank.set(0, -1.75);
    Program relative_literal;
    relative_literal.add(0x100, 1, operand(4, 24), {relative_literal.relative({1, 2, 0, 1, 0})});
    assert(f.run(relative_literal)); assert(f.bank.get(24) == 101); // Wrapped -4 DWORD %3 ==0.
    f.bank.set(152, 53);
    Program literal_step;
    literal_step.add(0x100, 1, operand(4, 25), {literal_step.relative({1, 1, 4, 3, 0})});
    assert(f.run(literal_step)); assert(f.bank.get(25) == 53); // CLIT[4%3]=102, q408 &255=152.
    f.literals.declared_count = 0; assert(f.run(literal).error == PresError::zero_literal_count);
    f.bank.set(6, 42); f.tables[9].mask = 31;
    Program four_stride; four_stride.add(0x100, 1, operand(4, 30), {operand(9, 12)});
    assert(f.run(four_stride)); assert(f.bank.get(30) == 42);
    f.bank.bits(0, 0x1122334455667788ull); f.bank.bits(1, 0x99aabbccddeeff00ull);
    Program half_double; half_double.add(0x100, 1, operand(4, 31), {operand(9, 1)});
    assert(f.run(half_double)); assert(f.bank.bits(31) == 0xddeeff0011223344ull);
    Program bad9; bad9.add(0x100, 1, operand(4, 30), {bad9.relative({1, 9, 12, 2, 0})});
    assert(f.run(bad9).error == PresError::unsupported_table);
    Program literal_chain;
    f.literals.declared_count = 3; f.bank.set(0, 0x1p32 + 1.75); f.bank.set(4, 19);
    literal_chain.add(0x100, 1, operand(4, 20), {literal_chain.relative({1, 2, 0, 3, 0})});
    assert(f.run(literal_chain)); assert(f.bank.get(20) == 19); // Signed64 conversion, lowDWORD wrap.
    f.bank.set(0, std::numeric_limits<double>::infinity());
    assert(f.run(literal_chain)); assert(f.bank.get(20) == f.bank.get(0)); // Masked FISTP indefinite lowDWORD0.
    f.bank.set(0, 1.75); f.bank.set(4, -1.75);
    Program typed;
    typed.ir.relative_registers = {{0, 2, 0}, {0, 3, 0}};
    auto chained = operand(2, 0); chained.relative_count = 2;
    typed.add(0x100, 1, operand(4, 26), {chained});
    assert(f.run(typed)); assert(f.bank.get(26) == 37);
    typed.ir.inputs[0].relative_begin = 1;
    assert(f.run(typed).error == PresError::invalid_program);
}
void bits_and_branches() {
    Fixture f; f.bank.bits(0, 0x7ff0000000000123ull); f.bank.bits(1, 0x8000000000000000ull);
    Program mov; mov.add(0x100, 2, operand(4, 10), {operand(2, 0)});
    assert(f.run(mov)); assert(f.bank.bits(10) == f.bank.bits(0) && f.bank.bits(11) == f.bank.bits(1));
    Program overlap; overlap.add(0x100, 2, operand(4, 1), {operand(2, 0)});
    assert(f.run(overlap).error == PresError::unproved_memcpy_overlap);
    f.bank.set(0, 0); f.bank.set(1, -0.); f.bank.set(2, 7); f.bank.set(3, 9);
    Program max; max.add(0x201, 1, operand(4, 10), {operand(2, 0), operand(3, 1)});
    assert(f.run(max)); assert(f.bank.bits(10) == 0x8000000000000000ull);
    f.bank.bits(0, 0x7ff8000000000123ull); assert(f.run(max)); assert(f.bank.bits(10) == f.bank.bits(1));
    f.bank.set(0, 1); f.bank.bits(1, 0x7ff8000000000456ull);
    assert(f.run(max)); assert(f.bank.bits(10) == 0x7ff8000000000456ull);
    Program cmp; cmp.add(0x300, 1, operand(4, 10), {operand(2, 0), operand(3, 2), operand(3, 3)});
    for (double x : {0., -0., 1., -1., std::numeric_limits<double>::quiet_NaN()}) {
        f.bank.set(0, x); assert(f.run(cmp)); assert(f.bank.get(10) == (x >= 0 ? 7 : 9));
    }
    Program zero; zero.add(0x103, 1, operand(4, 10), {operand(2, 1)});
    f.bank.set(1, -0.); assert(f.run(zero)); assert(f.bank.bits(10) == 0xfff0000000000000ull);
    Program rsq; rsq.add(0x107, 1, operand(4, 11), {operand(2, 1)});
    assert(f.run(rsq)); assert(f.bank.bits(11) == 0x7ff0000000000000ull);
    // FCOM (not FUCOM) sets invalid for quiet NaNs; MOV itself must not quiet them.
    assert((f.env.status_word & 1u) != 0);
}
void wide_and_diagnostics() {
    Fixture f; f.bank.set(0, -2);
    Program rsq; rsq.add(0x107, 1, operand(4, 10), {operand(2, 0)});
    assert(f.run(rsq)); assert(f.bank.bits(10) == 0x3fe6a09e667f3bcdull);
    f.bank.set(0, 1); Program frc; frc.add(0x104, 1, operand(4, 11), {operand(2, 0)});
    auto wide = libm; wide.floor = wide_return;
    assert(f.run(frc, wide)); assert(f.bank.get(11) == 0x1p-64);
    auto side_effect = libm; side_effect.floor = rereading_floor;
    floor_source = f.bank.bytes.data(); f.bank.set(0, 1.25);
    assert(f.run(frc, side_effect)); assert(f.bank.get(11) == 3.25); // FSUBR rereads after callback.
    f.bank.bits(0, 0x7ff0000000000123ull);
    auto checked = libm; checked.sin = checked_sine;
    Program snan; snan.add(0x108, 1, operand(4, 11), {operand(2, 0)});
    asm volatile("fnclex");
    assert(f.run(snan, checked)); assert(std::isnan(f.bank.get(11)));
    f.bank.set(0, 1);
    const PresNumericProvider unavailable{};
    auto missing = f.run(rsq, unavailable);
    assert(missing.error == PresError::missing_numeric_provider && missing.instruction_offset == 100);
    assert(missing.detail.find("sqrt") != std::string_view::npos);
    for (auto op : {0x104u, 0x105u, 0x108u, 0x109u}) {
        Program p; p.add(op, 1, operand(4, 10), {operand(2, 0)});
        assert(f.run(p, unavailable).error == PresError::missing_numeric_provider);
    }
    Program plain; plain.add(0x204, 1, operand(4, 10), {operand(2, 0), operand(3, 0)});
    assert(f.run(plain, unavailable)); assert(f.bank.get(10) == 2);
    Program unknown; unknown.add(0x106, 1, operand(4, 10), {operand(2, 0)});
    assert(f.run(unknown).error == PresError::unsupported_opcode);
    Program wrong; wrong.add(0x108, 1, operand(4, 10), {operand(2, 0)}, true);
    assert(f.run(wrong).error == PresError::unsupported_opcode);
    Program badtable; badtable.add(0x100, 1, operand(4, 10), {operand(8, 0)});
    assert(f.run(badtable).error == PresError::unsupported_table);
    f.tables[3].mapped = false; assert(f.run(plain).error == PresError::unmapped_table);
    Program count; count.add(0x100, 1, operand(4, 10), {operand(2, 0)});
    count.add(0x106, 1, operand(4, 11), {operand(2, 0)}); count.ir.declared_instruction_count = 1;
    assert(f.run(count)); count.ir.declared_instruction_count = 3;
    assert(f.run(count).error == PresError::invalid_program);
    Program emptydot; emptydot.add(0x500, 0, operand(4, 12), {operand(2, 0), operand(2, 0)});
    assert(f.run(emptydot)); assert(f.bank.bits(12) == 0);
    Program wide_count; wide_count.add(0x101, 65536, operand(4, 0), {operand(2, 0)});
    assert(f.run(wide_count).error == PresError::range); // 20-bit n must not truncate to u16 zero.
    Program no_import; no_import.add(0x107, 0, operand(4, 12), {operand(7, 5)});
    assert(f.run(no_import, unavailable)); // No source value load or helper call for n=0.
    f.bank.set(0, 1); f.bank.set(1, 0x1p-30);
    Program rounding; rounding.add(0x204, 1, operand(4, 10), {operand(2, 0), operand(2, 1)});
    const std::uint16_t single_precision = 0x007f, extended_precision = 0x037f;
    asm volatile("fldcw %0" : : "m"(single_precision));
    assert(f.run(rounding, unavailable)); assert(f.bank.get(10) == 1);
    assert(f.env.control_word == single_precision);
    asm volatile("fldcw %0" : : "m"(extended_precision));
    assert(f.run(rounding, unavailable)); assert(f.bank.get(10) == 1 + 0x1p-30);
    f.bank.set(1, 0x1p-54);
    const std::uint16_t upward = 0x0b7f;
    const std::uint32_t opposite_simd_rounding = 0x3f80;
    asm volatile("fldcw %0; ldmxcsr %1" : : "m"(upward), "m"(opposite_simd_rounding));
    f.env.conversion_capability_selector = 0x1234;
    assert(f.run(rounding, unavailable)); assert(f.bank.get(10) == 1 + 0x1p-52);
    assert(f.env.control_word == upward && f.env.mxcsr == opposite_simd_rounding);
    assert(f.env.conversion_capability_selector == 0x1234);
    Program raw; raw.add(0x100, 1, operand(4, 11), {operand(2, 0)});
    assert(f.run(raw, unavailable)); assert((f.env.status_word & 0x0200u) == 0);
    const std::uint32_t ordinary_simd = 0x1f80;
    asm volatile("fldcw %0; ldmxcsr %1" : : "m"(extended_precision), "m"(ordinary_simd));
    f.bank.set(0, 10); Program tenth; tenth.add(0x103, 1, operand(4, 11), {operand(2, 0)});
    assert(f.run(tenth, unavailable)); assert((f.env.status_word & 0x0200u) == 0);
}
void typed_stores() {
    const auto saved = capture_pres_numeric_environment(0);
    NumericEnvironment env = saved;
    const std::uint32_t ordinary_simd = 0x1f80;
    auto reset = [&](std::uint16_t cw, std::uint32_t mxcsr = 0x1f80) {
        asm volatile("fnclex; fldcw %0; ldmxcsr %1" : : "m"(cw), "m"(mxcsr));
    };
    reset(0x037f);
    // BOOL and INT share signed FILD32, including noncanonical BOOL words.
    for (auto [input, expected] : std::array<std::pair<std::uint32_t, std::uint64_t>, 3>{{
             {2u, 0x4000000000000000ull}, {0xffffffffu, 0xbff0000000000000ull},
             {0x80000000u, 0xc1e0000000000000ull}}}) {
        assert(pres_signed_word_to_double(input, env) == expected);
        assert((env.status_word & 0x3fu) == 0 && env.mxcsr == ordinary_simd);
    }
    assert(pres_float_word_to_double(0x80000000u, env) == 0x8000000000000000ull);
    assert(pres_float_word_to_double(0x7f800001u, env) == 0x7ff8000020000000ull);
    assert((env.status_word & 1u) != 0 && env.mxcsr == ordinary_simd);
    reset(0x037f);
    assert(pres_double_to_float_word(0x7ff0000020000000ull, env) == 0x7fc00001u);
    assert((env.status_word & 1u) != 0);
    for (unsigned rc = 0; rc != 4; ++rc) {
        const auto cw = static_cast<std::uint16_t>(0x037f | (rc << 10));
        const std::uint32_t opposite_simd = 0x1f80 | (((rc + 2) & 3u) << 13);
        reset(cw, opposite_simd);
        assert(pres_double_to_float_word(0x3ff0000010000000ull, env) ==
               (rc == 2 ? 0x3f800001u : 0x3f800000u)); // 1 + half a float ULP.
        assert(pres_double_to_float_word(0xbff0000010000000ull, env) ==
               (rc == 1 ? 0xbf800001u : 0xbf800000u));
        assert(env.control_word == cw && (env.status_word & 0x20u) != 0);
        assert(env.mxcsr == opposite_simd); // Narrowing obeys x87, not SIMD RC.
        for (auto selector : {0u, 0x1234u}) {
            env.conversion_capability_selector = selector;
            reset(cw);
            assert(pres_double_to_integer_word(0x3ffc000000000000ull, env) == 1u);
            assert(pres_double_to_integer_word(0xbffc000000000000ull, env) == 0xffffffffu);
            assert(pres_double_to_integer_word(0x3fd0000000000000ull, env) == 0u);
            assert(pres_double_to_integer_word(0xbfd0000000000000ull, env) == 0u);
            assert(env.control_word == cw && env.conversion_capability_selector == selector);
            assert((env.status_word & 0x20u) == (selector ? 0u : 0x20u));
            assert((env.mxcsr & 0x3fu) == (selector ? 0x20u : 0u));
        }
    }
    for (auto selector : {0u, 1u}) {
        env.conversion_capability_selector = selector;
        reset(0x037f);
        assert(pres_double_to_integer_word(std::bit_cast<std::uint64_t>(0x1p32 + 1.75), env) ==
               (selector ? 0x80000000u : 1u));
        assert((env.status_word & 0x3fu) == (selector ? 0u : 0x20u));
        assert((env.mxcsr & 0x3fu) == (selector ? 1u : 0u));
        for (auto invalid : {0x7ff0000000000000ull, 0x43e0000000000000ull,
                             0x7ff0000000000001ull}) {
            reset(0x037f);
            assert(pres_double_to_integer_word(invalid, env) == (selector ? 0x80000000u : 0u));
            assert((env.status_word & 1u) == (!selector || invalid == 0x7ff0000000000001ull));
            assert((env.mxcsr & 1u) == (selector ? 1u : 0u));
        }
    }
    asm volatile("fldcw %0; ldmxcsr %1" : : "m"(saved.control_word), "m"(saved.mxcsr));
}
} // namespace
int main() {
    // Authored tests require the ordinary Linux ambient extended precision/masked state.
    // The executable sets its own test state, NOT a production effect lifecycle default.
    const auto saved = capture_pres_numeric_environment(0);
    const std::uint16_t test_cw = 0x037f;
    const std::uint32_t test_mxcsr = 0x1f80;
    asm volatile("fldcw %0; ldmxcsr %1" : : "m"(test_cw), "m"(test_mxcsr));
    all_thirteen(); alias_and_temporaries(); addressing(); bits_and_branches(); wide_and_diagnostics();
    typed_stores();
    asm volatile("fldcw %0; ldmxcsr %1" : : "m"(saved.control_word), "m"(saved.mxcsr));
    std::cout << "authored preshader alias/address/bit/branch/wide-provider assertions complete\n";
}
