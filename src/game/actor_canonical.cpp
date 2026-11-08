#include "game/actor_canonical.hpp"
#include "game/actor_level_spatial.hpp"
#include "game/skeleton.hpp"
#include "game/actor_transform.hpp"

#include <bit>
#include <limits>
#include <stdexcept>
#include <string>

namespace supercan {
namespace {
using u32 = std::uint32_t;
using i32 = std::int32_t;
using u16 = std::uint16_t;
using u8 = std::uint8_t;

[[noreturn]] void fault(const std::string& what) {
    throw std::runtime_error("Canonical MDL route: " + what);
}
std::byte* at(u32 address) {
    if (address < 0x10000u) fault("native translation of a source null-region dereference");
    return actor_word_pointer(address);
}
u32 word_of(const void* pointer) {
    const auto value = reinterpret_cast<std::uintptr_t>(pointer);
    if (value > UINT32_MAX) fault("storage is not 32-bit addressable");
    return static_cast<u32>(value);
}
template<class T> T get(u32 address) {
    T value;
    std::memcpy(&value, at(address), sizeof value);
    return value;
}
template<class T> void put(u32 address, T value) { std::memcpy(at(address), &value, sizeof value); }
u32 w(u32 address) { return get<u32>(address); }
i32 s(u32 address) { return get<i32>(address); }
i32 h(u32 address) { return get<std::int16_t>(address); }
u32 saturate(std::uint64_t product) { return product > UINT32_MAX ? UINT32_MAX : static_cast<u32>(product); }
// FLD32/FSTP32 transport (quiets SNaN, raises status under the live CW).
void fmove(void* destination, const void* source) {
    asm volatile("flds (%1)\n\tfstps (%0)" : : "r"(destination), "r"(source) : "st", "memory");
}
void fmove(u32 destination, u32 source) { fmove(at(destination), at(source)); }
void fzero(void* destination) {
    asm volatile("fldz\n\tfstps (%0)" : : "r"(destination) : "st", "memory");
}
// destination = FSTP32(FLD first; FADD second).
void fsum(void* destination, const void* first, const void* second) {
    asm volatile("flds (%1); fadds (%2); fstps (%0)"
                 : : "r"(destination), "r"(first), "r"(second) : "st", "memory");
}
// destination = FSTP32(FLD destination; FDIV divisor).
void fdiv_store(void* destination, const void* divisor) {
    asm volatile("flds (%0); fdivs (%1); fstps (%0)" : : "r"(destination), "r"(divisor) : "st", "memory");
}
// FNSTSW after FLD first; FLD second; FCOMPP (ST0=second compared with ST1=first).
u16 fcom_status(const void* first, const void* second) {
    u16 status;
    asm volatile("flds (%1); flds (%2); fcompp; fnstsw %%ax"
                 : "=a"(status) : "r"(first), "r"(second) : "cc", "st", "st(1)", "memory");
    return status;
}
// FNSTSW after FLDZ; FCOMP m32.
u16 fzero_status(const void* value) {
    u16 status;
    asm volatile("fldz; fcomps (%1); fnstsw %%ax" : "=a"(status) : "r"(value) : "cc", "st", "memory");
    return status;
}
// FNSTSW after FLD m32; FCOM m64 (the loaded operand stays ST0, then is popped).
u16 fcom_double_status(const void* value, const double* limit) {
    u16 status;
    asm volatile("flds (%1); fcoml (%2); fnstsw %%ax; fstp %%st(0)"
                 : "=a"(status) : "r"(value), "r"(limit) : "cc", "st", "memory");
    return status;
}
// MSVC "TEST AH,mask; JP": taken when AH&mask has an even bit count.
bool parity_taken(u16 status, u32 mask) {
    return (std::popcount(static_cast<u32>(status >> 8) & mask) & 1) == 0;
}
// FLD m32; FMUL m64; FISTP m64 under RC=chop (CW|0xc00), restoring the live CW.
i32 chopped_product(const void* value, const double* factor) {
    std::int64_t result;
    u16 saved, forced;
    asm volatile("flds (%[v]); fnstcw %[saved]; fmull (%[f]); movzwl %[saved], %%eax; orl $0xc00, %%eax; "
                 "movw %%ax, %[forced]; fldcw %[forced]; fistpll %[r]; fldcw %[saved]"
                 : [r] "=m"(result), [saved] "=m"(saved), [forced] "=m"(forced)
                 : [v] "r"(value), [f] "r"(factor) : "eax", "st", "memory");
    return static_cast<i32>(static_cast<u32>(static_cast<std::uint64_t>(result)));
}
// 1004b250(ECX=accumulator, EDX=term, stack weight): accumulator += term * weight.
void accumulate(void* accumulator, const void* term, const void* weight) {
    asm volatile("flds (%1); flds (%2); fld %%st(0); fmulp %%st, %%st(2); flds (%0); faddp %%st, %%st(2); "
                 "fxch %%st(1); fstps (%0)\n\t"
                 "flds 4(%1); fmul %%st(1), %%st; fadds 4(%0); fstps 4(%0)\n\t"
                 "fmuls 8(%1); fadds 8(%0); fstps 8(%0)"
                 : : "r"(accumulator), "r"(term), "r"(weight) : "st", "st(1)", "st(2)", "memory");
}

// 10194bf4/1019499c (.rdata) and 101f5de0/101f549c (.data, file-initialized
// values; the mutable globals have no native writer).
constexpr u32 bound_minimum_bits = 0x72177617u;
constexpr u32 bound_maximum_bits = 0xf2177617u;
constexpr double reciprocal_1024 = 0.0009765625; // 1018d988
constexpr double negative_one = -1.0;            // 10194ae8
// 1022dc70: float3 in the loader zero-filled .data tail; no writer in the retained exports.
constexpr std::array<float, 3> vector_1022dc70{};
// 102001d8: 162 x float3 (.data, file-initialized; only 101739f0/10173aa0 reference
// it, both FLD32 readers). Raw words from the SHA-guarded acknex.dll image.
constexpr std::array<u32, 486> normal_table{
    0xbf06964fu, 0x00000000u, 0x3f59c444u, 0xbee2bef0u, 0x3e7496abu, 0x3f5d3b6du,
    0xbe9729f6u, 0x00000000u, 0x3f74969au, 0xbe9e377au, 0x3f000000u, 0x3f4f1bbdu,
    0xbe265beau, 0x3e86965fu, 0x3f737868u, 0x00000000u, 0x00000000u, 0x3f800000u,
    0x00000000u, 0x3f59c444u, 0x3f06964fu, 0xbe1729f6u, 0x3f3770efu, 0x3f2e8512u,
    0x3e1729f6u, 0x3f3770efu, 0x3f2e8512u, 0x00000000u, 0x3f06964fu, 0x3f59c444u,
    0x3e9e377au, 0x3f000000u, 0x3f4f1bbdu, 0x3f06964fu, 0x00000000u, 0x3f59c444u,
    0x3e9729f6u, 0x00000000u, 0x3f74969au, 0x3ee2bef0u, 0x3e7496abu, 0x3f5d3b6du,
    0x3e265beau, 0x3e86965fu, 0x3f737868u, 0xbf2e8512u, 0x3e1729f6u, 0x3f3770efu,
    0xbf4f1bbdu, 0x3e9e377au, 0x3f000000u, 0xbf167914u, 0x3ed9c433u, 0x3f302d49u,
    0xbf59c444u, 0x3f06964fu, 0x00000000u, 0xbf5d3b6du, 0x3ee2bef0u, 0x3e7496abu,
    0xbf3770efu, 0x3f2e8512u, 0x3e1729f6u, 0xbf302d49u, 0x3f167914u, 0x3ed9c433u,
    0xbf000000u, 0x3f4f1bbdu, 0x3e9e377au, 0xbe7496abu, 0x3f5d3b6du, 0x3ee2bef0u,
    0xbed9c433u, 0x3f302d49u, 0x3f167914u, 0xbf3770efu, 0x3f2e8512u, 0xbe1729f6u,
    0xbf000000u, 0x3f4f1bbdu, 0xbe9e377au, 0xbf06964fu, 0x3f59c444u, 0x00000000u,
    0x00000000u, 0x3f59c444u, 0xbf06964fu, 0xbe7496abu, 0x3f5d3b6du, 0xbee2bef0u,
    0x00000000u, 0x3f74969au, 0xbe9729f6u, 0xbe86965fu, 0x3f737868u, 0xbe265beau,
    0x00000000u, 0x3f800000u, 0x00000000u, 0x00000000u, 0x3f74969au, 0x3e9729f6u,
    0xbe86965fu, 0x3f737868u, 0x3e265beau, 0x3e7496abu, 0x3f5d3b6du, 0x3ee2bef0u,
    0x3e86965fu, 0x3f737868u, 0x3e265beau, 0x3f000000u, 0x3f4f1bbdu, 0x3e9e377au,
    0x3e7496abu, 0x3f5d3b6du, 0xbee2bef0u, 0x3e86965fu, 0x3f737868u, 0xbe265beau,
    0x3f000000u, 0x3f4f1bbdu, 0xbe9e377au, 0x3f59c444u, 0x3f06964fu, 0x00000000u,
    0x3f3770efu, 0x3f2e8512u, 0x3e1729f6u, 0x3f3770efu, 0x3f2e8512u, 0xbe1729f6u,
    0x3f06964fu, 0x3f59c444u, 0x00000000u, 0x3ed9c433u, 0x3f302d49u, 0x3f167914u,
    0x3f5d3b6du, 0x3ee2bef0u, 0x3e7496abu, 0x3f302d49u, 0x3f167914u, 0x3ed9c433u,
    0x3f4f1bbdu, 0x3e9e377au, 0x3f000000u, 0x3f2e8512u, 0x3e1729f6u, 0x3f3770efu,
    0x3f167914u, 0x3ed9c433u, 0x3f302d49u, 0x3f74969au, 0x3e9729f6u, 0x00000000u,
    0x3f800000u, 0x00000000u, 0x00000000u, 0x3f737868u, 0x3e265beau, 0x3e86965fu,
    0x3f59c444u, 0xbf06964fu, 0x00000000u, 0x3f74969au, 0xbe9729f6u, 0x00000000u,
    0x3f5d3b6du, 0xbee2bef0u, 0x3e7496abu, 0x3f737868u, 0xbe265beau, 0x3e86965fu,
    0x3f4f1bbdu, 0xbe9e377au, 0x3f000000u, 0x3f2e8512u, 0xbe1729f6u, 0x3f3770efu,
    0x3f59c444u, 0x00000000u, 0x3f06964fu, 0x3f5d3b6du, 0x3ee2bef0u, 0xbe7496abu,
    0x3f4f1bbdu, 0x3e9e377au, 0xbf000000u, 0x3f737868u, 0x3e265beau, 0xbe86965fu,
    0x3f06964fu, 0x00000000u, 0xbf59c444u, 0x3f2e8512u, 0x3e1729f6u, 0xbf3770efu,
    0x3f2e8512u, 0xbe1729f6u, 0xbf3770efu, 0x3f59c444u, 0x00000000u, 0xbf06964fu,
    0x3f4f1bbdu, 0xbe9e377au, 0xbf000000u, 0x3f5d3b6du, 0xbee2bef0u, 0xbe7496abu,
    0x3f737868u, 0xbe265beau, 0xbe86965fu, 0x3e1729f6u, 0x3f3770efu, 0xbf2e8512u,
    0x3e9e377au, 0x3f000000u, 0xbf4f1bbdu, 0x3ed9c433u, 0x3f302d49u, 0xbf167914u,
    0x3ee2bef0u, 0x3e7496abu, 0xbf5d3b6du, 0x3f167914u, 0x3ed9c433u, 0xbf302d49u,
    0x3f302d49u, 0x3f167914u, 0xbed9c433u, 0xbe1729f6u, 0x3f3770efu, 0xbf2e8512u,
    0xbe9e377au, 0x3f000000u, 0xbf4f1bbdu, 0x00000000u, 0x3f06964fu, 0xbf59c444u,
    0xbf06964fu, 0x00000000u, 0xbf59c444u, 0xbee2bef0u, 0x3e7496abu, 0xbf5d3b6du,
    0xbe9729f6u, 0x00000000u, 0xbf74969au, 0xbe265beau, 0x3e86965fu, 0xbf737868u,
    0x00000000u, 0x00000000u, 0xbf800000u, 0x3e9729f6u, 0x00000000u, 0xbf74969au,
    0x3e265beau, 0x3e86965fu, 0xbf737868u, 0xbee2bef0u, 0xbe7496abu, 0xbf5d3b6du,
    0xbe9e377au, 0xbf000000u, 0xbf4f1bbdu, 0xbe265beau, 0xbe86965fu, 0xbf737868u,
    0x00000000u, 0xbf59c444u, 0xbf06964fu, 0xbe1729f6u, 0xbf3770efu, 0xbf2e8512u,
    0x3e1729f6u, 0xbf3770efu, 0xbf2e8512u, 0x00000000u, 0xbf06964fu, 0xbf59c444u,
    0x3e9e377au, 0xbf000000u, 0xbf4f1bbdu, 0x3ee2bef0u, 0xbe7496abu, 0xbf5d3b6du,
    0x3e265beau, 0xbe86965fu, 0xbf737868u, 0x3e7496abu, 0xbf5d3b6du, 0xbee2bef0u,
    0x3f000000u, 0xbf4f1bbdu, 0xbe9e377au, 0x3ed9c433u, 0xbf302d49u, 0xbf167914u,
    0x3f3770efu, 0xbf2e8512u, 0xbe1729f6u, 0x3f302d49u, 0xbf167914u, 0xbed9c433u,
    0x3f167914u, 0xbed9c433u, 0xbf302d49u, 0x00000000u, 0xbf74969au, 0xbe9729f6u,
    0x00000000u, 0xbf800000u, 0x00000000u, 0x3e86965fu, 0xbf737868u, 0xbe265beau,
    0x00000000u, 0xbf59c444u, 0x3f06964fu, 0x00000000u, 0xbf74969au, 0x3e9729f6u,
    0x3e7496abu, 0xbf5d3b6du, 0x3ee2bef0u, 0x3e86965fu, 0xbf737868u, 0x3e265beau,
    0x3f000000u, 0xbf4f1bbdu, 0x3e9e377au, 0x3f3770efu, 0xbf2e8512u, 0x3e1729f6u,
    0x3f06964fu, 0xbf59c444u, 0x00000000u, 0xbe7496abu, 0xbf5d3b6du, 0xbee2bef0u,
    0xbf000000u, 0xbf4f1bbdu, 0xbe9e377au, 0xbe86965fu, 0xbf737868u, 0xbe265beau,
    0xbf59c444u, 0xbf06964fu, 0x00000000u, 0xbf3770efu, 0xbf2e8512u, 0xbe1729f6u,
    0xbf3770efu, 0xbf2e8512u, 0x3e1729f6u, 0xbf06964fu, 0xbf59c444u, 0x00000000u,
    0xbf000000u, 0xbf4f1bbdu, 0x3e9e377au, 0xbe7496abu, 0xbf5d3b6du, 0x3ee2bef0u,
    0xbe86965fu, 0xbf737868u, 0x3e265beau, 0xbf5d3b6du, 0xbee2bef0u, 0x3e7496abu,
    0xbf4f1bbdu, 0xbe9e377au, 0x3f000000u, 0xbf302d49u, 0xbf167914u, 0x3ed9c433u,
    0xbf2e8512u, 0xbe1729f6u, 0x3f3770efu, 0xbee2bef0u, 0xbe7496abu, 0x3f5d3b6du,
    0xbf167914u, 0xbed9c433u, 0x3f302d49u, 0xbe9e377au, 0xbf000000u, 0x3f4f1bbdu,
    0xbe1729f6u, 0xbf3770efu, 0x3f2e8512u, 0xbed9c433u, 0xbf302d49u, 0x3f167914u,
    0xbe265beau, 0xbe86965fu, 0x3f737868u, 0x3ee2bef0u, 0xbe7496abu, 0x3f5d3b6du,
    0x3e265beau, 0xbe86965fu, 0x3f737868u, 0x3e9e377au, 0xbf000000u, 0x3f4f1bbdu,
    0x3e1729f6u, 0xbf3770efu, 0x3f2e8512u, 0x00000000u, 0xbf06964fu, 0x3f59c444u,
    0x3ed9c433u, 0xbf302d49u, 0x3f167914u, 0x3f167914u, 0xbed9c433u, 0x3f302d49u,
    0x3f302d49u, 0xbf167914u, 0x3ed9c433u, 0xbf74969au, 0x3e9729f6u, 0x00000000u,
    0xbf737868u, 0x3e265beau, 0x3e86965fu, 0xbf800000u, 0x00000000u, 0x00000000u,
    0xbf59c444u, 0x00000000u, 0x3f06964fu, 0xbf74969au, 0xbe9729f6u, 0x00000000u,
    0xbf737868u, 0xbe265beau, 0x3e86965fu, 0xbf5d3b6du, 0x3ee2bef0u, 0xbe7496abu,
    0xbf737868u, 0x3e265beau, 0xbe86965fu, 0xbf4f1bbdu, 0x3e9e377au, 0xbf000000u,
    0xbf5d3b6du, 0xbee2bef0u, 0xbe7496abu, 0xbf737868u, 0xbe265beau, 0xbe86965fu,
    0xbf4f1bbdu, 0xbe9e377au, 0xbf000000u, 0xbf2e8512u, 0x3e1729f6u, 0xbf3770efu,
    0xbf2e8512u, 0xbe1729f6u, 0xbf3770efu, 0xbf59c444u, 0x00000000u, 0xbf06964fu,
    0xbf302d49u, 0x3f167914u, 0xbed9c433u, 0xbf167914u, 0x3ed9c433u, 0xbf302d49u,
    0xbed9c433u, 0x3f302d49u, 0xbf167914u, 0xbed9c433u, 0xbf302d49u, 0xbf167914u,
    0xbf167914u, 0xbed9c433u, 0xbf302d49u, 0xbf302d49u, 0xbf167914u, 0xbed9c433u,
};
// 10173aa0: FLD32/FSTP32 x, y, z of entry `index`; no write outside 0..0xa1.
bool table_normal(i32 index, void* x, void* y, void* z) {
    if (index < 0 || index >= 0xa2) return false;
    fmove(x, &normal_table[static_cast<u32>(index) * 3u]);
    fmove(y, &normal_table[static_cast<u32>(index) * 3u + 1u]);
    fmove(z, &normal_table[static_cast<u32>(index) * 3u + 2u]);
    return true;
}
// MDLxR non-kind-8 position: FLD32 scale; FILD32 zero-extended u16; FMULP; FADD32 offset; FSTP32.
void scaled_coordinate(void* destination, const void* scale, i32 value, const void* offset) {
    asm volatile("flds (%1); fildl %2; fmulp; fadds (%3); fstps (%0)"
                 : : "r"(destination), "r"(scale), "m"(value), "r"(offset) : "st", "st(1)", "memory");
}
// 100ebe10 non-kind-8 UV: FILD32 numerator; FIDIV32 divisor; FSTP32.
void integer_quotient(void* destination, i32 numerator, i32 divisor) {
    asm volatile("fildl %1; fidivl %2; fstps (%0)" : : "r"(destination), "m"(numerator), "m"(divisor) : "st", "memory");
}

// 1004b150(ECX=dst, EDX=src): ordered smaller source replaces destination.
void bounds_min(void* destination, const void* source) {
    asm volatile(
        "flds 0(%0); flds 0(%1); fcompp; fnstsw %%ax; testb $5, %%ah; jp 1f; flds 0(%1); fstps 0(%0)\n1:\n\t"
        "flds 4(%0); flds 4(%1); fcompp; fnstsw %%ax; testb $5, %%ah; jp 2f; flds 4(%1); fstps 4(%0)\n2:\n\t"
        "flds 8(%0); flds 8(%1); fcompp; fnstsw %%ax; testb $5, %%ah; jp 3f; flds 8(%1); fstps 8(%0)\n3:"
        : : "r"(destination), "r"(source) : "ax", "cc", "st", "st(1)", "memory");
}
// 1004b190: ordered larger source replaces destination.
void bounds_max(void* destination, const void* source) {
    asm volatile(
        "flds 0(%0); flds 0(%1); fcompp; fnstsw %%ax; testb $0x41, %%ah; jne 1f; flds 0(%1); fstps 0(%0)\n1:\n\t"
        "flds 4(%0); flds 4(%1); fcompp; fnstsw %%ax; testb $0x41, %%ah; jne 2f; flds 4(%1); fstps 4(%0)\n2:\n\t"
        "flds 8(%0); flds 8(%1); fcompp; fnstsw %%ax; testb $0x41, %%ah; jne 3f; flds 8(%1); fstps 8(%0)\n3:"
        : : "r"(destination), "r"(source) : "ax", "cc", "st", "st(1)", "memory");
}
// 1004b1d0(ECX=min, EDX=max, stack source): min then max per axis, fresh reads.
void bounds_pair(void* minimum, void* maximum, const void* source) {
    asm volatile(
        "flds 0(%0); flds 0(%2); fcompp; fnstsw %%ax; testb $5, %%ah; jp 1f; flds 0(%2); fstps 0(%0)\n1:\n\t"
        "flds 0(%1); flds 0(%2); fcompp; fnstsw %%ax; testb $0x41, %%ah; jne 2f; flds 0(%2); fstps 0(%1)\n2:\n\t"
        "flds 4(%0); flds 4(%2); fcompp; fnstsw %%ax; testb $5, %%ah; jp 3f; flds 4(%2); fstps 4(%0)\n3:\n\t"
        "flds 4(%1); flds 4(%2); fcompp; fnstsw %%ax; testb $0x41, %%ah; jne 4f; flds 4(%2); fstps 4(%1)\n4:\n\t"
        "flds 8(%0); flds 8(%2); fcompp; fnstsw %%ax; testb $5, %%ah; jp 5f; flds 8(%2); fstps 8(%0)\n5:\n\t"
        "flds 8(%1); flds 8(%2); fcompp; fnstsw %%ax; testb $0x41, %%ah; jne 6f; flds 8(%2); fstps 8(%1)\n6:"
        : : "r"(minimum), "r"(maximum), "r"(source) : "ax", "cc", "st", "st(1)", "memory");
}

// ---- MDLxR (100ec840) over its sub-reader: MDL7R kind 8 (10174fe0..10176f80) or
// MDL4R kind 5 (101783e0, MDL3R base 10177cd0; vtable 101c87c4). Each wrapper keeps
// its decoded kind branch: >=8 forwards to MDL7R, else the MDLxR/MDL4R bodies below.
struct Reader {
    u32 base{}, end{}, cursor{}, size{}, header{}, group{}, skin{}, bpp{}, uv{}, triangle{};
    u32 vertex{}, frame{}, frame_vertex{}, scratch{}, deformers{};
    u32 bone{}, matrix{}, deformer{}, element{}, weight_record{}; // MDL7R +20/+48/+58/+5c/+60
    i32 weights{};
    u8 mip{};
    i32 kind{};                     // sub-reader +14 (100eb3f0: 8 MDL7R, 5 MDL4R)
    i32 groups{}, bones{}, skins{}; // MDLxR +4/+14/+8
    u32 material{0xffffffffu};      // MDLxR +30 (ctor -1; zeroed by 100ebc40 while +64 is 0)
    u32 deformer_start{};           // MDLxR +88: furthest group end (100ebae0)
    i32 deformer_total{};           // MDLxR +84: group byte+1 sum (100ebae0)
    i32 deformer_bone{-1};          // MDLxR +8c (100ec840 ctor -1)
    i32 deformer_index{}, element_index{}, weight_index{}; // MDLxR +90/+94/+98
    // MDLxR state of the non-kind-8 branches (100eb7a0 header copy, 100eb3c0 cursors).
    i32 first_width{}, first_height{};                      // +18/+1c
    i32 skin_width{}, skin_height{}, skin_depth{};          // +20/+24/+28
    u8 skin_mip{}, skin_kind{};                             // +2c/+34
    i32 vertex_count{}, triangle_count{}, uv_count{}, frame_count{}; // +38/+3c/+40/+44
    std::array<u32, 6> transform{};                         // +48..+5c scale xyz, offset xyz
    i32 group_index{}, skin_index{}, vertex_index{-1}, frame_index{}; // +60/+64/+68/+70
    std::array<char, 16> frame_name{};                      // +74 (ctor byte 0; +83 never written)
    bool frame_name_terminated{true};
    i32 normal_index{};                                     // DAT_101fd374 (written before every read)
    u32 m4_depth{};                                         // MDL4R +1c
    u8 m4_mip{};                                            // MDL4R +20

    // Field reads are confined to the acquired file; the source reads its heap.
    template<class T> T field(u32 address) const {
        if (address < base || address - base > end - base || end - address < sizeof(T))
            fault("reader access outside the acquired MDL file buffer");
        return get<T>(address);
    }
    const void* bytes(u32 address, u32 length) const {
        if (address < base || address - base > end - base || end - address < length)
            fault("reader access outside the acquired MDL file buffer");
        return at(address);
    }
    u16 stride(u32 offset) const { return field<u16>(header + offset); }
    u32 tell() const { return cursor - base; }                         // 10175090
    bool seek(u32 offset) {                                             // 101750b0
        const u32 target = base + offset;
        if (target < base || base + size <= target) return false;
        cursor = target;
        return true;
    }
    u32 read(u32 count) {                                               // 10175100
        if (cursor + count > base + size) { cursor = base + size; return 0; }
        const u32 record = cursor;
        cursor += count;
        return record;
    }
    bool skip(u32 count) { return read(count) != 0; }                   // 10174fe0
    // 100eb760: 100eb3f0 selects the sub-reader by magic, then its +08 load.
    u32 load(u32 buffer, u32 length) {
        base = buffer;
        end = buffer + length;
        std::string magic;
        for (u32 i = 0; i != 4; ++i) magic.push_back(field<char>(buffer + i));
        if (magic == "MDL4") return load_mdl4(buffer, length);
        if (magic == "MDL7") {
            kind = 8;
            return load_mdl7(buffer, length);
        }
        for (const std::string_view other : {"MDL3", "MDL5", "MDL6", "IDP2", "IDPO", "MDL2"})
            if (magic == other)
                fault("100eb3f0 selects the " + magic + " MDLxR sub-reader; only MDL7R 10175520 and MDL4R 101783e0 are ported");
        return 0;
    }
    u32 load_mdl4(u32 buffer, u32 length) {                             // 10178430
        kind = 5;                                                       // 101783e0
        if (length < 0x54) return 0;
        header = buffer;
        cursor = base + 0x54;
        size = length;
        return size;
    }
    u32 load_mdl7(u32 buffer, u32 length) {                             // 10175670
        base = buffer;
        end = buffer + length;
        header = buffer;
        if (field<char>(header) != 'M' || field<char>(header + 1) != 'D' ||
            field<char>(header + 2) != 'L' || field<char>(header + 3) != '7') return 0;
        cursor = base + 0x30;
        size = field<u32>(header + 0x10) + field<u32>(header + 0x14) + field<u32>(header + 0x18);
        return size;
    }
    i32 m4_count(u32 offset) const { return header ? field<i32>(header + offset) : 0; } // 10177d20..de0
    // 100eba20: bones/groups. Kind 8 reads 10175710; other kinds run 100eb7a0.
    void header_counts() {
        if (kind >= 8) {
            bones = field<i32>(header + 8);
            groups = field<i32>(header + 0xc);
            return;
        }
        groups = bones = 0;
        skins = field<i32>(header + 0x30);
        first_width = skin_width = field<i32>(header + 0x34);
        first_height = skin_height = field<i32>(header + 0x38);
        vertex_count = field<i32>(header + 0x3c);
        triangle_count = field<i32>(header + 0x40);
        uv_count = m4_count(0x48);                                      // sub +40
        frame_count = field<i32>(header + 0x44);
        for (u32 i = 0; i != 6; ++i) fmove(&transform[i], bytes(header + 8 + i * 4, 4));
        groups = 1;
    }
    void reset() {                                                      // 100eb3c0
        group_index = skin_index = frame_index = 0;
        vertex_index = -1;
        if (kind >= 8) deformers = 0;
    }
    // ---- MDL4R bodies ----
    bool m4_skin_header(u8& type, i32& width, i32& height, i32& depth, u8& mipmapped) { // 10177600
        if (!header || field<i32>(header + 0x30) <= 0) return false;
        const u32 record = read(4);
        if (!record) return false;
        type = field<u8>(record);
        width = field<i32>(header + 0x34);
        height = field<i32>(header + 0x38);
        m4_depth = 0;
        depth = 0;
        mipmapped = 0;
        switch (field<u32>(record) & 7u) {
        case 0: m4_depth = 1; break;
        case 2: case 3: m4_depth = 2; break;
        default: return false;
        }
        depth = static_cast<i32>(m4_depth);
        m4_mip = (field<u32>(record) & 8u) ? 1 : 0;
        mipmapped = m4_mip;
        return true;
    }
    bool m4_skin_pixels(u32* level0) {                                  // 10177700 (no mip levels)
        const u32 count = field<u32>(header + 0x34) * field<u32>(header + 0x38) * m4_depth;
        if (level0) return (*level0 = read(count)) != 0;
        return skip(count);
    }
    bool m4_skip_skins() {                                              // 10177a70
        for (i32 i = 0; i < m4_count(0x30); ++i) {
            u8 type = 0, mipmapped = 0;
            i32 width = 0, height = 0, depth = 0;
            if (!m4_skin_header(type, width, height, depth, mipmapped) || !m4_skin_pixels(nullptr)) return false;
        }
        return true;
    }
    bool m4_skip_records(u32 count_offset, u32 record_size) {           // 10177fa0/10177ff0/10178670
        const u32 count = static_cast<u32>(m4_count(count_offset));
        return count == 0 || skip(count * record_size);
    }
    bool m4_frame_header(bool store_name) {                             // 101784c0 (bbox outputs unused)
        if (field<i32>(header + 0x44) <= 0) return false;
        const u32 record = read(0x24);
        if (!record || field<u32>(record) != 2) return false;
        if (store_name) {                                               // strncpy(MDLxR+74, +14, 15)
            bool terminated = false;
            for (u32 i = 0; i != 15; ++i) {
                const char c = terminated ? '\0' : field<char>(record + 0x14 + i);
                if (!c) terminated = true;
                frame_name[i] = c;
            }
            frame_name_terminated = terminated;
        }
        return true;
    }
    bool m4_skip_frames() {                                             // 10177bf0
        for (i32 i = 0; i < m4_count(0x44); ++i)
            if (!m4_frame_header(false) || !m4_skip_records(0x3c, 8)) return false;
        return true;
    }
    bool m4_vertex(std::array<u16, 3>& xyz, i32& normal) {              // 101785e0 -> 101785a0
        if (field<i32>(header + 0x3c) <= 0) return false;
        const u32 record = read(8);
        if (!record) return false;
        for (u32 i = 0; i != 3; ++i) xyz[i] = field<u16>(record + i * 2);
        normal = 0;
        if (field<u8>(record + 6) < 0xa2) normal = field<u8>(record + 6);
        return true;
    }
    // 100ec140/100ec3a0 kind<8: scale +48.. times the raw u16 plus offset +54..
    void m4_position(const std::array<u16, 3>& xyz, void* x, void* y, void* z) const {
        void* out[3]{x, y, z};
        for (u32 i = 0; i != 3; ++i) scaled_coordinate(out[i], &transform[i], xyz[i], &transform[3 + i]);
    }
    // ---- MDLxR wrappers ----
    bool skip_bones() {                                                 // 100eb1e0 -> +10
        if (kind < 8) return true;                                      // 10177a30
        if (!header) return false;                                      // 10175b20
        for (i32 i = 0; i < field<i32>(header + 8); ++i)
            if (!skip(stride(0x1c))) return false;
        return true;
    }
    bool group_header(u8& kind_out, i32& extent) {                      // 100ebae0 -> 10175d50
        if (kind < 8) {
            if (group_index >= 1) return false;
            ++group_index;
            kind_out = 1;
            extent = 0;
            return true;
        }
        if (field<i32>(header + 0xc) <= 0) return false;
        group = read(0x2c);
        if (!group) return false;
        kind_out = field<u8>(group);
        extent = field<i32>(group + 4);
        deformers += field<u8>(group + 1);
        if (weights < field<u8>(group + 2)) weights = field<u8>(group + 2);
        const u32 group_end = tell() + field<u32>(group + 4) - 0x2cu;   // MDLxR wrapper
        if (deformer_start < group_end) {
            deformer_start = group_end;
            deformer_total += field<u8>(group + 1);
        }
        return true;
    }
    void counts(i32& skin_count, i32& uvs, i32& triangles, i32& vertices, i32& frames) { // 100ebb90
        if (kind < 8) {
            skin_count = skins;
            uvs = uv_count;
            triangles = triangle_count;
            vertices = vertex_count;
            frames = frame_count;
            return;
        }                                                               // 10175e00
        skin_count = field<i32>(group + 0x18);
        uvs = field<i32>(group + 0x1c);
        triangles = field<i32>(group + 0x20);
        vertices = field<i32>(group + 0x24);
        frames = field<i32>(group + 0x28);
        skins = skin_count; // 100ebb90 MDLxR+8 copy
    }
    bool m7_skin_header(u8& type) {                                     // 10175e60
        if (field<i32>(group + 0x18) <= 0) return false;
        skin = read(stride(0x1e));
        if (!skin) return false;
        type = field<u8>(skin);
        return true;
    }
    bool skin_header(u8& type) {                                        // 100ebc40 (name byte not kept)
        if (skin_index == 0) material = 0;
        if (kind >= 8) {
            if (!m7_skin_header(type)) return false;
            skin_kind = type;
            return true;
        }
        if (skin_index >= skins) return false;
        if (!m4_skin_header(skin_kind, skin_width, skin_height, skin_depth, skin_mip)) return false;
        if (skin_kind != 7 && (skin_kind & 0xc0u)) return false;
        if (skin_index == 0 && skin_kind != 7) {
            first_width = skin_width;
            first_height = skin_height;
        }
        type = skin_kind;
        ++skin_index;
        return true;
    }
    bool skin_dims(i32& width, i32& height, i32& depth, u8& mipmapped) { // 100ebd00
        if (kind < 8) {
            width = skin_width;
            height = skin_height;
            depth = skin_depth;
            mipmapped = skin_mip;
            return true;
        }
        if (!m7_skin_dims(width, height, depth, mipmapped)) return false;
        if ((skin_kind & 7u) == 1u) material = static_cast<u32>(width);
        return true;
    }
    bool m7_skin_dims(i32& width, i32& height, i32& depth, u8& mipmapped) { // 10175ed0
        if (!skin) return false;
        width = field<i32>(skin + 4);
        height = field<i32>(skin + 8);
        static constexpr std::array<u32, 8> depths{1, 0, 2, 2, 3, 4, 1, 1}; // table 10175fe0
        const u8 skin_type = field<u8>(skin);
        bpp = depths[skin_type & 7u];
        if ((skin_type & 7u) == 1u) mip = 0;
        depth = static_cast<i32>(bpp);
        mip = (field<u8>(skin) & 8u) ? 1 : 0;
        mipmapped = mip;
        return true;
    }
    bool skin_pixels(u32* level0, bool level1, bool level2, bool level3) { // 100ebd80 -> 10176000
        if (kind < 8) return m4_skin_pixels(level0);                    // 10177700
        i32 width = field<i32>(skin + 4), height = field<i32>(skin + 8);
        auto bytes_for = [&] { return static_cast<u32>(width) * static_cast<u32>(height) * bpp; };
        if (level0) {
            *level0 = read(bytes_for());
            if (!*level0) return false;
        } else skip(bytes_for());
        if (!mip) return true;
        for (const bool wanted : {level1, level2, level3}) {
            width /= 2;
            height /= 2;
            if (wanted) { if (!read(bytes_for())) return false; }
            else skip(bytes_for());
        }
        return true;
    }
    bool effect_count(i32& count) {                                     // 100ebdf0 -> 101762e0
        if (kind < 8 || !skin || !(field<u8>(skin) & 0x20u)) return false;
        const u32 record = read(4);
        if (!record) return false;
        scratch = field<u32>(record);
        count = static_cast<i32>(scratch);
        return true;
    }
    bool effect_bytes() {                                               // 100ebdd0 -> 10176340 (copy not materialized)
        if (kind < 8 || !skin || !(field<u8>(skin) & 0x20u) || static_cast<i32>(scratch) <= 0) return false;
        return read(scratch) != 0;
    }
    bool material_record() {                                            // 100ebdb0 -> 10176190 (record not materialized)
        if (kind < 8 || !skin || !(field<u8>(skin) & 0x10u)) return false;
        return read(stride(0x22)) != 0;
    }
    bool skin_body() {                                                  // 100eb220 -> 10175770
        if (kind < 8) return m4_skin_pixels(nullptr);                   // 10177a40
        i32 width = 0, height = 0, depth = 0;
        u8 mipmapped = 0;
        if (!m7_skin_dims(width, height, depth, mipmapped)) return false;
        if ((field<u8>(skin) & 7u) == 6u) {
            if (!skip(static_cast<u32>(width))) return false;
        } else if (width > 0 && height > 0) {
            u32 level0 = 0;
            if (!skin_pixels(&level0, true, true, true)) return false;
        }
        if ((field<u8>(skin) & 0x10u) && !skip(stride(0x22))) return false;
        if (field<u8>(skin) & 0x20u) {
            i32 count = 0;
            if (!effect_count(count)) return false;
            if (count > 0 && !skip(static_cast<u32>(count))) return false;
        }
        return true;
    }
    bool skip_skins() {                                                 // 100eb240 -> 101758a0
        if (kind < 8) return m4_skip_skins();                           // 10177a70
        if (!group) return false;
        for (i32 i = 0; i < field<i32>(group + 0x18); ++i) {
            u8 type = 0;
            if (!m7_skin_header(type) || !skin_body()) return false;
        }
        return true;
    }
    bool skip_count(u32 count_offset, u32 stride_offset) {              // 10175910/60/b0
        if (!group) return false;
        const i32 count = field<i32>(group + count_offset);
        if (count == 0) return true;
        return skip(static_cast<u32>(stride(stride_offset)) * static_cast<u32>(count));
    }
    bool skip_uvs() { return kind < 8 ? m4_skip_records(0x48, 4) : skip_count(0x1c, 0x24); }        // 100eb260
    bool skip_triangles() { return kind < 8 ? m4_skip_records(0x40, 0xc) : skip_count(0x20, 0x26); } // 100eb280
    bool skip_vertices() {                                              // 100eb2a0
        if (kind >= 8) return skip_count(0x24, 0x28);                   // 101759b0
        float position = 0.f;
        i32 binding = 0;
        for (i32 i = 0; i < vertex_count; ++i)
            if (!base_vertex(&position, &position, &position, &binding)) return false;
        return true;
    }
    bool frame_header(i32& replacements, i32& matrices, char* name) {   // 100ec2c0 -> 10176940
        if (kind < 8) {
            if (frame_index == 0) replacements = 0;
            else {
                if (frame_index >= frame_count || !m4_frame_header(true)) return false;
                vertex_index = 0;
                replacements = vertex_count;
            }
            matrices = 0;
            if (name) {                                                 // strncpy(name, MDLxR+74, 16)
                if (!frame_name_terminated)
                    fault("100ec2c0 copies the never-written MDLxR+83 byte after a 15-character frame name");
                bool terminated = false;
                for (u32 i = 0; i != 16; ++i) {
                    const char c = terminated ? '\0' : frame_name[i];
                    if (!c) terminated = true;
                    name[i] = c;
                }
            }
            ++frame_index;
            return true;
        }
        if (field<i32>(group + 0x28) < 1) return false;                 // 10176940
        frame = read(stride(0x2e));
        if (!frame) return false;
        replacements = field<i32>(frame + 0x10);
        matrices = field<i32>(frame + 0x14);
        if (name) {                                                     // strncpy(name, frame, 15)
            bool terminated = false;
            for (u32 i = 0; i != 15; ++i) {
                const char c = terminated ? '\0' : field<char>(frame + i);
                if (!c) terminated = true;
                name[i] = c;
            }
        }
        return true;
    }
    bool skip_frame_body() {                                            // 100eb310 -> 10175a90
        if (kind < 8) return m4_skip_records(0x3c, 8);                  // 10178670
        if (!frame) return false;
        if (field<i32>(frame + 0x10) != 0 &&
            !skip(static_cast<u32>(stride(0x2a)) * field<u32>(frame + 0x10))) return false;
        if (field<i32>(frame + 0x14) != 0 &&
            !skip(static_cast<u32>(stride(0x2c)) * field<u32>(frame + 0x14))) return false;
        return true;
    }
    bool skip_frames() {                                                // 100eb330 -> 10175a00
        if (kind < 8) {
            if (frame_index != 0) return false;
            if (vertex_index == -1) return m4_skip_frames();            // 10177bf0
            for (i32 i = 1; i < m4_count(0x44); ++i)
                if (!m4_frame_header(false) || !m4_skip_records(0x3c, 8)) return false;
            return true;
        }
        if (!group) return false;
        for (i32 i = 0; i < field<i32>(group + 0x28); ++i) {
            i32 replacements = 0, matrices = 0;
            if (!frame_header(replacements, matrices, nullptr) || !skip_frame_body()) return false;
        }
        return true;
    }
    bool skip_group() {                                                 // 100eb200 -> 10175b80
        if (kind < 8)                                                   // 10177c60
            return m4_skip_skins() && m4_skip_records(0x48, 4) && m4_skip_records(0x40, 0xc) && m4_skip_frames();
        if (!group) return false;
        if (field<u8>(group) == 1)
            return skip_skins() && skip_uvs() && skip_triangles() && skip_vertices() && skip_frames();
        const u32 remaining = field<u32>(group + 4) - 0x2c;
        return remaining != 0 && skip(remaining);
    }
    bool uv_pair(void* u, void* v) {                                    // 100ebe10 -> 101763b0
        if (kind < 8) {                                                 // kind 1 (+6c seam) branch not reachable
            i32 divisor_u = 1, divisor_v = 1;
            if (first_width > 0 && first_height > 0) {
                divisor_u = first_width;
                divisor_v = first_height;
            }
            if (m4_count(0x48) <= 0) return false;                      // 10177ea0
            const u32 record = read(4);
            if (!record) return false;
            integer_quotient(u, static_cast<std::int16_t>(field<u16>(record)), divisor_u);
            integer_quotient(v, static_cast<std::int16_t>(field<u16>(record + 2)), divisor_v);
            return true;
        }
        if (field<i32>(group + 0x1c) <= 0) return false;
        uv = read(stride(0x24));
        if (!uv) return false;
        fmove(u, bytes(uv, 4));
        fmove(v, bytes(uv + 4, 4));
        return true;
    }
    static i32 widened(u16 value) { return value == 0xffffu ? -1 : value; }
    // 100ebf70 -> 10176590 (validated) / 10176e40 (additional, unvalidated).
    bool triangle_record(std::array<i32, 11>& out, bool validate) {
        if (validate) {
            out[6] = static_cast<i32>(material);
            if (kind < 8) {                                             // 100ebf70 -> 10177f00
                out[7] = out[8] = out[9] = out[10] = -1;
                if (field<i32>(header + 0x40) <= 0) return false;
                triangle = read(0xc);
                if (!triangle) return false;
                for (u32 i = 0; i != 6; ++i) out[i] = field<u16>(triangle + i * 2);
                for (u32 i = 0; i != 3; ++i)                            // unvalidated in the source
                    if (out[i] >= vertex_count)
                        fault("10177f00 vertex index beyond MDLxR+38: 100e8830 would index past its working records");
                return true;
            }
            if (field<i32>(group + 0x20) <= 0) return false;
        } else if (kind < 8) return false;                              // 100ec5d0
        triangle = read(stride(0x26));
        if (!triangle) return false;
        for (u32 i = 0; i != 3; ++i) out[i] = field<u16>(triangle + i * 2);
        for (u32 i = 0; i != 3; ++i) out[3 + i] = widened(field<u16>(triangle + 6 + i * 2));
        if (stride(0x26) >= 0x10) out[6] = field<i32>(triangle + 0xc);
        out[7] = out[8] = out[9] = out[10] = -1;
        if (stride(0x26) >= 0x1a) {
            for (u32 i = 0; i != 3; ++i) out[7 + i] = widened(field<u16>(triangle + 0x10 + i * 2));
            out[10] = field<i32>(triangle + 0x16);
        }
        if (!validate) return true;
        for (u32 i = 0; i != 3; ++i)
            if (out[i] < 0 || out[i] >= field<i32>(group + 0x24)) return false;
        return true;
    }
    bool base_vertex(void* x, void* y, void* z, void* binding) {        // 100ec140 -> 101767e0
        if (kind < 8) {
            if (frame_index != 0) return false;
            if (vertex_index == -1) {
                if (!m4_frame_header(true)) return false;
                vertex_index = 0;
            }
            if (vertex_index >= vertex_count) return false;
            std::array<u16, 3> xyz{};
            i32 normal = 0;
            if (!m4_vertex(xyz, normal)) return false;
            m4_position(xyz, x, y, z);
            ++vertex_index;
            const i32 unbound = -1;
            std::memcpy(binding, &unbound, 4);
            normal_index = normal;
            return true;
        }
        if (field<i32>(group + 0x24) <= 0) return false;
        vertex = read(stride(0x28));
        if (!vertex) return false;
        fmove(x, bytes(vertex, 4));
        fmove(y, bytes(vertex + 4, 4));
        fmove(z, bytes(vertex + 8, 4));
        const i32 index = widened(field<u16>(vertex + 0xc));
        std::memcpy(binding, &index, 4);
        return true;
    }
    bool normal_from(u32 source, u16 source_stride, void* x, void* y, void* z) { // 10176890/10176a70
        if (!source) return false;
        if (source_stride < 0x1a) {
            if (stride(0x28) == 0x10) {
                table_normal(field<u16>(source + 0xe), x, y, z);         // 10173aa0
                return false;
            }
            fzero(z); fzero(y); fzero(x);
            return false;
        }
        fmove(x, bytes(source + 0xe, 4));
        fmove(y, bytes(source + 0x12, 4));
        fmove(z, bytes(source + 0x16, 4));
        return true;
    }
    bool base_normal(u32 record) {                                      // 100ec280 -> 10176890
        if (kind < 8) {
            table_normal(normal_index, at(record + 0x18), at(record + 0x1c), at(record + 0x20));
            return false;
        }
        return normal_from(vertex, stride(0x28), at(record + 0x18), at(record + 0x1c), at(record + 0x20));
    }
    bool frame_vertex_record(i32& index, void* x, void* y, void* z) {   // 100ec3a0 -> 101769c0
        if (kind < 8) {
            if (frame_index == 0 || frame_index > frame_count) return false;
            std::array<u16, 3> xyz{};
            i32 normal = 0;
            if (!m4_vertex(xyz, normal)) return false;
            m4_position(xyz, x, y, z);
            index = vertex_index++;
            normal_index = normal;
            return true;
        }
        if (!frame || field<i32>(frame + 0x10) < 1) return false;
        frame_vertex = read(stride(0x2a));
        if (!frame_vertex) return false;
        fmove(x, bytes(frame_vertex, 4));
        fmove(y, bytes(frame_vertex + 4, 4));
        fmove(z, bytes(frame_vertex + 8, 4));
        index = widened(field<u16>(frame_vertex + 0xc));
        return true;
    }
    bool frame_normal(void* x, void* y, void* z) {                      // 100ec4b0 -> 10176a70
        if (kind < 8) {
            table_normal(normal_index, x, y, z);
            return false;
        }
        return normal_from(frame_vertex, stride(0x2a), x, y, z);
    }
    bool has_entity() {                                                 // 100ec530 -> 10176ba0
        if (kind < 8 || !header || field<u32>(header + 0x14) == 0) return false;
        seek(0);
        return seek(field<u32>(header + 0x10));
    }
    bool next_chunk(i32& chunk_kind, i32& count) {                      // 100ec550 -> 10176be0
        if (kind < 8) return false;
        const u32 position = tell() - field<u32>(header + 0x10) + 0xc;
        if (static_cast<i32>(position) > field<i32>(header + 0x14) || position < 0xc) return false;
        group = read(0xc);
        if (!group) return false;
        scratch = position;
        chunk_kind = field<i32>(group);
        count = field<i32>(group + 8);
        return true;
    }
    bool skip_chunk() {                                                 // 100ec570 -> 10176c70
        if (kind < 8 || !group) return false;
        return seek(scratch + field<u32>(group + 4));
    }
    bool chunk_group(i32& index, i32& sets) {                           // 100ec590 -> 10176ca0
        if (kind < 8) return false;
        const u32 record = read(8);
        if (!record) return false;
        index = field<i32>(record);
        sets = field<i32>(record + 4);
        return true;
    }
    bool chunk_set(float& value, i32& count) {                          // 100ec5b0 -> 10176ce0
        if (kind < 8) return false;
        const u32 record = read(8);
        if (!record) return false;
        fmove(&value, bytes(record, 4));
        count = field<i32>(record + 4);
        return true;
    }
    void copy_name(char* destination, u32 source, u32 count) const {    // 1015a2d0 strncpy
        bool terminated = false;
        for (u32 i = 0; i != count; ++i) {
            const char c = terminated ? '\0' : field<char>(source + i);
            if (!c) terminated = true;
            destination[i] = c;
        }
    }
    // 100e7330 -> 100ebac0 -> 10175c70.
    bool bone_record(i32& parent, void* x, void* y, void* z, char* name) {
        if (kind < 8 || field<i32>(header + 8) <= 0) return false;
        bone = read(stride(0x1c));
        if (!bone) return false;
        parent = widened(field<u16>(bone));
        fmove(x, bytes(bone + 4, 4));
        fmove(y, bytes(bone + 8, 4));
        fmove(z, bytes(bone + 0xc, 4));
        if (name) *name = '\0';
        if (stride(0x1c) >= 0x24 && name) copy_name(name, bone + 0x10, 0x13);
        return true;
    }
    // 100ec4f0 -> 10176b20: raw 64-byte matrix, then u16 bone at +40.
    bool matrix_record(i32& index, void* out) {
        if (kind < 8) return false;
        matrix = read(stride(0x2c));
        if (!matrix) return false;
        index = widened(field<u16>(matrix + 0x40));
        std::memcpy(out, bytes(matrix, 0x40), 0x40);
        return true;
    }
    // 10177150 (header 16 bytes: type +1, group +4, elements +8, size +c).
    bool deformer_header(u8& type, i32& target, i32& elements, i32* extent) {
        deformer = read(0x10);
        if (!deformer) return false;
        type = field<u8>(deformer + 1);
        target = field<i32>(deformer + 4);
        elements = field<i32>(deformer + 8);
        if (extent) *extent = field<i32>(deformer + 0xc);
        return true;
    }
    // 101771c0 without the name (element 0x1c bytes: bone +0, name +4, count +18).
    bool deformer_element(i32& index, i32& count) {
        element = read(0x1c);
        if (!element) return false;
        index = field<i32>(element);
        count = field<i32>(element + 0x18);
        return true;
    }
    // 10177230 (vertex i32 +0, weight float +4).
    bool deformer_weight(void* vertex_out, void* weight_out) {
        weight_record = read(8);
        if (!weight_record) return false;
        const i32 index = field<i32>(weight_record);
        std::memcpy(vertex_out, &index, 4);
        fmove(weight_out, bytes(weight_record + 4, 4));
        return true;
    }
    bool skip_deformer() {                                              // 101772d0
        if (deformers == 0) return false;
        u8 type = 0;
        i32 target = 0, elements = 0, extent = 0;
        if (!deformer_header(type, target, elements, &extent)) return false;
        return skip(static_cast<u32>(extent) - 0x10u);
    }
    bool skip_element_weights() {                                       // 10177330
        for (i32 i = 0; i < field<i32>(element + 0x18); ++i) {
            i32 index = 0;
            float weight = 0.f;
            if (!deformer_weight(&index, &weight)) return false;
        }
        return true;
    }
    // 100e86d0 -> 100ec5f0 (machine order). Outputs are the ld_stc +58/+5c/+60
    // cells; type and element counts land in the wrapper's own argument slots.
    bool bone_weight(i32 index, u32 group_out, u32 vertex_out, u32 weight_out) {
        if (kind < 8 || deformer_total <= 0 || weights <= 1) return false;
        if (index < 0 || index >= bones) return false;
        if (deformer_start == 0) {
            deformer_start = tell();
            deformer_bone = -1;
        }
        if (deformer_bone != index) {
            weight_index = element_index = deformer_index = 0;
            deformer = element = weight_record = 0;
            seek(deformer_start);
            deformer_bone = index;
        }
        while (deformer_index < deformer_total) {
            if (!deformer) {
                u8 type = 0;
                i32 target = 0, elements = 0;
                if (!deformer_header(type, target, elements, nullptr)) return false;
                put(group_out, target);
                weight_index = element_index = 0;
                element = weight_record = 0;
            }
            if (field<u8>(deformer + 1) != 0) skip_deformer(); // reads the NEXT 16 bytes as a header
            else if (element_index < field<i32>(deformer + 8)) {
                do {
                    if (!element) {
                        i32 element_bone = 0, count = 0;
                        if (!deformer_element(element_bone, count)) return false;
                        weight_index = 0;
                        weight_record = 0;
                    }
                    if (field<i32>(element) == index) {
                        if (weight_index < field<i32>(element + 0x18)) {
                            if (!deformer_weight(at(vertex_out), at(weight_out))) return false;
                            put(group_out, field<i32>(deformer + 4));
                            ++weight_index;
                            return true;
                        }
                    } else skip_element_weights();
                    element = weight_record = 0;
                    ++element_index;
                } while (element_index < field<i32>(deformer + 8));
            }
            deformer = element = weight_record = 0;
            ++deformer_index;
        }
        deformer_bone = -1;
        return false;
    }
    // 100ec820: influence count (MDL7R +54, else bones != 0); other kinds report 0.
    i32 influences() const {
        if (kind < 8) return 0;
        return weights != 0 ? weights : (bones != 0 ? 1 : 0);
    }
};

// 10033820: next power of two above value-1 (1 maps to 2).
i32 power_of_two(i32 value) {
    if (value == 0) return 1;
    if (value < 0) fault("10033820 never terminates for a negative texture extent");
    i32 remaining = value - 1;
    u8 shifts = 0;
    while ((remaining >>= 1) != 0) ++shifts;
    return static_cast<i32>(1u << ((shifts + 1u) & 0x1fu));
}
// 10070f0b..5e: FILD extent, B64 spill, FILD power, FDIVR, B64 store.
double extent_ratio(i32 extent) {
    const i32 power = power_of_two(extent);
    double ratio;
    asm volatile("fildl %1\n\tfstpl %0\n\tfildl %2\n\tfdivrl %0\n\tfstpl %0"
                 : "=m"(ratio) : "m"(extent), "m"(power) : "st", "memory");
    return ratio;
}
// 10078150: copies at most limit-1 characters, always terminates.
void bounded_copy(char* destination, const char* source, i32 limit) {
    char c = *source;
    if (!c) { *destination = '\0'; return; }
    do {
        if (--limit < 1) break;
        ++source;
        *destination++ = c;
        c = *source;
    } while (c);
    *destination = '\0';
}
// 100781d0: signed byte below '@' becomes a space.
void canonical_name(char* text) {
    for (; *text; ++text)
        if (static_cast<signed char>(*text) < '@') *text = ' ';
}

class Builder {
public:
    Builder(ActorMemory& memory, const ActorCanonicalInput& input, std::vector<void*>& allocations)
        : memory_(memory), input_(input), allocations_(allocations), type_(word_of(input.type_record)) {}
    void run() {
        try {
            build();
        } catch (...) {
            destroy();
            throw;
        }
        destroy();
    }

private:
    ActorMemory& memory_;
    const ActorCanonicalInput& input_;
    std::vector<void*>& allocations_;
    u32 type_;
    Reader reader_;
    u32 file_{}, ld_{}, g_{};
    i32 texture_width_{}, texture_height_{}; // DAT_105bcab0 / DAT_105bcb08
    u32 last_named_{};                       // DAT_105bcb0c
    i32 name_group_{};                       // DAT_105bcb38
    std::array<char, 16> previous_name_{};   // DAT_105bcb3c

    u32 heap(u32 bytes) { return word_of(memory_.heap_allocate(bytes)); } // 1015a0a1
    void release(u32 address) { if (address) memory_.heap_release(at(address)); } // 101594ee
    u32 arena(u32 bytes, const char* site) {                     // 1004c330(bytes, 0)
        allocations_.reserve(allocations_.size() + 1);
        void* result = memory_.allocate(bytes, 0);
        if (!result)
            fault(std::string("1004c330 returned null at ") + site +
                  "; source abandons the load at 10070707 with partial G published");
        allocations_.push_back(result);
        return word_of(result);
    }
    u32 group(i32 index) const { return w(ld_ + 4) + static_cast<u32>(index) * 0x50u; }

    // 100ecb90: working-vertex constructor.
    static void construct_vertex(u32 record) {
        for (const u32 offset : {0x2cu, 0x30u, 0x38u, 0x3cu, 0x24u, 0x40u}) put<i32>(record + offset, -1);
        put<u8>(record + 0x28, 0);
        put<u8>(record + 0x34, 0);
        for (const u32 offset : {8u, 4u, 0u, 0x14u, 0x10u, 0xcu}) fzero(at(record + offset));
    }
    // 100ec8f0: nine x87 transports, then raw fields; padding bytes not copied.
    static void copy_vertex(u32 destination, u32 source) {
        for (u32 offset = 0; offset <= 0x20; offset += 4) fmove(destination + offset, source + offset);
        put(destination + 0x24, w(source + 0x24));
        put(destination + 0x28, get<u8>(source + 0x28));
        put(destination + 0x2c, w(source + 0x2c));
        put(destination + 0x30, w(source + 0x30));
        put(destination + 0x34, get<u8>(source + 0x34));
        put(destination + 0x38, w(source + 0x38));
        put(destination + 0x3c, w(source + 0x3c));
        put(destination + 0x40, w(source + 0x40));
    }
    // 100ecbd0 incl. decoded post-free continuation.
    i32 append_vertex(u32 record_group, u32 source) {
        put(record_group + 0xc, w(record_group + 0xc) + 1u);
        const i32 count = s(record_group + 0xc);
        i32 capacity = s(record_group + 0x10);
        if (count > capacity) {
            capacity = static_cast<i32>(static_cast<u32>(capacity) + 0x200u);
            const u32 bytes = saturate(std::uint64_t(static_cast<u32>(capacity)) * 0x44u);
            put(record_group + 0x10, capacity);
            const u32 created = heap(bytes);
            for (u32 i = 0; i != static_cast<u32>(capacity); ++i) construct_vertex(created + i * 0x44u);
            for (i32 i = s(record_group + 0xc) - 2; i >= 0; --i)
                copy_vertex(created + static_cast<u32>(i) * 0x44u, w(record_group) + static_cast<u32>(i) * 0x44u);
            if (source) {
                const u32 slot = created + static_cast<u32>(s(record_group + 0xc)) * 0x44u - 0x44u;
                put(slot + 0x2c, w(source + 0x2c));
                put(slot + 0x38, w(source + 0x38));
            }
            release(w(record_group));
            put(record_group, created);
        } else if (source) {
            const u32 slot = w(record_group) + static_cast<u32>(count) * 0x44u - 0x44u;
            put(slot + 0x2c, w(source + 0x2c));
            put(slot + 0x38, w(source + 0x38));
        }
        return s(record_group + 0xc) - 1;
    }
    // 100ec9a0 incl. decoded returning-free continuation.
    u32 grow_triangles(u32 record_group, i32 extra) {
        u32 existing = w(record_group + 0x14);
        for (const u32 offset : {0x3cu, 0x40u, 0x44u})
            if (s(record_group + offset) > 0) existing += w(record_group + offset);
        const u32 total = static_cast<u32>(extra) + existing;
        const u32 created = heap(saturate(std::uint64_t(total) * 0x2cu));
        for (u32 i = 0; i != total; ++i) {
            const u32 record = created + i * 0x2cu;
            for (u32 offset = 0; offset <= 0x20; offset += 4) put<i32>(record + offset, -1);
            put<i32>(record + 0x24, 0);
            put<i32>(record + 0x28, 0);
        }
        if (existing != 0) {
            std::memcpy(at(created), at(w(record_group + 4)), existing * 0x2cu);
            release(w(record_group + 4));
        }
        put(record_group + 4, created);
        put(record_group + 0x48, created);
        return created + existing * 0x2cu;
    }
    // 100ecb40: identical IDs, else both nonnegative and FUCOMPP-equal u and v.
    static bool uv_equal(i32 a, i32 b, u32 record_group) {
        if (a == b) return true;
        if (a < 0 || b < 0) return false;
        if (a >= s(record_group + 0x18) || b >= s(record_group + 0x18))
            fault("100ecb40 would read beyond the group UV array");
        const u32 uvs = w(record_group + 8);
        return get<float>(uvs + static_cast<u32>(a) * 8u) == get<float>(uvs + static_cast<u32>(b) * 8u) &&
               get<float>(uvs + static_cast<u32>(a) * 8u + 4u) == get<float>(uvs + static_cast<u32>(b) * 8u + 4u);
    }
    // 100e6f90 (machine order): per corner, claim or walk/extend duplicate chain.
    void resolve(const void* positions, const void* uvs, void* output, u32 set, u32 record_group) {
        for (u32 k = 0; k != 3; ++k) {
            i32 id, uv_id;
            std::memcpy(&id, static_cast<const std::byte*>(positions) + k * 4, 4);
            std::memcpy(&uv_id, static_cast<const std::byte*>(uvs) + k * 4, 4);
            u32 record = w(record_group) + static_cast<u32>(id) * 0x44u;
            i32 primary = id;
            if (s(record + 0x40) >= 0) primary = s(record + 0x40);
            const u32 slot = set * 0xcu;
            bool matched = false;
            while (get<u8>(record + slot + 0x28) != 0) {
                if (uv_equal(s(record + slot + 0x2c), uv_id, record_group)) { matched = true; break; }
                const u32 link = record + (set * 3u + 0xcu) * 4u;
                id = s(link);
                if (id < 1) {
                    id = s(record_group + 0xc);
                    put(link, id);
                    append_vertex(record_group, record);
                }
                record = w(record_group) + static_cast<u32>(id) * 0x44u;
            }
            if (!matched) {
                put<u8>(record + slot + 0x28, 1);
                put(record + 0x40, primary);
                put(record + slot + 0x2c, uv_id);
            }
            std::memcpy(static_cast<std::byte*>(output) + k * 4, &id, 4);
        }
    }

    // 100e8830 (MDLxR path). false = LAB_100e8adc.
    bool prepare() {
        if (reader_.groups <= 0) return false;
        ld_ = heap(0x84);                                        // 100ecac0
        put<u32>(ld_, 0);
        for (u32 offset = 4; offset < 0x84; offset += 4) put<u32>(ld_ + offset, 0);
        for (const u32 offset : {0x20u, 0x24u, 0x28u, 0x54u, 0x58u, 0x5cu, 0x70u, 0x7cu}) put<i32>(ld_ + offset, -1);
        for (const u32 offset : {0x40u, 0x44u, 0x48u}) put<u32>(ld_ + offset, 0x3f800000u);
        put<u8>(ld_ + 0x3c, 1);
        put<i32>(ld_ + 0x80, 2);
        const u32 start = reader_.tell();
        if (!reader_.skip_bones()) return false;
        {
            const u32 count = static_cast<u32>(reader_.groups);
            const u32 bytes = saturate(std::uint64_t(count) * 0x50u);
            const u32 block = heap(bytes > 0xfffffffbu ? UINT32_MAX : bytes + 4u); // new[] cookie
            put(block, count);
            for (u32 i = 0; i != count; ++i) {                    // 100ec960
                const u32 record = block + 4u + i * 0x50u;
                for (u32 offset = 0; offset <= 0x20; offset += 4) put<u32>(record + offset, 0);
                for (u32 offset = 0x2c; offset <= 0x38; offset += 4) put<u32>(record + offset, 0);
                put<u32>(record + 0x48, 0);
                put<u32>(record + 0x4c, 0);
                for (const u32 offset : {0x3cu, 0x40u, 0x44u}) put<i32>(record + offset, -1);
            }
            put(ld_ + 4, block + 4u);
        }
        put(ld_ + 0x38, reader_.tell());
        i32 sets = 1;
        for (i32 index = 0; index < reader_.groups; ++index) {
            const u32 previous = index == 0 ? 0u : group(index - 1);
            const u32 current = group(index);
            i32 level = 0;
            u8 kind = 0;
            i32 extent = 0, skin_count = 0, uv_count = 0, triangle_count = 0, vertex_count = 0, frame_count = 0;
            put(current + 0x20, reader_.tell());
            if (!reader_.group_header(kind, extent)) return false;
            if (kind != 1 && !reader_.skip_group()) return false;
            reader_.counts(skin_count, uv_count, triangle_count, vertex_count, frame_count);
            if (index == 0) {
                for (i32 i = 0; i < reader_.skins; ++i) {
                    u8 skin_kind = 0;
                    if (!reader_.skin_header(skin_kind) || !reader_.skin_body()) return false;
                }
                put(ld_ + 0xc, skin_count);
                put(ld_ + 0x18, frame_count);
                u32 entries = 0;
                if (frame_count >= 1) {
                    entries = heap(saturate(std::uint64_t(static_cast<u32>(frame_count)) * 8u));
                    for (i32 i = 0; i != frame_count; ++i) {             // 100ecab0
                        put<u32>(entries + static_cast<u32>(i) * 8u, 0);
                        put<u32>(entries + static_cast<u32>(i) * 8u + 4u, 0);
                    }
                }
                put(ld_ + 8, entries);
            } else if (!reader_.skip_skins()) return false;
            put(current + 0x1c, w(ld_ + 0x10));
            put(current + 0x34, previous ? w(previous + 0x34) + w(previous + 0x2c) : 0u);
            put(current + 0x38, previous ? w(previous + 0x38) + w(previous + 0x30) : 0u);
            bool complete;
            if (triangle_count == 0) {
                if (!reader_.skip_uvs() || !reader_.skip_triangles() || !reader_.skip_vertices()) return false;
                complete = reader_.skip_frames();
            } else if (uv_count == 0) {
                if (!reader_.skip_uvs()) return false;
                allocate_vertices(current, vertex_count);
                grow_triangles(current, triangle_count);
                put(current + 0x14, triangle_count);
                for (i32 t = 0; t < triangle_count; ++t) {
                    std::array<i32, 11> out{};
                    out[6] = -1;
                    out[10] = -1;
                    if (!reader_.triangle_record(out, true)) return false;
                    const u32 record = w(current + 4) + static_cast<u32>(t) * 0x2cu;
                    put(record, out[0]);
                    put(record + 4, out[1]);
                    put(record + 8, out[2]);
                    put(record + 0x24, out[6]);
                    put(record + 0x28, out[10]);
                    if (out[10] > -1 && level < 2) level = 2;
                }
                for (i32 v = 0; v < vertex_count; ++v) {
                    const u32 record = w(current) + static_cast<u32>(v) * 0x44u;
                    if (!reader_.base_vertex(at(record), at(record + 4), at(record + 8), at(record + 0x24))) return false;
                    if (!reader_.base_normal(record)) put<u8>(ld_ + 0x3c, 0);
                    put(record + 0x40, v);
                }
                complete = reader_.skip_frames();
            } else {
                allocate_vertices(current, vertex_count);
                grow_triangles(current, triangle_count);
                put(current + 0x14, triangle_count);
                const u32 uvs = heap(saturate(std::uint64_t(static_cast<u32>(uv_count)) * 8u));
                for (i32 i = 0; i < uv_count; ++i) {                     // 100e6d80
                    fzero(at(uvs + static_cast<u32>(i) * 8u + 4u));
                    fzero(at(uvs + static_cast<u32>(i) * 8u));
                }
                put(current + 8, uvs);
                put(current + 0x18, uv_count);
                for (i32 i = 0; i < uv_count; ++i)
                    reader_.uv_pair(at(uvs + static_cast<u32>(i) * 8u), at(uvs + static_cast<u32>(i) * 8u + 4u));
                i32 distinct = 0;
                for (i32 t = 0; t < triangle_count; ++t) {
                    std::array<i32, 11> out{};
                    out[3] = out[4] = out[5] = out[6] = out[7] = out[8] = out[9] = out[10] = -1;
                    if (!reader_.triangle_record(out, true)) return false;
                    const u32 record = w(current + 4) + static_cast<u32>(t) * 0x2cu;
                    for (u32 i = 0; i != 3; ++i) {
                        put(record + 0xc + i * 4, out[3 + i]);
                        put(record + 0x18 + i * 4, out[7 + i]);
                    }
                    put(record + 0x24, out[6]);
                    put(record + 0x28, out[10]);
                    if (out[7] > -1 && out[8] > -1 && out[9] > -1 &&
                        out[7] != out[8] && out[7] != out[9] && out[8] != out[9]) ++distinct;
                    if ((out[10] > -1 || distinct > 0) && level < 2) level = 2;
                    resolve(out.data(), out.data() + 3, at(record), 0, current);
                }
                if (level > 1 && distinct != 0)
                    for (i32 t = 0; t < triangle_count; ++t) {
                        const u32 record = w(current + 4) + static_cast<u32>(t) * 0x2cu;
                        resolve(at(record), at(record + 0x18), at(record), 1, current);
                    }
                for (i32 v = 0; v < vertex_count; ++v) {
                    const u32 record = w(current) + static_cast<u32>(v) * 0x44u;
                    if (s(record + 0x40) == -1) put(record + 0x40, v);
                    if (!reader_.base_vertex(at(record), at(record + 4), at(record + 8), at(record + 0x24))) return false;
                    if (!reader_.base_normal(record)) put<u8>(ld_ + 0x3c, 0);
                    fmove(record + 0xc, record);
                    fmove(record + 0x10, record + 4);
                    fmove(record + 0x14, record + 8);
                }
                put(current + 0x30, w(current + 0xc) - w(current + 0x2c));
                complete = reader_.skip_frames();
            }
            if (!complete) return false;
            put(current + 0x48, w(current + 4));
            put(current + 0x4c, w(current + 0x14));
            put(ld_ + 0x10, w(ld_ + 0x10) + w(current + 0xc));
            put(ld_ + 0x14, w(ld_ + 0x14) + w(current + 0x14));
            put(ld_ + 0x1c, w(ld_ + 0x1c) + w(current + 0x2c));
            if (sets < level) sets = level;
        }
        if (reader_.has_entity() && !additional_sets(sets)) return false;
        reader_.seek(start);                                       // MDLxR+0c
        reader_.reset();                                           // 100eb3c0
        put<i32>(ld_ + 0x54, -1);
        put<i32>(ld_ + 0x58, -1);
        put<i32>(ld_ + 0x5c, -1);
        fzero(at(ld_ + 0x60));
        put(ld_ + 0x80, sets);
        return true;
    }
    void allocate_vertices(u32 current, i32 count) {
        const u32 vertices = heap(saturate(std::uint64_t(static_cast<u32>(count)) * 0x44u));
        for (u32 i = 0; i != static_cast<u32>(count); ++i) construct_vertex(vertices + i * 0x44u);
        put(current, vertices);
        put(current + 0x10, count);
        put(current + 0xc, count);
        put(current + 0x2c, count);
    }
    // 100e8830 entity-lump additional triangle sets (machine 100e9180..).
    bool additional_sets(i32 sets) {
        u32 stored = 0;
        i32 kind = 0, count = 0;
        // Stale-preserving triangle locals: unread positions keep prior values.
        std::array<i32, 11> out{};
        if (!reader_.next_chunk(kind, count)) return true;
        do {
            if (kind == 1) {
                for (i32 c = 0; c < count; ++c) {
                    i32 index = -1, set_count = 0;
                    if (!reader_.chunk_group(index, set_count)) return false;
                    u32 target = 0;
                    bool accept = false;
                    if (index > -1 && index < reader_.groups && w(group(index) + 0x14) != 0) {
                        target = group(index);
                        accept = true;
                    }
                    for (i32 set = 0; set < set_count; ++set) {
                        float ignored = 0.f;
                        i32 triangles = 0;
                        if (!reader_.chunk_set(ignored, triangles)) return false;
                        if (set > 2) accept = false;
                        u32 records = 0;
                        if (accept) {
                            if (triangles != 0) records = grow_triangles(target, triangles);
                            put(target + 0x3c + static_cast<u32>(set) * 4u, triangles);
                            if (s(ld_ + 0x50) <= set) put(ld_ + 0x50, set + 1);
                        }
                        i32 distinct = 0;
                        for (i32 t = 0; t < triangles; ++t) {
                            for (std::size_t i = 3; i != 11; ++i) out[i] = -1;
                            reader_.triangle_record(out, false);
                            if (records) {
                                const u32 record = records + static_cast<u32>(t) * 0x2cu;
                                for (u32 i = 0; i != 3; ++i) {
                                    put(record + i * 4, out[i]);
                                    put(record + 0xc + i * 4, out[3 + i]);
                                    put(record + 0x18 + i * 4, out[7 + i]);
                                }
                                put(record + 0x24, out[6]);
                                put(record + 0x28, out[10]);
                                if (out[7] > -1 && out[8] > -1 && out[9] > -1 &&
                                    out[7] != out[8] && out[7] != out[9] && out[8] != out[9]) ++distinct;
                                resolve(out.data(), out.data() + 3, at(record), 0, target);
                                ++stored;
                            }
                        }
                        if (sets > 1 && distinct != 0)
                            for (i32 t = 0; t < triangles; ++t) {
                                const u32 record = records + static_cast<u32>(t) * 0x2cu;
                                resolve(at(record), at(record + 0x18), at(record), 1, target);
                            }
                    }
                    if (target) put(target + 0x30, w(target + 0xc) - w(target + 0x2c));
                }
            } else reader_.skip_chunk();
        } while (reader_.next_chunk(kind, count));
        if (stored != 0) {
            put<u32>(ld_ + 0x10, 0);
            for (i32 index = 0; index < reader_.groups; ++index) {
                const u32 previous = index == 0 ? 0u : group(index - 1);
                const u32 current = group(index);
                put(current + 0x1c, w(ld_ + 0x10));
                put(current + 0x34, previous ? w(previous + 0x34) + w(previous + 0x2c) : 0u);
                put(current + 0x38, previous ? w(previous + 0x38) + w(previous + 0x30) : 0u);
                put(ld_ + 0x10, w(ld_ + 0x10) + w(current + 0xc));
            }
        }
        return true;
    }

    // 100e74e0 (MDLxR path).
    bool first_group(u8& kind) {
        if (!ld_ || s(ld_ + 0x20) != -1) return false;
        i32 extent = 0;
        if (!reader_.group_header(kind, extent)) return false;
        put<i32>(ld_ + 0x20, 0);
        while (kind != 1) {
            if (!reader_.skip_group()) return false;
            put(ld_ + 0x20, s(ld_ + 0x20) + 1);
            if (s(ld_ + 0x20) >= reader_.groups) return false;
            if (!reader_.group_header(kind, extent)) return false;
        }
        kind = 1;
        put<i32>(ld_ + 0x24, -1);
        put<i32>(ld_ + 0x28, -1);
        return true;
    }
    // 100e79c0.
    i32 additional_sum() {
        if (!w(ld_ + 0x50) || reader_.groups <= 0) return 0;
        i32 sum = 0;
        for (i32 index = 0; index < reader_.groups; ++index) {
            const u32 record = group(index);
            i32 value = s(record + 0x14);
            if (s(record + 0x3c) >= 0) value = s(record + 0x3c);
            sum += value;
            if (s(record + 0x40) >= 0) value = s(record + 0x40);
            sum += value;
            sum += s(record + 0x44) < 0 ? value : s(record + 0x44);
        }
        return sum;
    }
    // 100e7a20.
    i32 next_level() {
        if (!w(ld_ + 0x50) || s(ld_ + 0x4c) >= 3) return 0;
        i32 sum = 0;
        for (i32 index = 0; index < reader_.groups; ++index) {
            const u32 record = group(index);
            i32 level = s(ld_ + 0x4c);
            while (s(record + 0x3c + static_cast<u32>(level) * 4u) < 0 && level > 0) --level;
            const i32 count = s(record + 0x3c + static_cast<u32>(level) * 4u);
            if (count > 0) {
                put(record + 0x4c, count);
                u32 pointer = w(record + 4) + w(record + 0x14) * 0x2cu;
                for (i32 j = 0; j < level; ++j) pointer += w(record + 0x3c + static_cast<u32>(j) * 4u) * 0x2cu;
                put(record + 0x48, pointer);
            } else if (count == 0) {
                put<u32>(record + 0x48, 0);
                put<u32>(record + 0x4c, 0);
            } else {
                put(record + 0x48, w(record + 4));
                put(record + 0x4c, w(record + 0x14));
            }
            sum += s(record + 0x4c);
        }
        if (sum != 0) {
            put<i32>(ld_ + 0x24, -1);
            put<i32>(ld_ + 0x20, 0);
        }
        put(ld_ + 0x4c, s(ld_ + 0x4c) + 1);
        return sum;
    }
    // 100e7610.
    i32 expanded_index(i32 id, u32 record_group) const {
        if (s(w(record_group) + static_cast<u32>(id) * 0x44u + 0x40u) == id) return s(record_group + 0x34) + id;
        return s(record_group + 0x38) - s(record_group + 0x2c) + s(ld_ + 0x1c) + id;
    }
    // 100e76b0 (MDLxR path).
    bool next_triangle(i32& a, i32& b, i32& c) {
        for (;;) {
            const i32 index = s(ld_ + 0x20);
            if (index < 0 || index >= reader_.groups) return false;
            if (s(ld_ + 0x24) == -1) {
                put<i32>(ld_ + 0x20, 0);
                put<i32>(ld_ + 0x24, 0);
            }
            const u32 record_group = group(s(ld_ + 0x20));
            const i32 t = s(ld_ + 0x24);
            if (t < s(record_group + 0x4c)) {
                const u32 record = w(record_group + 0x48) + static_cast<u32>(t * 0x2c);
                put(ld_ + 0x24, t + 1);
                a = expanded_index(s(record), record_group);
                b = expanded_index(s(record + 4), record_group);
                c = expanded_index(s(record + 8), record_group);
                put(ld_ + 0x70, w(record + 0x24));
                put(ld_ + 0x7c, w(record + 0x28));
                return true;
            }
            put(ld_ + 0x20, s(ld_ + 0x20) + 1);
            if (s(ld_ + 0x20) >= reader_.groups) return false;
            put<i32>(ld_ + 0x24, 0);
        }
    }
    // Expanded-order cursor shared by 100e7b20 and 100e83d0; returns the current record.
    bool next_expanded(u32& record_group, u32& current, i32& ordinal, bool reset_marker) {
        for (;;) {
            const i32 index = s(ld_ + 0x20);
            if (index < 0 || index >= reader_.groups * 2) return false;
            if (reset_marker && s(ld_ + 0x28) == -1) {
                put<i32>(ld_ + 0x20, 0);
                put<i32>(ld_ + 0x28, 0);
            }
            const i32 g = s(ld_ + 0x20);
            const i32 cursor = s(ld_ + 0x28);
            if (g >= reader_.groups) {
                record_group = group(g - reader_.groups);
                if (cursor < s(record_group + 0x30)) {
                    put(ld_ + 0x28, cursor + 1);
                    ordinal = cursor + s(record_group + 0x2c);
                    break;
                }
            } else {
                record_group = group(g);
                if (cursor < s(record_group + 0x2c)) {
                    put(ld_ + 0x28, cursor + 1);
                    ordinal = cursor;
                    break;
                }
            }
            put(ld_ + 0x20, s(ld_ + 0x20) + 1);
            put<i32>(ld_ + 0x28, 0);
        }
        current = w(record_group) + static_cast<u32>(ordinal) * 0x44u;
        put(ld_ + 0x34, current);
        return true;
    }
    // ld+40..48 <- x87(primary normal); then each times B64 -1 (10194ae8).
    void emit_normal(u32 primary) {
        fmove(ld_ + 0x40, primary + 0x18);
        fmove(ld_ + 0x44, primary + 0x1c);
        fmove(ld_ + 0x48, primary + 0x20);
        asm volatile(
            "flds 0x40(%0); fldl %1; fmul %%st, %%st(1); fxch %%st(1); fstps 0x40(%0)\n\t"
            "flds 0x44(%0); fmul %%st(1), %%st; fstps 0x44(%0)\n\t"
            "fmuls 0x48(%0); fstps 0x48(%0)"
            : : "r"(at(ld_)), "m"(negative_one) : "st", "st(1)", "memory");
    }
    float uv_component(u32 record_group, i32 id, u32 offset) {
        float value;
        if (id < 0) fzero(&value);
        else {
            if (id >= s(record_group + 0x18)) fault("100e7b20 would read beyond the group UV array");
            fmove(&value, at(w(record_group + 8) + static_cast<u32>(id) * 8u + offset));
        }
        return value;
    }
    // 100e7b20 (MDLxR path).
    bool expanded_vertex(float* position, i32& binding, i32& alias) {
        u32 record_group, current;
        i32 ordinal;
        if (!next_expanded(record_group, current, ordinal, true)) return false;
        const u32 primary = w(record_group) + static_cast<u32>(s(w(ld_ + 0x34) + 0x40)) * 0x44u;
        fmove(position, at(primary));
        fmove(position + 1, at(primary + 4));
        fmove(position + 2, at(primary + 8));
        binding = s(primary + 0x24);
        emit_normal(primary);
        static constexpr std::array<std::array<u32, 3>, 4> slots{{
            {0x68u, 0x2cu, 0u}, {0x6cu, 0x2cu, 4u}, {0x74u, 0x38u, 0u}, {0x78u, 0x38u, 4u}}};
        for (const auto& [slot, id_offset, component] : slots) {
            float value = uv_component(record_group, s(current + id_offset), component);
            fmove(at(ld_ + slot), &value);
        }
        alias = primary == current ? -1 : s(current + 0x40) + s(record_group + 0x34);
        return true;
    }
    // 100e83d0 (MDLxR path).
    bool sparse_vertex(i32& index, float* position) {
        u32 record_group, current;
        i32 ordinal;
        if (!next_expanded(record_group, current, ordinal, false)) return false;
        const u32 primary = w(record_group) + static_cast<u32>(s(current + 0x40)) * 0x44u;
        fmove(position, at(primary + 0xc));
        fmove(position + 1, at(primary + 0x10));
        fmove(position + 2, at(primary + 0x14));
        emit_normal(primary);
        index = s(ld_ + 0x20) < reader_.groups ? s(ld_ + 0x28) - 1 + s(record_group + 0x34)
                                               : s(ld_ + 0x28) - 1 + s(ld_ + 0x1c) + s(record_group + 0x38);
        return true;
    }
    // 100e8590.
    bool normal(float* out) {
        if (!get<u8>(ld_ + 0x3c)) return false;
        fmove(out, at(ld_ + 0x40));
        fmove(out + 1, at(ld_ + 0x44));
        fmove(out + 2, at(ld_ + 0x48));
        return true;
    }
    // 100e8080.
    bool uv(u32 u, u32 v, i32 set) {
        fzero(at(u));
        fzero(at(v));
        if (!w(ld_ + 0x34) || set < 0 || set >= s(ld_ + 0x80)) return false;
        fmove(u, ld_ + 0x68 + static_cast<u32>(set) * 0xcu);
        fmove(v, ld_ + 0x6c + static_cast<u32>(set) * 0xcu);
        return true;
    }
    // 100e80e0: re-locates frame `target` of the group at the cursor.
    bool locate_frame(i32 target) {
        u8 kind = 0;
        i32 extent = 0, skin_count, uvs, triangles, vertices, frames;
        if (!reader_.group_header(kind, extent) || kind != 1) return false;
        reader_.counts(skin_count, uvs, triangles, vertices, frames);
        reader_.skip_skins();
        reader_.skip_uvs();
        reader_.skip_triangles();
        reader_.skip_vertices();
        for (i32 i = 0; i < target; ++i) {
            i32 replacements = 0, matrices = 0;
            if (!reader_.frame_header(replacements, matrices, nullptr)) return false;
            if ((replacements != 0 || matrices != 0) && !reader_.skip_frame_body()) return false;
        }
        return true;
    }
    // 100e81c0 (machine order).
    bool prepare_frame(char* name) {
        const u32 entry = w(ld_ + 8) + static_cast<u32>(s(ld_ + 0x2c)) * 8u;
        put<u32>(entry, 0);
        put<u32>(entry + 4, 0);
        for (i32 index = 0; index < reader_.groups; ++index) {
            const u32 record_group = group(index);
            reader_.seek(w(record_group + 0x20));
            reader_.reset();                                       // 100eb3c0
            locate_frame(s(ld_ + 0x2c));
            i32 replacements = 0, matrices = 0;
            if (!reader_.frame_header(replacements, matrices, index == 0 ? name : nullptr)) return false;
            put(entry, w(entry) + static_cast<u32>(replacements));
            put(entry + 4, w(entry + 4) + static_cast<u32>(matrices));
            for (i32 i = 0; i < s(record_group + 0xc); ++i) {
                const u32 record = w(record_group) + static_cast<u32>(i) * 0x44u;
                fmove(record + 0xc, record);
                fmove(record + 0x10, record + 4);
                fmove(record + 0x14, record + 8);
            }
            for (i32 k = 0; k < replacements; ++k) {
                i32 vertex_index = 0;
                float position[3]{}, normal_state[3]{};
                if (!reader_.frame_vertex_record(vertex_index, &position[0], &position[1], &position[2])) return false;
                reader_.frame_normal(&normal_state[0], &normal_state[1], &normal_state[2]);
                for (u32 axis = 0; axis != 3; ++axis) {
                    fmove(at(w(record_group) + static_cast<u32>(vertex_index) * 0x44u + 0xc + axis * 4), &position[axis]);
                }
                for (u32 axis = 0; axis != 3; ++axis) {
                    fmove(at(w(record_group) + static_cast<u32>(vertex_index) * 0x44u + 0x18 + axis * 4), &normal_state[axis]);
                }
            }
            put(record_group + 0x24, matrices);
            put(record_group + 0x28, reader_.tell());
        }
        if (w(entry) != 0) put(entry, w(ld_ + 0x10));
        return true;
    }
    // 100e9760 (MDLxR path).
    bool frame_counts(i32& replacements, i32& matrices, char* name) {
        if (!w(ld_ + 0x38) || s(ld_ + 0x2c) >= s(ld_ + 0x18) || s(ld_ + 0x20) >= reader_.groups * 2 ||
            !prepare_frame(name)) return false;
        const u32 entry = w(ld_ + 8) + static_cast<u32>(s(ld_ + 0x2c)) * 8u;
        put(ld_ + 0x2c, s(ld_ + 0x2c) + 1);
        replacements = s(entry);
        matrices = s(entry + 4);
        put<i32>(ld_ + 0x20, 0);
        put<i32>(ld_ + 0x28, 0);
        put<i32>(ld_ + 0x30, 0);
        return true;
    }
    // 1006cdf0 with the 1006ced0 publication state.
    void name_frame(u32 frame, const char* name) {
        char* stored = reinterpret_cast<char*>(at(frame + 0x20));
        bounded_copy(stored, name, 0x10);
        if (!last_named_) {
            name_group_ = 0;
            bounded_copy(previous_name_.data(), stored, 0x10);
            canonical_name(previous_name_.data());
            put(frame + 4, name_group_);
        } else {
            std::array<char, 20> local{};
            bounded_copy(local.data(), stored, 0x10);
            canonical_name(local.data());
            if (memory_.platform().stricmp(local.data(), previous_name_.data()) != 0) {
                name_group_ = h(g_ + 6);
                bounded_copy(previous_name_.data(), local.data(), 0x10);
            }
            put(frame + 4, name_group_);
        }
        last_named_ = frame;
    }
    // 1006ced0.
    u32 vertex_frame(u32 count, const char* site) {
        const u32 frame = arena(count * 0x38u + 0x34u, site);
        put(w(g_) + static_cast<u32>(h(g_ + 6)) * 4u, frame);
        put<std::int16_t>(g_ + 6, static_cast<std::int16_t>(h(g_ + 6) + 1));
        return frame;
    }
    // 1006f850 extent publication only; texture/material receivers are not materialized.
    void texture_extent(u8 kind, u32 pixels, i32 width, i32 height, i32 depth) {
        std::array<std::uint32_t, 2> extent{};
        switch (kind & 7u) {
        case 1: return;
        case 7: {
            std::string name;
            for (u32 cursor = pixels;; ++cursor) {
                const char c = reader_.field<char>(cursor);
                if (!c) break;
                name.push_back(c);
            }
            extent = input_.external_skin_dimensions(name);
            break;
        }
        case 6:
            extent = input_.embedded_dds_dimensions(std::span<const std::uint8_t>(
                static_cast<const std::uint8_t*>(reader_.bytes(pixels, static_cast<u32>(width))),
                static_cast<u32>(width)));
            break;
        default: {
            u32 bytes = static_cast<u32>(width) * static_cast<u32>(height) * static_cast<u32>(depth);
            if (kind & 8u) {
                const i32 base = static_cast<i32>(bytes);
                bytes += static_cast<u32>((base >> 6) + (base >> 4) + (base >> 2));
            }
            if (bytes == 0) return;
            extent = {static_cast<u32>(width), static_cast<u32>(height)};
        }
        }
        if (texture_width_ == 0) {
            texture_width_ = static_cast<i32>(extent[0]);
            texture_height_ = static_cast<i32>(extent[1]);
        }
    }
    // 10070660 skin loop (10070993..): reader cursor, kinds and extents only.
    void skins(i32 count) {
        texture_width_ = 0;
        for (i32 i = 0; i < count; ++i) {
            u8 kind = 0;
            if (!reader_.skin_header(kind)) fault("skin header reader failed (source reports 0x516 and continues)");
            i32 width = 0, height = 0, depth = 0;
            u8 mipmapped = 0;
            reader_.skin_dims(width, height, depth, mipmapped);
            if ((kind & 7u) != 1u && width > 0) {                       // kind 1: G+14 copy (not kept)
                u32 pixels = 0;
                if (!reader_.skin_pixels(&pixels, false, false, false))
                    fault("skin pixel reader failed before 1006f850 (stale source pointer)");
                texture_extent(kind, pixels, width, height, depth);
            }
            if (kind & 0x30u) {
                if (kind & 0x10u) reader_.material_record();
                if (kind & 0x20u) {
                    i32 effect = 0;
                    reader_.effect_count(effect);
                    if (effect > 0) reader_.effect_bytes();
                }
            }
        }
    }
    void triangles(i32 expanded_total, i32 main_total) {
        const u32 remapped = arena(static_cast<u32>(s(g_ + 0x64)) * 6u, "10070bb0 G+60");
        put(g_ + 0x60, remapped);
        const u32 expanded = arena(static_cast<u32>(expanded_total) * 6u, "10070bc8 G+5c");
        put(g_ + 0x5c, expanded);
        const u32 materials = arena(static_cast<u32>(expanded_total) * 4u, "10070be0 G+74");
        put(g_ + 0x74, materials);
        const u32 expanded_end = expanded + static_cast<u32>(expanded_total) * 6u;
        u32 cursor = expanded, material_cursor = materials;
        i32 a = 0, b = 0, c = 0;
        bool seen = false;
        auto store = [&](bool clamp) {
            if (!next_triangle(a, b, c) && !seen)
                fault("100e76b0 exhausted before any triangle (source stores uninitialized locals)");
            seen = true;
            i32 material = -1;
            if (s(ld_ + 0x80) > 0) material = s(ld_ + 0x70);                       // 100e7980(.,0)
            if (cursor + 6u > expanded_end) fault("expanded triangle IDs would overrun G+5c");
            put(cursor, static_cast<u16>(a));
            put(cursor + 2, static_cast<u16>(b));
            put(cursor + 4, static_cast<u16>(c));
            cursor += 6;
            if (clamp && material < 0) material = 0;
            put(material_cursor, material);
            material_cursor += 4;
        };
        for (i32 t = 0; t < s(g_ + 0x64); ++t) store(true);
        if (expanded_total != main_total) {
            i32 count = next_level();
            while (count > 0 && get<u8>(g_ + 0x81) < 3) {
                put(g_ + 0x68 + static_cast<u32>(get<u8>(g_ + 0x81)) * 4u, count);
                put<u8>(g_ + 0x81, static_cast<u8>(get<u8>(g_ + 0x81) + 1));
                for (; count != 0; --count) store(false);
                count = next_level();
            }
        }
    }
    void vertices() {
        double u_scale = 1.0, v_scale = 1.0;
        if (texture_width_ != 0) {
            u_scale = extent_ratio(texture_width_);
            v_scale = extent_ratio(texture_height_);
        }
        u32 record = w(g_ + 0x1c);
        for (i32 i = 0; i < s(g_ + 0x44); ++i, record += 0x38u) {
            float position[3], normal_out[3];
            i32 binding = 0, alias = 0;
            if (!expanded_vertex(position, binding, alias)) fault("100e7b20 exhausted before G+44 expanded vertices");
            fmove(at(record), &position[0]);
            fmove(at(record + 4), &position[1]);
            fmove(at(record + 8), &position[2]);
            if (normal(normal_out)) {
                fmove(at(record + 0xc), &normal_out[0]);
                fmove(at(record + 0x10), &normal_out[1]);
                fmove(at(record + 0x14), &normal_out[2]);
            } else put(type_, w(type_) | 0x2000u);
            uv(record + 0x18, record + 0x1c, 0);
            asm volatile("flds (%0); fmull %2; fstps (%0)\n\tflds (%1); fmull %3; fstps (%1)"
                         : : "r"(at(record + 0x18)), "r"(at(record + 0x1c)), "m"(u_scale), "m"(v_scale)
                         : "st", "memory");
            uv(record + 0x20, record + 0x24, 1);
            std::uint16_t status;
            asm volatile("fldz; fcoms (%1); fnstsw %%ax; testb $0x44, %%ah; jp 1f\n\t"
                         "fcomps (%2); fnstsw %%ax; testb $0x44, %%ah; jp 2f\n\t"
                         "xorw %%ax, %%ax; jmp 3f\n"
                         "1: fstp %%st(0)\n"
                         "2: movw $1, %%ax\n"
                         "3: movw %%ax, %0"
                         : "=m"(status) : "r"(at(record + 0x20)), "r"(at(record + 0x24))
                         : "ax", "cc", "st", "memory");
            if (status == 0) {
                fmove(record + 0x20, record + 0x18);
                fmove(record + 0x24, record + 0x1c);
            } else put(type_, w(type_) | 0x1000u);
            put(record + 0x28, binding);
            put(record + 0x2c, alias);
            put<i32>(record + 0x30, -1);
            if (alias != -1) {
                if (s(g_ + 0x40) == 0) put(g_ + 0x40, i);
                u32 tail = w(g_ + 0x1c) + static_cast<u32>(alias) * 0x38u;
                while (s(tail + 0x30) != -1) tail = w(g_ + 0x1c) + w(tail + 0x30) * 0x38u;
                put(tail + 0x30, i);
            }
        }
        if (s(g_ + 0x40) == 0) put(g_ + 0x40, w(g_ + 0x44));
        const u32 base = w(g_ + 0x1c);
        for (i32 k = 0; k < s(g_ + 0x64) * 3; ++k) {
            u16 id = get<u16>(w(g_ + 0x5c) + static_cast<u32>(k) * 2u);
            if (s(base + static_cast<u32>(id) * 0x38u + 0x2c) != -1)
                id = get<u16>(base + static_cast<u32>(id) * 0x38u + 0x2c);
            put(w(g_ + 0x60) + static_cast<u32>(k) * 2u, id);
        }
    }
    // 10070660 bone table (100707c8..10070847); G+0c/G+08 publish only with DAT_101e130c&2.
    void bone_table() {
        const i32 count = reader_.bones;
        const u32 table = arena(static_cast<u32>(count) * 0x24u, "100707d1 bone table");
        if (input_.engine_flags & 2u) {
            put(g_ + 0xc, table);
            put<std::int16_t>(g_ + 8, static_cast<std::int16_t>(count));
        }
        for (i32 i = 0; i < count; ++i) {
            const u32 record = table + static_cast<u32>(i) * 0x24u;
            i32 parent = 0;
            if (!reader_.bone_record(parent, at(record), at(record + 4), at(record + 8),
                                     reinterpret_cast<char*>(at(record + 0x10))))
                fault("100e7330 bone reader failed (source reports 0x516 and stores a stale parent)");
            put(record + 0xc, parent);
        }
    }
    // 100e85d0 (MDLxR path): matrices of the prepared frame, group by group.
    bool matrix_entry(i32& index, void* matrix) {
        for (;;) {
            if (s(ld_ + 0x20) >= reader_.groups) put<i32>(ld_ + 0x20, 0);
            const u32 record_group = group(s(ld_ + 0x20));
            if (s(ld_ + 0x30) == 0) reader_.seek(w(record_group + 0x28));
            if (s(ld_ + 0x30) < s(record_group + 0x24)) {
                if (!reader_.matrix_record(index, matrix)) return false;
                put(ld_ + 0x30, s(ld_ + 0x30) + 1);
                return true;
            }
            put(ld_ + 0x20, s(ld_ + 0x20) + 1);
            put<i32>(ld_ + 0x30, 0);
            if (s(ld_ + 0x20) >= reader_.groups) return false;
        }
    }
    u32 deformer_group(i32 index) const {
        if (index < 0 || index >= reader_.groups) fault("100e86d0 deformer group beyond the ld_stc group records");
        return group(index);
    }
    // 100e7640: next working duplicate of `vertex` after the ld+64 cursor.
    i32 next_duplicate(i32 vertex, u32 record_group) {
        if (vertex < 0 || vertex >= s(record_group + 0x2c)) return -1;
        i32 candidate = static_cast<i32>(w(ld_ + 0x64) + w(record_group + 0x2c));
        if (candidate >= s(record_group + 0xc)) return -1;
        for (;;) {
            if (s(w(record_group) + static_cast<u32>(candidate) * 0x44u + 0x40u) == vertex) {
                const u32 result = w(record_group + 0x38) + w(ld_ + 0x1c) - w(record_group + 0x2c) +
                                   static_cast<u32>(candidate);
                put(ld_ + 0x64, w(ld_ + 0x64) + 1u);
                return static_cast<i32>(result);
            }
            put(ld_ + 0x64, w(ld_ + 0x64) + 1u);
            if (++candidate >= s(record_group + 0xc)) return -1;
        }
    }
    // 100e86d0: one (expanded vertex, weight) of authored bone `index`; every
    // working duplicate of a weighted source vertex repeats its cached weight.
    bool bone_weight(i32 index, i32& vertex, float* weight) {
        if (!ld_ || index < 0) return false;
        if (s(ld_ + 0x54) == index && s(ld_ + 0x58) >= 0 && s(ld_ + 0x5c) >= 0) {
            vertex = next_duplicate(s(ld_ + 0x5c), deformer_group(s(ld_ + 0x58)));
            if (vertex >= 0) {
                fmove(weight, at(ld_ + 0x60));
                return true;
            }
            put<i32>(ld_ + 0x54, -1);
            put<i32>(ld_ + 0x5c, -1);
            fzero(at(ld_ + 0x60));
            put<u32>(ld_ + 0x64, 0);
        }
        if (!reader_.bone_weight(index, ld_ + 0x58, ld_ + 0x5c, ld_ + 0x60)) return false;
        const u32 record_group = deformer_group(s(ld_ + 0x58));
        const i32 id = s(ld_ + 0x5c);
        if (id < 0 || id >= s(record_group + 0xc)) fault("100e7610 weight vertex beyond the group working vertices");
        vertex = expanded_index(id, record_group);
        fmove(weight, at(ld_ + 0x60));
        put(ld_ + 0x54, index);
        put<u32>(ld_ + 0x64, 0);
        return true;
    }
    // 10071303..100713dc: descending four-lane insertion (laterbone wins exact ties).
    void insert_weight(i32 vertex, i32 index, const float& weight) {
        const u32 records = w(g_ + 0x10);
        const u32 record = records + (static_cast<u32>(vertex) << 5);
        auto lane = [&](u32 i) {
            const u32 address = record + i * 4u;
            if (address < records || address - records >= (w(g_ + 0x44) << 5))
                fault("10071315 weight lane read outside the G+10 records");
            return at(address);
        };
        u32 i = 0;
        if (!parity_taken(fcom_status(lane(0), &weight), 5)) {     // weight < lane0
            do ++i;                                                  // unbounded raw lane scan
            while (((fcom_status(&weight, lane(i)) >> 8) & 0x41) == 0);
            if (i >= 4) return;
        }
        if (!parity_taken(fzero_status(lane(i)), 5)) {              // 0 < lane i: shift
            for (u32 j = 3; j > i; --j) {
                fmove(lane(j), lane(j - 1));
                put(record + 0x10 + j * 4u, w(record + 0x10 + (j - 1) * 4u));
            }
        }
        put(record + 0x10 + i * 4u, index);
        fmove(lane(i), &weight);
    }
    // 1007141b..10071516: float32 sum of K lanes against B64 10194d00.
    void normalize_weights() {
        static constexpr double threshold = std::bit_cast<double>(0x3f1a36e2e0000000ull);
        for (i32 v = 0; v < s(g_ + 0x44); ++v) {
            const u32 count = get<u8>(g_ + 0x82);
            const u32 record = w(g_ + 0x10) + static_cast<u32>(v) * 0x20u;
            float sum;
            fzero(&sum);
            for (u32 i = 0; i < count; ++i) fsum(&sum, &sum, at(record + i * 4u));
            if ((fcom_double_status(&sum, &threshold) >> 8) & 0x41) {
                put<u32>(record, 0x3f800000u);
                put(record + 0x10, w(w(g_ + 0x1c) + static_cast<u32>(v) * 0x38u + 0x28u));
                continue;
            }
            for (u32 i = 0; i != 4; ++i) {
                if (get<u8>(g_ + 0x82) > i) fdiv_store(at(record + i * 4u), &sum);
                else put<u32>(record + i * 4u, 0);
            }
        }
    }
    // 10071252..10071516 (DAT_101e130c&0x1000000, first authored frame only).
    void bind_weights(i32 matrices) {
        const u8 queried = static_cast<u8>(reader_.influences()); // 100e87e0 -> 100ec820
        put<u8>(g_ + 0x82, queried);
        const i32 limit = input_.bone_weight_limit_raw >> 10;
        if (static_cast<i32>(queried) > limit) put<u8>(g_ + 0x82, static_cast<u8>(limit));
        if (get<u8>(g_ + 0x82) > 4) put<u8>(g_ + 0x82, 4);
        if (get<u8>(g_ + 0x82) <= 1) return;
        put(g_ + 0x10, arena(w(g_ + 0x44) << 5, "100712c0 G+10 weights"));
        for (i32 index = 0; index < matrices; ++index) {
            i32 vertex = 0;
            float weight = 0.f;
            while (bone_weight(index, vertex, &weight)) insert_weight(vertex, index, weight);
        }
        normalize_weights();
    }
    // 100711ad..10071250: matrix frame registered in the G+00 list.
    u32 matrix_frame(i32 index, i32 matrices, const char* name) {
        const u32 frame = arena(static_cast<u32>(matrices) * 0x44u + 0x34u, "100711bd matrix frame");
        put(w(g_) + static_cast<u32>(h(g_ + 6)) * 4u, frame);
        put<std::int16_t>(g_ + 6, static_cast<std::int16_t>(h(g_ + 6) + 1));
        put(frame, matrices);
        name_frame(frame, name);
        for (i32 k = 0; k < matrices; ++k) {
            i32 bone = 0;
            std::array<std::byte, 0x40> matrix;
            if (!matrix_entry(bone, matrix.data()))
                fault("100e85d0 matrix reader failed (source copies stale bone/matrix locals)");
            const u32 entry = frame + 0x34u + static_cast<u32>(k) * 0x44u;
            put(entry, bone);
            std::memcpy(at(entry + 4), matrix.data(), matrix.size()); // REP MOVSD
        }
        if ((input_.engine_flags & 0x1000000u) && index == 0) bind_weights(matrices);
        return frame;
    }
    void frames(i32 count) {
        u32 current = w(w(g_)); // base frame registered by 1006ced0
        std::array<char, 20> name{}; // 10070660 local_24 persists across frames
        for (i32 index = 0; index < count; ++index) {
            i32 replacements = 0, matrices = 0;
            frame_counts(replacements, matrices, name.data());
            if (index == 0 && replacements == 0 && matrices == 0) name_frame(current, name.data());
            if (matrices != 0) current = matrix_frame(index, matrices, name.data());
            if (replacements == 0 && !(index > 0 && matrices == 0)) continue;
            if (w(current) != 0) {
                // 1007154c: after a matrix frame the sparse records are consumed and discarded.
                for (i32 k = 0; k < replacements; ++k) {
                    i32 ignored_index = 0;
                    float ignored_position[3]{}, ignored_normal[3]{};
                    sparse_vertex(ignored_index, ignored_position);
                    normal(ignored_normal);
                }
                continue;
            }
            const u32 created = vertex_frame(w(g_ + 0x44), "100715a2 vertex frame");
            current = created;
            std::memcpy(at(created + 0x34), at(w(g_ + 0x1c)), w(g_ + 0x44) * 0x38u);
            name_frame(created, name.data());
            put<std::int16_t>(g_ + 4, static_cast<std::int16_t>(h(g_ + 4) + 1));
            for (i32 k = 0; k < replacements; ++k) {
                i32 vertex_index = 0;
                float position[3]{}, normal_out[3]{};
                if (!sparse_vertex(vertex_index, position))
                    fault("100e83d0 exhausted inside a replacement frame (source stores stale locals)");
                const u32 record = created + 0x34u + static_cast<u32>(vertex_index) * 0x38u;
                fmove(at(record), &position[0]);
                fmove(at(record + 4), &position[1]);
                fmove(at(record + 8), &position[2]);
                if (normal(normal_out)) {
                    fmove(at(record + 0xc), &normal_out[0]);
                    fmove(at(record + 0x10), &normal_out[1]);
                    fmove(at(record + 0x14), &normal_out[2]);
                } else put(type_, w(type_) | 0x2000u);
            }
        }
    }
    // 1005d200.
    void frame_bounds(i32 index) {
        const u32 list = w(g_);
        const u32 frame = w(list + static_cast<u32>(index) * 4u);
        if (!frame || w(frame) != 0) return;
        const i32 limit = h(g_ + 4) - 1;
        const i32 selected = index > limit ? limit : index;
        u32 source = w(list + static_cast<u32>(selected) * 4u) + 0x34u;
        asm volatile("flds %1; fsts 8(%0); flds %2; fsts 0x14(%0); fsts 0x18(%0); fstps 0x1c(%0); "
                     "fsts 0xc(%0); fstps 0x10(%0)"
                     : : "r"(at(frame)), "m"(bound_minimum_bits), "m"(bound_maximum_bits)
                     : "st", "st(1)", "memory");
        for (i32 i = 0; i < s(g_ + 0x40); ++i, source += 0x38u)
            bounds_pair(at(frame + 8), at(frame + 0x14), at(source));
        bounds_min(at(type_ + 0x5c), at(frame + 8));
        bounds_max(at(type_ + 0x68), at(frame + 0x14));
    }
    // 1004b720(ECX=c, EDX=d, stack out): out = c x d; raw DE E9 = FSUBP ST(1),ST(0) (ST1-ST0).
    static void cross(void* out, const void* c, const void* d) {
        asm volatile("flds 4(%1); fmuls 8(%2); flds 8(%1); fmuls 4(%2); .byte 0xde,0xe9; fstps 0(%0)\n\t"
                     "flds 8(%1); fmuls 0(%2); flds 0(%1); fmuls 8(%2); .byte 0xde,0xe9; fstps 4(%0)\n\t"
                     "flds 0(%1); fmuls 4(%2); flds 0(%2); fmuls 4(%1); .byte 0xde,0xe9; fstps 8(%0)"
                     : : "r"(out), "r"(c), "r"(d) : "st", "st(1)", "memory");
    }
    // 1004b810 -> 1004b790(ECX=v, stack 1.0f). The caller discards the ST0 length (FSTP ST0).
    void normalize(void* v) {
        float scale, length;
        asm volatile("fld1; fstps %0" : "=m"(scale) : : "st");
        asm volatile("flds 4(%1); flds 0(%1); flds 8(%1); fld %%st(1); fmulp %%st, %%st(2); fld %%st(2); "
                     "fmulp %%st, %%st(3); fxch %%st(1); faddp %%st, %%st(2); fmul %%st(0), %%st; "
                     "faddp %%st, %%st(1); fstps %0"
                     : "=m"(length) : "r"(v) : "st", "st(1)", "st(2)", "st(3)", "memory");
        long double input;
        asm volatile("flds %1; fstpt %0" : "=m"(input) : "m"(length) : "st");
        const long double root = actor_producer_sqrt(input, input_.math_runtime_mode); // 10155040
        asm volatile("fldt %1; fstps %0" : "=m"(length) : "m"(root) : "st");
        asm volatile("flds %0; fstps %0" : "+m"(length) : : "st");
        // 1004b7c5: FLDZ; FLD32 len; FUCOM ST1; FSTP ST1; JNP skips only an equal (zero) length.
        // 1004b7d6: scale = FSTP32(scale / len) (raw D8 F1), then x, y, z products.
        asm volatile("fldz; flds %1; fucom %%st(1); fnstsw %%ax; fstp %%st(1); testb $0x44, %%ah; jnp 1f\n\t"
                     "flds %0; .byte 0xd8,0xf1; fstps %0\n\t"
                     "flds 0(%2); flds %0; fld %%st(0); fmulp %%st, %%st(2); fxch %%st(1); fstps 0(%2)\n\t"
                     "fld %%st(0); fmuls 4(%2); fstps 4(%2); fmuls 8(%2); fstps 8(%2)\n"
                     "1: fstp %%st(0)"
                     : "+m"(scale) : "m"(length), "r"(v) : "ax", "cc", "st", "st(1)", "st(2)", "st(3)", "memory");
    }
    // 1005cdb0(G, index). Like the 1005d200 port, its 10235f64 G publication is not kept.
    void regenerate_normals(i32 index) {
        const u32 list = w(g_);
        const u32 frame = w(list + static_cast<u32>(index) * 4u);
        if (!frame || w(frame) != 0) return;
        const i32 limit = h(g_ + 4) - 1;
        const u32 base = w(list + static_cast<u32>(index > limit ? limit : index) * 4u) + 0x34u;
        for (i32 i = 0; i < s(g_ + 0x40); ++i)
            for (u32 axis = 0; axis != 3; ++axis)
                fmove(at(base + static_cast<u32>(i) * 0x38u + 0xcu + axis * 4u), &vector_1022dc70[axis]);
        auto difference = [](float* out, u32 minuend, u32 subtrahend) { // FLD32; FSUB32; FSTP32
            asm volatile("flds (%1); fsubs (%2); fstps (%0)"
                         : : "r"(out), "r"(at(minuend)), "r"(at(subtrahend)) : "st", "memory");
        };
        u32 ids = w(g_ + 0x60);
        for (i32 t = 0; t < s(g_ + 0x64); ++t, ids += 6u) {
            const u32 a = base + static_cast<u32>(get<u16>(ids)) * 0x38u;
            const u32 b = base + static_cast<u32>(get<u16>(ids + 2)) * 0x38u;
            const u32 c = base + static_cast<u32>(get<u16>(ids + 4)) * 0x38u;
            float first[3], second[3], face[3];
            for (u32 axis = 0; axis != 3; ++axis) difference(&first[axis], b + axis * 4u, a + axis * 4u);
            for (u32 axis = 0; axis != 3; ++axis) difference(&second[axis], c + axis * 4u, a + axis * 4u);
            cross(face, second, first);
            normalize(face);
            for (const u32 corner : {a, b, c})
                for (u32 axis = 0; axis != 3; ++axis)
                    fsum(at(corner + 0xcu + axis * 4u), at(corner + 0xcu + axis * 4u), &face[axis]);
        }
        for (i32 i = 0; i < s(g_ + 0x40); ++i) normalize(at(base + static_cast<u32>(i) * 0x38u + 0xcu));
    }
    // 1006d5e0.
    void finalize() {
        asm volatile("flds %1; fsts 0x5c(%0); flds %2; fsts 0x68(%0); fsts 0x6c(%0); fstps 0x70(%0); "
                     "fsts 0x60(%0); fstps 0x64(%0)"
                     : : "r"(at(type_)), "m"(bound_minimum_bits), "m"(bound_maximum_bits)
                     : "st", "st(1)", "memory");
        for (i32 i = 0; i < h(g_ + 4); ++i) {
            frame_bounds(i);
            if (w(type_) & 0x2000u) regenerate_normals(i);
        }
        put(type_, w(type_) & 0xffffdfffu);
        if (h(g_ + 8) != 0) {
            const i32 count = h(g_ + 6) - 1;
            put(type_ + 0x4c, count < 1 ? 1 : count);
        } else put<i32>(type_ + 0x4c, h(g_ + 6));
    }
    // 10070660 (load-flag 8 clear).
    void build() {
        file_ = heap(static_cast<u32>(input_.file.size())); // native 32-bit copy of the caller buffer
        std::memcpy(at(file_), input_.file.data(), input_.file.size());
        g_ = arena(0xa0, "10070686 G");
        put(type_ + 0x78, g_);
        // 100eb760 -> 100eb3f0 selects the MDLxR sub-reader by magic (MDL7R or MDL4R).
        const u32 size = reader_.load(file_, static_cast<u32>(input_.file.size()));
        if (size == 0) fault("MDLxR 100eb760 load returned 0; fallback readers MSXFR 100ed5c0, HMP7R and 100ea2f0 are not ported");
        if (static_cast<i32>(size) < 0) fault("100e6de0 negative size (source reports 0x516)");
        put(type_, w(type_) | 0xf4020u);
        reader_.header_counts();                                  // 100eba20 (bones, groups)
        if (!prepare()) fault("100e8830 canonical preparation failed (source continues with partial ld_stc)");
        if (reader_.bones != 0) bone_table();                    // 100e9560 bone count (local_9c)
        u8 kind = 0;
        if (!first_group(kind) || !kind) fault("100e74e0 first group search failed (source reports 0x516)");
        i32 skin_count = 0, uvs = 0, ignored_triangles = 0, ignored_vertices = 0, frame_count = 0;
        i32 additional = 0, triangle_total = 0, expanded_total = 0;
        if (s(ld_ + 0x20) == 0) {                                 // 100e9650
            reader_.counts(skin_count, uvs, ignored_triangles, ignored_vertices, frame_count);
            additional = additional_sum();
            triangle_total = s(ld_ + 0x14);
            expanded_total = s(ld_ + 0x10);
        }
        if (!(input_.engine_flags & 0x200000u)) additional = 0;
        additional += triangle_total;
        put<std::int16_t>(g_ + 0xa, static_cast<std::int16_t>(h(g_ + 0xa) + static_cast<std::int16_t>(skin_count)));
        put(g_ + 0x44, s(g_ + 0x44) + expanded_total);
        put(g_ + 0x64, s(g_ + 0x64) + triangle_total);
        put<std::int16_t>(g_ + 4, static_cast<std::int16_t>(h(g_ + 4) + static_cast<std::int16_t>(frame_count)));
        if (!(s(g_ + 0x44) < 0x10000 && s(g_ + 0x64) < 0x10000))
            fault("counts exceed 0xffff (source 0x51c; continuation depends on DAT_1022af94&0x10)");
        skins(skin_count);
        if (s(g_ + 0x64) >= 1) triangles(additional, triangle_total);
        put<std::int16_t>(g_ + 6, 0);
        put<std::int16_t>(g_ + 4, 1);
        put(g_, arena(static_cast<u32>(frame_count) * 4u + 4u, "10070ea7 frame list"));
        last_named_ = 0;
        const u32 base = vertex_frame(w(g_ + 0x44), "10070ec9 base frame");
        put(g_ + 0x1c, base + 0x34u);
        put<u32>(base + 0x20, 0x7361625fu);                       // "_bas" 10194d10
        put<u16>(base + 0x24, 0x0065u);                           // "e\0"  10194d14
        vertices();
        frames(frame_count);
        finalize();                                               // after 100e8690 reader close
    }
    // 100e6da0 -> ld_stc 100ecd50/100ecd00, then the native buffer copy.
    void destroy() noexcept {
        if (ld_) {
            const u32 records = w(ld_ + 4);
            if (records) {
                const u32 block = records - 4u;
                for (u32 i = w(block); i-- != 0;) {               // 100eca70, reverse
                    const u32 record = records + i * 0x50u;
                    for (const u32 offset : {0u, 4u, 8u}) release(w(record + offset));
                }
                release(block);
            }
            release(w(ld_ + 8));
            release(ld_);
            ld_ = 0;
        }
        release(file_);
        file_ = 0;
    }
};
} // namespace

void build_actor_canonical_model(ActorMemory& memory, const ActorCanonicalInput& input,
                                 std::vector<void*>& allocations) {
    if (!input.type_record) throw std::invalid_argument("canonical MDL build requires its type record");
    if (input.file.size() > UINT32_MAX) throw std::length_error("canonical MDL file exceeds source DWORD extent");
    Builder(memory, input, allocations).run();
}

namespace {
constexpr u32 pose_stride = 0x94;
constexpr double negative_255 = -255.0; // 10193080
constexpr double positive_255 = 255.0;  // 10192a20

// 1005b6ae..1005b74b: per axis ordered-greater maximum, then ordered-less minimum.
void deformed_bounds(void* minimum, void* maximum, const void* point) {
    asm volatile(
        "flds 0(%1); flds 0(%2); fcompp; fnstsw %%ax; testb $0x41, %%ah; jne 1f; flds 0(%2); fstps 0(%1)\n1:\n\t"
        "flds 0(%0); flds 0(%2); fcompp; fnstsw %%ax; testb $5, %%ah; jp 2f; flds 0(%2); fstps 0(%0)\n2:\n\t"
        "flds 4(%1); flds 4(%2); fcompp; fnstsw %%ax; testb $0x41, %%ah; jne 3f; flds 4(%2); fstps 4(%1)\n3:\n\t"
        "flds 4(%0); flds 4(%2); fcompp; fnstsw %%ax; testb $5, %%ah; jp 4f; flds 4(%2); fstps 4(%0)\n4:\n\t"
        "flds 8(%1); flds 8(%2); fcompp; fnstsw %%ax; testb $0x41, %%ah; jne 5f; flds 8(%2); fstps 8(%1)\n5:\n\t"
        "flds 8(%0); flds 8(%2); fcompp; fnstsw %%ax; testb $5, %%ah; jp 6f; flds 8(%2); fstps 8(%0)\n6:"
        : : "r"(minimum), "r"(maximum), "r"(point) : "ax", "cc", "st", "st(1)", "memory");
}
skeletal_kernel::Matrix matrix_at(u32 address) {
    skeletal_kernel::Matrix matrix;
    std::memcpy(matrix.data(), at(address), sizeof matrix);
    return matrix;
}
skeletal_kernel::Vector vector_at(u32 address) {
    skeletal_kernel::Vector vector;
    std::memcpy(vector.data(), at(address), sizeof vector);
    return vector;
}
// 100387e0 -> 100387a0: malloc((size+4)&~3), then memset(size).
u32 pose_allocate(ActorMemory& memory, u32 size) {
    void* pose = memory.object_allocate((size + 4u) & ~3u, size);
    if (!pose) fault("100387a0 returned null for a pose buffer (source reports 0x3ed; 10045750 then writes it)");
    std::memset(pose, 0, size);
    return word_of(pose);
}
// 10045750(ECX=G): bind point = own xyz plus every ancestor xyz (FLD anc; FADD own).
u32 allocate_pose(ActorMemory& memory, u32 g) {
    const u32 pose = pose_allocate(memory, static_cast<u32>(h(g + 8)) * pose_stride);
    u32 bone = w(g + 0xc);
    for (i32 i = 0; i < h(g + 8); ++i, bone += 0x24u) {
        const u32 entry = pose + static_cast<u32>(i) * pose_stride;
        fmove(entry + 8, bone);
        fmove(entry + 0xc, bone + 4);
        fmove(entry + 0x10, bone + 8);
        if (s(bone + 0xc) < 0) continue;
        put(entry, pose + static_cast<u32>(s(bone + 0xc)) * pose_stride);
        i32 depth = 0;
        for (i32 parent = s(bone + 0xc); parent >= 0;) {
            if (parent >= h(g + 8)) fault("10045750 parent index beyond the G+0c bone table");
            if (++depth > h(g + 8)) fault("10045750 never terminates on a cyclic bone parent chain");
            const u32 ancestor = w(g + 0xc) + static_cast<u32>(parent) * 0x24u;
            for (u32 axis = 0; axis != 3; ++axis)
                fsum(at(entry + 8 + axis * 4), at(ancestor + axis * 4), at(entry + 8 + axis * 4));
            parent = s(ancestor + 0xc);
        }
    }
    return pose;
}
// 100457f0 with the explicit G (source reads E+260 -> +78).
u32 selected_pose(ActorMemory& memory, u32 e, u32 g) {
    const i32 selector = s(e + 0x224);
    if (selector == 0) return w(e + 0x4ac);
    i32 index = (selector >> 10) - 1;
    if (index < 0) index = 0;
    else if (index > 3) index = 3;
    const u32 cell = e + 0x4ac + static_cast<u32>(index) * 4u;
    if (!w(cell)) put(cell, allocate_pose(memory, g));
    return w(cell);
}
// 10059730: one-based frame raw; boned lists skip the reserved base entry.
u32 sampled_frame(u32 g, i32 raw) {
    const i32 index = (raw >> 10) - 1 + (h(g + 8) != 0 ? 1 : 0);
    if (index < 0 || index >= h(g + 6)) fault("10059730 reads outside the registered G+00 frame list");
    return w(w(g) + static_cast<u32>(index) * 4u);
}
// 10059b20: parent first; derived = local*parent.derived, parent.derived or local.
void derive_pose_entry(u32 entry, i32 depth, i32 bones) {
    if (s(entry + 4) == 2) return;
    const u32 parent = w(entry);
    const i32 own = s(entry + 4);
    if (parent) {
        if (depth >= bones) fault("10059b20 never terminates on a cyclic pose parent chain");
        derive_pose_entry(parent, depth + 1, bones);
        if (s(entry + 4) == 1 && s(parent + 4) == 2) {
            const auto derived = skeletal_kernel::multiply(matrix_at(entry + 0x54), matrix_at(parent + 0x14));
            std::memcpy(at(entry + 0x14), derived.data(), sizeof derived);
            put<i32>(entry + 4, 2);
            return;
        }
        if (s(parent + 4) == 2) {
            std::memcpy(at(entry + 0x14), at(parent + 0x14), 0x40);
            put<i32>(entry + 4, 2);
            return;
        }
        if (s(entry + 4) != 1) return;
    } else if (own != 1) return;
    std::memcpy(at(entry + 0x14), at(entry + 0x54), 0x40);
    put<i32>(entry + 4, 2);
}
// 1005b590(ECX=output, EDX=source; weight record, count).
void deform_vertex(std::byte* output, u32 source, u32 weights, i32 count, u32 type, u32 e, u32 g) {
    using namespace skeletal_kernel;
    const i32 bone = s(source + 0x28);
    const u32 entry = static_cast<u32>(bone) * pose_stride + w(e + 0x4ac);
    auto copy = [&] { for (u32 k = 0; k != 6; ++k) fmove(output + k * 4u, at(source + k * 4u)); };
    if (bone < 0 || entry == 0) return copy();
    if (bone >= h(g + 8)) fault("1005b590 binding beyond the E+4ac primary pose");
    if (count <= 1) {
        if (s(entry + 4) != 1) return copy();
        const Matrix matrix = matrix_at(entry + 0x14);
        const Vector position = transform_coord(vector_at(source), matrix);
        const Vector normal = transform_normal(vector_at(source + 0xc), matrix);
        std::memcpy(output, position.data(), sizeof position);
        std::memcpy(output + 0xc, normal.data(), sizeof normal);
    } else {
        for (u32 k = 0; k != 6; ++k) fmove(output + k * 4u, &vector_1022dc70[k % 3u]);
        for (i32 lane = 0; lane < count; ++lane) {
            const i32 lane_bone = s(weights + 0x10 + static_cast<u32>(lane) * 4u);
            if (lane_bone < 0 || lane_bone >= h(g + 8)) fault("1005b590 weight bone beyond the E+4ac primary pose");
            const Matrix matrix = matrix_at(static_cast<u32>(lane_bone) * pose_stride + w(e + 0x4ac) + 0x14);
            const std::byte* weight = at(weights + static_cast<u32>(lane) * 4u);
            const Vector position = transform_coord(vector_at(source), matrix);
            accumulate(output, position.data(), weight);
            const Vector normal = transform_normal(vector_at(source + 0xc), matrix);
            accumulate(output + 0xc, normal.data(), weight);
        }
    }
    deformed_bounds(at(type + 0x5c), at(type + 0x68), output);
}
// 1005d000 primary-pose branch: base frame G+00[clamp] skinned into DAT_10236000.
const std::byte* skin_pose(u32 type, u32 e, u32 g, std::vector<float>& scratch) {
    // E+228 is zero here, so the GPU-palette baseline return (1005d04c) is not taken.
    const i32 last = h(g + 4) - 1;
    if (last < 0) fault("1005d000 indexes the frame list before its base entry");
    u32 source = w(w(g)) + 0x34u;
    const i32 count = get<u8>(g + 0x82);
    u32 weights = w(g + 0x10);
    scratch.resize(static_cast<std::size_t>(s(g + 0x40)) * 14u);
    auto* output = reinterpret_cast<std::byte*>(scratch.data());
    for (i32 i = 0; i < s(g + 0x40); ++i, source += 0x38u, weights += 0x20u)
        deform_vertex(output + static_cast<std::size_t>(i) * 0x38u, source, weights, count, type, e, g);
    entity_bounds(at(e)); // 1005d0ba: 10044bd0(ECX=*105ba334 = the 1005d960 lock owner); E+260==0 returns
    return output;
}
} // namespace

void bind_actor_canonical_pose(ActorMemory& memory, std::byte* type_record, std::byte* entity) {
    const u32 type = word_of(type_record), e = word_of(entity);
    release_actor_canonical_poses(memory, entity);
    if (w(e + 0x26c)) fault("10045700 E+26c release 10033720 is not ported");
    const u32 g = w(type + 0x78);
    if (!g) fault("10045960 requires the published G at T+78");
    if (!(w(type) & 0x20u) || !w(g + 0xc)) return;
    put(e + 0x4ac, allocate_pose(memory, g));
    // 10045840(E, 2): status 0, derived and local identity (FSTS of FLDZ/FLD1).
    for (i32 i = 0; i < h(g + 8); ++i) {
        const u32 entry = w(e + 0x4ac) + static_cast<u32>(i) * pose_stride;
        put<u32>(entry + 4, 0);
        for (u32 m = 0; m != 32; ++m) put<u32>(entry + 0x14 + m * 4u, (m % 16u) % 5u == 0 ? 0x3f800000u : 0u);
    }
}

void release_actor_canonical_poses(ActorMemory& memory, std::byte* entity) {
    const u32 e = word_of(entity);
    for (u32 slot = 0; slot != 4; ++slot) {
        if (const u32 pose = w(e + 0x4ac + slot * 4u)) {
            memory.release(at(pose)); // 10038800
            put<u32>(e + 0x4ac + slot * 4u, 0);
        }
    }
}

void animate_actor_canonical_bones(ActorMemory& memory, std::byte* type_record, std::byte* entity,
                                   std::int32_t retained_old_weight_raw, std::uint32_t additive) {
    using namespace skeletal_kernel;
    const u32 type = word_of(type_record), e = word_of(entity), g = w(type + 0x78);
    if (!g) fault("10045a40 requires the published G at T+78");
    // 10045a40.
    const i32 frame_raw = s(e + 0x38), next_raw = s(e + 0x3c);
    const u32 first = sampled_frame(g, frame_raw);
    const float fraction = stored(static_cast<double>(frame_raw & 0x3ff) / 1024);
    const float retained = retained_old_weight_raw < 1 ? 0.f : percentage(retained_old_weight_raw);
    u32 second = 0;
    if (fraction > .009999999776482582f) { // C101945d8
        if (next_raw == 0 && frame_raw > std::numeric_limits<i32>::max() - 1024)
            fault("10045a40 adjacent frame raw overflows");
        second = sampled_frame(g, next_raw != 0 ? next_raw : frame_raw + 1024);
    }
    put(e + 0x4bc, w(e + 0x4bc) + static_cast<u32>(frame_raw) + static_cast<u32>(next_raw));
    // 10059c80.
    if (!(w(type) & 0x2a0u) || !w(e + 0x4ac)) return;
    const u32 pose = selected_pose(memory, e, g);
    const float new_weight = stored(1.0 - retained);
    const float first_weight = stored(1.0 - fraction);
    auto entry_of = [&](u32 record) {
        const i32 bone = s(record);
        if (bone < 0 || bone >= h(g + 8)) fault("10059c80 frame bone beyond the selected pose");
        return pose + static_cast<u32>(bone) * pose_stride;
    };
    auto store = [](u32 address, const Matrix& matrix) { std::memcpy(at(address), matrix.data(), sizeof matrix); };
    for (i32 k = 0; k < s(first); ++k) {
        const u32 record = first + 0x34u + static_cast<u32>(k) * 0x44u;
        const u32 entry = entry_of(record);
        const Matrix authored = matrix_at(record + 4);
        Matrix local = matrix_at(entry + 0x54);
        if (retained == 0.f) {
            if (additive == 0) local = authored;
            else {
                store(entry + 0x14, local);
                local = multiply(local, authored);
            }
        } else mix(local, retained, authored, second ? stored(static_cast<double>(first_weight) * new_weight) : new_weight);
        store(entry + 0x54, local);
        put<i32>(entry + 4, 1);
    }
    for (i32 k = 0; second && k < s(second); ++k) {
        const u32 record = second + 0x34u + static_cast<u32>(k) * 0x44u;
        const u32 entry = entry_of(record);
        const Matrix authored = matrix_at(record + 4);
        Matrix local = matrix_at(entry + 0x54);
        if (retained != 0.f) mix(local, 1, authored, stored(static_cast<double>(new_weight) * fraction));
        else if (additive == 0) mix(local, first_weight, authored, fraction);
        else mix(local, first_weight, multiply(scaled(matrix_at(entry + 0x14), fraction), authored), 1);
        store(entry + 0x54, local);
        put<i32>(entry + 4, 1);
    }
    put(e + 0x64, w(e + 0x64) | 0x4000u);
}

void* lock_actor_canonical_model(ActorMemory& memory, std::byte* type_record, std::byte* entity) {
    const u32 type = word_of(type_record);
    const u32 g = w(type + 0x78);
    if (!g) fault("1005d9f0 requires the published G at T+78");
    if (w(g + 0x58)) return nullptr;                              // already locked/uploaded
    if (!entity) fault("1005d9f0 without an owner skips upload; factory faults on null G+58");
    if (!(w(type) & 0x2a0u)) fault("10059750 rejected T flags; factory faults on null G+58");
    bool attempted = false;
    // 1005bce0 returns null without a device: CPU receiver G+58.
    void* receiver = write_actor_canonical_vertices(memory, type_record, entity, true, [&]() -> void* {
        attempted = true;
        void* allocated = memory.allocate(w(g + 0x44) << 6, 0);
        if (allocated) put(g + 0x58, word_of(allocated));
        return allocated;
    });
    if (!receiver && !attempted)
        fault("1005d340 published no G+58 receiver (G+40 <= 0); factory faults on null G+58");
    return receiver;
}

void* write_actor_canonical_vertices(ActorMemory&, std::byte* type_record, std::byte* entity,
                                     bool require_no_mesh, const std::function<void*()>& receiver) {
    const u32 type = word_of(type_record);
    const u32 g = w(type + 0x78);
    if (!g) fault("1005d340 requires the published G at T+78");
    const u32 e = word_of(entity);
    // 1005d340.
    if (w(e + 0x228)) fault("1001e5d0 receiver preparation is not ported");
    if (w(e + 0x64) & 0x4000u) {                                  // 10059ba0
        for (i32 i = 0; i < h(g + 8); ++i)
            derive_pose_entry(w(e + 0x4ac) + static_cast<u32>(i) * pose_stride, 0, h(g + 8));
        for (i32 i = 0; i < h(g + 8); ++i) {
            const u32 status = w(e + 0x4ac) + 4u + static_cast<u32>(i) * pose_stride;
            if (s(status) == 2) put<i32>(status, 1);
        }
        put(e + 0x64, w(e + 0x64) & 0xffffbfffu);
        put(e + 0x64, w(e + 0x64) | 0x20000000u);                 // E+228 == 0: CPU branch
        put(type, w(type) & 0xf0ffffffu);
    }
    if (require_no_mesh && w(g + 0x20)) fault("render mesh cache G+20 is not ported");
    put(e + 0x64, w(e + 0x64) | 0x2000u);
    if (s(g + 0x40) > 0) {
        std::vector<float> scratch; // DAT_10236000
        const std::byte* pose;
        if (w(e + 0x4ac) && h(g + 8)) pose = skin_pose(type, e, g, scratch);
        else {
            // 1005d000 selected-frame path.
            const i32 frame_raw = s(e + 0x38);
            i32 current = (frame_raw >> 10) - 1;
            if (current < 0) current = 0;
            else if (current > s(type + 0x4c) - 1) current = s(type + 0x4c) - 1;
            const i32 limit = h(g + 4) - 1;
            const u32 list = w(g);
            const u32 current_frame = w(list + static_cast<u32>(current > limit ? limit : current) * 4u);
            pose = at(current_frame + 0x34u);
            i32 next = s(e + 0x3c) != 0 ? (s(e + 0x3c) >> 10) - 1 : frame_raw >> 10;
            if (next >= s(type + 0x4c) || next < 0) next = 0;
            if (next != current) {
                const u32 next_frame = w(list + static_cast<u32>(next > limit ? limit : next) * 4u);
                float fraction, complement;
                const i32 integer = frame_raw >> 10;
                // 1005d11d..4d. 1-frac is one rounded subtraction (machine FSUBRP).
                asm volatile("fildl %2; fmull %3; fstps %0; flds %0; fisubl %4; fstps %0; "
                             "fld1; fsubs %0; fstps %1"
                             : "=m"(fraction), "=m"(complement)
                             : "m"(frame_raw), "m"(reciprocal_1024), "m"(integer)
                             : "st", "st(1)", "st(2)", "memory");
                scratch.resize(static_cast<std::size_t>(s(g + 0x40)) * 14u);
                const std::byte* a = at(current_frame + 0x34u);
                const std::byte* b = at(next_frame + 0x34u);
                for (i32 i = 0; i < s(g + 0x40); ++i) {
                    float* out = scratch.data() + static_cast<std::size_t>(i) * 14u;
                    const auto* cur = a + static_cast<std::size_t>(i) * 0x38u;
                    const auto* nxt = b + static_cast<std::size_t>(i) * 0x38u;
                    asm volatile(
                        "flds %3; flds %4\n\t"
                        "flds 0(%2); fmul %%st(2), %%st; flds 0(%1); fmul %%st(2), %%st; faddp; fstps 0(%0)\n\t"
                        "flds 4(%2); fmul %%st(2), %%st; flds 4(%1); fmul %%st(2), %%st; faddp; fstps 4(%0)\n\t"
                        "flds 8(%1); fmul %%st(1), %%st; flds 8(%2); fmul %%st(3), %%st; faddp; fstps 8(%0)\n\t"
                        "flds 12(%2); fmul %%st(2), %%st; flds 12(%1); fmul %%st(2), %%st; faddp; fstps 12(%0)\n\t"
                        "flds 16(%2); fmul %%st(2), %%st; flds 16(%1); fmul %%st(2), %%st; faddp; fstps 16(%0)\n\t"
                        "flds 20(%2); fmul %%st(2), %%st; flds 20(%1); fmul %%st(2), %%st; faddp; fstps 20(%0)\n\t"
                        "fstp %%st(0); fstp %%st(0)"
                        : : "r"(out), "r"(cur), "r"(nxt), "m"(fraction), "m"(complement)
                        : "st", "st(1)", "st(2)", "st(3)", "memory");
                }
                pose = reinterpret_cast<const std::byte*>(scratch.data());
            }
        }
        void* destination = receiver();
        if (!destination) return nullptr;
        const u32 buffer = word_of(destination);
        const bool first = (w(type) & 0x10000u) != 0;
        const u32 base = w(g + 0x1c);
        const u32 weights = w(g + 0x10);
        for (i32 i = 0; i < s(g + 0x40); ++i) {
            const auto* source = pose + static_cast<std::size_t>(i) * 0x38u;
            u32 record = base + static_cast<u32>(i) * 0x38u;
            u32 target = buffer + static_cast<u32>(i) * 0x40u;
            u32 weight = weights + static_cast<u32>(i) * 0x20u;
            for (;;) {
                static constexpr std::array<u32, 6> order{0, 2, 1, 3, 5, 4};
                for (u32 k = 0; k != 6; ++k) fmove(at(target + k * 4), source + order[k] * 4);
                if (first) {
                    for (u32 k = 0; k != 4; ++k) fmove(target + 0x18 + k * 4, record + 0x18 + k * 4);
                    if (!weights) {                                    // LOD0 < 3 with null G+10
                        put(target + 0x3c, w(record + 0x28));
                        put<u32>(target + 0x38, 0xff);
                    } else {
                        // 1005d5db..1005d6a9: bone bytes, then chopped weight*255 bytes.
                        put(target + 0x3c, (((((w(weight + 0x1c) << 8) + w(weight + 0x18)) << 8) +
                                              w(weight + 0x14)) << 8) + w(weight + 0x10));
                        u32 high = static_cast<u32>(chopped_product(at(weight + 0xc), &negative_255)) << 8;
                        high = (high + static_cast<u32>(chopped_product(at(weight + 8), &negative_255))) << 8;
                        high = (high + static_cast<u32>(chopped_product(at(weight + 4), &negative_255))) << 8;
                        put(target + 0x38, static_cast<u32>(chopped_product(at(weight), &positive_255)) - high);
                    }
                }
                if (s(record + 0x30) < 0) break;
                const u32 duplicate = w(record + 0x30);
                target = buffer + duplicate * 0x40u;
                weight = weights + duplicate * 0x20u;
                record = base + duplicate * 0x38u;
            }
        }
        put(type, w(type) & ~0x10000u);
        put(type, w(type) & 0xffffbfffu);
        put(e + 0x64, w(e + 0x64) & 0xdfffffffu);
        // E+228 == 0 always here (checked above), so the key is published.
        put(g + 0x30, w(e + 0x4bc) + w(e + 0x3c) + w(e + 0x38));
        return destination;
    }
    put(type, w(type) & 0xffffbfffu);
    put(e + 0x64, w(e + 0x64) & 0xdfffffffu);
    put(g + 0x30, w(e + 0x4bc) + w(e + 0x3c) + w(e + 0x38));
    return nullptr;
}

} // namespace supercan
