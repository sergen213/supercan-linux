#include "game/actor_transform.hpp"

#include <cerrno>
#include <limits>
#include <stdexcept>

namespace supercan {
namespace {
static_assert(std::numeric_limits<long double>::digits == 64 &&
              std::numeric_limits<long double>::max_exponent == 16384,
              "Actor instruction recipes require native x87 binary80 arithmetic");
static_assert(std::numeric_limits<float>::is_iec559 &&
              std::numeric_limits<float>::digits == 24 && sizeof(float) == 4);
} // namespace

// 10155040/1015505d and retained classifier/control/exit leaves. The public
// binary80 argument/result transport is native, not the original ST0 ABI.
long double actor_producer_sqrt(long double input, std::uint32_t live_runtime_mode) {
    static_assert(sizeof(double) == 8 && std::numeric_limits<double>::digits == 53);
    constexpr double double_one = 1.0;
    constexpr unsigned char negative_nan[10] =
        {0, 0, 0, 0, 0, 0, 0, 0xc0, 0xff, 0xff};
    struct { std::uint32_t low, high; } classified;
    std::uint16_t saved_control, installed_control;
    double error_spill;
    long double result;
    std::uint32_t error;
    asm volatile(
        "fldt %[input]\n\t"
        "fstl 0(%[bits])\n\t"
        "movl 4(%[bits]), %%eax\n\t"
        "andl $0x7ff00000, %%eax\n\t"
        "cmpl $0x7ff00000, %%eax\n\t"
        "fstcw %[saved]\n\t"
        "movl 4(%[bits]), %%eax\n\t"
        "jz 1f\n\t"
        "cmpw $0x027f, %[saved]\n\t"
        "jz 2f\n\t"
        "movzwl %[saved], %%edx\n\t"
        "andl $0x0300, %%edx\n\t"
        "orl $0x007f, %%edx\n\t"
        "movw %%dx, %[installed]\n\t"
        "fldcw %[installed]\n\t"
        "2:\n\t"
        "testl $0x80000000, %%eax\n\t"
        "jnz 3f\n\t"
        "fsqrt\n\t"
        "jmp 5f\n\t"
        "3:\n\t"
        "testl $0x7ff00000, %%eax\n\t"
        "jnz 4f\n\t"
        "testl $0x000fffff, %%eax\n\t"
        "jnz 4f\n\t"
        "cmpl $0, 0(%[bits])\n\t"
        "jnz 4f\n\t"
        "jmp 5f\n\t"
        "1:\n\t"
        "testl $0x000fffff, %%eax\n\t"
        "jnz 8f\n\t"
        "cmpl $0, 0(%[bits])\n\t"
        "jnz 8f\n\t"
        "andl $0x80000000, %%eax\n\t"
        "jz 5f\n\t"
        "4:\n\t"
        "fstp %%st(0)\n\t"
        "fldt %[nan]\n\t"
        "movl $1, %%eax\n\t"
        "jmp 6f\n\t"
        "8:\n\t"
        "testl $0x00080000, %%eax\n\t"
        "jz 9f\n\t"
        "movl $7, %%eax\n\t"
        "jmp 6f\n\t"
        "9:\n\t"
        "faddl %[double_one]\n\t"
        "movl $1, %%eax\n\t"
        "jmp 6f\n\t"
        "5:\n\t"
        "cmpl $0, %[mode]\n\t"
        "jnz 7f\n\t"
        "cmpw $0x027f, %[saved]\n\t"
        "jz 7f\n\t"
        "testw $0x20, %[saved]\n\t"
        "jz 7f\n\t"
        "fstsw %%ax\n\t"
        "testw $0x20, %%ax\n\t"
        "jz 7f\n\t"
        "movl $8, %%eax\n\t"
        "6:\n\t"
        "cmpl $0, %[mode]\n\t"
        "jnz 7f\n\t"
        // Actual 10162eb7 consumes ST0 to B64 before its unavailable service.
        // Native failure restores ambient CW, rather than inventing mutable
        // MSVC exception-record/result/control outputs.
        "fstpl %[error_spill]\n\t"
        "cmpw $0x027f, %[saved]\n\t"
        "jz 10f\n\t"
        "fldcw %[saved]\n\t"
        "jmp 10f\n\t"
        "7:\n\t"
        "xorl %%eax, %%eax\n\t"
        "cmpw $0x027f, %[saved]\n\t"
        "jz 11f\n\t"
        "fldcw %[saved]\n\t"
        "11:\n\t"
        "fstpt %[result]\n\t"
        "10:"
        : "=&a"(error), [saved] "=m"(saved_control),
          [installed] "=m"(installed_control), [error_spill] "=m"(error_spill),
          [result] "=m"(result)
        : [input] "m"(input), [bits] "r"(&classified),
          [mode] "r"(live_runtime_mode), [nan] "m"(negative_nan),
          [double_one] "m"(double_one)
        : "dx", "cc", "memory", "st");
    if (error == 1 || error == 7) {
        errno = EDOM;
        throw std::domain_error("Actor sqrt requires original MSVC CRT domain/NaN exception service");
    }
    if (error == 8)
        throw std::runtime_error("Actor sqrt requires original MSVC CRT precision exception service");
    return result;
}

// 100868a0..10086943: reciprocal B32 spill, then live X/Y/Z publication.
void actor_project_point(float* out3, const float* matrix16, const float* point3) noexcept {
    float reciprocal;
    asm volatile(
        "flds 48(%[m])\n\t"
        "fmuls 0(%[p])\n\t"
        "flds 52(%[m])\n\t"
        "fmuls 4(%[p])\n\t"
        "faddp\n\t"
        "flds 56(%[m])\n\t"
        "fmuls 8(%[p])\n\t"
        "faddp\n\t"
        "fadds 60(%[m])\n\t"
        "fld1\n\t"
        ".byte 0xde, 0xf1\n\t" // Original FDIVRP ST1,ST0: 1 / denominator.
        "fstps %[r]\n\t"
        "flds 4(%[m])\n\t"
        "flds %[r]\n\t"
        "fld %%st(0)\n\t"
        "fmulp %%st, %%st(2)\n\t"
        "flds 4(%[p])\n\t"
        "fmulp %%st, %%st(2)\n\t"
        "flds 0(%[m])\n\t"
        "fmul %%st(1), %%st\n\t"
        "fmuls 0(%[p])\n\t"
        "faddp %%st, %%st(2)\n\t"
        "flds 8(%[m])\n\t"
        "fmul %%st(1), %%st\n\t"
        "fmuls 8(%[p])\n\t"
        "faddp %%st, %%st(2)\n\t"
        "flds 12(%[m])\n\t"
        "fmul %%st(1), %%st\n\t"
        "faddp %%st, %%st(2)\n\t"
        "fxch %%st(1)\n\t"
        "fstps 0(%[out])\n\t"
        "flds 16(%[m])\n\t"
        "fmul %%st(1), %%st\n\t"
        "fmuls 0(%[p])\n\t"
        "flds 20(%[m])\n\t"
        "fmul %%st(2), %%st\n\t"
        "fmuls 4(%[p])\n\t"
        "faddp\n\t"
        "flds 24(%[m])\n\t"
        "fmul %%st(2), %%st\n\t"
        "fmuls 8(%[p])\n\t"
        "faddp\n\t"
        "flds 28(%[m])\n\t"
        "fmul %%st(2), %%st\n\t"
        "faddp\n\t"
        "fstps 4(%[out])\n\t"
        "flds 32(%[m])\n\t"
        "fmul %%st(1), %%st\n\t"
        "fmuls 0(%[p])\n\t"
        "flds 36(%[m])\n\t"
        "fmul %%st(2), %%st\n\t"
        "fmuls 4(%[p])\n\t"
        "faddp\n\t"
        "flds 40(%[m])\n\t"
        "fmul %%st(2), %%st\n\t"
        "fmuls 8(%[p])\n\t"
        "faddp\n\t"
        "flds 44(%[m])\n\t"
        "fmulp %%st, %%st(2)\n\t"
        "faddp\n\t"
        "fstps 8(%[out])"
        : [r] "=m"(reciprocal)
        : [out] "r"(out3), [m] "r"(matrix16), [p] "r"(point3)
        : "memory", "st", "st(1)", "st(2)");
}

// 10085ec0..10085f4e: construct translation before either projection call.
void actor_refresh_point(float* out3, const float* localcenter3,
                         const float* actorposition3, const float* rotation16) noexcept {
    struct {
        float point[3];
        float translation[16];
        unsigned char tag;
    } workspace;
    asm volatile(
        "fld1\n\t"
        "fsts 12(%[w])\n\t"
        "fldz\n\t"
        "fsts 16(%[w])\n\t"
        "fsts 20(%[w])\n\t"
        "movb $0, 76(%[w])\n\t"
        "flds 0(%[p])\n\t"
        "fstps 24(%[w])\n\t"
        "fsts 28(%[w])\n\t"
        "fsts 36(%[w])\n\t"
        "fxch %%st(1)\n\t"
        "fsts 32(%[w])\n\t"
        "flds 4(%[p])\n\t"
        "fstps 40(%[w])\n\t"
        "fxch %%st(1)\n\t"
        "fsts 44(%[w])\n\t"
        "fsts 48(%[w])\n\t"
        "fxch %%st(1)\n\t"
        "fsts 52(%[w])\n\t"
        "flds 8(%[p])\n\t"
        "fstps 56(%[w])\n\t"
        "fxch %%st(1)\n\t"
        "fsts 60(%[w])\n\t"
        "fsts 64(%[w])\n\t"
        "fstps 68(%[w])\n\t"
        "fstps 72(%[w])"
        :
        : [w] "r"(&workspace), [p] "r"(actorposition3)
        : "memory", "st", "st(1)", "st(2)");
    actor_project_point(workspace.point, rotation16, localcenter3);
    actor_project_point(out3, workspace.translation, workspace.point);
}

} // namespace supercan
