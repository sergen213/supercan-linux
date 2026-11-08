#include "game/actor.hpp"

#include <stdexcept>

#if !defined(__linux__) || !(defined(__x86_64__) || defined(__i386__)) || !defined(__GNUC__)
#error "Native actor float fill requires Linux GNU-compatible x87 inline assembly"
#endif

namespace supercan {

void model_skill_copy(std::span<const std::uint32_t, 100> source,
                      std::span<std::uint32_t, 100> destination) noexcept {
    // 0032822c..0032a454; confirmed compiled initializer rows 10172..10218.
    // Keep each source read after the preceding store: these views may overlap.
    destination[48] = source[48];
    destination[49] = source[49];
    destination[52] = source[52];
    destination[51] = source[51];
    destination[50] = source[50];
    destination[58] = source[58];
    destination[57] = source[57];
    destination[56] = source[56];
    destination[55] = source[55];
    destination[54] = source[54];
    destination[53] = source[53];
    destination[61] = source[61];
    destination[60] = source[60];
    destination[59] = source[59];
    destination[62] = source[62];
    destination[63] = source[63];
    destination[64] = source[64];
    destination[67] = source[67];
    destination[66] = source[66];
    destination[65] = source[65];
    destination[68] = source[68];
    destination[69] = source[69];
    destination[70] = source[70];
    destination[71] = source[71];
    destination[72] = source[72];
    destination[73] = source[73];
    destination[74] = source[74];
    destination[75] = source[75];
    destination[76] = source[76];
    destination[77] = source[77];
    destination[78] = source[78];
    destination[79] = source[79];
    destination[80] = source[80];
    destination[81] = source[81];
    destination[82] = source[82];
    destination[83] = source[83];
    destination[84] = source[84];
    destination[85] = source[85];
    destination[86] = source[86];
    destination[87] = source[87];
    destination[88] = source[88];
    destination[89] = source[89];
    destination[90] = source[90];
    destination[91] = source[91];
    destination[92] = source[92];
    destination[93] = source[93];
}

std::uint32_t* actor_float_fill(std::span<std::uint32_t> destination,
                               std::span<const std::uint32_t> source) {
    if (destination.empty()) return destination.data();
    if (source.empty())
        throw std::invalid_argument("Actor float fill requires a nonempty borrowed source");
    // 10092ec6/10092ecb and 10092c20/10092c27: never snapshot or raw-copy source[0].
    for (auto& word : destination)
        asm volatile("flds %1; fstps %0"
                     : "=m"(word) : "m"(source[0]) : "st", "memory");
    return destination.data() + destination.size();
}

void sprite_resource_bounds(std::span<std::uint32_t, 31> resource,
                            std::span<const std::uint32_t, 5> descriptor) noexcept {
    std::uint32_t count_scratch, value_scratch, dimension;
    // 1006de58..1006debe: retain the Float32 count on ST0 across the first pair.
    // One asm keeps every descriptor reload after earlier stores, even under aliasing.
    // GNU AT&T fdivrp below encodes DE FA (Intel FDIVP ST2,ST0); peak depth is three.
    asm volatile(
        "fildl %[count]\n\t"
        "movl 12(%[descriptor]), %[dimension]\n\t"
        "sarl $1, %[dimension]\n\t"
        "fstps %[count_scratch]\n\t"
        "movl %[dimension], %[value_scratch]\n\t"
        "fildl %[value_scratch]\n\t"
        "fchs\n\t"
        "flds %[count_scratch]\n\t"
        "fld %%st(0)\n\t"
        "fdivrp %%st, %%st(2)\n\t"
        "fxch %%st(1)\n\t"
        "fstps %[value_scratch]\n\t"
        "flds %[value_scratch]\n\t"
        "fsts %[negative_width_first]\n\t"
        "fstps %[negative_width_second]\n\t"
        "movl 12(%[descriptor]), %[dimension]\n\t"
        "sarl $1, %[dimension]\n\t"
        "movl %[dimension], %[value_scratch]\n\t"
        "fidivrl %[value_scratch]\n\t"
        "fstps %[value_scratch]\n\t"
        "flds %[value_scratch]\n\t"
        "fsts %[positive_width_first]\n\t"
        "fstps %[positive_width_second]\n\t"
        "movl 16(%[descriptor]), %[dimension]\n\t"
        "sarl $1, %[dimension]\n\t"
        "movl %[dimension], %[value_scratch]\n\t"
        "fildl %[value_scratch]\n\t"
        "fchs\n\t"
        "fstps %[negative_height]\n\t"
        "movl 16(%[descriptor]), %[dimension]\n\t"
        "sarl $1, %[dimension]\n\t"
        "movl %[dimension], %[value_scratch]\n\t"
        "fildl %[value_scratch]\n\t"
        "fstps %[positive_height]"
        : [count_scratch] "=&m"(count_scratch),
          [value_scratch] "=&m"(value_scratch),
          [dimension] "=&r"(dimension),
          [negative_width_first] "=m"(resource[24]),
          [negative_width_second] "=m"(resource[23]),
          [positive_width_first] "=m"(resource[27]),
          [positive_width_second] "=m"(resource[26]),
          [negative_height] "=m"(resource[25]),
          [positive_height] "=m"(resource[28])
        : [count] "m"(resource[19]), [descriptor] "r"(descriptor.data())
        : "st", "st(1)", "st(2)", "cc", "memory");
}

} // namespace supercan
