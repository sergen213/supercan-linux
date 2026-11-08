#include "game/actor_level_environment.hpp"

#include "game/actor_canonical.hpp"
#include "game/actor_transform.hpp"

#include <bit>
#include <limits>

#if !defined(__x86_64__)
#error "The recovered level environment numeric program requires x64 x87 hardware"
#endif

namespace supercan {
namespace {
using X = long double;
static_assert(std::numeric_limits<X>::digits == 64);
// One x87 instruction per helper under the ambient CW. Extended spills (FSTP80/FLD80)
// are exact and flag-free, so composing helpers equals the original register chains.
X ld(const float& m) noexcept { // FLD32
    X r;
    asm volatile("flds %1; fstpt %0" : "=m"(r) : "m"(m) : "st");
    return r;
}
void st(float& m, X v) noexcept { // FSTP32
    asm volatile("fldt %1; fstps %0" : "=m"(m) : "m"(v) : "st");
}
X fild(const std::int32_t& m) noexcept {
    X r;
    asm volatile("fildl %1; fstpt %0" : "=m"(r) : "m"(m) : "st");
    return r;
}
X chs(X a) noexcept {
    X r;
    asm volatile("fldt %1; fchs; fstpt %0" : "=m"(r) : "m"(a) : "st");
    return r;
}
X mul(X a, X b) noexcept {
    X r;
    asm volatile("fldt %1; fldt %2; fmulp; fstpt %0" : "=m"(r) : "m"(a), "m"(b) : "st", "st(1)");
    return r;
}
X add(X a, X b) noexcept {
    X r;
    asm volatile("fldt %1; fldt %2; faddp; fstpt %0" : "=m"(r) : "m"(a), "m"(b) : "st", "st(1)");
    return r;
}
X divide(X a, X b) noexcept { // a/b: raw DE F9 = FDIVP ST(1),ST(0)
    X r;
    asm volatile("fldt %1; fldt %2; .byte 0xde,0xf9; fstpt %0" : "=m"(r) : "m"(a), "m"(b) : "st", "st(1)");
    return r;
}
X mulm(X a, const double& m) noexcept { // FMUL m64
    X r;
    asm volatile("fldt %1; fmull %2; fstpt %0" : "=m"(r) : "m"(a), "m"(m) : "st");
    return r;
}
X mulm(X a, const float& m) noexcept { // FMUL m32
    X r;
    asm volatile("fldt %1; fmuls %2; fstpt %0" : "=m"(r) : "m"(a), "m"(m) : "st");
    return r;
}
X addm(X a, const double& m) noexcept { // FADD m64
    X r;
    asm volatile("fldt %1; faddl %2; fstpt %0" : "=m"(r) : "m"(a), "m"(m) : "st");
    return r;
}
X subm(X a, const float& m) noexcept { // FSUB m32: a-m
    X r;
    asm volatile("fldt %1; fsubs %2; fstpt %0" : "=m"(r) : "m"(a), "m"(m) : "st");
    return r;
}
X divm(X a, const double& m) noexcept { // FDIV m64: a/m
    X r;
    asm volatile("fldt %1; fdivl %2; fstpt %0" : "=m"(r) : "m"(a), "m"(m) : "st");
    return r;
}
X divrm(X a, const double& m) noexcept { // FDIVR m64: m/a
    X r;
    asm volatile("fldt %1; fdivrl %2; fstpt %0" : "=m"(r) : "m"(a), "m"(m) : "st");
    return r;
}
X fimulm(X a, const std::int32_t& m) noexcept { // FIMUL m32
    X r;
    asm volatile("fldt %1; fimull %2; fstpt %0" : "=m"(r) : "m"(a), "m"(m) : "st");
    return r;
}

// Raw .rdata words (guarded static dump of the SHA-verified original).
const double k1018d988 = std::bit_cast<double>(0x3f50000000000000ULL); // 1/1024
const double k1018d9e0 = std::bit_cast<double>(0x3fe0000000000000ULL); // 0.5
const double k10194650 = std::bit_cast<double>(0x40d8e70000000000ULL); // 25500
const double k1018e218 = std::bit_cast<double>(0x3f91df46a0000000ULL); // degrees->radians (B32-derived)
const double k1018daf0 = std::bit_cast<double>(0x3f847ae140000000ULL); // 0.01f as double
const float k101945d8 = std::bit_cast<float>(0x3c23d70aU);              // 0.01f
const double k10194648 = std::bit_cast<double>(0x3fe8000000000000ULL); // 0.75
const double k1018bad8 = std::bit_cast<double>(0x4090000000000000ULL); // 1024
const double k101954d0 = std::bit_cast<double>(0x3f91df46aaaaaaabULL); // degrees->radians

// 1004b840 (fastcall ecx=source, edx=destination, stack scale; RET 4). Live rereads alias-safe.
void vec_scale(const float* source, float* destination, const float& scale) noexcept {
    const X x = ld(source[0]);
    const X s = ld(scale);
    st(destination[0], mul(x, s));
    st(destination[1], mul(ld(source[1]), s));
    st(destination[2], mulm(s, source[2]));
}

// 1004ab40 (ecx=destination, stack pan,tilt; RET 8). Native slots p1/p2 are the arg words,
// l4/l8 its locals. The ecx==0 skip is unreachable: its only caller here passes &1022db78.
void vec_direction(float* destination, float p1, float p2, const ScreenNumericRuntime& runtime) {
    float l4, l8;
    st(l8, mulm(ld(p2), k1018e218));
    st(p2, screen_crt_cos(ld(l8), runtime));
    st(l4, ld(p2));
    st(p2, mulm(ld(p1), k1018e218));
    st(p1, screen_crt_cos(ld(p2), runtime));
    st(destination[0], mulm(ld(p1), l4));
    st(p2, screen_crt_sin(ld(p2), runtime));
    st(destination[1], mulm(ld(p2), l4));
    st(p2, screen_crt_sin(ld(l8), runtime));
    st(destination[2], ld(p2));
}

// 1004b810 -> 1004b790(1.0f). The ST0 length it returns is discarded by 10047740 (FSTP ST0).
void vec_normalize(float* v, const ScreenNumericRuntime& runtime) {
    float scale, length;
    st(scale, X(1)); // FLD1; FSTP32 arg
    const X y = ld(v[1]);
    const X x = ld(v[0]);
    const X z = ld(v[2]);
    const X xx = mul(x, x);
    const X yy = mul(y, y);
    st(length, add(add(yy, xx), mul(z, z)));
    st(length, actor_producer_sqrt(ld(length), runtime.crt_handler_bypass ? 1U : 0U)); // 10155040
    st(length, ld(length));
    // 1004b7c5: FLDZ; FLD32 len; FUCOM ST1; FNSTSW; FSTP ST1. JNP (skip) only for equal.
    std::uint16_t status;
    X live;
    asm volatile("fldz; flds %2; fucom %%st(1); fnstsw %%ax; fstp %%st(1); fstpt %1"
                 : "=a"(status), "=m"(live) : "m"(length) : "st", "st(1)", "cc");
    if (__builtin_parity((status >> 8) & 0x44U)) return;
    st(scale, divide(ld(scale), live));
    const X v0 = ld(v[0]);
    const X s = ld(scale);
    st(v[0], mul(v0, s));
    st(v[1], mulm(s, v[1]));
    st(v[2], mulm(s, v[2]));
}
} // namespace

void level_environment_publish(ActorLevelEnvironment& e, ActorMemory& memory,
                               const ScreenNumericRuntime& runtime) {
    const auto& in = e.input;
    float frame[7]; // [esp+0..18] after SUB ESP,1Ch
    float& f0 = frame[0];
    float& f4 = frame[1];
    float& f8 = frame[2];
    float& fc = frame[3];
    const X c = k1018d988; // FLD64 retained in ST0 through the FIMUL
    st(f0, mul(fild(in.v1020bec4[0]), c));
    st(f8, addm(ld(f0), k1018d9e0));
    st(f0, mul(fild(in.v1020bec4[1]), c));
    st(fc, mul(fild(in.v1020bec4[2]), c));
    st(e.g1022dbd4[0], mul(fild(in.v1020bec0[2]), c));
    st(e.g1022dbd4[1], mul(fild(in.v1020bec0[1]), c));
    st(e.g1022dbd4[2], mul(fild(in.v1020bec0[0]), c));
    e.g1022dbe0 = in.v1020bebc == 0 ? 0.0F : 1.0F; // FLDZ/FLD1; FSTP32
    st(f4, fimulm(c, in.v1020bebc));
    st(f4, divm(ld(f4), k10194650));
    float argument;
    st(argument, ld(f4));
    vec_scale(e.g1022dbd4.data(), e.g1022dbd4.data(), argument);
    float pan, tilt;
    st(tilt, ld(f0));
    st(pan, ld(f8));
    vec_direction(e.g1022db78.data(), pan, tilt, runtime);
    st(frame[4], subm(ld(in.g1022dc70[0]), e.g1022db78[0]));
    st(frame[5], subm(ld(in.g1022dc70[1]), e.g1022db78[1]));
    st(frame[6], subm(ld(in.g1022dc70[2]), e.g1022db78[2]));
    vec_normalize(frame + 4, runtime);
    st(e.g1022dbe4, ld(frame[4]));
    st(e.g1022dbe8, ld(frame[6]));
    st(e.g1022dbec, ld(frame[5]));
    e.g1022dbf0 = 0.0F; // FLDZ; FSTP32
    st(e.g1022db88[0], ld(e.g1022db78[0]));
    st(e.g1022db88[1], ld(e.g1022db78[1]));
    st(e.g1022db88[2], ld(e.g1022db78[2]));
    st(f8, mulm(ld(f0), k1018e218));
    st(f8, screen_crt_tan(ld(f8), runtime)); // 10155140
    st(f8, ld(f8));
    // 1004789a: FCOM m64; TEST AH,5; JP keeps (>=, unordered), else FLD32 101945d8.
    asm volatile("flds %1\n\t"
                 "fcoml %2\n\t"
                 "fnstsw %%ax\n\t"
                 "testb $5, %%ah\n\t"
                 "jp 1f\n\t"
                 "fstp %%st(0)\n\t"
                 "flds %3\n\t"
                 "1: fstps %0"
                 : "=m"(f0) : "m"(f8), "m"(k1018daf0), "m"(k101945d8) : "ax", "cc", "st");
    st(f8, divrm(ld(f0), k10194648));
    st(argument, ld(f8));
    vec_scale(e.g1022db88.data(), e.g1022db88.data(), argument);
    st(e.g1022db74, mulm(fild(in.v1020bde8), k1018d988));
    st(argument, ld(fc));
    vec_scale(e.g1022db78.data(), e.g1022db78.data(), argument);
    // 10043f90(ecx=1022db78, edx=*1020bec8): FMUL by FLD64 1024, 10153b20 each.
    const X fixed = k1018bad8;
    for (std::size_t i = 0; i < 3; ++i)
        e.v1020bec8[i] = stored_double_to_signed(mul(ld(e.g1022db78[i]), fixed), runtime.conversion_sse2);

    e.g1022db24 = in.v1020bd9c[0] >> 10;
    e.g1022db28 = in.v1020bd9c[1] >> 10;
    e.g1022db2c = in.v1020bd9c[2] >> 10;
    // Wrapping ADD; IMUL 55555556h quotient == truncating signed /3.
    const auto sum = static_cast<std::int32_t>(static_cast<std::uint32_t>(e.g1022db2c) +
                                               static_cast<std::uint32_t>(e.g1022db28) +
                                               static_cast<std::uint32_t>(e.g1022db24));
    const std::int32_t average = sum / 3;
    if (e.g1022da90 == average) return;
    const auto low = static_cast<std::uint16_t>(average);
    for (auto node = memory.state().pool.allocated_head; node != 0;) {
        auto* entity = actor_word_pointer(node);
        if (*reinterpret_cast<volatile std::int16_t*>(entity + 0x484) == e.g1022da90) {
            *reinterpret_cast<volatile std::uint16_t*>(entity + 0x486) =
                static_cast<std::uint16_t>(static_cast<std::uint32_t>(e.g1022db24) - static_cast<std::uint32_t>(average));
            *reinterpret_cast<volatile std::uint16_t*>(entity + 0x488) =
                static_cast<std::uint16_t>(static_cast<std::uint32_t>(e.g1022db28) - static_cast<std::uint32_t>(average));
            *reinterpret_cast<volatile std::uint16_t*>(entity + 0x48a) =
                static_cast<std::uint16_t>(static_cast<std::uint32_t>(e.g1022db2c) - static_cast<std::uint32_t>(average));
            *reinterpret_cast<volatile std::uint16_t*>(entity + 0x484) = low;
        }
        node = *reinterpret_cast<volatile std::uint32_t*>(entity + 4);
    }
    e.g1022da90 = average;
}

// 100866f0 (cdecl dest, a1, a2, a3). Slots s0..s10 are [esp+0..10]; a1..a3 the arg words.
void actor_angle_matrix(float* d, float a1, float a2, float a3, const ScreenNumericRuntime& runtime) {
    st(a1, mulm(ld(a1), k101954d0));
    st(a2, mulm(ld(a2), k101954d0));
    st(a3, mulm(X(k101954d0), a3)); // FMUL m32 with the retained constant in ST0
    float s0, s4, s8, sc, s10;
    st(s0, screen_crt_cos(ld(a1), runtime));
    st(s4, ld(s0));
    st(a1, screen_crt_sin(ld(a1), runtime));
    st(s8, ld(a1));
    st(a1, screen_crt_cos(ld(a3), runtime));
    st(sc, ld(a1));
    st(a1, screen_crt_sin(ld(a3), runtime));
    st(s10, ld(a1));
    st(a1, screen_crt_cos(ld(a2), runtime));
    st(a3, ld(a1));
    st(a1, screen_crt_sin(ld(a2), runtime));
    st(s0, ld(a1));
    // 10086796..10086835 register chain (peak eight x87 slots), as exact extended values.
    const X ct = ld(a3);
    const X cp = ld(s4);
    st(d[0], mul(cp, ct));
    st(a3, chs(ld(s0)));
    const X t1 = mul(ld(a3), cp);
    const X sp = ld(s8);
    st(a1, chs(sp));
    const X w = ld(a1);
    const X cr = ld(sc);
    const X wcr = mul(w, cr);
    const X sr = ld(s10);
    const X srt1 = mul(sr, t1);
    st(d[1], add(wcr, srt1));
    st(a2, chs(sr));
    const X u = mulm(ld(a2), a1);
    const X t1cr = mul(t1, cr);
    st(d[2], add(t1cr, u));
    st(d[4], mul(ct, sp));
    const X t2 = mul(sp, ld(a3));
    const X crcp = mul(cr, cp);
    const X srt2 = mul(sr, t2);
    st(d[5], add(crcp, srt2));
    const X v = mul(cp, ld(a2));
    const X t2cr = mul(t2, cr);
    st(d[6], add(t2cr, v));
    st(d[8], ld(s0));
    st(d[9], mul(sr, ct));
    st(d[10], mul(ct, cr));
}
} // namespace supercan
