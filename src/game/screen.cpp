#include "screen.hpp"

#include <bit>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <immintrin.h>
#include <limits>

#if !defined(__x86_64__)
#error "The recovered native screen numeric program requires x64 x87/SSE2 hardware"
#endif

namespace supercan {
namespace {
using X = long double;
static_assert(sizeof(X)>=10 && std::numeric_limits<X>::digits==64);
// Explicit instructions retain the caller's x87 precision, rounding and masks.
// Extended spills do not add a binary32/64 rounding stage. No host CRT math.
// Binary helpers push two temporaries. Reserve BOTH x87 slots so optimized
// callers cannot retain seven live values and cause a masked stack overflow.
X xa(X a,X b) noexcept {
    X r;
    asm volatile("fldt %1; fldt %2; faddp; fstpt %0" : "=m"(r) : "m"(a),"m"(b) : "st","st(1)");
    return r;
}
X xs(X a,X b) noexcept {
    X r;
    asm volatile("fldt %1; fldt %2; .byte 0xde,0xe9; fstpt %0" : "=m"(r) : "m"(a),"m"(b) : "st","st(1)");
    return r;
}
X xm(X a,X b) noexcept {
    X r;
    asm volatile("fldt %1; fldt %2; fmulp; fstpt %0" : "=m"(r) : "m"(a),"m"(b) : "st","st(1)");
    return r;
}
X xd(X a,X b) noexcept {
    X r;
    asm volatile("fldt %1; fldt %2; .byte 0xde,0xf9; fstpt %0" : "=m"(r) : "m"(a),"m"(b) : "st","st(1)");
    return r;
}
X xn(X a) noexcept {
    X r;
    asm volatile("fldt %1; fchs; fstpt %0" : "=m"(r) : "m"(a) : "st");
    return r;
}
X xabs(X a) noexcept {
    X r;
    asm volatile("fldt %1; fabs; fstpt %0" : "=m"(r) : "m"(a) : "st");
    return r;
}
X xi(std::int32_t a) noexcept {
    X r;
    asm volatile("fildl %1; fstpt %0" : "=m"(r) : "m"(a) : "st");
    return r;
}
float f32(X a) noexcept {
    float r;
    asm volatile("fldt %1; fstps %0" : "=m"(r) : "m"(a) : "st");
    return r;
}
double f64(X a) noexcept {
    double r;
    asm volatile("fldt %1; fstpl %0" : "=m"(r) : "m"(a) : "st");
    return r;
}
std::uint16_t xcompare(X a,X b) noexcept {
    std::uint16_t status;
    asm volatile("fldt %2; fldt %1; fcompp; fnstsw %0" : "=a"(status) : "m"(a),"m"(b) : "st","st(1)");
    return status & 0x4500;
}
float q10(GameValue a) noexcept { return f32(xm(xi(a),X(0x1p-10))); }
static X screen_sin(X,const ScreenNumericRuntime&);
static X screen_cos(X,const ScreenNumericRuntime&);
static X screen_tan(X,const ScreenNumericRuntime&);
static X screen_atan(X,const ScreenNumericRuntime&);
static X screen_math_exit(X,double,std::uint16_t,ScreenMathOperation,const ScreenNumericRuntime&) noexcept;
static X screen_math_exception(X,double,std::uint16_t,ScreenMathOperation,std::uint32_t,const ScreenNumericRuntime&) noexcept;

// Native x86 x87 implementation: no host-libm or synthetic status flags.
static std::uint16_t screen_exception_cw() noexcept {
    std::uint16_t word;
    asm volatile("fstcw %0" : "=m"(word));
    return word;
}
static void screen_exception_load_cw(std::uint16_t word) noexcept {
    asm volatile("fldcw %0" : : "m"(word));
}
static std::uint16_t screen_exception_status() noexcept {
    std::uint16_t word;
    asm volatile("fstsw %0" : "=a"(word));
    return word;
}
static void screen_exception_clear() noexcept {
    // 1016cff4 captures the nonwaiting status, then clears only exceptions.
    std::uint16_t ignored;
    asm volatile("fnstsw %0; fnclex" : "=a"(ignored));
}
static std::uint16_t screen_exception_compare_zero(double value) noexcept {
    std::uint16_t word;
    asm volatile("fldz; fcompl %1; fnstsw %%ax"
                 : "=a"(word) : "m"(value) : "st");
    return word;
}
static void screen_exception_trigger(std::uint32_t flags) noexcept {
    // Exact extended80 operands 101ffa70/101ffa7c, not rounded literals.
    static constexpr unsigned char huge[10] =
        {0,0,0,0,0,0,0,0x80,0x10,0x44};
    static constexpr unsigned char tiny[10] =
        {1,0,0,0,0,0,0,0x80,0,0x30};
    double sink;
    std::int32_t integer_sink;
    if (flags & 1u)
        asm volatile("fldt %1; fistpl %0; fwait"
                     : "=m"(integer_sink) : "m"(huge) : "st");
    if (flags & 8u) {
        (void)screen_exception_status();
        asm volatile("fldt %1; fstpl %0; fwait"
                     : "=m"(sink) : "m"(huge) : "st");
        (void)screen_exception_status();
    }
    if (flags & 0x10u)
        asm volatile("fldt %1; fstpl %0; fwait"
                     : "=m"(sink) : "m"(tiny) : "st");
    if (flags & 4u)
        // DE F1 is original FDIVRP: ST(1)=ST(0)/ST(1), i.e. 1/0.
        asm volatile("fldz; fld1; .byte 0xde,0xf1; fstp %%st(0); fwait"
                     : : : "st", "st(1)");
    if (flags & 0x20u)
        asm volatile("fldpi; fstpl %0; fwait" : "=m"(sink) : : "st");
}
static double screen_exception_normalize(double value, int& exponent) noexcept {
    // 1016c733 + 1016c6ae. Integer shifts are the original normalizer,
    // including the exponent setter's actual binary64 store/load sequence.
    const auto comparison = screen_exception_compare_zero(value);
    if (((comparison >> 8) & 0x44u) == 0x40u) {
        exponent = 0;
        return 0.0;
    }
    auto bits = std::bit_cast<std::uint64_t>(value);
    const auto original_bits = bits;
    if ((bits & UINT64_C(0x7ff0000000000000)) == 0 &&
        (bits & UINT64_C(0x000fffffffffffff)) != 0) {
        const bool negative = ((comparison >> 8) & 0x41u) == 0;
        exponent = -1021;
        while (!(bits & UINT64_C(0x0010000000000000))) {
            bits <<= 1;
            --exponent;
        }
        bits &= ~UINT64_C(0x0010000000000000);
        if (negative) bits |= UINT64_C(0x8000000000000000);
    } else {
        exponent = int((original_bits >> 52) & 0x7ffu) - 1022;
    }
    double stored = f64(X(std::bit_cast<double>(bits)));
    const auto preserved_word = (bits >> 48) & 0x800fu;
    auto stored_bits = std::bit_cast<std::uint64_t>(stored);
    stored_bits = (stored_bits & UINT64_C(0x0000ffffffffffff)) |
                  ((UINT64_C(0x3fe0) | preserved_word) << 48);
    // Original setter FLD after the high-word replacement.
    return f64(X(std::bit_cast<double>(stored_bits)));
}
static bool screen_exception_handle(std::uint32_t flags, double& result,
                                    std::uint16_t saved_cw) noexcept {
    std::uint32_t residual = flags & 0x1fu;
    // 1016cae3 priority is a chain, NOT independent handling of every bit.
    if ((flags & 8u) && (saved_cw & 1u)) {
        screen_exception_trigger(1u);
        residual &= ~8u;
    } else if ((flags & 4u) && (saved_cw & 4u)) {
        screen_exception_trigger(4u);
        residual &= ~4u;
    } else if ((flags & 1u) && (saved_cw & 8u)) {
        screen_exception_trigger(8u);
        const auto ah = (screen_exception_compare_zero(result) >> 8) & 5u;
        // TEST AH,5 / JP: zeros and unordered take the negative branch.
        const bool negative = ah == 0 || ah == 5;
        std::uint64_t magnitude = UINT64_C(0x7ff0000000000000);
        switch (saved_cw & 0xc00u) {
        case 0x400u:
            if (!negative) magnitude = UINT64_C(0x7fefffffffffffff);
            break;
        case 0x800u:
            if (negative) magnitude = UINT64_C(0x7fefffffffffffff);
            break;
        case 0xc00u:
            magnitude = UINT64_C(0x7fefffffffffffff);
            break;
        default: break;
        }
        if (negative) magnitude |= UINT64_C(0x8000000000000000);
        result = f64(X(std::bit_cast<double>(magnitude)));
        residual &= ~1u;
    } else if ((flags & 2u) && (saved_cw & 0x10u)) {
        bool lost = (flags & 0x10u) != 0;
        const auto ah = (screen_exception_compare_zero(result) >> 8) & 0x44u;
        if (ah == 0x40u) {
            lost = true; // both signs of zero are left untouched
        } else {
            int exponent;
            double normalized = screen_exception_normalize(result, exponent);
            exponent -= 1536;
            if (exponent < -1074) {
                result = f64(xm(X(normalized), X(0.0)));
                lost = true;
            } else {
                const auto sign_comparison =
                    (screen_exception_compare_zero(normalized) >> 8) & 0x41u;
                const bool negative = sign_comparison == 0;
                auto significand = std::bit_cast<std::uint64_t>(normalized);
                significand = (significand & UINT64_C(0x000fffffffffffff)) |
                              UINT64_C(0x0010000000000000);
                for (int shift = -1021 - exponent; shift > 0; --shift) {
                    if (significand & 1u) lost = true;
                    significand >>= 1;
                }
                X adjusted = X(std::bit_cast<double>(significand));
                if (negative) adjusted = xn(adjusted);
                result = f64(adjusted);
            }
        }
        if (lost) screen_exception_trigger(0x10u);
        residual &= ~2u;
    }
    if ((flags & 0x10u) && (saved_cw & 0x20u)) {
        screen_exception_trigger(0x20u);
        residual &= ~0x10u;
    }
    return residual == 0;
}
static void screen_exception_errno(std::uint32_t code) noexcept {
    if (code == 1) errno = 0x21;
    else if (code == 2 || code == 3) errno = 0x22;
}
static std::uint32_t screen_exception_os_status(std::uint32_t flags) noexcept {
    std::uint32_t status = 0;
    if (flags & 0x10u) status = 0xc000008fu;
    if (flags & 2u) status = 0xc0000093u;
    if (flags & 1u) status = 0xc0000091u;
    if (flags & 4u) status = 0xc000008eu;
    if (flags & 8u) status = 0xc0000090u;
    return status;
}
static std::uint16_t screen_exception_continue_cw(std::uint16_t original,
                                                 std::uint16_t requested) noexcept {
    // Callback supplies the decoded original SEH record fields via CW.
    // Original handler can clear exception masks, but cannot set mask bits.
    auto result = std::uint16_t(original & (requested | ~0x3du));
    result = std::uint16_t((result & ~0xc00u) | (requested & 0xc00u));
    // Preserve original 1016ca7a bug: EDX=fffff3ff (RC, not PC mask).
    // Valid record precision fields clear RC and retain old PC bits.
    switch (requested & 0x300u) {
    case 0x300u: result = std::uint16_t((result & ~0xc00u) | 0x300u); break;
    case 0x200u: result = std::uint16_t((result & ~0xc00u) | 0x200u); break;
    case 0: result = std::uint16_t(result & ~0xc00u); break;
    default: break; // source PC=0x100 has no encoding case
    }
    return result;
}
static X screen_math_exception(X result, double argument, std::uint16_t saved_cw,
                               ScreenMathOperation operation, std::uint32_t code,
                               const ScreenNumericRuntime& runtime) noexcept {
    const auto incoming_cw=saved_cw; // Outer10162eb7 word is not the mutable SEH copy.
    // 10162eb7 spills BEFORE __87except, under the actual incoming CW.
    double stored_result = f64(result);
    std::uint32_t flags = 0;
    switch (code) {
    case 1: case 5: flags = 8u; break;
    case 2: flags = 4u; break;
    case 3: flags = 0x11u; break;
    case 4: flags = 0x12u; break;
    case 7: code = 1; break; // qNaN: errno only, no numeric/status handler
    case 8: flags = 0x10u; break;
    default: break;
    }
    if (flags && !screen_exception_handle(flags, stored_result, saved_cw)) {
        ScreenMathException record{};
        // __statfp precedes the argument/result copies in __raise_exc_ex.
        record.status_word = screen_exception_status();
        record.operation = operation;
        record.argument = f64(X(argument));
        record.result = f64(X(stored_result));
        record.exception_mask = flags;
        record.saved_control_word = saved_cw;
        record.error = errno;
        record.boundary = ScreenMathBoundary::seh;
        record.code = code;
        record.exception_status = screen_exception_os_status(flags);
        screen_exception_clear();
        if (!runtime.exception) {
            // Win32 RaiseException without a continuing handler does not
            // return a fabricated numeric result. Native nonreturn boundary.
            std::raise(SIGFPE);
            std::abort();
        }
        runtime.exception(record, runtime.exception_context);
        errno = record.error;
        saved_cw = screen_exception_continue_cw(saved_cw, record.saved_control_word);
        // Original continuation copies back FLD/FSTP64 before __ctrlfp.
        stored_result = f64(X(record.result));
    }
    // __ctrlfp(savedCW,ffff) is unconditional inside __87except.
    (void)screen_exception_cw();
    screen_exception_load_cw(saved_cw);
    // __87except calls hardcoded default10171490, NOT installed matherr.
    // It returns zero without changing the result; errno mapping follows.
    screen_exception_errno(code);
    X answer = X(stored_result); // original FLD precedes final CW restore
    if (incoming_cw != 0x027fu) screen_exception_load_cw(incoming_cw);
    return answer;
}
static X screen_math_exit(X result, double argument, std::uint16_t saved_cw,
                          ScreenMathOperation operation,
                          const ScreenNumericRuntime& runtime) noexcept {
    // 10162fab returns extended ST0 unchanged unless precision dispatch runs.
    if (saved_cw == 0x027fu) return result;
    if ((saved_cw & 0x20u) && (screen_exception_status() & 0x20u))
        return screen_math_exception(result, argument, saved_cw, operation, 8u, runtime);
    screen_exception_load_cw(saved_cw);
    return result;
}
static X screen_atan_fast_nan(double argument, const ScreenNumericRuntime& runtime) noexcept {
    // 101638d2 -> 1016c32d(code3eb) -> 1016c529 -> 1016c4c0.
    // No multiplication: FMUL0 belongs only to sin/cos/tan cases3f2..3f4.
    // All three pointers alias; copy through FLD/FSTP64 first, then reload.
    double result = f64(X(argument));
    ScreenMathException record{};
    record.operation = ScreenMathOperation::arctangent;
    record.argument = f64(X(result));
    // 1016c44f/451 also load/store arg2 from that same updated spill.
    (void)f64(X(result));
    record.result = f64(X(result));
    record.exception_mask = 0;
    record.saved_control_word = screen_exception_cw();
    record.error = errno;
    record.boundary = ScreenMathBoundary::matherr;
    record.code = 1;
    record.exception_status = 0;
    record.status_word = screen_exception_status();
    record.handled = false;
    const auto callback_cw = record.saved_control_word;
    if (runtime.exception) runtime.exception(record, runtime.exception_context);
    if (record.saved_control_word != callback_cw)
        screen_exception_load_cw(record.saved_control_word);
    errno = record.error;
    if (!record.handled) errno = 0x21;
    // CW edits at the installed-handler boundary model the handler's own
    // hardware mutation; unchanged CW is never restored by this source path.
    return X(f64(X(record.result)));
}

// Original incoming XMM7 upper64 is retained by MOVLPD and consumed by
// a discarded MULPD lane; runtime supplies its bits explicitly.
// Original table101c3200==101bd8f0, SHA256:
// 1d7aefb52d9bc952e9d373db13fcc8c638f59962c0b44e098933acd4b3d7a39a.
alignas(16) static constexpr std::uint64_t screen_sc_table[] = {
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL, 0x3ff0000000000000ULL,
    0xbf73b92e176d6d31ULL, 0x3fb917a6bc29b42cULL, 0xbc3e2718e0000000ULL, 0x3ff0000000000000ULL,
    0xbf93ad06011469fbULL, 0x3fc8f8b83c69a60bULL, 0xbc626d19c0000000ULL, 0x3ff0000000000000ULL,
    0xbfa60bea939d225aULL, 0x3fd294062ed59f06ULL, 0xbc75d28da0000000ULL, 0x3ff0000000000000ULL,
    0xbfb37ca1866b95cfULL, 0x3fd87de2a6aea963ULL, 0xbc672cede0000000ULL, 0x3ff0000000000000ULL,
    0xbfbe3a6873fa1279ULL, 0x3fde2b5d3806f63bULL, 0x3c5e0d8920000000ULL, 0x3ff0000000000000ULL,
    0xbfc592675bc57974ULL, 0x3fe1c73b39ae68c8ULL, 0x3c8b25dd20000000ULL, 0x3ff0000000000000ULL,
    0xbfcd0dfe53aba2fdULL, 0x3fe44cf325091dd6ULL, 0x3c68076a20000000ULL, 0x3ff0000000000000ULL,
    0x3fca827999fcef32ULL, 0x3fe6a09e667f3bcdULL, 0xbc8bdd3420000000ULL, 0x3fe0000000000000ULL,
    0x3fc133cc94247758ULL, 0x3fe8bc806b151741ULL, 0xbc82c5e120000000ULL, 0x3fe0000000000000ULL,
    0x3fac73b39ae68c87ULL, 0x3fea9b66290ea1a3ULL, 0x3c39f630e0000000ULL, 0x3fe0000000000000ULL,
    0xbf9d4a2c7f909c4eULL, 0x3fec38b2f180bdb1ULL, 0xbc76e0b180000000ULL, 0x3fe0000000000000ULL,
    0xbfbe087565455a75ULL, 0x3fed906bcf328d46ULL, 0x3c7457e620000000ULL, 0x3fe0000000000000ULL,
    0x3fa4a03176acf82dULL, 0x3fee9f4156c62ddaULL, 0x3c8760b1e0000000ULL, 0x3fd0000000000000ULL,
    0xbfac1d1f0e5967d5ULL, 0x3fef6297cff75cb0ULL, 0x3c75621720000000ULL, 0x3fd0000000000000ULL,
    0xbf9ba1650f592f50ULL, 0x3fefd88da3d12526ULL, 0xbc887df640000000ULL, 0x3fc0000000000000ULL,
    0x0000000000000000ULL, 0x3ff0000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
    0x3f9ba1650f592f50ULL, 0x3fefd88da3d12526ULL, 0xbc887df640000000ULL, 0xbfc0000000000000ULL,
    0x3fac1d1f0e5967d5ULL, 0x3fef6297cff75cb0ULL, 0x3c75621720000000ULL, 0xbfd0000000000000ULL,
    0xbfa4a03176acf82dULL, 0x3fee9f4156c62ddaULL, 0x3c8760b1e0000000ULL, 0xbfd0000000000000ULL,
    0x3fbe087565455a75ULL, 0x3fed906bcf328d46ULL, 0x3c7457e620000000ULL, 0xbfe0000000000000ULL,
    0x3f9d4a2c7f909c4eULL, 0x3fec38b2f180bdb1ULL, 0xbc76e0b180000000ULL, 0xbfe0000000000000ULL,
    0xbfac73b39ae68c87ULL, 0x3fea9b66290ea1a3ULL, 0x3c39f630e0000000ULL, 0xbfe0000000000000ULL,
    0xbfc133cc94247758ULL, 0x3fe8bc806b151741ULL, 0xbc82c5e120000000ULL, 0xbfe0000000000000ULL,
    0xbfca827999fcef32ULL, 0x3fe6a09e667f3bcdULL, 0xbc8bdd3420000000ULL, 0xbfe0000000000000ULL,
    0x3fcd0dfe53aba2fdULL, 0x3fe44cf325091dd6ULL, 0x3c68076a20000000ULL, 0xbff0000000000000ULL,
    0x3fc592675bc57974ULL, 0x3fe1c73b39ae68c8ULL, 0x3c8b25dd20000000ULL, 0xbff0000000000000ULL,
    0x3fbe3a6873fa1279ULL, 0x3fde2b5d3806f63bULL, 0x3c5e0d8920000000ULL, 0xbff0000000000000ULL,
    0x3fb37ca1866b95cfULL, 0x3fd87de2a6aea963ULL, 0xbc672cede0000000ULL, 0xbff0000000000000ULL,
    0x3fa60bea939d225aULL, 0x3fd294062ed59f06ULL, 0xbc75d28da0000000ULL, 0xbff0000000000000ULL,
    0x3f93ad06011469fbULL, 0x3fc8f8b83c69a60bULL, 0xbc626d19c0000000ULL, 0xbff0000000000000ULL,
    0x3f73b92e176d6d31ULL, 0x3fb917a6bc29b42cULL, 0xbc3e2718e0000000ULL, 0xbff0000000000000ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL, 0xbff0000000000000ULL,
    0x3f73b92e176d6d31ULL, 0xbfb917a6bc29b42cULL, 0x3c3e2718e0000000ULL, 0xbff0000000000000ULL,
    0x3f93ad06011469fbULL, 0xbfc8f8b83c69a60bULL, 0x3c626d19c0000000ULL, 0xbff0000000000000ULL,
    0x3fa60bea939d225aULL, 0xbfd294062ed59f06ULL, 0x3c75d28da0000000ULL, 0xbff0000000000000ULL,
    0x3fb37ca1866b95cfULL, 0xbfd87de2a6aea963ULL, 0x3c672cede0000000ULL, 0xbff0000000000000ULL,
    0x3fbe3a6873fa1279ULL, 0xbfde2b5d3806f63bULL, 0xbc5e0d8920000000ULL, 0xbff0000000000000ULL,
    0x3fc592675bc57974ULL, 0xbfe1c73b39ae68c8ULL, 0xbc8b25dd20000000ULL, 0xbff0000000000000ULL,
    0x3fcd0dfe53aba2fdULL, 0xbfe44cf325091dd6ULL, 0xbc68076a20000000ULL, 0xbff0000000000000ULL,
    0xbfca827999fcef32ULL, 0xbfe6a09e667f3bcdULL, 0x3c8bdd3420000000ULL, 0xbfe0000000000000ULL,
    0xbfc133cc94247758ULL, 0xbfe8bc806b151741ULL, 0x3c82c5e120000000ULL, 0xbfe0000000000000ULL,
    0xbfac73b39ae68c87ULL, 0xbfea9b66290ea1a3ULL, 0xbc39f630e0000000ULL, 0xbfe0000000000000ULL,
    0x3f9d4a2c7f909c4eULL, 0xbfec38b2f180bdb1ULL, 0x3c76e0b180000000ULL, 0xbfe0000000000000ULL,
    0x3fbe087565455a75ULL, 0xbfed906bcf328d46ULL, 0xbc7457e620000000ULL, 0xbfe0000000000000ULL,
    0xbfa4a03176acf82dULL, 0xbfee9f4156c62ddaULL, 0xbc8760b1e0000000ULL, 0xbfd0000000000000ULL,
    0x3fac1d1f0e5967d5ULL, 0xbfef6297cff75cb0ULL, 0xbc75621720000000ULL, 0xbfd0000000000000ULL,
    0x3f9ba1650f592f50ULL, 0xbfefd88da3d12526ULL, 0x3c887df640000000ULL, 0xbfc0000000000000ULL,
    0x0000000000000000ULL, 0xbff0000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
    0xbf9ba1650f592f50ULL, 0xbfefd88da3d12526ULL, 0x3c887df640000000ULL, 0x3fc0000000000000ULL,
    0xbfac1d1f0e5967d5ULL, 0xbfef6297cff75cb0ULL, 0xbc75621720000000ULL, 0x3fd0000000000000ULL,
    0x3fa4a03176acf82dULL, 0xbfee9f4156c62ddaULL, 0xbc8760b1e0000000ULL, 0x3fd0000000000000ULL,
    0xbfbe087565455a75ULL, 0xbfed906bcf328d46ULL, 0xbc7457e620000000ULL, 0x3fe0000000000000ULL,
    0xbf9d4a2c7f909c4eULL, 0xbfec38b2f180bdb1ULL, 0x3c76e0b180000000ULL, 0x3fe0000000000000ULL,
    0x3fac73b39ae68c87ULL, 0xbfea9b66290ea1a3ULL, 0xbc39f630e0000000ULL, 0x3fe0000000000000ULL,
    0x3fc133cc94247758ULL, 0xbfe8bc806b151741ULL, 0x3c82c5e120000000ULL, 0x3fe0000000000000ULL,
    0x3fca827999fcef32ULL, 0xbfe6a09e667f3bcdULL, 0x3c8bdd3420000000ULL, 0x3fe0000000000000ULL,
    0xbfcd0dfe53aba2fdULL, 0xbfe44cf325091dd6ULL, 0xbc68076a20000000ULL, 0x3ff0000000000000ULL,
    0xbfc592675bc57974ULL, 0xbfe1c73b39ae68c8ULL, 0xbc8b25dd20000000ULL, 0x3ff0000000000000ULL,
    0xbfbe3a6873fa1279ULL, 0xbfde2b5d3806f63bULL, 0xbc5e0d8920000000ULL, 0x3ff0000000000000ULL,
    0xbfb37ca1866b95cfULL, 0xbfd87de2a6aea963ULL, 0x3c672cede0000000ULL, 0x3ff0000000000000ULL,
    0xbfa60bea939d225aULL, 0xbfd294062ed59f06ULL, 0x3c75d28da0000000ULL, 0x3ff0000000000000ULL,
    0xbf93ad06011469fbULL, 0xbfc8f8b83c69a60bULL, 0x3c626d19c0000000ULL, 0x3ff0000000000000ULL,
    0xbf73b92e176d6d31ULL, 0xbfb917a6bc29b42cULL, 0x3c3e2718e0000000ULL, 0x3ff0000000000000ULL,
};
alignas(16) static constexpr std::uint64_t screen_sc_coefficients[] = {
    0xbfc5555555555555ULL, 0xbfe0000000000000ULL,
    0x3f81111111111111ULL, 0x3fa5555555555555ULL,
    0xbf2a01a01a01a01aULL, 0xbf56c16c16c16c17ULL,
    0x3ec71de3a556c734ULL, 0x3efa01a01a01a01aULL,
    0x40245f306dc9c883ULL, 0x4338000000000000ULL,
    0x3d90b4611a600000ULL, 0x3d90b4611a600000ULL,
    0x3fb921fb54400000ULL, 0x3b63198a2e037073ULL,
    0x4360000000000000ULL, 0x3c80000000000000ULL,
    0x3fefffffffffffffULL,
};

static X screen_sc_load64(double value) {
    X result;
    asm volatile("fldl %1; fstpt %0" : "=m"(result) : "m"(value) : "st");
    return result;
}

static X screen_sc_load80(const std::uint64_t* bits) {
    X result;
    asm volatile("fldt (%1); fstpt %0" : "=m"(result) : "r"(bits) : "st", "memory");
    return result;
}

// Ordinary wrapper FST64 retains the original extended ST0 argument.
static double screen_sc_argument(X& value) {
    double argument;
    X retained;
    asm volatile("fldt %2; fstl %0; fstpt %1"
                 : "=m"(argument), "=m"(retained) : "m"(value) : "st");
    value = retained;
    return argument;
}

static X screen_sc_fallback(X value, double argument, bool cosine,
                            const ScreenNumericRuntime& runtime) {
    std::uint16_t saved;
    asm volatile("fstcw %0" : "=m"(saved)); // waiting FSTCW, not FNSTCW
    const auto bits = std::bit_cast<std::uint64_t>(argument);
    const auto operation = cosine ? ScreenMathOperation::cosine : ScreenMathOperation::sine;
    X result;
    if ((bits & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL) {
        constexpr std::uint16_t crt_word = 0x027f;
        if (saved != crt_word)
            asm volatile("fldcw %0" : : "m"(crt_word));
        // Source constant101bbf4a: exact integer14488038916154245685,
        // encoded 35c26821a2da0fc93e40; deliberately NOT a 2*pi divisor.
        static constexpr std::uint64_t divisor[] = {0xc90fdaa22168c235ULL, 0x403eULL};
        if (cosine) {
            asm volatile(
                "fldt %[value]\n\t"
                "fcos\n\t"
                "fstsw %%ax\n\t"
                "test $0x400, %%ax\n\t"
                "jz 2f\n\t"
                "fldt (%[divisor])\n\t"
                "fxch %%st(1)\n\t"
                "1: fprem1\n\t"
                "fstsw %%ax\n\t"
                "test $0x400, %%ax\n\t"
                "jnz 1b\n\t"
                "fstp %%st(1)\n\t"
                "fcos\n\t"
                "2: fstpt %[result]"
                : [result] "=m"(result)
                : [value] "m"(value), [divisor] "r"(divisor)
                : "ax", "st", "st(1)", "cc", "memory");
        } else {
            asm volatile(
                "fldt %[value]\n\t"
                "fsin\n\t"
                "fstsw %%ax\n\t"
                "test $0x400, %%ax\n\t"
                "jz 2f\n\t"
                "fldt (%[divisor])\n\t"
                "fxch %%st(1)\n\t"
                "1: fprem1\n\t"
                "fstsw %%ax\n\t"
                "test $0x400, %%ax\n\t"
                "jnz 1b\n\t"
                "fstp %%st(1)\n\t"
                "fsin\n\t"
                "2: fstpt %[result]"
                : [result] "=m"(result)
                : [value] "m"(value), [divisor] "r"(divisor)
                : "ax", "st", "st(1)", "cc", "memory");
        }
        if (!runtime.crt_handler_bypass)
            return screen_math_exit(result, argument, saved, operation, runtime);
    } else {
        std::uint32_t code;
        if ((bits & 0x000fffffffffffffULL) == 0) {
            // Original FLD80@101ff4f0, negative quiet NaN (no FSIN/FCOS).
            static constexpr std::uint64_t indefinite[] = {0xc000000000000000ULL, 0xffffULL};
            result = screen_sc_load80(indefinite);
            code = 1;
        } else if ((bits & 0x0008000000000000ULL) != 0) {
            result = value;
            code = 7;
        } else {
            // Original10162f39 FADD64 one quiets sNaN and raises invalid.
            static constexpr double one = 1.0;
            asm volatile("fldt %1; faddl %2; fstpt %0"
                         : "=m"(result) : "m"(value), "m"(one) : "st");
            code = 1;
        }
        if (!runtime.crt_handler_bypass)
            return screen_math_exception(result, argument, saved, operation, code, runtime);
    }
    // Original bypass10162f9e. Never globally reset either FP environment.
    if (saved != 0x027f)
        asm volatile("fldcw %0" : : "m"(saved));
    return result;
}

static X screen_sc_cold(double argument, bool cosine,
                        const ScreenNumericRuntime& runtime) {
    const auto bits = std::bit_cast<std::uint64_t>(argument);
    X value;
    if ((bits & 0x7ff0000000000000ULL) == 0x7ff0000000000000ULL) {
        // Exact10162f45 bit construction avoids FLD64 quieting a signaling NaN.
        const std::uint64_t extended[] = {
            bits << 11, ((bits >> 48) | 0x7fffULL) & 0xffffULL
        };
        value = screen_sc_load80(extended);
    } else {
        value = screen_sc_load64(argument);
    }
    return screen_sc_fallback(value, argument, cosine, runtime);
}

// Both source instruction streams are identical except table base/index +16.
static X screen_sc_main(double argument, bool cosine,
                        const ScreenNumericRuntime& runtime) {
    double result;
    const std::uint32_t index_bias = cosine ? 0x1c7610U : 0x1c7600U;
    const auto high_lane = runtime.sine_cosine_xmm7_high;
    asm volatile(
        "movq %[argument], %%xmm0\n\t"
        // Integer moves supply the original caller's discarded upper lane.
        "movq %[high_lane], %%xmm7\n\t"
        "pslldq $8, %%xmm7\n\t"
        "movlpd 64(%[coef]), %%xmm1\n\t" // 101654f5
        "mulsd %%xmm0, %%xmm1\n\t" // 101654fd
        "movlpd 72(%[coef]), %%xmm2\n\t" // 10165501
        "cvtsd2si %%xmm1, %%edx\n\t" // 10165509
        "addsd %%xmm2, %%xmm1\n\t" // 1016550d
        "movlpd 96(%[coef]), %%xmm3\n\t" // 10165511
        "subsd %%xmm2, %%xmm1\n\t" // 10165519
        "movapd 80(%[coef]), %%xmm2\n\t" // 1016551d
        "mulsd %%xmm1, %%xmm3\n\t" // 10165525
        "unpcklpd %%xmm1, %%xmm1\n\t" // 10165529
        "add %[bias], %%edx\n\t" // 1016552d
        "movsd %%xmm0, %%xmm4\n\t" // 10165533
        "and $0x3f, %%edx\n\t" // 10165537
        "movapd 48(%[coef]), %%xmm5\n\t" // 1016553a
        "lea (%[table]), %%rax\n\t" // 10165542
        "shl $0x5, %%edx\n\t" // 10165548
        "add %%rdx, %%rax\n\t" // 1016554b
        "mulpd %%xmm1, %%xmm2\n\t" // 1016554d
        "subsd %%xmm3, %%xmm0\n\t" // 10165551
        "mulsd 104(%[coef]), %%xmm1\n\t" // 10165555
        "subsd %%xmm3, %%xmm4\n\t" // 1016555d
        "movlpd 8(%%rax), %%xmm7\n\t" // 10165561
        "unpcklpd %%xmm0, %%xmm0\n\t" // 10165566
        "movsd %%xmm4, %%xmm3\n\t" // 1016556a
        "subsd %%xmm2, %%xmm4\n\t" // 1016556e
        "mulpd %%xmm0, %%xmm5\n\t" // 10165572
        "subpd %%xmm2, %%xmm0\n\t" // 10165576
        "movapd 16(%[coef]), %%xmm6\n\t" // 1016557a
        "mulsd %%xmm4, %%xmm7\n\t" // 10165582
        "subsd %%xmm4, %%xmm3\n\t" // 10165586
        "mulpd %%xmm0, %%xmm5\n\t" // 1016558a
        "mulpd %%xmm0, %%xmm0\n\t" // 1016558e
        "subsd %%xmm2, %%xmm3\n\t" // 10165592
        "movapd (%%rax), %%xmm2\n\t" // 10165596
        "subsd %%xmm3, %%xmm1\n\t" // 1016559a
        "movlpd 24(%%rax), %%xmm3\n\t" // 1016559e
        "addsd %%xmm3, %%xmm2\n\t" // 101655a3
        "subsd %%xmm2, %%xmm7\n\t" // 101655a7
        "mulsd %%xmm4, %%xmm2\n\t" // 101655ab
        "mulpd %%xmm0, %%xmm6\n\t" // 101655af
        "mulsd %%xmm4, %%xmm3\n\t" // 101655b3
        "mulpd %%xmm0, %%xmm2\n\t" // 101655b7
        "mulpd %%xmm0, %%xmm0\n\t" // 101655bb
        "addpd 32(%[coef]), %%xmm5\n\t" // 101655bf
        "mulsd (%%rax), %%xmm4\n\t" // 101655c7
        "addpd 0(%[coef]), %%xmm6\n\t" // 101655cb
        "mulpd %%xmm0, %%xmm5\n\t" // 101655d3
        "movsd %%xmm3, %%xmm0\n\t" // 101655d7
        "addsd 8(%%rax), %%xmm3\n\t" // 101655db
        "mulpd %%xmm7, %%xmm1\n\t" // 101655e0
        "movsd %%xmm4, %%xmm7\n\t" // 101655e4
        "addsd %%xmm3, %%xmm4\n\t" // 101655e8
        "addpd %%xmm5, %%xmm6\n\t" // 101655ec
        "movlpd 8(%%rax), %%xmm5\n\t" // 101655f0
        "subsd %%xmm3, %%xmm5\n\t" // 101655f5
        "subsd %%xmm4, %%xmm3\n\t" // 101655f9
        "addsd 16(%%rax), %%xmm1\n\t" // 101655fd
        "mulpd %%xmm2, %%xmm6\n\t" // 10165602
        "addsd %%xmm0, %%xmm5\n\t" // 10165606
        "addsd %%xmm7, %%xmm3\n\t" // 1016560a
        "addsd %%xmm5, %%xmm1\n\t" // 1016560e
        "addsd %%xmm3, %%xmm1\n\t" // 10165612
        "addsd %%xmm6, %%xmm1\n\t" // 10165616
        "unpckhpd %%xmm6, %%xmm6\n\t" // 1016561a
        "addsd %%xmm6, %%xmm1\n\t" // 1016561e
        "addsd %%xmm1, %%xmm4\n\t" // 10165625
        "movlpd %%xmm4, %[result]"
        : [result] "=m"(result)
        : [argument] "m"(argument), [coef] "r"(screen_sc_coefficients),
          [table] "r"(screen_sc_table), [bias] "r"(index_bias),
          [high_lane] "m"(high_lane)
        : "rax", "rdx", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4",
          "xmm5", "xmm6", "xmm7", "cc", "memory");
    return screen_sc_load64(result);
}

static X screen_sc_kernel(X value, bool cosine, const ScreenNumericRuntime& runtime) {
    bool fast = false;
    if (runtime.crt_sse2 && (_mm_getcsr() & 0x1f80U) == 0x1f80U) {
        std::uint16_t word;
        asm volatile("fnstcw %0" : "=m"(word));
        fast = (word & 0x7fU) == 0x7fU;
    }
    if (!fast) {
        const double argument = screen_sc_argument(value);
        return screen_sc_fallback(value, argument, cosine, runtime);
    }
    const double argument = f64(value); // original fast adapter FSTP64
    const auto bits = std::bit_cast<std::uint64_t>(argument);
    const auto ax = static_cast<std::uint16_t>(((bits >> 48) & 0x7fffU) - 0x3030U);
    if (ax <= 0x10c5U)
        return screen_sc_main(argument, cosine, runtime);
    if (static_cast<std::int16_t>(ax) > static_cast<std::int16_t>(0x10c5))
        return screen_sc_cold(argument, cosine, runtime);
    double result;
    if (cosine) {
        const auto magnitude_bits = bits & 0x7fffffffffffffffULL;
        constexpr double one = 1.0;
        asm volatile("movq %1, %%xmm0; movlpd %2, %%xmm1; "
                     "subsd %%xmm0, %%xmm1; movlpd %%xmm1, %0"
                     : "=m"(result) : "m"(magnitude_bits), "m"(one)
                     : "xmm0", "xmm1");
    } else if ((ax >> 4) == 0x0cfdU) {
        asm volatile("movq %1, %%xmm0; mulsd 128(%2), %%xmm0; movlpd %%xmm0, %0"
                     : "=m"(result) : "m"(argument), "r"(screen_sc_coefficients)
                     : "xmm0", "memory");
    } else {
        // Original tiny finite instructions are required for FP side effects,
        // although returned value is original XMM0 rather than computed XMM3.
        asm volatile("movq %1, %%xmm0; movlpd 112(%2), %%xmm3; "
                     "mulsd %%xmm0, %%xmm3; subsd %%xmm0, %%xmm3; "
                     "mulsd 120(%2), %%xmm3; movlpd %%xmm0, %0"
                     : "=m"(result) : "m"(argument), "r"(screen_sc_coefficients)
                     : "xmm0", "xmm3", "memory");
    }
    return screen_sc_load64(result);
}

X screen_sin(X value, const ScreenNumericRuntime& runtime) {
    return screen_sc_kernel(value, false, runtime);
}

X screen_cos(X value, const ScreenNumericRuntime& runtime) {
    return screen_sc_kernel(value, true, runtime);
}

// Exact original 10155140/10154720 CRT instruction paths and raw coefficients.
alignas(16) static constexpr std::uint64_t tn_tan_table[] = {
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x3f9664f4882c10faULL, 0x0000000000000000ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x3f8226e355e6c23dULL, 0x3fd5555555555555ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x3f6d6d3d0e157de0ULL, 0x3fc1111111111111ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x3f57da36452b75e3ULL, 0x3faba1ba1ba1ba1cULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x3ff0000000000000ULL, 0x0000000000000000ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x3f953f834e435f9bULL, 0x0000000000000000ULL,
    0x3f9b74ea3c6e8e46ULL, 0x0000000000000000ULL, 0x3f85ad63da5b7511ULL, 0x3fb97558dc230b9bULL,
    0x3f88130826cb3788ULL, 0x3fd62ac976fc4985ULL, 0x3f757c8577bb08baULL, 0x3fb1381eb6247521ULL,
    0x3f754e955922170cULL, 0x3fc27f838746482dULL, 0x3f64e39111055b30ULL, 0x3fa3e6093e666320ULL,
    0x3f6301df0de9dae3ULL, 0x3fafa8ae1f1dca06ULL, 0x3fb936bb8c5b2da2ULL, 0x3c587d054e88f7a5ULL,
    0x3ff0000000000000ULL, 0x3f83dde2a8935dd9ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
    0x3faa34075a279ea3ULL, 0x0000000000000000ULL, 0x3fa70153432d65faULL, 0x0000000000000000ULL,
    0x3f9d03ef891a4602ULL, 0x3fca77d9d62ca5f8ULL, 0x3f97a265b35f4628ULL, 0x3fd8cf51433258faULL,
    0x3f8f88e3b58fd909ULL, 0x3fc2b15401771ceaULL, 0x3f888f57f3562f8eULL, 0x3fc7370fc028a723ULL,
    0x3f80f44c20b7f9f0ULL, 0x3fb6dfaa214368e9ULL, 0x3f79b4b628891863ULL, 0x3fb6cb8e172dbbf0ULL,
    0x3fc975f5e0553158ULL, 0x3c2ef5d3593fe814ULL, 0x3ff0000000000000ULL, 0x3fa4420303dec550ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x3fbb8ec59314533eULL, 0x0000000000000000ULL,
    0x3fb6d3f409aa36d0ULL, 0x0000000000000000ULL, 0x3fb13950dcb427fdULL, 0x3fd5335ed87ab0bbULL,
    0x3fabb382ce0ae8a5ULL, 0x3fddba4179143126ULL, 0x3fa552f15f2b28d4ULL, 0x3fd015ab59f21a6dULL,
    0x3fa0e98422c27d95ULL, 0x3fd0576ce19fc6aaULL, 0x3f9a48988f2c2950ULL, 0x3fc59462c0b3f22cULL,
    0x3f94b61c1883a4b8ULL, 0x3fc30eb83f838640ULL, 0x3fd36a08355c63dcULL, 0xbc6d704d1dce993dULL,
    0x3ff0000000000000ULL, 0x3fb78e922b82ab63ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
    0x3fccfc5656f37042ULL, 0x0000000000000000ULL, 0x3fc90125aa563951ULL, 0x0000000000000000ULL,
    0x3fc505333d0e7c5dULL, 0x3fdf0ed99bed9b2eULL, 0x3fc1f2505fe7c47cULL, 0x3fe2edd996c125e5ULL,
    0x3fbe5c715a02bbd8ULL, 0x3fda08b786362c20ULL, 0x3fb9d3424b4435edULL, 0x3fd911bd4b494091ULL,
    0x3fb5e4c7b56658beULL, 0x3fd3c09293a2fd76ULL, 0x3fb29910da271794ULL, 0x3fd189be3303df2bULL,
    0x3fda827999fcef32ULL, 0x3c708b2fb68c1467ULL, 0x3ff0000000000000ULL, 0x3fc5f619980c4337ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x3fdff10fcc03e501ULL, 0x0000000000000000ULL,
    0x3fddb63b44a4e845ULL, 0x0000000000000000ULL, 0x3fdb72a43768ad9fULL, 0x3fe5fdb93dd01ccaULL,
    0x3fd972b2a61d2811ULL, 0x3fe977f95645ad0bULL, 0x3fd78ca3d013b3abULL, 0x3fe4f192bf0bf914ULL,
    0x3fd5d0604d53e730ULL, 0x3fe499333f8b9000ULL, 0x3fd4322ae2b82f08ULL, 0x3fe27ae15936a835ULL,
    0x3fd2b3fbb1c61c9bULL, 0x3fe1659eef478605ULL, 0x3fe11ab7190834ecULL, 0xbc8e564bcdb625eaULL,
    0x3ff0000000000000ULL, 0x3fd248f1b07217e3ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
    0x3ff2de9c2b2c49d0ULL, 0x0000000000000000ULL, 0x3ff33e582655bc98ULL, 0x0000000000000000ULL,
    0x3ff3972eff691fa2ULL, 0x3feeed87e93463bdULL, 0x3ff3f5b2070e10a0ULL, 0x3ff20c10f4d790a4ULL,
    0x3ff4541aa04e8ea3ULL, 0x3ff1369e386accd3ULL, 0x3ff4b521222a66ddULL, 0x3ff2081722a9777eULL,
    0x3ff5178f52a04a6eULL, 0x3ff22137ddaa0031ULL, 0x3ff57c014447d47cULL, 0x3ff293111e9c7f1dULL,
    0x3fe561b82ab7f990ULL, 0x3c87a8c5209c7df1ULL, 0x3ff0000000000000ULL, 0x3fdc92d84170bcc6ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x40085e24c7ab4d5aULL, 0x0000000000000000ULL,
    0x400b963de93ea75dULL, 0x0000000000000000ULL, 0x400f37e294a7f25aULL, 0x3ff5f9844b6261cbULL,
    0x4011aab05a9dd812ULL, 0x3ffaf5a574c30018ULL, 0x4013fe8b7f2ce8e3ULL, 0x3ffd7334fe8e54faULL,
    0x4016a10c670d618dULL, 0x4000e0124db97058ULL, 0x40199c5f24df44ddULL, 0x4003006e697d6eceULL,
    0x401cfc4d83298b82ULL, 0x40058c1919d490d6ULL, 0x3fea43002ae42850ULL, 0xbc7a6db8118e20e6ULL,
    0x4000000000000000ULL, 0xbfd4e526e33345b8ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
    0x4021965965965966ULL, 0x0000000000000000ULL, 0x402664f4882c10faULL, 0x0000000000000000ULL,
    0x402c834283cd3723ULL, 0x4000000000000000ULL, 0x403226e355e6c23dULL, 0x4005555555555555ULL,
    0x40371c9634451939ULL, 0x400aaaaaaaaaaaabULL, 0x403d6d3d0e157de0ULL, 0x4011111111111111ULL,
    0x4042bbcea738201fULL, 0x4015b05b05b05b06ULL, 0x4047da36452b75e3ULL, 0x401ba1ba1ba1ba1cULL,
    0x3ff0000000000000ULL, 0x0000000000000000ULL, 0x4000000000000000ULL, 0x0000000000000000ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0xbf33eaf94f48b8d3ULL, 0x0000000000000000ULL,
    0x3f20b8ea0cf7586fULL, 0x0000000000000000ULL, 0xbf0abaf3d0258911ULL, 0xbfab5a8c23e49fe9ULL,
    0x3ef60d152d53222eULL, 0x3fa172b221169451ULL, 0xbee1d3b5bb254dbcULL, 0xbf84c7dbdbf93b8eULL,
    0x3ecd336405b4630bULL, 0x3f743924ee9aada7ULL, 0xbeb7b7b9794a8297ULL, 0xbf5d41f5e015f797ULL,
    0x3ea35dfbe41a4a56ULL, 0x3f49a2abe4c2a251ULL, 0xbfce49ce5af9e000ULL, 0x3d1eb8608c743719ULL,
    0x0000000000000000ULL, 0x3fd782941b4863cfULL, 0x3ff0000000000000ULL, 0xfffffff800000000ULL,
    0xbf2b9320535ad890ULL, 0x0000000000000000ULL, 0x3f16d61d018fdf1fULL, 0x0000000000000000ULL,
    0xbf0139e40359f1beULL, 0xbfa67e17a4317c6dULL, 0x3eebb40582672d0fULL, 0x3f9f455b2f1b621eULL,
    0xbed5531751ccf238ULL, 0xbf804beef437b9acULL, 0x3ec0e993c791a2b5ULL, 0x3f7080c2919a1db2ULL,
    0xbeaa48a2336a5b0eULL, 0xbf55a4430a268358ULL, 0x3e94b61fdfd978e4ULL, 0x3f431806d7767a58ULL,
    0xbfc9bbe82aea0000ULL, 0xbd3a23697723ea61ULL, 0x0000000000000000ULL, 0x3fd6e642df7796ffULL,
    0x3ff0000000000000ULL, 0xfffffff800000000ULL, 0xbf231c78b9ff07ceULL, 0x0000000000000000ULL,
    0x3f0ff0e0a5517182ULL, 0x0000000000000000ULL, 0xbef66191790b4cbcULL, 0xbfa21ac0848a46c6ULL,
    0x3ee1d3ecb16435faULL, 0x3f9c71ea2a1aa832ULL, 0xbec9dd1afdd299efULL, 0xbf7933633f8dbaafULL,
    0x3eb415d6309fc6eaULL, 0x3f6b83babee60471ULL, 0xbe9dae1194a0a697ULL, 0xbf4fd07b3e5c67b3ULL,
    0x3e86bd759a8f3e3eULL, 0x3f3d1eb1a4beb7a4ULL, 0xbfc549ce29cfc000ULL, 0xbd397b33bf159358ULL,
    0x0000000000000000ULL, 0x3fd666f0871fee6cULL, 0x3ff0000000000000ULL, 0xfffffff800000000ULL,
    0xbf1a39587d98a556ULL, 0x0000000000000000ULL, 0x3f0704c29d88dc01ULL, 0x0000000000000000ULL,
    0xbeed054a73742a2bULL, 0xbf9c2a1358844587ULL, 0x3ed7a32655688a79ULL, 0x3f9a48f4ee33f1d6ULL,
    0xbebf8939a8dc9888ULL, 0xbf72f746aad4b5b8ULL, 0x3ea88f829102efa1ULL, 0x3f678228dabc29cfULL,
    0xbe90f4569289afb8ULL, 0xbf46f3a3741fb4edULL, 0x3e79b4bfa97f6663ULL, 0x3f36db70ca89ff3fULL,
    0xbfc0ee13a8a2a000ULL, 0xbd338b9f3da24be1ULL, 0x0000000000000000ULL, 0x3fd601fd11cd6c69ULL,
    0x3ff0000000000000ULL, 0xfffffff800000000ULL, 0xbf116b011a154b97ULL, 0x0000000000000000ULL,
    0x3f0147bf2d427630ULL, 0x0000000000000000ULL, 0xbee264d4b93820c8ULL, 0xbf94ab8cbb6cbb18ULL,
    0x3ed0568b888d4d92ULL, 0x3f98b19b60730f7cULL, 0xbeb2f950e4b1fb11ULL, 0xbf6b21cd22cf9f74ULL,
    0x3e9f499e4a3ff0a6ULL, 0x3f64aad7fd2b83ceULL, 0xbe83487c637b73afULL, 0xbf3fc092e522591aULL,
    0x3e6e3aaea158e8bcULL, 0x3f329d2fe5e82ffaULL, 0xbfb9477fd636a000ULL, 0xbd135ef9c2c2d2bcULL,
    0x0000000000000000ULL, 0x3fd5b566f2fdb123ULL, 0x3ff0000000000000ULL, 0xfffffff800000000ULL,
    0xbf05448dc41acb64ULL, 0x0000000000000000ULL, 0x3efb7ad2dbb03d6fULL, 0x0000000000000000ULL,
    0xbed5aea59e42962dULL, 0xbf8b23982579f8efULL, 0x3ec81441288a1ed9ULL, 0x3f979a3ab0198dc5ULL,
    0xbea57cd32fdfe253ULL, 0xbf617caa5766336fULL, 0x3e954ed6600944c3ULL, 0x3f62c646a4e0aaf8ULL,
    0xbe74e3a36b8fb29cULL, 0xbf33f952dc4c0409ULL, 0x3e6301ec9bffe365ULL, 0x3f2fc566b8869e44ULL,
    0xbfb0cc62e1e04000ULL, 0xbd119cbc016b907fULL, 0x0000000000000000ULL, 0x3fd57fb3e6b9d8faULL,
    0x3ff0000000000000ULL, 0xfffffff800000000ULL, 0xbef429d75daf22a6ULL, 0x0000000000000000ULL,
    0x3ef7a27d06bca545ULL, 0x0000000000000000ULL, 0xbec41c3e7211c19aULL, 0xbf7ae3f4956ed53eULL,
    0x3ec3901bee750e72ULL, 0x3f96f71391d443f5ULL, 0xbe936e0936661e6cULL, 0xbf5122e8506f9381ULL,
    0x3e9041b9cb6dd43fULL, 0x3f61b0c76698b2ffULL, 0xbe625a8a576bf12bULL, 0xbf23499de5a0e9dcULL,
    0x3e5b1c2c110384ddULL, 0x3f2cb89968d43db6ULL, 0xbfa0c4146ecac000ULL, 0x3d13500fcd7dd58cULL,
    0x0000000000000000ULL, 0x3fd55fe085a2c8fbULL, 0x3ff0000000000000ULL, 0xfffffff800000000ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x3ef66a8f2bf70ebeULL, 0x0000000000000000ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x3ec22805d644267fULL, 0x3f96c16c16c16c17ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x3e8d6db2c4e09162ULL, 0x3f61566abc011567ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x3e57da4e1f79955cULL, 0x3f2bbd779334ef0bULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL, 0x3fd5555555555555ULL,
    0x3ff0000000000000ULL, 0xfffffff800000000ULL, 0x3ef429d75daf22a6ULL, 0x0000000000000000ULL,
    0x3ef7a27d06bca545ULL, 0x0000000000000000ULL, 0x3ec41c3e7211c19aULL, 0x3f7ae3f4956ed53eULL,
    0x3ec3901bee750e72ULL, 0x3f96f71391d443f5ULL, 0x3e936e0936661e6cULL, 0x3f5122e8506f9381ULL,
    0x3e9041b9cb6dd43fULL, 0x3f61b0c76698b2ffULL, 0x3e625a8a576bf12bULL, 0x3f23499de5a0e9dcULL,
    0x3e5b1c2c110384ddULL, 0x3f2cb89968d43db6ULL, 0x3fa0c4146ecac000ULL, 0xbd13500fcd7dd58cULL,
    0x0000000000000000ULL, 0x3fd55fe085a2c8fbULL, 0x3ff0000000000000ULL, 0xfffffff800000000ULL,
    0x3f05448dc41acb64ULL, 0x0000000000000000ULL, 0x3efb7ad2dbb03d6fULL, 0x0000000000000000ULL,
    0x3ed5aea59e42962dULL, 0x3f8b23982579f8efULL, 0x3ec81441288a1ed9ULL, 0x3f979a3ab0198dc5ULL,
    0x3ea57cd32fdfe253ULL, 0x3f617caa5766336fULL, 0x3e954ed6600944c3ULL, 0x3f62c646a4e0aaf8ULL,
    0x3e74e3a36b8fb29cULL, 0x3f33f952dc4c0409ULL, 0x3e6301ec9bffe365ULL, 0x3f2fc566b8869e44ULL,
    0x3fb0cc62e1e04000ULL, 0x3d119cbc016b907fULL, 0x0000000000000000ULL, 0x3fd57fb3e6b9d8faULL,
    0x3ff0000000000000ULL, 0xfffffff800000000ULL, 0x3f116b011a154b97ULL, 0x0000000000000000ULL,
    0x3f0147bf2d427630ULL, 0x0000000000000000ULL, 0x3ee264d4b93820c8ULL, 0x3f94ab8cbb6cbb18ULL,
    0x3ed0568b888d4d92ULL, 0x3f98b19b60730f7cULL, 0x3eb2f950e4b1fb11ULL, 0x3f6b21cd22cf9f74ULL,
    0x3e9f499e4a3ff0a6ULL, 0x3f64aad7fd2b83ceULL, 0x3e83487c637b73afULL, 0x3f3fc092e522591aULL,
    0x3e6e3aaea158e8bcULL, 0x3f329d2fe5e82ffaULL, 0x3fb9477fd636a000ULL, 0x3d135ef9c2c2d2bcULL,
    0x0000000000000000ULL, 0x3fd5b566f2fdb123ULL, 0x3ff0000000000000ULL, 0xfffffff800000000ULL,
    0x3f1a39587d98a556ULL, 0x0000000000000000ULL, 0x3f0704c29d88dc01ULL, 0x0000000000000000ULL,
    0x3eed054a73742a2bULL, 0x3f9c2a1358844587ULL, 0x3ed7a32655688a79ULL, 0x3f9a48f4ee33f1d6ULL,
    0x3ebf8939a8dc9888ULL, 0x3f72f746aad4b5b8ULL, 0x3ea88f829102efa1ULL, 0x3f678228dabc29cfULL,
    0x3e90f4569289afb8ULL, 0x3f46f3a3741fb4edULL, 0x3e79b4bfa97f6663ULL, 0x3f36db70ca89ff3fULL,
    0x3fc0ee13a8a2a000ULL, 0x3d338b9f3da24be1ULL, 0x0000000000000000ULL, 0x3fd601fd11cd6c69ULL,
    0x3ff0000000000000ULL, 0xfffffff800000000ULL, 0x3f231c78b9ff07ceULL, 0x0000000000000000ULL,
    0x3f0ff0e0a5517182ULL, 0x0000000000000000ULL, 0x3ef66191790b4cbcULL, 0x3fa21ac0848a46c6ULL,
    0x3ee1d3ecb16435faULL, 0x3f9c71ea2a1aa832ULL, 0x3ec9dd1afdd299efULL, 0x3f7933633f8dbaafULL,
    0x3eb415d6309fc6eaULL, 0x3f6b83babee60471ULL, 0x3e9dae1194a0a697ULL, 0x3f4fd07b3e5c67b3ULL,
    0x3e86bd759a8f3e3eULL, 0x3f3d1eb1a4beb7a4ULL, 0x3fc549ce29cfc000ULL, 0x3d397b33bf159358ULL,
    0x0000000000000000ULL, 0x3fd666f0871fee6cULL, 0x3ff0000000000000ULL, 0xfffffff800000000ULL,
    0x3f2b9320535ad890ULL, 0x0000000000000000ULL, 0x3f16d61d018fdf1fULL, 0x0000000000000000ULL,
    0x3f0139e40359f1beULL, 0x3fa67e17a4317c6dULL, 0x3eebb40582672d0fULL, 0x3f9f455b2f1b621eULL,
    0x3ed5531751ccf238ULL, 0x3f804beef437b9acULL, 0x3ec0e993c791a2b5ULL, 0x3f7080c2919a1db2ULL,
    0x3eaa48a2336a5b0eULL, 0x3f55a4430a268358ULL, 0x3e94b61fdfd978e4ULL, 0x3f431806d7767a58ULL,
    0x3fc9bbe82aea0000ULL, 0x3d3a23697723ea61ULL, 0x0000000000000000ULL, 0x3fd6e642df7796ffULL,
    0x3ff0000000000000ULL, 0xfffffff800000000ULL, 0x3f33eaf94f48b8d3ULL, 0x0000000000000000ULL,
    0x3f20b8ea0cf7586fULL, 0x0000000000000000ULL, 0x3f0abaf3d0258911ULL, 0x3fab5a8c23e49fe9ULL,
    0x3ef60d152d53222eULL, 0x3fa172b221169451ULL, 0x3ee1d3b5bb254dbcULL, 0x3f84c7dbdbf93b8eULL,
    0x3ecd336405b4630bULL, 0x3f743924ee9aada7ULL, 0x3eb7b7b9794a8297ULL, 0x3f5d41f5e015f797ULL,
    0x3ea35dfbe41a4a56ULL, 0x3f49a2abe4c2a251ULL, 0x3fce49ce5af9e000ULL, 0xbd1eb8608c743719ULL,
    0x0000000000000000ULL, 0x3fd782941b4863cfULL, 0x3ff0000000000000ULL, 0xfffffff800000000ULL,
    0xc021965965965966ULL, 0x0000000000000000ULL, 0x402664f4882c10faULL, 0x0000000000000000ULL,
    0xc02c834283cd3723ULL, 0xc000000000000000ULL, 0x403226e355e6c23dULL, 0x4005555555555555ULL,
    0xc0371c9634451939ULL, 0xc00aaaaaaaaaaaabULL, 0x403d6d3d0e157de0ULL, 0x4011111111111111ULL,
    0xc042bbcea738201fULL, 0xc015b05b05b05b06ULL, 0x4047da36452b75e3ULL, 0x401ba1ba1ba1ba1cULL,
    0xbff0000000000000ULL, 0x0000000000000000ULL, 0x4000000000000000ULL, 0x0000000000000000ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0xc0085e24c7ab4d5aULL, 0x0000000000000000ULL,
    0x400b963de93ea75dULL, 0x0000000000000000ULL, 0xc00f37e294a7f25aULL, 0xbff5f9844b6261cbULL,
    0x4011aab05a9dd812ULL, 0x3ffaf5a574c30018ULL, 0xc013fe8b7f2ce8e3ULL, 0xbffd7334fe8e54faULL,
    0x4016a10c670d618dULL, 0x4000e0124db97058ULL, 0xc0199c5f24df44ddULL, 0xc003006e697d6eceULL,
    0x401cfc4d83298b82ULL, 0x40058c1919d490d6ULL, 0xbfea43002ae42850ULL, 0x3c7a6db8118e20e6ULL,
    0x4000000000000000ULL, 0xbfd4e526e33345b8ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
    0xbff2de9c2b2c49d0ULL, 0x0000000000000000ULL, 0x3ff33e582655bc98ULL, 0x0000000000000000ULL,
    0xbff3972eff691fa2ULL, 0xbfeeed87e93463bdULL, 0x3ff3f5b2070e10a0ULL, 0x3ff20c10f4d790a4ULL,
    0xbff4541aa04e8ea3ULL, 0xbff1369e386accd3ULL, 0x3ff4b521222a66ddULL, 0x3ff2081722a9777eULL,
    0xbff5178f52a04a6eULL, 0xbff22137ddaa0031ULL, 0x3ff57c014447d47cULL, 0x3ff293111e9c7f1dULL,
    0xbfe561b82ab7f990ULL, 0xbc87a8c5209c7df1ULL, 0x3ff0000000000000ULL, 0x3fdc92d84170bcc6ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0xbfdff10fcc03e501ULL, 0x0000000000000000ULL,
    0x3fddb63b44a4e845ULL, 0x0000000000000000ULL, 0xbfdb72a43768ad9fULL, 0xbfe5fdb93dd01ccaULL,
    0x3fd972b2a61d2811ULL, 0x3fe977f95645ad0bULL, 0xbfd78ca3d013b3abULL, 0xbfe4f192bf0bf914ULL,
    0x3fd5d0604d53e730ULL, 0x3fe499333f8b9000ULL, 0xbfd4322ae2b82f08ULL, 0xbfe27ae15936a835ULL,
    0x3fd2b3fbb1c61c9bULL, 0x3fe1659eef478605ULL, 0xbfe11ab7190834ecULL, 0x3c8e564bcdb625eaULL,
    0x3ff0000000000000ULL, 0x3fd248f1b07217e3ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
    0xbfccfc5656f37042ULL, 0x0000000000000000ULL, 0x3fc90125aa563951ULL, 0x0000000000000000ULL,
    0xbfc505333d0e7c5dULL, 0xbfdf0ed99bed9b2eULL, 0x3fc1f2505fe7c47cULL, 0x3fe2edd996c125e5ULL,
    0xbfbe5c715a02bbd8ULL, 0xbfda08b786362c20ULL, 0x3fb9d3424b4435edULL, 0x3fd911bd4b494091ULL,
    0xbfb5e4c7b56658beULL, 0xbfd3c09293a2fd76ULL, 0x3fb29910da271794ULL, 0x3fd189be3303df2bULL,
    0xbfda827999fcef32ULL, 0xbc708b2fb68c1467ULL, 0x3ff0000000000000ULL, 0x3fc5f619980c4337ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0xbfbb8ec59314533eULL, 0x0000000000000000ULL,
    0x3fb6d3f409aa36d0ULL, 0x0000000000000000ULL, 0xbfb13950dcb427fdULL, 0xbfd5335ed87ab0bbULL,
    0x3fabb382ce0ae8a5ULL, 0x3fddba4179143126ULL, 0xbfa552f15f2b28d4ULL, 0xbfd015ab59f21a6dULL,
    0x3fa0e98422c27d95ULL, 0x3fd0576ce19fc6aaULL, 0xbf9a48988f2c2950ULL, 0xbfc59462c0b3f22cULL,
    0x3f94b61c1883a4b8ULL, 0x3fc30eb83f838640ULL, 0xbfd36a08355c63dcULL, 0x3c6d704d1dce993dULL,
    0x3ff0000000000000ULL, 0x3fb78e922b82ab63ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
    0xbfaa34075a279ea3ULL, 0x0000000000000000ULL, 0x3fa70153432d65faULL, 0x0000000000000000ULL,
    0xbf9d03ef891a4602ULL, 0xbfca77d9d62ca5f8ULL, 0x3f97a265b35f4628ULL, 0x3fd8cf51433258faULL,
    0xbf8f88e3b58fd909ULL, 0xbfc2b15401771ceaULL, 0x3f888f57f3562f8eULL, 0x3fc7370fc028a723ULL,
    0xbf80f44c20b7f9f0ULL, 0xbfb6dfaa214368e9ULL, 0x3f79b4b628891863ULL, 0x3fb6cb8e172dbbf0ULL,
    0xbfc975f5e0553158ULL, 0xbc2ef5d3593fe814ULL, 0x3ff0000000000000ULL, 0x3fa4420303dec550ULL,
    0x0000000000000000ULL, 0x0000000000000000ULL, 0xbf953f834e435f9bULL, 0x0000000000000000ULL,
    0x3f9b74ea3c6e8e46ULL, 0x0000000000000000ULL, 0xbf85ad63da5b7511ULL, 0xbfb97558dc230b9bULL,
    0x3f88130826cb3788ULL, 0x3fd62ac976fc4985ULL, 0xbf757c8577bb08baULL, 0xbfb1381eb6247521ULL,
    0x3f754e955922170cULL, 0x3fc27f838746482dULL, 0xbf64e39111055b30ULL, 0xbfa3e6093e666320ULL,
    0x3f6301df0de9dae3ULL, 0x3fafa8ae1f1dca06ULL, 0xbfb936bb8c5b2da2ULL, 0xbc587d054e88f7a5ULL,
    0x3ff0000000000000ULL, 0x3f83dde2a8935dd9ULL, 0x0000000000000000ULL, 0x0000000000000000ULL,
};
alignas(16) static constexpr std::uint64_t tn_tan_fixed[] = {
    0x40245f306dc9c883ULL, 0x40245f306dc9c883ULL, 0x4378000000000000ULL, 0x4338000000000000ULL,
    0x3fb921fb54444000ULL, 0x3fb921fb54440000ULL, 0xbd32e7b967674000ULL, 0x3d468c234c4c0000ULL,
    0x3aa8a2e03707344aULL, 0x3ae98a2e03707345ULL, 0x3d32e7b9676733afULL, 0x3ff0000000000000ULL,
    0xfffffffffffc0000ULL, 0x0000000000000000ULL, 0x8000000000000000ULL, 0x4360000000000000ULL,
    0x3c80000000000000ULL,
};
alignas(16) static constexpr std::uint64_t tn_atan_fixed[] = {
    0x7ff0000000000000ULL, 0x7ff0000000000000ULL, 0x7fffffffffffffffULL, 0x7fffffffffffffffULL,
    0x3ff921fb54442d18ULL, 0xbff921fb54442d18ULL, 0x3fd5555555555552ULL, 0x0000000000000000ULL,
    0x3fc249249246aa76ULL, 0xbfc99999999992acULL, 0x3fb745d15933de8aULL, 0xbfbc71c71b835923ULL,
    0x3fb110f5eeb76ecaULL, 0xbfb3b1390a3b9899ULL, 0x3faae4492fe3a600ULL, 0xbfae1c1704144b68ULL,
    0x3fa51fa164891abeULL, 0xbfa8171d55d53138ULL, 0x3f974721481ca2a2ULL, 0xbfa124ce2388f2cbULL,
    0x3f66107c30e0b8a5ULL, 0xbf866e5652b14bbdULL, 0x3fd55555555554ebULL, 0x0000000000000000ULL,
    0x3fc249249014497eULL, 0xbfc9999999976718ULL, 0x3fb7453ba342480fULL, 0xbfbc71c4eebfb10eULL,
    0x3fae9be97b0f8d08ULL, 0xbfb39ad683f878c6ULL, 0x0000000000040201ULL, 0x0000000000000000ULL,
    0xbff0000000000000ULL, 0x3ff0000000000000ULL, 0x4020000000000000ULL, 0x4020000000000000ULL,
    0x3fd8000000000000ULL, 0x3fa0000000000000ULL, 0x3e40000000000000ULL, 0x434d02967c31cdb5ULL,
    0x0010000000000000ULL, 0x0200000000000000ULL,
};
alignas(16) static constexpr std::uint64_t tn_atan_table[] = {
    0x3f9ffd55b8000000ULL, 0x3ded4bb12542779dULL, 0x3fa0000000000000ULL, 0x3faff55bb4000000ULL,
    0x3df967ef4e36cb28ULL, 0x3fb0000000000000ULL, 0x3fb7ee1824000000ULL, 0x3e00178874609356ULL,
    0x3fb8000000000000ULL, 0x3fbfd5ba98000000ULL, 0x3e05617b6e32c898ULL, 0x3fc0000000000000ULL,
    0x3fc3d6eee8000000ULL, 0x3df8cc4d8b0d1d86ULL, 0x3fc4000000000000ULL, 0x3fc7b97b48000000ULL,
    0x3e1e72d811347b0bULL, 0x3fc8000000000000ULL, 0x3fcb90d750000000ULL, 0x3e1493051022f622ULL,
    0x3fcc000000000000ULL, 0x3fcf5b75f8000000ULL, 0x3e02c80dd62adb8fULL, 0x3fd0000000000000ULL,
    0x3fd18bf5a0000000ULL, 0x3e285f8bc130ca47ULL, 0x3fd2000000000000ULL, 0x3fd3627734000000ULL,
    0x3e283f5e5e69c5acULL, 0x3fd4000000000000ULL, 0x3fd530ad98000000ULL, 0x3e151cd49db53370ULL,
    0x3fd6000000000000ULL, 0x3fd6f61940000000ULL, 0x3e1e4def08e71546ULL, 0x3fd8000000000000ULL,
    0x3fd8b24d38000000ULL, 0x3e14a1b256db42e9ULL, 0x3fda000000000000ULL, 0x3fda64eec0000000ULL,
    0x3e2e611fe5b6427dULL, 0x3fdc000000000000ULL, 0x3fdc0db4c8000000ULL, 0x3e14ec9ef8cf8c64ULL,
    0x3fde000000000000ULL, 0x3fddac6704000000ULL, 0x3e161bb4f68adfc9ULL, 0x3fe0000000000000ULL,
    0x3fdf40dd08000000ULL, 0x3e2aa0a0be5c66d2ULL, 0x3fe1000000000000ULL, 0x3fe0657e94000000ULL,
    0x3e1b6619f8a92da8ULL, 0x3fe2000000000000ULL, 0x3fe1255d98000000ULL, 0x3e3fde9547b50944ULL,
    0x3fe3000000000000ULL, 0x3fe1e00ba8000000ULL, 0x3e3ef7f59f9b5c83ULL, 0x3fe4000000000000ULL,
    0x3fe2958e58000000ULL, 0x3e2308e30dec318aULL, 0x3fe5000000000000ULL, 0x3fe345f01c000000ULL,
    0x3e19c6f76881089cULL, 0x3fe6000000000000ULL, 0x3fe3f13fb8000000ULL, 0x3e13d2de87b3e2d2ULL,
    0x3fe7000000000000ULL, 0x3fe4978fa0000000ULL, 0x3e3934f7092419a8ULL, 0x3fe8000000000000ULL,
    0x3fe538f578000000ULL, 0x3e3c4830f5c8916bULL, 0x3fe9000000000000ULL, 0x3fe5d58984000000ULL,
    0x3e38b4d8c0801472ULL, 0x3fea000000000000ULL, 0x3fe66d6638000000ULL, 0x3e223e086d22b203ULL,
    0x3feb000000000000ULL, 0x3fe700a7c4000000ULL, 0x3e2784633ce7965bULL, 0x3fec000000000000ULL,
    0x3fe78f6bbc000000ULL, 0x3e25d315e501a822ULL, 0x3fed000000000000ULL, 0x3fe819d0b4000000ULL,
    0x3e38ac52664089ddULL, 0x3fee000000000000ULL, 0x3fe89ff5fc000000ULL, 0x3e3abf8fbd548cb4ULL,
    0x3fef000000000000ULL, 0x3fe921fb54000000ULL, 0x3e010b4611a62633ULL, 0x3ff0000000000000ULL,
    0x3fe9a000a8000000ULL, 0x3e235bd8e2b2823cULL, 0x3ff0800000000000ULL, 0x3fea1a25f0000000ULL,
    0x3e3641282f3a59e5ULL, 0x3ff1000000000000ULL, 0x3fea908af8000000ULL, 0x3e32d8ea4ea2841aULL,
    0x3ff1800000000000ULL, 0x3feb034f38000000ULL, 0x3e092721e4177297ULL, 0x3ff2000000000000ULL,
    0x3feb7291b4000000ULL, 0x3e1c4b7b38ed8cf6ULL, 0x3ff2800000000000ULL, 0x3febde70ec000000ULL,
    0x3e2439fe6cba9539ULL, 0x3ff3000000000000ULL, 0x3fec470abc000000ULL, 0x3e3969e8096a61dcULL,
    0x3ff3800000000000ULL, 0x3fecac7c54000000ULL, 0x3e3c237cf21b5c27ULL, 0x3ff4000000000000ULL,
    0x3fed0ee224000000ULL, 0x3e23886a64b27dceULL, 0x3ff4800000000000ULL, 0x3fed6e57cc000000ULL,
    0x3e3a78564d1388d7ULL, 0x3ff5000000000000ULL, 0x3fedcaf82c000000ULL, 0x3e2c1a6f38198d31ULL,
    0x3ff5800000000000ULL, 0x3fee24dd44000000ULL, 0x3e190aba2fbd6309ULL, 0x3ff6000000000000ULL,
    0x3fee7c2040000000ULL, 0x3e31a87c3778f594ULL, 0x3ff6800000000000ULL, 0x3feed0d97c000000ULL,
    0x3e1208391ed9d61cULL, 0x3ff7000000000000ULL, 0x3fef232070000000ULL, 0x3e3d758b8d41498cULL,
    0x3ff7800000000000ULL, 0x3fef730bd0000000ULL, 0x3e340fb4d9007888ULL, 0x3ff8000000000000ULL,
    0x3fefc0b170000000ULL, 0x3e2ec926bf666465ULL, 0x3ff8800000000000ULL, 0x3ff006132c000000ULL,
    0x3e41a6b0bb6687bfULL, 0x3ff9000000000000ULL, 0x3ff02abf68000000ULL, 0x3e32f6d0ba07f176ULL,
    0x3ff9800000000000ULL, 0x3ff04e6724000000ULL, 0x3e4bd00eb85c4552ULL, 0x3ffa000000000000ULL,
    0x3ff07113c4000000ULL, 0x3e4549d108e15e27ULL, 0x3ffa800000000000ULL, 0x3ff092ce44000000ULL,
    0x3e48c29e61269f9bULL, 0x3ffb000000000000ULL, 0x3ff0b39f4c000000ULL, 0x3e46511d724b268bULL,
    0x3ffb800000000000ULL, 0x3ff0d38f2c000000ULL, 0x3e16e827a42f23ddULL, 0x3ffc000000000000ULL,
    0x3ff0f2a5d8000000ULL, 0x3e3fff0263cd585dULL, 0x3ffc800000000000ULL, 0x3ff110eb00000000ULL,
    0x3e1fce7daed4d008ULL, 0x3ffd000000000000ULL, 0x3ff12e65f8000000ULL, 0x3e419557641b49efULL,
    0x3ffd800000000000ULL, 0x3ff14b1dd4000000ULL, 0x3e3f90ce0eded2a9ULL, 0x3ffe000000000000ULL,
    0x3ff1671958000000ULL, 0x3e4101932a34b594ULL, 0x3ffe800000000000ULL, 0x3ff1825f04000000ULL,
    0x3e4a0186c7cd5b82ULL, 0x3fff000000000000ULL, 0x3ff19cf518000000ULL, 0x3e48301ee6b48631ULL,
    0x3fff800000000000ULL, 0x3ff1b6e190000000ULL, 0x3e475df2236368cdULL, 0x4000000000000000ULL,
    0x3ff1d02a2c000000ULL, 0x3e46e70a78e851d9ULL, 0x4000400000000000ULL, 0x3ff1e8d470000000ULL,
    0x3e4e2eae52816b65ULL, 0x4000800000000000ULL, 0x3ff200e5ac000000ULL, 0x3e406eb0e9bed3ceULL,
    0x4000c00000000000ULL, 0x3ff21862f0000000ULL, 0x3e4fd6f1b2910ec5ULL, 0x4001000000000000ULL,
    0x3ff22f5124000000ULL, 0x3e4ffb85a94a430eULL, 0x4001400000000000ULL, 0x3ff245b4f8000000ULL,
    0x3e4791888486a48cULL, 0x4001800000000000ULL, 0x3ff25b92ec000000ULL, 0x3e417bd24514338eULL,
    0x4001c00000000000ULL, 0x3ff270ef54000000ULL, 0x3e3a53a249665394ULL, 0x4002000000000000ULL,
    0x3ff285ce58000000ULL, 0x3e3c9731fa293642ULL, 0x4002400000000000ULL, 0x3ff29a33f8000000ULL,
    0x3e37bdbea481da3eULL, 0x4002800000000000ULL, 0x3ff2ae2408000000ULL, 0x3e4e991ca4052873ULL,
    0x4002c00000000000ULL, 0x3ff2c1a240000000ULL, 0x3e3d66dc360acb56ULL, 0x4003000000000000ULL,
    0x3ff2d4b228000000ULL, 0x3e01d1ae0e7bd892ULL, 0x4003400000000000ULL, 0x3ff2e75728000000ULL,
    0x3e20674a822dc7dfULL, 0x4003800000000000ULL, 0x3ff2f99488000000ULL, 0x3e4b50da6122febcULL,
    0x4003c00000000000ULL, 0x3ff30b6d78000000ULL, 0x3e36a4da8589532cULL, 0x4004000000000000ULL,
    0x3ff31ce4fc000000ULL, 0x3e226268e9cd3682ULL, 0x4004400000000000ULL, 0x3ff32dfe00000000ULL,
    0x3e3c11c2172c6bceULL, 0x4004800000000000ULL, 0x3ff33ebb58000000ULL, 0x3e3df782abf530b1ULL,
    0x4004c00000000000ULL, 0x3ff34f1fb8000000ULL, 0x3e48cf584980d79bULL, 0x4005000000000000ULL,
    0x3ff35f2dc0000000ULL, 0x3e400a0dd417c1d8ULL, 0x4005400000000000ULL, 0x3ff36ee7f0000000ULL,
    0x3e4512321da6fbedULL, 0x4005800000000000ULL, 0x3ff37e50b8000000ULL, 0x3e38fe91c5f13d98ULL,
    0x4005c00000000000ULL, 0x3ff38d6a6c000000ULL, 0x3e2c266a5bb4e206ULL, 0x4006000000000000ULL,
    0x3ff39c374c000000ULL, 0x3e3238f7af78f7a2ULL, 0x4006400000000000ULL, 0x3ff3aab984000000ULL,
    0x3e420f935623cb63ULL, 0x4006800000000000ULL, 0x3ff3b8f330000000ULL, 0x3e1859ea2ea8da37ULL,
    0x4006c00000000000ULL, 0x3ff3c6e650000000ULL, 0x3e267008eb5b1d9bULL, 0x4007000000000000ULL,
    0x3ff3d494d8000000ULL, 0x3e41f8ee4d8c3468ULL, 0x4007400000000000ULL, 0x3ff3e200ac000000ULL,
    0x3e45006cc570d645ULL, 0x4007800000000000ULL, 0x3ff3ef2b9c000000ULL, 0x3e45ef249a156fa4ULL,
    0x4007c00000000000ULL, 0x3ff3fc1768000000ULL, 0x3e4bd42affebbe5cULL, 0x4008000000000000ULL,
    0x3ff408c5c4000000ULL, 0x3e42c5bb163f992dULL, 0x4008400000000000ULL, 0x3ff4153850000000ULL,
    0x3e40d97cc06c2894ULL, 0x4008800000000000ULL, 0x3ff42170a0000000ULL, 0x3e4ae340d1e5c775ULL,
    0x4008c00000000000ULL, 0x3ff42d7040000000ULL, 0x3e31f9ec125611b7ULL, 0x4009000000000000ULL,
    0x3ff43938a4000000ULL, 0x3e35b4f1d47fe5a1ULL, 0x4009400000000000ULL, 0x3ff444cb3c000000ULL,
    0x3e37d780c613b6f7ULL, 0x4009800000000000ULL, 0x3ff4502968000000ULL, 0x3e474fca44605208ULL,
    0x4009c00000000000ULL, 0x3ff45b5480000000ULL, 0x3e4b9a8d00cf2539ULL, 0x400a000000000000ULL,
    0x3ff4664dd0000000ULL, 0x3e3ce02f94e3b319ULL, 0x400a400000000000ULL, 0x3ff4711694000000ULL,
    0x3e3fedde1d92c3bcULL, 0x400a800000000000ULL, 0x3ff47bb004000000ULL, 0x3e3c4732d68be634ULL,
    0x400ac00000000000ULL, 0x3ff4861b4c000000ULL, 0x3e2f7ce1fea982c3ULL, 0x400b000000000000ULL,
    0x3ff490598c000000ULL, 0x3e400af173c0fbdfULL, 0x400b400000000000ULL, 0x3ff49a6be0000000ULL,
    0x3e4061d292c3f0d9ULL, 0x400b800000000000ULL, 0x3ff4a45358000000ULL, 0x3e38759bfd332878ULL,
    0x400bc00000000000ULL, 0x3ff4ae10fc000000ULL, 0x3e1962692c4fc176ULL, 0x400c000000000000ULL,
    0x3ff4b7a5c8000000ULL, 0x3e4392cd4c26fe1bULL, 0x400c400000000000ULL, 0x3ff4c112b8000000ULL,
    0x3e4cfbe3187dd199ULL, 0x400c800000000000ULL, 0x3ff4ca58c0000000ULL, 0x3e13b78c88a26f4cULL,
    0x400cc00000000000ULL, 0x3ff4d378c0000000ULL, 0x3e3999a0cf1bd42dULL, 0x400d000000000000ULL,
    0x3ff4dc73a0000000ULL, 0x3e393f1b44494636ULL, 0x400d400000000000ULL, 0x3ff4e54a38000000ULL,
    0x3e4c7367beab998cULL, 0x400d800000000000ULL, 0x3ff4edfd64000000ULL, 0x3e151079a0981511ULL,
    0x400dc00000000000ULL, 0x3ff4f68de8000000ULL, 0x3e433930bb269f3eULL, 0x400e000000000000ULL,
    0x3ff4fefc94000000ULL, 0x3e41c53cfb940a04ULL, 0x400e400000000000ULL, 0x3ff5074a28000000ULL,
    0x3e430956168f4910ULL, 0x400e800000000000ULL, 0x3ff50f7760000000ULL, 0x3e4ea540045e84bbULL,
    0x400ec00000000000ULL, 0x3ff51784f8000000ULL, 0x3e40aa25cdb92387ULL, 0x400f000000000000ULL,
    0x3ff51f739c000000ULL, 0x3e4b1efb4d960003ULL, 0x400f400000000000ULL, 0x3ff5274400000000ULL,
    0x3e2dd4e551b9aeceULL, 0x400f800000000000ULL, 0x3ff52ef6c4000000ULL, 0x3e47eea8b4210b39ULL,
    0x400fc00000000000ULL, 0x3ff5368c94000000ULL, 0x3e31e9cfc9a42e1bULL, 0x4010000000000000ULL,
    0x3ff53e0608000000ULL, 0x3e42634e9107312eULL, 0x4010200000000000ULL, 0x3ff54563c0000000ULL,
    0x3e318794c773e215ULL, 0x4010400000000000ULL, 0x3ff54ca64c000000ULL, 0x3e4e7f48e86e8702ULL,
    0x4010600000000000ULL, 0x3ff553ce48000000ULL, 0x3e2408ec981357a9ULL, 0x4010800000000000ULL,
    0x3ff55adc38000000ULL, 0x3e3bab71a782c80aULL, 0x4010a00000000000ULL, 0x3ff561d0ac000000ULL,
    0x3e375b852ff61d4eULL, 0x4010c00000000000ULL, 0x3ff568ac28000000ULL, 0x3e436d1ca43d8916ULL,
    0x4010e00000000000ULL, 0x3ff56f6f30000000ULL, 0x3e4d1f3537104891ULL, 0x4011000000000000ULL,
    0x3ff5761a48000000ULL, 0x3e23a2142ec6b750ULL, 0x4011200000000000ULL, 0x3ff57cade4000000ULL,
    0x3e37dba50fe7479aULL, 0x4011400000000000ULL, 0x3ff5832a80000000ULL, 0x3e4932bb843423edULL,
    0x4011600000000000ULL, 0x3ff5899094000000ULL, 0x3e4a6fe4d58f1b6fULL, 0x4011800000000000ULL,
    0x3ff58fe094000000ULL, 0x3e2384a92ddbf7f0ULL, 0x4011a00000000000ULL, 0x3ff5961ae8000000ULL,
    0x3e460c2594a368d4ULL, 0x4011c00000000000ULL, 0x3ff59c4004000000ULL, 0x3e447f5e78ab521eULL,
    0x4011e00000000000ULL, 0x3ff5a25050000000ULL, 0x3e408a7300c61686ULL, 0x4012000000000000ULL,
    0x3ff5a84c34000000ULL, 0x3e23be0a215f8f50ULL, 0x4012200000000000ULL, 0x3ff5ae3410000000ULL,
    0x3e478e233a83e4acULL, 0x4012400000000000ULL, 0x3ff5b4084c000000ULL, 0x3e4a08263a8e6771ULL,
    0x4012600000000000ULL, 0x3ff5b9c948000000ULL, 0x3e34c0d72e244c35ULL, 0x4012800000000000ULL,
    0x3ff5bf775c000000ULL, 0x3e43940431bd210bULL, 0x4012a00000000000ULL, 0x3ff5c512e8000000ULL,
    0x3e3c5bb9e8c1c10cULL, 0x4012c00000000000ULL, 0x3ff5ca9c44000000ULL, 0x3dfaa57fd53cbaaeULL,
    0x4012e00000000000ULL, 0x3ff5d013c4000000ULL, 0x3dfadabd7e0aee86ULL, 0x4013000000000000ULL,
    0x3ff5d579bc000000ULL, 0x3e42a9fee487fcabULL, 0x4013200000000000ULL, 0x3ff5dace84000000ULL,
    0x3e34dff1c02e7eb5ULL, 0x4013400000000000ULL, 0x3ff5e01268000000ULL, 0x3e38df7c9a75fae2ULL,
    0x4013600000000000ULL, 0x3ff5e545b8000000ULL, 0x3e3b1a4c79381d41ULL, 0x4013800000000000ULL,
    0x3ff5ea68c0000000ULL, 0x3e43bbfd3134acc0ULL, 0x4013a00000000000ULL, 0x3ff5ef7bcc000000ULL,
    0x3e466f2bd383f92dULL, 0x4013c00000000000ULL, 0x3ff5f47f24000000ULL, 0x3e4f0412f8939478ULL,
    0x4013e00000000000ULL, 0x3ff5f97314000000ULL, 0x3e3254856d9dd5cbULL, 0x4014000000000000ULL,
    0x3ff5fe57dc000000ULL, 0x3e1a3d8504f0de87ULL, 0x4014200000000000ULL, 0x3ff6032dc0000000ULL,
    0x3e3db31f5cdeaec3ULL, 0x4014400000000000ULL, 0x3ff607f508000000ULL, 0x3dfa3d5ccafdcb05ULL,
    0x4014600000000000ULL, 0x3ff60cadf0000000ULL, 0x3e0f22265c6a071cULL, 0x4014800000000000ULL,
    0x3ff61158b8000000ULL, 0x3e3e44d231f90cbeULL, 0x4014a00000000000ULL, 0x3ff615f5a0000000ULL,
    0x3e49c660234f23f5ULL, 0x4014c00000000000ULL, 0x3ff61a84e8000000ULL, 0x3e301dd7838c7d99ULL,
    0x4014e00000000000ULL, 0x3ff61f06c4000000ULL, 0x3e45495c46b782afULL, 0x4015000000000000ULL,
    0x3ff6237b74000000ULL, 0x3e422c04afd7a5ffULL, 0x4015200000000000ULL, 0x3ff627e330000000ULL,
    0x3e24815d20954589ULL, 0x4015400000000000ULL, 0x3ff62c3e2c000000ULL, 0x3e35153f86deec92ULL,
    0x4015600000000000ULL, 0x3ff6308ca0000000ULL, 0x3e450f714969afbbULL, 0x4015800000000000ULL,
    0x3ff634cec4000000ULL, 0x3e3badbbf36168e6ULL, 0x4015a00000000000ULL, 0x3ff63904c8000000ULL,
    0x3e44cd8c90418df9ULL, 0x4015c00000000000ULL, 0x3ff63d2ee4000000ULL, 0x3dfc77ff464ba4ccULL,
    0x4015e00000000000ULL, 0x3ff6414d44000000ULL, 0x3de298f71d04facdULL, 0x4016000000000000ULL,
    0x3ff6456018000000ULL, 0x3e48ae3049917061ULL, 0x4016200000000000ULL, 0x3ff6496798000000ULL,
    0x3e2dc3d89d3a99a4ULL, 0x4016400000000000ULL, 0x3ff64d63ec000000ULL, 0x3e0e12511525f2a5ULL,
    0x4016600000000000ULL, 0x3ff6515540000000ULL, 0x3e456f9ada35794cULL, 0x4016800000000000ULL,
    0x3ff6553bc8000000ULL, 0x3e2f8f30a067da76ULL, 0x4016a00000000000ULL, 0x3ff65917a8000000ULL,
    0x3e478e550cde766aULL, 0x4016c00000000000ULL, 0x3ff65ce910000000ULL, 0x3e4b79ffe3d2e7d0ULL,
    0x4016e00000000000ULL, 0x3ff660b02c000000ULL, 0x3e1cda81794d2541ULL, 0x4017000000000000ULL,
    0x3ff6646d1c000000ULL, 0x3e48fe9ea5eefbf0ULL, 0x4017200000000000ULL, 0x3ff6682010000000ULL,
    0x3e4df4d31fcd70c1ULL, 0x4017400000000000ULL, 0x3ff66bc930000000ULL, 0x3e3c7d911c0eee6bULL,
    0x4017600000000000ULL, 0x3ff66f689c000000ULL, 0x3e4f3766b894b59dULL, 0x4017800000000000ULL,
    0x3ff672fe80000000ULL, 0x3e4ffc7d02f89b98ULL, 0x4017a00000000000ULL, 0x3ff6768b00000000ULL,
    0x3e4996690df5852bULL, 0x4017c00000000000ULL, 0x3ff67a0e40000000ULL, 0x3e3e3d2742f162ebULL,
    0x4017e00000000000ULL, 0x3ff67d8860000000ULL, 0x3e4de4cde4c9085aULL, 0x4018000000000000ULL,
    0x3ff680f988000000ULL, 0x3e4d939889f0ae31ULL, 0x4018200000000000ULL, 0x3ff68461dc000000ULL,
    0x3de4d78d157ee252ULL, 0x4018400000000000ULL, 0x3ff687c174000000ULL, 0x3e42ecaa09544e51ULL,
    0x4018600000000000ULL, 0x3ff68b1878000000ULL, 0x3e4ce963043357d6ULL, 0x4018800000000000ULL,
    0x3ff68e670c000000ULL, 0x3df6a28a9e282be5ULL, 0x4018a00000000000ULL, 0x3ff691ad44000000ULL,
    0x3e4bbc4ac2c88d71ULL, 0x4018c00000000000ULL, 0x3ff694eb4c000000ULL, 0x3e2a2c3b001d18c8ULL,
    0x4018e00000000000ULL, 0x3ff6982138000000ULL, 0x3e44ea82948cf8dfULL, 0x4019000000000000ULL,
    0x3ff69b4f2c000000ULL, 0x3e45fdabbef520cbULL, 0x4019200000000000ULL, 0x3ff69e7544000000ULL,
    0x3e445d6e69f296efULL, 0x4019400000000000ULL, 0x3ff6a1939c000000ULL, 0x3e4633c1938e9425ULL,
    0x4019600000000000ULL, 0x3ff6a4aa50000000ULL, 0x3e4d562246bc8e5eULL, 0x4019800000000000ULL,
    0x3ff6a7b980000000ULL, 0x3e2d7d30339b7d85ULL, 0x4019a00000000000ULL, 0x3ff6aac140000000ULL,
    0x3e3b907909467e87ULL, 0x4019c00000000000ULL, 0x3ff6adc1b0000000ULL, 0x3e28021f521e096cULL,
    0x4019e00000000000ULL, 0x3ff6b0bae8000000ULL, 0x3e086037d05ca8faULL, 0x401a000000000000ULL,
    0x3ff6b3ad00000000ULL, 0x3e3bf799b4676489ULL, 0x401a200000000000ULL, 0x3ff6b69814000000ULL,
    0x3e4540b076533be1ULL, 0x401a400000000000ULL, 0x3ff6b97c3c000000ULL, 0x3e4d84f71fc8ea98ULL,
    0x401a600000000000ULL, 0x3ff6bc5994000000ULL, 0x3e32bf3b11977d7cULL, 0x401a800000000000ULL,
    0x3ff6bf302c000000ULL, 0x3e47e2fb0c763ca6ULL, 0x401aa00000000000ULL, 0x3ff6c20024000000ULL,
    0x3e22c3702f81afccULL, 0x401ac00000000000ULL, 0x3ff6c4c98c000000ULL, 0x3e301c285cfffb93ULL,
    0x401ae00000000000ULL, 0x3ff6c78c7c000000ULL, 0x3e46f58cab24735bULL, 0x401b000000000000ULL,
    0x3ff6ca4910000000ULL, 0x3e195694d38764abULL, 0x401b200000000000ULL, 0x3ff6ccff54000000ULL,
    0x3e4b4c2930a4adbaULL, 0x401b400000000000ULL, 0x3ff6cfaf68000000ULL, 0x3e35c847358f29f7ULL,
    0x401b600000000000ULL, 0x3ff6d25958000000ULL, 0x3e4a7aca1ada7c8aULL, 0x401b800000000000ULL,
    0x3ff6d4fd40000000ULL, 0x3e3f4c9bbedeb557ULL, 0x401ba00000000000ULL, 0x3ff6d79b30000000ULL,
    0x3e3a369de9f9da8dULL, 0x401bc00000000000ULL, 0x3ff6da333c000000ULL, 0x3e42bcb7925188a0ULL,
    0x401be00000000000ULL, 0x3ff6dcc578000000ULL, 0x3e4dab2fe5ac6f37ULL, 0x401c000000000000ULL,
    0x3ff6df51fc000000ULL, 0x3e30a85ada634ba7ULL, 0x401c200000000000ULL, 0x3ff6e1d8d4000000ULL,
    0x3e350141972d7afbULL, 0x401c400000000000ULL, 0x3ff6e45a14000000ULL, 0x3e496344f1054222ULL,
    0x401c600000000000ULL, 0x3ff6e6d5d4000000ULL, 0x3e2e9a4960de1ed7ULL, 0x401c800000000000ULL,
    0x3ff6e94c20000000ULL, 0x3e25e96402f41f4cULL, 0x401ca00000000000ULL, 0x3ff6ebbd0c000000ULL,
    0x3df42077226cd722ULL, 0x401cc00000000000ULL, 0x3ff6ee28a8000000ULL, 0x3e21f21cd73fb01aULL,
    0x401ce00000000000ULL, 0x3ff6f08f04000000ULL, 0x3e4a1aff5e6a858fULL, 0x401d000000000000ULL,
    0x3ff6f2f038000000ULL, 0x3e3085fa489ecf00ULL, 0x401d200000000000ULL, 0x3ff6f54c4c000000ULL,
    0x3e437f8725a7829aULL, 0x401d400000000000ULL, 0x3ff6f7a354000000ULL, 0x3e4e2bcf4ac31fa1ULL,
    0x401d600000000000ULL, 0x3ff6f9f564000000ULL, 0x3e30fd3ef66c1c3bULL, 0x401d800000000000ULL,
    0x3ff6fc4284000000ULL, 0x3e40957f767b5ea8ULL, 0x401da00000000000ULL, 0x3ff6fe8ac8000000ULL,
    0x3e427f95cb5940faULL, 0x401dc00000000000ULL, 0x3ff700ce40000000ULL, 0x3e30908bb26c8754ULL,
    0x401de00000000000ULL, 0x3ff7030cf8000000ULL, 0x3e3403196e341e77ULL, 0x401e000000000000ULL,
    0x3ff7054700000000ULL, 0x3e3b9c3d9a4e6f96ULL, 0x401e200000000000ULL, 0x3ff7077c68000000ULL,
    0x3e2fad1f7bd24cfeULL, 0x401e400000000000ULL, 0x3ff709ad3c000000ULL, 0x3e35751e6e8b1342ULL,
    0x401e600000000000ULL, 0x3ff70bd98c000000ULL, 0x3e2b2c8660d4b2fdULL, 0x401e800000000000ULL,
    0x3ff70e0164000000ULL, 0x3e35c6050be5b49aULL, 0x401ea00000000000ULL, 0x3ff71024d4000000ULL,
    0x3e202019d6b1016cULL, 0x401ec00000000000ULL, 0x3ff71243e4000000ULL, 0x3e4d88975e2b7f7eULL,
    0x401ee00000000000ULL, 0x3ff7145eac000000ULL, 0x3e004451c04b50d1ULL, 0x401f000000000000ULL,
    0x3ff716752c000000ULL, 0x3e4674230fe87b5eULL, 0x401f200000000000ULL, 0x3ff718877c000000ULL,
    0x3e20cbd14b345ee3ULL, 0x401f400000000000ULL, 0x3ff71a95a0000000ULL, 0x3e3e0a4fa234ee85ULL,
    0x401f600000000000ULL, 0x3ff71c9fa8000000ULL, 0x3e4a20a593da4558ULL, 0x401f800000000000ULL,
    0x3ff71ea5a4000000ULL, 0x3e2cd1b9d467c728ULL, 0x401fa00000000000ULL, 0x3ff720a798000000ULL,
    0x3e46700f732d3334ULL, 0x401fc00000000000ULL, 0x3ff722a598000000ULL, 0x3e2a2ba735456050ULL,
    0x401fe00000000000ULL, 0x3ff7249fa8000000ULL, 0x3e44cb510b51983dULL, 0x4020000000000000ULL,
    0x3ff921fb54442d18ULL, 0x3c91a62633145c07ULL,
};

// A compiler barrier preserves even deliberately discarded arithmetic: its
// original MXCSR exception/status effects are observable (101658ab..af).
static inline __m128d tn_step(__m128d value) {
    asm volatile("" : "+x"(value) : : "memory");
    return value;
}
static inline __m128d tn_pair(const std::uint64_t* p) {
    return _mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p)));
}
static inline __m128d tn_low(const std::uint64_t* p) {
    return _mm_castsi128_pd(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(p)));
}
static inline double tn_scalar(const std::uint64_t* p) {
    return std::bit_cast<double>(*p);
}
struct TnCompare { unsigned char below, equal, unordered; };
static inline TnCompare tn_compare(__m128d lhs, __m128d rhs) {
    TnCompare c;
    asm volatile("comisd %4,%3; setb %0; sete %1; setp %2"
                 : "=qm"(c.below), "=qm"(c.equal), "=qm"(c.unordered)
                 : "x"(lhs), "x"(rhs) : "cc", "memory");
    return c;
}
static inline std::uint16_t tn_cw() {
    std::uint16_t cw;
    asm volatile("fstcw %0" : "=m"(cw) : : "memory");
    return cw;
}
static inline void tn_set_cw(std::uint16_t cw) {
    asm volatile("fldcw %0" : : "m"(cw) : "memory");
}
static bool tn_fast_gate(const ScreenNumericRuntime& runtime) {
    if (!runtime.crt_sse2) return false;
    const auto mxcsr = _mm_getcsr();
    if ((mxcsr & 0x1f80U) != 0x1f80U) return false;
    return (tn_cw() & 0x007fU) == 0x007fU;
}
// Exact FLD80 constants, not pi constants rounded by the host compiler.
static X tn_extended(std::uint64_t significand, std::uint16_t exponent) {
    std::array<unsigned char,16> raw{};
    std::memcpy(raw.data(), &significand, 8);
    std::memcpy(raw.data()+8, &exponent, 2);
    X value;
    asm volatile("fldt %1; fstpt %0" : "=m"(value) : "m"(raw) : "st", "memory");
    return value;
}
// 10162f45's cold adapter constructs nonfinite ext80 explicitly. For NaNs,
// FLD binary64 would change when/how a signaling payload is quieted.
static X tn_cold_argument(double argument) {
    const auto bits = std::bit_cast<std::uint64_t>(argument);
    if ((bits & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL)
        return X(argument);
    const std::uint64_t significand = (bits << 11) | 0x8000000000000000ULL;
    const std::uint16_t exponent = std::uint16_t((bits >> 48) | 0x7fffU);
    return tn_extended(significand, exponent);
}
static X tn_fallback(X value, double argument, bool tangent,
                     const ScreenNumericRuntime& runtime) {
    const auto saved = tn_cw();
    const auto bits = std::bit_cast<std::uint64_t>(argument);
    const auto op = tangent ? ScreenMathOperation::tangent : ScreenMathOperation::arctangent;
    if ((bits & 0x7ff0000000000000ULL) == 0x7ff0000000000000ULL) {
        unsigned code=0;
        if ((bits & 0x000fffffffffffffULL) != 0) {
            code = (bits & 0x0008000000000000ULL) ? 7U : 1U;
            if (code == 1U) value = xa(value, X(1.0)); // 10162f39 FADD64 +1
        } else if (tangent) {
            value = tn_extended(0xc000000000000000ULL, 0xffff);
            code=1;
        } else {
            value = tn_extended(0xc90fdaa22168c235ULL, 0x3fff);
            if (bits >> 63) value = xn(value);
        }
        if (!runtime.crt_handler_bypass)
            return code!=0 ? screen_math_exception(value,argument,saved,op,code,runtime)
                           : screen_math_exit(value,argument,saved,op,runtime);
        if (saved!=0x027fU) tn_set_cw(saved);
        return value;
    }
    if (saved != 0x027fU) tn_set_cw(0x027fU);
    X result;
    if (tangent) {
        const std::array<unsigned char,10> divisor = {
            0x35,0xc2,0x68,0x21,0xa2,0xda,0x0f,0xc9,0x3e,0x40};
        // FPTAN leaves ST0 untouched when C2=1; only successful FPTAN
        // pushes the extra 1.0. FPREM1 repeats until C2 clears.
        asm volatile(
            "fldt %1; fptan; fstsw %%ax; testw $0x0400,%%ax; jnz 1f; "
            "fstp %%st(0); jmp 3f; "
            "1: fldt %2; fxch %%st(1); "
            "2: fprem1; fstsw %%ax; testw $0x0400,%%ax; jnz 2b; "
            "fstp %%st(1); fptan; fstp %%st(0); "
            "3: fstpt %0"
            : "=m"(result) : "m"(value), "m"(divisor)
            : "ax", "cc", "st", "st(1)", "memory");
    } else {
        asm volatile("fldt %1; fld1; fpatan; fstpt %0"
                     : "=m"(result) : "m"(value) : "st", "st(1)", "memory");
    }
    if (!runtime.crt_handler_bypass)
        return screen_math_exit(result, argument, saved, op, runtime);
    if (saved!=0x027fU) tn_set_cw(saved);
    return result;
}

static X tn_tan_fast(double argument, const ScreenNumericRuntime& runtime) {
    __m128d x0 = _mm_set_sd(argument);
    __m128d x1{}, x2{}, x3{}, x4{}, x5{}, x6{}, x7{};
    const auto bits = std::bit_cast<std::uint64_t>(argument);
    // SUB/CMP are 16-bit, with unsigned JA followed by signed JG using
    // flags from CMP AX,08a8. In particular infinity enters the cold path.
    const std::uint16_t ax = std::uint16_t(((bits >> 48) & 0x7fffU) - 0x3820U);
    if (ax > 0x08a8U) {
        if (std::int16_t(ax) > std::int16_t(0x08a8U))
            return tn_fallback(tn_cold_argument(argument), argument, true, runtime);
        if ((ax >> 4) == 0x0c7eU) {
            x3 = _mm_move_sd(x3, x0);
            x3 = tn_step(_mm_mul_sd(x3, tn_low(tn_tan_fixed+16))); // discarded, status required
        }
        x3 = _mm_move_sd(x3, tn_low(tn_tan_fixed+15));
        x3 = tn_step(_mm_mul_sd(x3, x0));
        x3 = tn_step(_mm_add_sd(x3, x0));
        x3 = tn_step(_mm_mul_sd(x3, tn_low(tn_tan_fixed+16)));
        return X(_mm_cvtsd_f64(x3));
    }
    const std::uint64_t* table = nullptr;
    int index = 0;
    x0 = _mm_unpacklo_pd(x0, x0); // 101656c5
    x1 = tn_pair(tn_tan_fixed + 0); // 101656c9
    x1 = tn_step(_mm_mul_pd(x1, x0)); // 101656d1
    index = _mm_cvtsd_si32(x1); // 101656d5
    x2 = tn_pair(tn_tan_fixed + 2); // 101656d9
    x1 = tn_step(_mm_add_pd(x1, x2)); // 101656e1
    x3 = tn_pair(tn_tan_fixed + 4); // 101656e5
    x1 = tn_step(_mm_sub_pd(x1, x2)); // 101656ed
    x5 = _mm_move_sd(x5, tn_low(tn_tan_fixed + 10)); // 101656f1
    index = int((std::uint32_t(index) + 0x72900U) & 31U); // 101656f9
    x4 = tn_pair(tn_tan_fixed + 6); // 101656ff
    x3 = tn_step(_mm_mul_pd(x3, x1)); // 10165707
    x5 = tn_step(_mm_mul_sd(x5, x1)); // 1016570e
    x4 = tn_step(_mm_mul_pd(x4, x1)); // 10165714
    x0 = tn_step(_mm_sub_pd(x0, x3)); // 1016571a
    x1 = tn_step(_mm_mul_pd(x1, tn_pair(tn_tan_fixed + 8))); // 1016571e
    x5 = tn_step(_mm_add_sd(x5, x0)); // 1016572d
    x2 = x0; // 10165731
    x0 = tn_step(_mm_sub_pd(x0, x4)); // 10165735
    x6 = _mm_move_sd(x6, tn_low(tn_tan_fixed + 11)); // 10165739
    x5 = tn_step(_mm_and_pd(x5, tn_pair(tn_tan_fixed + 12))); // 1016574a
    x3 = x0; // 10165752
    table = tn_tan_table + index * 22; // 10165756
    x2 = tn_step(_mm_sub_pd(x2, x0)); // 10165758
    x0 = _mm_unpackhi_pd(x0, x0); // 1016575c
    x6 = tn_step(_mm_div_sd(x6, x5)); // 10165760
    x2 = tn_step(_mm_sub_pd(x2, x4)); // 10165764
    x7 = tn_pair(table + 2); // 10165768
    x3 = tn_step(_mm_sub_sd(x3, x5)); // 1016576d
    x7 = tn_step(_mm_mul_pd(x7, x0)); // 10165771
    x2 = tn_step(_mm_sub_pd(x2, x1)); // 10165775
    x1 = tn_pair(table + 6); // 10165779
    x1 = tn_step(_mm_mul_pd(x1, x0)); // 1016577e
    x4 = tn_pair(table + 12); // 10165782
    x4 = tn_step(_mm_mul_pd(x4, x0)); // 10165787
    x2 = tn_step(_mm_add_sd(x2, x3)); // 1016578b
    x3 = x0; // 1016578f
    x0 = tn_step(_mm_mul_pd(x0, x0)); // 10165793
    x7 = tn_step(_mm_add_pd(x7, tn_pair(table))); // 10165797
    x1 = tn_step(_mm_add_pd(x1, tn_pair(table + 4))); // 1016579b
    x1 = tn_step(_mm_mul_pd(x1, x0)); // 101657a0
    x4 = tn_step(_mm_add_pd(x4, tn_pair(table + 10))); // 101657a4
    x7 = tn_step(_mm_add_pd(x7, x1)); // 101657a9
    x1 = tn_pair(table + 14); // 101657ad
    x1 = tn_step(_mm_mul_pd(x1, x0)); // 101657b2
    x0 = tn_step(_mm_mul_pd(x0, x0)); // 101657b6
    x4 = tn_step(_mm_add_pd(x4, x1)); // 101657ba
    x1 = tn_pair(table + 8); // 101657be
    x1 = tn_step(_mm_mul_pd(x1, x0)); // 101657c3
    x7 = tn_step(_mm_add_pd(x7, x1)); // 101657c7
    x1 = x3; // 101657cb
    x3 = tn_step(_mm_mul_pd(x3, x0)); // 101657cf
    x0 = tn_step(_mm_mul_sd(x0, x0)); // 101657d3
    x1 = tn_step(_mm_mul_pd(x1, tn_pair(table + 18))); // 101657d7
    x4 = tn_step(_mm_mul_pd(x4, x3)); // 101657df
    x3 = _mm_move_sd(x3, x1); // 101657e3
    x7 = tn_step(_mm_add_pd(x7, x4)); // 101657e7
    x4 = _mm_move_sd(x4, x1); // 101657eb
    x0 = tn_step(_mm_mul_sd(x0, x7)); // 101657ef
    x7 = _mm_unpackhi_pd(x7, x7); // 101657f3
    x0 = tn_step(_mm_add_sd(x0, x7)); // 101657f7
    x1 = _mm_unpackhi_pd(x1, x1); // 101657fb
    x3 = tn_step(_mm_add_sd(x3, x1)); // 101657ff
    x4 = tn_step(_mm_sub_sd(x4, x3)); // 10165803
    x1 = tn_step(_mm_add_sd(x1, x4)); // 10165807
    x4 = _mm_move_sd(x4, x2); // 1016580b
    x7 = _mm_move_sd(x7, tn_low(table + 18)); // 1016580f
    x2 = _mm_unpackhi_pd(x2, x2); // 10165817
    x7 = tn_step(_mm_add_sd(x7, tn_low(table + 19))); // 1016581b
    x7 = tn_step(_mm_mul_sd(x7, x2)); // 10165823
    x7 = tn_step(_mm_add_sd(x7, tn_low(table + 17))); // 10165827
    x7 = tn_step(_mm_add_sd(x7, x1)); // 1016582f
    x0 = tn_step(_mm_add_sd(x0, x7)); // 10165833
    x7 = _mm_move_sd(x7, tn_low(tn_tan_fixed + 11)); // 10165837
    x4 = tn_step(_mm_mul_sd(x4, x6)); // 1016583f
    x2 = _mm_move_sd(x2, tn_low(table + 21)); // 10165843
    x2 = tn_step(_mm_and_pd(x2, x6)); // 1016584b
    x5 = tn_step(_mm_mul_sd(x5, x2)); // 1016584f
    x6 = tn_step(_mm_mul_sd(x6, tn_low(table + 20))); // 10165853
    x7 = tn_step(_mm_sub_sd(x7, x5)); // 1016585b
    x2 = tn_step(_mm_sub_sd(x2, tn_low(table + 16))); // 1016585f
    x7 = tn_step(_mm_sub_sd(x7, x4)); // 10165867
    x7 = tn_step(_mm_mul_sd(x7, x6)); // 1016586b
    x4 = _mm_move_sd(x4, x3); // 1016586f
    x3 = tn_step(_mm_sub_sd(x3, x2)); // 10165873
    x2 = tn_step(_mm_add_sd(x2, x3)); // 10165877
    x4 = tn_step(_mm_sub_sd(x4, x2)); // 1016587b
    x0 = tn_step(_mm_add_sd(x0, x4)); // 1016587f
    x0 = tn_step(_mm_sub_sd(x0, x7)); // 10165883
    x0 = tn_step(_mm_add_sd(x0, x3)); // 1016588a
    return X(_mm_cvtsd_f64(x0)); // MOVLPD spill64; FLD64
}

// Both coefficient lanes are evaluated independently and then added low+high.
// The long and short source polynomials use different raw coefficient tables.
static __m128d tn_atan_polynomial(__m128d x2, bool long_polynomial) {
    __m128d x1 = tn_step(_mm_mul_pd(x2,x2));
    __m128d x3 = tn_step(_mm_mul_pd(x1,x1));
    __m128d x5;
    if (long_polynomial) {
        x5 = tn_pair(tn_atan_fixed + 20); // 101636e8
        x5 = tn_step(_mm_mul_pd(x5, x3)); // 101636f0
        x5 = tn_step(_mm_add_pd(x5, tn_pair(tn_atan_fixed + 18))); // 101636f4
        x5 = tn_step(_mm_mul_pd(x5, x3)); // 101636fc
        x5 = tn_step(_mm_add_pd(x5, tn_pair(tn_atan_fixed + 16))); // 10163700
        x5 = tn_step(_mm_mul_pd(x5, x3)); // 10163708
        x5 = tn_step(_mm_add_pd(x5, tn_pair(tn_atan_fixed + 14))); // 1016370c
        x5 = tn_step(_mm_mul_pd(x5, x3)); // 10163714
        x5 = tn_step(_mm_add_pd(x5, tn_pair(tn_atan_fixed + 12))); // 10163718
        x5 = tn_step(_mm_mul_pd(x5, x3)); // 10163720
        x5 = tn_step(_mm_add_pd(x5, tn_pair(tn_atan_fixed + 10))); // 10163724
        x5 = tn_step(_mm_mul_pd(x5, x3)); // 1016372c
        x5 = tn_step(_mm_add_pd(x5, tn_pair(tn_atan_fixed + 8))); // 10163730
        x5 = tn_step(_mm_mul_pd(x5, x3)); // 10163738
        x5 = tn_step(_mm_add_pd(x5, tn_pair(tn_atan_fixed + 6))); // 1016373c
    } else {
        x5 = tn_pair(tn_atan_fixed + 28); // 1016367a
        x5 = tn_step(_mm_mul_pd(x5, x3)); // 10163682
        x5 = tn_step(_mm_add_pd(x5, tn_pair(tn_atan_fixed + 26))); // 10163686
        x5 = tn_step(_mm_mul_pd(x5, x3)); // 1016368e
        x5 = tn_step(_mm_add_pd(x5, tn_pair(tn_atan_fixed + 24))); // 10163692
        x5 = tn_step(_mm_mul_pd(x5, x3)); // 1016369a
        x5 = tn_step(_mm_add_pd(x5, tn_pair(tn_atan_fixed + 22))); // 1016369e
    }
    x5 = tn_step(_mm_mul_sd(x5,x1));
    x3 = _mm_shuffle_pd(x5,x5,1);
    x5 = tn_step(_mm_add_sd(x5,x3));
    return x5;
}
static X tn_atan_fast(double argument, const ScreenNumericRuntime& runtime) {
    __m128d x7 = _mm_set1_pd(argument); // 1016362e UNPCKLPD
    __m128d x2 = tn_step(_mm_and_pd(x7,tn_pair(tn_atan_fixed+2)));
    auto c = tn_compare(x2,tn_low(tn_atan_fixed+39)); // 101bd8a8
    if (c.unordered) return screen_atan_fast_nan(argument,runtime);
    if (!c.below) {
        __m128d x0 = tn_step(_mm_and_pd(_mm_move_sd(_mm_setzero_pd(),x2),
                                      tn_low(tn_atan_fixed)));
        // Actual 101638b7 UCOMISD; here the operand is exponent-only.
        unsigned char unordered;
        const __m128d infinity = tn_low(tn_atan_fixed);
        asm volatile("ucomisd %2,%1; setp %0" : "=qm"(unordered)
                     : "x"(x0), "x"(infinity) : "cc", "memory");
        if (unordered) return screen_atan_fast_nan(argument,runtime);
        const unsigned sign = unsigned(std::bit_cast<std::uint64_t>(argument)>>63);
        // Original FLD tiny then FADD signed binary64 pi/2: retained X result,
        // not a binary64 SSE addition or an unconditional rounded pi/2.
        return xa(X(tn_scalar(tn_atan_fixed+41)),X(tn_scalar(tn_atan_fixed+4+sign)));
    }
    c = tn_compare(x2,tn_low(tn_atan_fixed+37)); // 101bd898: 1/32
    if (c.below) {
        c = tn_compare(x2,tn_low(tn_atan_fixed+38)); // 101bd8a0
        if (c.below) {
            c = tn_compare(x2,tn_low(tn_atan_fixed+31)); // +0.0
            if (c.equal) return X(argument);
            c = tn_compare(x2,tn_low(tn_atan_fixed+40)); // minimum normal64
            X tiny = xm(X(tn_scalar(tn_atan_fixed+41)),X(tn_scalar(tn_atan_fixed+41)));
            if (c.below) tiny = X(f64(tiny)); // underflow64 store/reload before FADD
            return xa(tiny,X(argument));
        }
        __m128d x5 = tn_atan_polynomial(x2,false);
        x5 = tn_step(_mm_mul_sd(x5,x7));
        x7 = tn_step(_mm_sub_sd(x7,x5));
        return X(_mm_cvtsd_f64(x7));
    }
    c = tn_compare(x2,tn_low(tn_atan_fixed+36)); // 101bd890: 3/8
    if (c.below) {
        __m128d x5 = tn_atan_polynomial(x2,true);
        x5 = tn_step(_mm_mul_sd(x5,x7));
        x7 = tn_step(_mm_sub_sd(x7,x5));
        return X(_mm_cvtsd_f64(x7));
    }
    __m128d x6 = tn_step(_mm_xor_pd(_mm_move_sd(_mm_setzero_pd(),x7),x2));
    __m128d x0, x3, x5;
    std::uint32_t table_offset;
    c = tn_compare(x2,tn_low(tn_atan_fixed+35)); // 101bd888: 8
    if (c.below) {
        x0 = tn_low(tn_atan_fixed+34);
        x5 = tn_low(tn_atan_fixed+30); // PSUBD integer constant 00040201
        x3 = _mm_move_sd(_mm_setzero_pd(),x2);
        x3 = tn_step(_mm_add_sd(x3,x0));
        __m128i shifted = _mm_srli_epi64(_mm_castpd_si128(x3),44);
        shifted = _mm_sub_epi32(shifted,_mm_castpd_si128(x5));
        table_offset = std::uint32_t(_mm_cvtsi128_si32(shifted));
        table_offset += table_offset*2U; // LEA EAX,[EAX+EAX*2]
        x5 = tn_low(tn_atan_table+table_offset+2);
        x3 = _mm_move_sd(_mm_setzero_pd(),x2);
        x2 = tn_step(_mm_sub_sd(x2,x5));
        x3 = tn_step(_mm_mul_sd(x3,x5));
        x3 = tn_step(_mm_add_sd(x3,tn_low(tn_atan_fixed+33)));
        x2 = tn_step(_mm_div_sd(x2,x3));
        x2 = _mm_unpacklo_pd(x2,x2);
    } else {
        table_offset = 0x300;
        x0 = _mm_move_sd(_mm_setzero_pd(),x2);
        x2 = tn_low(tn_atan_fixed+32); // -1.0
        x2 = tn_step(_mm_div_sd(x2,x0));
        x2 = _mm_unpacklo_pd(x2,x2);
    }
    x0 = tn_low(tn_atan_table+table_offset);
    __m128d x4 = tn_low(tn_atan_table+table_offset+1);
    x5 = tn_atan_polynomial(x2,false);
    x5 = tn_step(_mm_mul_sd(x5,x2));
    x5 = tn_step(_mm_sub_sd(x5,x4));
    x5 = tn_step(_mm_sub_sd(x5,x2));
    x0 = tn_step(_mm_sub_sd(x0,x5));
    x0 = tn_step(_mm_or_pd(x0,x6));
    return X(_mm_cvtsd_f64(x0));
}
static X screen_tan(X value, const ScreenNumericRuntime& runtime) {
    const bool fast = tn_fast_gate(runtime);
    // Both branches spill64 under the incoming CW. Only the fast bridge pops
    // the source x87 argument; fallback retains the original extended value.
    const double argument = f64(value);
    return fast ? tn_tan_fast(argument,runtime) : tn_fallback(value,argument,true,runtime);
}
static X screen_atan(X value, const ScreenNumericRuntime& runtime) {
    const bool fast = tn_fast_gate(runtime);
    const double argument = f64(value);
    return fast ? tn_atan_fast(argument,runtime) : tn_fallback(value,argument,false,runtime);
}


GameValue screen_fixed(float value,const ScreenNumericRuntime& numeric) noexcept {
    return stored_double_to_signed(xm(X(value),X(1024.0)),numeric.conversion_sse2);
}

void prepare_view(ScreenCache& cache,const ScreenView& view,std::uintptr_t identity) noexcept {
    cache.current_view_identity=identity;
    auto& c=cache.view;
    c.angles[0]=q10(view.angles[0]);
    c.angles[1]=q10(view.angles[1]);
    c.angles[2]=q10(view.angles[2]);
    c.position[0]=q10(view.position[0]);
    c.position[1]=q10(view.position[1]);
    c.position[2]=q10(view.position[2]);
    const float ox=q10(view.offset_x);
    c.center_fraction_x=f32(xa(X(ox),X(0.5)));
    const float oy=q10(view.offset_y);
    c.center_fraction_y=f32(xa(X(0.5),X(oy)));
    c.arc=q10(view.arc);
    c.aspect=q10(view.aspect);
    const float near=q10(view.clip_near);
    c.clip_near=(xcompare(X(1),X(near))&0x4100)!=0 ? near : 1.0f;
    const float minimum_far=f32(xa(X(1),X(c.clip_near)));
    const float far=q10(view.clip_far);
    c.clip_far=xcompare(X(far),X(minimum_far))==0x0100 ? minimum_far : far;
}

void prepare_basis(ScreenCache& cache,const ScreenNumericRuntime& numeric) noexcept {
    FloatVector sine{},cosine{};
    for (std::size_t i=0;i<3;++i) {
        if (xcompare(X(0),X(cache.view.angles[i]))==0x4000) {
            sine[i]=f32(X(0));
            cosine[i]=f32(X(1));
        } else {
            // 1018e218 is a widened binary32 constant, not pi/180.
            const float radians=f32(xm(X(cache.view.angles[i]),X(0x1.1df46ap-6)));
            sine[i]=f32(screen_sin(X(radians),numeric));
            cosine[i]=f32(screen_cos(X(radians),numeric));
        }
    }
    const X sp=sine[0],st=sine[1],sr=sine[2];
    const X cp=cosine[0],ct=cosine[1],cr=cosine[2];
    auto& m=cache.basis;
    m[0]=f32(xm(ct,cp));
    m[1]=f32(xm(ct,sp));
    m[2]=f32(st);
    X a=xm(xn(sr),st); a=xm(a,cp);
    X b=xm(cr,sp); m[3]=f32(xs(a,b));
    a=xm(cr,cp); b=xm(sr,st); b=xm(b,sp); m[4]=f32(xs(a,b));
    m[5]=f32(xm(sr,ct));
    a=xm(sr,sp); b=xm(cr,st); b=xm(b,cp); m[6]=f32(xs(a,b));
    a=xm(xn(cr),st); a=xm(a,sp); b=xm(sr,cp); m[7]=f32(xs(a,b));
    m[8]=f32(xm(cr,ct));
}

void prepare_viewport(ScreenCache& cache,const ScreenView& view,const ScreenRenderInputs& render) noexcept {
    auto& v=cache.viewport;
    if (view.size_x!=0) {
        v.left=view.pos_x>>10;
        v.right=fixed_add(view.size_x>>10,v.left);
        if (render.extent_x!=0 && v.right>render.extent_x) v.right=render.extent_x;
    } else {
        v.left=0;
        v.right=render.extent_x!=0 ? render.extent_x : render.video_width;
    }
    if (view.size_y!=0) {
        v.top=view.pos_y>>10;
        v.bottom=fixed_add(view.size_y>>10,v.top);
        if (render.extent_y!=0 && v.bottom>render.extent_y) v.bottom=render.extent_y;
    } else {
        v.top=0;
        v.bottom=render.extent_y!=0 ? render.extent_y : render.video_height;
    }
}

double sign_copy(double magnitude,double sign) noexcept {
    auto bits=std::bit_cast<std::uint64_t>(magnitude)&0x7fffffffffffffffull;
    bits|=std::bit_cast<std::uint64_t>(sign)&0x8000000000000000ull;
    return std::bit_cast<double>(bits);
}

void prepare_projection(ScreenCache& cache,const ScreenView& view,
                        const ScreenRenderInputs& render,const ScreenNumericRuntime& numeric) noexcept {
    auto& p=cache.projection;
    const auto& c=cache.view;
    const auto& v=cache.viewport;
    const auto wi=fixed_subtract(v.right,v.left),hi=fixed_subtract(v.bottom,v.top);
    p.left=f32(xi(v.left)); p.top=f32(xi(v.top));
    p.right=f32(xi(v.right)); p.bottom=f32(xi(v.bottom));
    float a=f32(xabs(X(c.aspect)));
    if (render.video_aspect_correction!=0) {
        X correction;
        if (render.video_threshold<8192) {
            const X numerator=xm(xi(render.video_height),X(320));
            const X denominator=xm(xi(render.video_width),X(240));
            correction=xd(numerator,denominator);
        } else {
            const float override=q10(render.video_aspect_override);
            const X ratio=xd(xi(render.video_height),xi(render.video_width));
            correction=xm(X(override),ratio);
        }
        a=f32(xm(correction,X(a)));
    }
    const float w=f32(xi(wi)),h=f32(xi(hi));
    p.derived_aspect=f32(xd(xm(X(w),X(a)),X(h)));
    float q=f32(xabs(X(c.arc)));
    if (xcompare(X(q),X(1))==0x0100) q=f32(X(1));
    else if (xcompare(X(175),X(q))==0x0100) q=f32(X(175));
    const X radians=xm(X(q),X(0x1.1df46a2529d39p-7));
    const X tangent=screen_tan(radians,numeric);
    p.horizontal_span=f32(xa(tangent,tangent));
    p.vertical_span=f32(xd(X(p.horizontal_span),X(p.derived_aspect)));
    if ((view.flags&0x80u)!=0 && render.ortho_bypass!=1 && (render.projection_flags&4u)!=0) {
        auto& e=p.ortho_extents;
        if (view.ortho_bounds[0]==0 && view.ortho_bounds[1]==0) {
            e[0]=f32(xm(xm(xi(wi),X(-0.5)),X(p.horizontal_span)));
            e[1]=f32(xm(xm(xi(wi),X(0.5)),X(p.horizontal_span)));
            e[2]=f32(xm(xm(xi(hi),X(-0.5)),X(p.horizontal_span)));
            e[3]=f32(xm(X(p.horizontal_span),xm(xi(hi),X(0.5))));
        } else {
            e[0]=q10(view.ortho_bounds[0]); e[1]=q10(view.ortho_bounds[1]);
            e[2]=q10(view.ortho_bounds[2]); e[3]=q10(view.ortho_bounds[3]);
            p.horizontal_span=f32(xd(xs(X(e[1]),X(e[0])),X(w)));
            p.vertical_span=f32(xd(xs(X(e[3]),X(e[2])),X(h)));
        }
    }
    const double aspect_sign=f64(X(c.aspect));
    const X vertical_angle=screen_atan(xm(X(0.5),X(p.vertical_span)),numeric);
    const double magnitude=f64(xa(vertical_angle,vertical_angle));
    p.signed_vertical_arc=f32(X(sign_copy(magnitude,aspect_sign)));
    const double product_sign=f64(xm(X(c.arc),X(c.aspect)));
    const double aspect_magnitude=f64(X(p.derived_aspect));
    p.signed_aspect=f32(X(sign_copy(aspect_magnitude,product_sign)));
    p.degrees_per_pixel_x=f32(xd(X(q),X(w)));
    p.degrees_per_pixel_y=f32(xd(X(p.degrees_per_pixel_x),X(a)));
    p.denominator_x=f32(xd(xa(xi(wi),X(1)),X(p.horizontal_span)));
    p.denominator_y=f32(xm(X(p.denominator_x),X(a)));
    p.center_x=f32(xs(xa(xm(X(w),X(c.center_fraction_x)),xi(v.left)),X(0.5)));
    p.center_y=f32(xs(xa(xm(X(h),X(c.center_fraction_y)),xi(v.top)),X(0.5)));
    if (xcompare(X(0),X(c.arc))==0x0000) {
        p.degrees_per_pixel_x=f32(xn(X(p.degrees_per_pixel_x)));
        p.denominator_x=f32(xn(X(p.denominator_x)));
    }
    if (xcompare(X(0),X(c.aspect))==0x0000) {
        p.degrees_per_pixel_y=f32(xn(X(p.degrees_per_pixel_y)));
        p.denominator_y=f32(xn(X(p.denominator_y)));
    }
}

void apply_screen_basis(FloatVector& source,FloatVector& destination,const FloatBasis& m) noexcept {
    source[0]=f32(xn(X(source[0])));
    const X a0=xm(X(source[0]),X(m[3])),a1=xm(X(source[0]),X(m[4])),a2=xm(X(source[0]),X(m[5]));
    const X b0=xm(X(source[1]),X(m[6])),b1=xm(X(source[1]),X(m[7])),b2=xm(X(source[1]),X(m[8]));
    const X s0=xa(a0,b0),s1=xa(a1,b1),s2=xa(a2,b2);
    const X c0=xm(X(source[2]),X(m[0])),c1=xm(X(source[2]),X(m[1])),c2=xm(X(source[2]),X(m[2]));
    const X r0=xa(s0,c0),r1=xa(s1,c1),r2=xa(s2,c2);
    destination[2]=f32(r2); destination[1]=f32(r1); destination[0]=f32(r0);
    source[0]=f32(xn(X(source[0])));
}
} // namespace

long double screen_crt_sin(long double value, const ScreenNumericRuntime& runtime) {
    return screen_sin(value, runtime);
}
long double screen_crt_cos(long double value, const ScreenNumericRuntime& runtime) {
    return screen_cos(value, runtime);
}
long double screen_crt_tan(long double value, const ScreenNumericRuntime& runtime) {
    return screen_tan(value, runtime);
}
// Render-path entries (10061b80, 1004ae00, 10061aa0, 1005f720) without the 100621b0 identity cache.
void screen_prepare_view(ScreenCache& cache, const ScreenView& view, std::uintptr_t identity) noexcept {
    prepare_view(cache, view, identity);
}
void screen_prepare_basis(ScreenCache& cache, const ScreenNumericRuntime& numeric) noexcept {
    prepare_basis(cache, numeric);
}
void screen_prepare_viewport(ScreenCache& cache, const ScreenView& view, const ScreenRenderInputs& render) noexcept {
    prepare_viewport(cache, view, render);
}
void screen_prepare_projection(ScreenCache& cache, const ScreenView& view, const ScreenRenderInputs& render,
                               const ScreenNumericRuntime& numeric) noexcept {
    prepare_projection(cache, view, render, numeric);
}

ScreenPrepareResult prepare_screen(ScreenCache& cache,ScreenViewInput view,
                                   const ScreenRenderInputs& render,const ScreenNumericRuntime& numeric) noexcept {
    if (view.identity==0) return ScreenPrepareResult::invalid_view;
    if (cache.cached_view_identity==view.identity) return ScreenPrepareResult::unchanged;
    if (view.fields==nullptr) return ScreenPrepareResult::invalid_view;
    prepare_view(cache,*view.fields,view.identity);
    prepare_basis(cache,numeric);
    prepare_viewport(cache,*view.fields,render);
    prepare_projection(cache,*view.fields,render,numeric);
    cache.cached_view_identity=view.identity;
    return ScreenPrepareResult::refreshed;
}

ScreenPrepareResult unproject_screen(FixedVector& vector,ScreenCache& cache,ScreenViewInput view,
                                     std::int32_t relative,const ScreenRenderInputs& render,
                                     const ScreenNumericRuntime& numeric) noexcept {
    const auto prepared=prepare_screen(cache,view,render,numeric);
    if (prepared==ScreenPrepareResult::invalid_view) return prepared;
    const float stored_z=q10(vector[2]);
    const float depth=f32(xa(X(stored_z),X(1)));
    const float stored_x=q10(vector[0]);
    const X horizontal_product=xm(xs(X(stored_x),X(cache.projection.center_x)),X(depth));
    const float horizontal=f32(xd(horizontal_product,X(cache.projection.denominator_x)));
    const float stored_y=q10(vector[1]);
    const X vertical_product=xm(xs(X(stored_y),X(cache.projection.center_y)),X(depth));
    const X vertical_denominator=xn(X(cache.projection.denominator_y));
    const float vertical=f32(xd(vertical_product,vertical_denominator));
    FloatVector local{horizontal,vertical,depth},output{};
    if (relative!=0) {
        output[0]=f32(X(depth)); output[1]=f32(xn(X(horizontal))); output[2]=f32(X(vertical));
    } else {
        apply_screen_basis(local,output,cache.basis);
        if (prepared==ScreenPrepareResult::refreshed) apply_screen_basis(local,output,cache.basis);
        output[0]=f32(xa(X(cache.view.position[0]),X(output[0])));
        output[1]=f32(xa(X(cache.view.position[1]),X(output[1])));
        output[2]=f32(xa(X(cache.view.position[2]),X(output[2])));
    }
    vector[0]=screen_fixed(output[0],numeric);
    vector[1]=screen_fixed(output[1],numeric);
    vector[2]=screen_fixed(output[2],numeric);
    return prepared;
}
} // namespace supercan
