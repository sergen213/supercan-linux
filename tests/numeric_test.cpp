#include "game/numeric.hpp"

#include <array>
#include <bit>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <xmmintrin.h>

namespace {
using supercan::GameValue;
constexpr auto minimum = std::numeric_limits<GameValue>::min();
constexpr auto maximum = std::numeric_limits<GameValue>::max();

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
template<class Error, class F> void rejects(F call, const char* message) {
    try { call(); }
    catch (const Error&) { return; }
    throw std::runtime_error(message);
}

void fixed_arithmetic() {
    struct Binary { GameValue a, b, result; };
    // Literal machine-equation vectors, including both signs at the half boundary.
    constexpr std::array products = {
        Binary{0, maximum, 0}, Binary{1024, 1024, 1024},
        Binary{1, 511, 0}, Binary{1, 512, 1}, Binary{1, 513, 1},
        Binary{-1, 511, 0}, Binary{-1, 512, 0}, Binary{-1, 513, -1},
        Binary{3, 512, 2}, Binary{-3, 512, -1}, Binary{-3, -512, 2},
        Binary{maximum, 2048, -2}, Binary{minimum, -1024, minimum},
        Binary{maximum, maximum, -4194304}, Binary{minimum, maximum, 2097152}
    };
    for (const auto& v : products)
        check(supercan::fixed_multiply(v.a, v.b) == v.result, "Q10 rounded product");
    constexpr std::array quotients = {
        Binary{1024, 1024, 1024}, Binary{1, 3, 341}, Binary{-1, 3, -341},
        Binary{1, -3, -341}, Binary{-1, -3, 341}, Binary{1, 2048, 0},
        Binary{-1, 2048, 0}, Binary{minimum, 1024, minimum},
        Binary{maximum, 1024, maximum}, Binary{minimum, minimum, 1024}
    };
    for (const auto& v : quotients)
        check(supercan::fixed_divide(v.a, v.b) == v.result, "Q10 truncating quotient");
    rejects<std::domain_error>([] { supercan::fixed_divide(0, 0); }, "zero divisor accepted");
    rejects<std::domain_error>([] { supercan::fixed_divide(1024, 0); }, "nonzero over zero accepted");
    rejects<std::overflow_error>([] { supercan::fixed_divide(maximum, 1); }, "positive quotient overflow accepted");
    rejects<std::overflow_error>([] { supercan::fixed_divide(minimum, 1); }, "negative quotient overflow accepted");
    rejects<std::overflow_error>([] { supercan::fixed_divide(minimum, -1024); }, "negated minimum quotient accepted");
    check(supercan::fixed_add(maximum, 1) == minimum, "addition positive wrap");
    check(supercan::fixed_add(minimum, -1) == maximum, "addition negative wrap");
    check(supercan::fixed_add(minimum, minimum) == 0, "addition low32");
    check(supercan::fixed_add(512, -1024) == -512, "addition signed values");
    check(supercan::fixed_subtract(minimum, 1) == maximum, "subtraction negative wrap");
    check(supercan::fixed_subtract(maximum, -1) == minimum, "subtraction positive wrap");
    check(supercan::fixed_subtract(0, minimum) == minimum, "subtraction low32");
}

void float_stores() {
    // Binary32 stores under the default nearest rounding mode, not double-only arithmetic.
    struct Store { GameValue raw; std::uint32_t bits; };
    constexpr std::array stores = {
        Store{0, 0x00000000u}, Store{1, 0x3a800000u}, Store{-1, 0xba800000u},
        Store{16777217, 0x46800000u}, Store{-16777217, 0xc6800000u},
        Store{maximum, 0x4a000000u}, Store{minimum, 0xca000000u}
    };
    for (const auto& v : stores)
        check(std::bit_cast<std::uint32_t>(supercan::fixed_to_float(v.raw)) == v.bits,
              "mandatory binary32 store");
    struct Conversion { std::uint32_t bits; GameValue raw; };
    constexpr std::array conversions = {
        Conversion{0x00000000u, 0}, Conversion{0x80000000u, 0},
        Conversion{0x3a000000u, 0}, Conversion{0xba000000u, 0},
        Conversion{0x3a800000u, 1}, Conversion{0xba800000u, -1},
        Conversion{0x3fffffffu, 2047}, Conversion{0xbfffffffu, -2047},
        Conversion{0x49ffffffu, 2147483520}, Conversion{0xc9ffffffu, -2147483520},
        Conversion{0xca000000u, minimum}, Conversion{0x00000001u, 0},
        Conversion{0x80000001u, 0}
    };
    for (const auto& v : conversions)
        check(supercan::float_to_fixed(std::bit_cast<float>(v.bits)) == v.raw,
              "binary32 scaled truncation");
    constexpr std::array unsupported = {
        0x4a000000u, 0xca000001u, 0x7f800000u, 0xff800000u, 0x7fc00000u
    };
    for (const auto bits : unsupported)
        rejects<std::domain_error>([&] { supercan::float_to_fixed(std::bit_cast<float>(bits)); },
                                   "unsupported x86 conversion domain accepted");
    check(supercan::float_to_fixed(supercan::fixed_to_float(16777217)) == 16777216,
          "binary32 quantization must survive conversion");
}

void truncating_conversions() {
    struct Conversion { std::uint32_t bits; GameValue raw; };
    constexpr std::array conversions = {
        Conversion{0x00000000u, 0}, Conversion{0x80000000u, 0},
        Conversion{0x00000001u, 0}, Conversion{0x80000001u, 0},
        Conversion{0x3a000000u, 0}, Conversion{0xba000000u, 0},
        Conversion{0x3ac00000u, 1}, Conversion{0xbac00000u, -1},
        Conversion{0x3fffffffu, 2047}, Conversion{0xbfffffffu, -2047},
        Conversion{0x49ffffffu, 2147483520}, Conversion{0xc9ffffffu, -2147483520},
        Conversion{0x4a000000u, minimum}, Conversion{0xca000000u, minimum},
        Conversion{0xca000001u, minimum}, Conversion{0x7f7fffffu, minimum},
        Conversion{0xff7fffffu, minimum}, Conversion{0x7f800000u, minimum},
        Conversion{0xff800000u, minimum}, Conversion{0x7fc00000u, minimum},
        Conversion{0xffc00000u, minimum}, Conversion{0x7f800001u, minimum}
    };
    for (const auto& v : conversions)
        check(supercan::float_to_fixed_truncated(std::bit_cast<float>(v.bits)) == v.raw,
              "SSE2 scaled truncation and indefinite result");
    struct Integer { double value; GameValue raw; };
    constexpr std::array integers = {
        Integer{0.0, 0}, Integer{-0.0, 0}, Integer{0.999, 0}, Integer{-0.999, 0},
        Integer{1.75, 1}, Integer{-1.75, -1},
        Integer{2147483647.0, maximum}, Integer{2147483647.5, maximum},
        Integer{2147483647.75, maximum}, Integer{0x1.fffffffffffffp30, maximum},
        Integer{2147483648.0, minimum}, Integer{2147483648.5, minimum},
        Integer{-2147483648.0, minimum}, Integer{-2147483648.5, minimum},
        Integer{-2147483648.75, minimum}, Integer{-2147483649.0, minimum},
        Integer{std::numeric_limits<double>::max(), minimum},
        Integer{std::numeric_limits<double>::lowest(), minimum},
        Integer{std::numeric_limits<double>::infinity(), minimum},
        Integer{-std::numeric_limits<double>::infinity(), minimum},
        Integer{std::numeric_limits<double>::quiet_NaN(), minimum}
    };
    for (const auto& v : integers)
        check(supercan::truncate_game_integer(v.value) == v.raw,
              "unscaled SSE2 truncation uses truncated integer range");
}

struct IsolatedFP {
    std::fenv_t saved{};
    IsolatedFP() { check(std::fegetenv(&saved) == 0, "save FP environment"); }
    ~IsolatedFP() { std::fesetenv(&saved); }
    void set(unsigned x87_rc, unsigned sse_rc) {
        const auto control = static_cast<std::uint16_t>(0x027fu | (x87_rc << 10));
        __asm__ volatile("fnclex\n\tfldcw %0" : : "m"(control) : "memory");
        _mm_setcsr(0x1f80u | (sse_rc << 13));
    }
};

void rounded_conversions() {
    IsolatedFP fp;
    struct Conversion { std::uint32_t bits; std::array<GameValue,4> raw; unsigned flags; };
    // Independent original FISTP captures: original-d3dx-provider.json q10, lines407..1638.
    constexpr std::array conversions = {
        Conversion{0x3a000000u, {0,0,1,0}, 0x20},
        Conversion{0xba000000u, {0,-1,0,0}, 0x20},
        Conversion{0x3ac00000u, {2,1,2,1}, 0x20},
        Conversion{0xbac00000u, {-2,-2,-1,-1}, 0x20},
        Conversion{0x7fc12345u, {minimum,minimum,minimum,minimum}, 1},
        Conversion{0x7f800000u, {minimum,minimum,minimum,minimum}, 1},
        Conversion{0x4a000000u, {minimum,minimum,minimum,minimum}, 1},
        Conversion{0xca000000u, {minimum,minimum,minimum,minimum}, 0},
        Conversion{0x49ffffffu, {2147483520,2147483520,2147483520,2147483520}, 0},
        Conversion{0xca000001u, {minimum,minimum,minimum,minimum}, 1}
    };
    for (unsigned rc=0; rc<4; ++rc) {
        for (const auto& v : conversions) {
            // Deliberately disagree with MXCSR: this converter must follow x87, not SSE.
            fp.set(rc, (rc+1)&3u);
            const auto raw=supercan::float_to_fixed_rounded(std::bit_cast<float>(v.bits));
            std::uint16_t status;
            __asm__ volatile("fnstsw %0" : "=m"(status));
            check(raw==v.raw[rc], "Q10 FISTP ambient rounding and finite limits");
            check((status&0x3fu)==v.flags,
                  "Q10 FISTP precision/invalid flags distinguish exact INT_MIN");
            check((_mm_getcsr()&0x3fu)==0, "Q10 FISTP must not use SSE conversion");
        }
    }
}

void selected_catmull_rom() {
    IsolatedFP fp;
    using Bits = std::array<std::uint32_t,3>;
    const auto vector=[](Bits bits) {
        return supercan::FloatVector{std::bit_cast<float>(bits[0]),
                                     std::bit_cast<float>(bits[1]),
                                     std::bit_cast<float>(bits[2])};
    };
    const auto bits=[](const supercan::FloatVector& v) {
        return Bits{std::bit_cast<std::uint32_t>(v[0]),
                    std::bit_cast<std::uint32_t>(v[1]),
                    std::bit_cast<std::uint32_t>(v[2])};
    };
    // Original selected SSE provider, fixture0 t=3e800000, RC0..3. Not a formula oracle.
    const std::array points = {
        vector({0xc4de88b0u,0xc4979d28u,0x430ead00u}),
        vector({0xc4de88b0u,0xc4979d28u,0x430ead00u}),
        vector({0xc4dcd990u,0xc49befe0u,0x42d80a00u}),
        vector({0xc4ce5518u,0xc497e800u,0x4306a780u})
    };
    constexpr std::array expected = {
        Bits{0xc4de8839u,0xc4989625u,0x43070311u},
        Bits{0xc4de883au,0xc4989626u,0x43070311u},
        Bits{0xc4de8836u,0xc4989623u,0x43070311u},
        Bits{0xc4de8836u,0xc4989623u,0x43070311u}
    };
    for (unsigned rc=0; rc<4; ++rc) {
        fp.set((rc+1)&3u, rc);
        check(bits(supercan::catmull_rom(points[0],points[1],points[2],points[3],0.25f))==
                  expected[rc], "selected SSE curve bits under ambient MXCSR rounding");
        fp.set((rc+1)&3u, rc);
        const auto positive=vector({0,0x80000000u,0});
        const auto negative=vector({0x80000000u,0,0x80000000u});
        const auto zero_bits=rc==1 ? 0x80000000u : 0u;
        check(bits(supercan::catmull_rom(positive,negative,positive,negative,0.0f))==
                  Bits{zero_bits,zero_bits,zero_bits},
              "selected SSE signedzero additions at endpoint");
    }
    fp.set(0,0);
    const auto nonfinite=vector({0x7f800000u,0xff800000u,0x7fc34567u});
    const supercan::FloatVector one{1,1,1};
    const auto endpoint=supercan::catmull_rom(nonfinite,one,one,one,0.0f);
    check(bits(endpoint)==Bits{0xffc00000u,0xffc00000u,0x7fc34567u},
          "zero-weight unused point contaminates endpoint with original NaN payloads");
    check((_mm_getcsr()&1u)!=0, "endpoint zero times infinity raises SSE invalid");
}

void integer_and_clamp() {
    struct Integer { GameValue value, result; };
    constexpr std::array integers = {
        Integer{0, 0}, Integer{1, 0}, Integer{-1, 0},
        Integer{1023, 0}, Integer{-1023, 0}, Integer{1024, 1024}, Integer{-1024, -1024},
        Integer{1025, 1024}, Integer{-1025, -1024},
        Integer{maximum, 2147482624}, Integer{minimum, minimum},
        Integer{minimum + 1, -2147482624}
    };
    for (const auto& v : integers)
        check(supercan::fixed_integer(v.value) == v.result,
              "Q10 integer truncates toward zero with signed wrap");
    struct Clamp { GameValue value, lower, upper, result; };
    constexpr std::array clamps = {
        Clamp{-11, -10, 10, -10}, Clamp{-10, -10, 10, -10},
        Clamp{0, -10, 10, 0}, Clamp{10, -10, 10, 10}, Clamp{11, -10, 10, 10},
        Clamp{minimum, minimum, maximum, minimum},
        Clamp{maximum, minimum, maximum, maximum},
        Clamp{minimum, -1024, 1024, -1024}, Clamp{maximum, -1024, 1024, 1024},
        Clamp{0, 1024, 1024, 1024},
        Clamp{-11, 10, -10, 10}, Clamp{-10, 10, -10, 10},
        Clamp{0, 10, -10, -10}, Clamp{10, 10, -10, -10}, Clamp{11, 10, -10, -10},
        Clamp{minimum, maximum, minimum, maximum},
        Clamp{maximum, maximum, minimum, minimum}
    };
    for (const auto& v : clamps)
        check(supercan::fixed_clamp(v.value, v.lower, v.upper) == v.result,
              "clamp checks upper bound before lower bound");
}

void acceleration() {
    struct Motion {
        GameValue speed, acceleration, friction, time_step, new_speed, displacement;
    };
    // Literal Q10 observations at the original binary32 store boundaries.
    constexpr std::array motions = {
        Motion{1024, 0, 0, 1024, 1024, 1024},
        Motion{1024, 1024, 0, 1024, 2048, 1536},
        Motion{1024, -2048, 0, 1024, -1024, 0},
        Motion{1024, 1024, 0, 512, 1536, 640},
        Motion{1024, 1024, 0, 2048, 3072, 4096},
        Motion{1024, 1024, 0, -1024, 0, -512},
        Motion{1024, 1024, -1, 1024, 2048, 1536},
        Motion{1024, 1024, -1024, 1024, 2048, 1536},
        Motion{1024, 1024, minimum, 1024, 2048, 1536},
        Motion{1024, 1024, 0, 0, 1024, 0},
        Motion{1024, 1024, 1024, 0, 1024, 0},
        Motion{1024, 0, 1024, 1024, 376, 647},
        Motion{0, 1024, 1024, 1024, 647, 376},
        Motion{0, -1024, 1024, 1024, -647, -376},
        Motion{1024, 0, 1024, 512, 621, 402},
        Motion{1024, 0, 1024, 2048, 138, 885},
        Motion{1024, 0, 1024, -1024, 2783, -1759},
        Motion{1024, 0, 8192, 1024, 0, 127},
        Motion{0, 1024, 8192, 1024, 127, 112},
        Motion{1024, 0, maximum, minimum, minimum, minimum},
        Motion{0, maximum, 1, 1, 2097152, 0},
        Motion{16777217, -16777216, 0, 1024, 0, 8388608},
        Motion{-16777217, 16777216, 0, 1024, 0, -8388608},
        Motion{16777217, 0, 0, 0, 16777216, 0}
    };
    for (const auto& v : motions) {
        GameValue speed = v.speed;
        check(supercan::fixed_accelerate(speed, v.acceleration, v.friction, v.time_step)
                  == v.displacement, "acceleration returns integrated displacement");
        check(speed == v.new_speed, "acceleration stores final speed separately");
    }
    GameValue speed = 1024;
    check(supercan::fixed_accelerate(speed, 0, 1024, 1024) == 647 && speed == 376,
          "damping first frame displacement and speed");
    check(supercan::fixed_accelerate(speed, 0, 1024, 1024) == 237 && speed == 138,
          "damping recurrence consumes the stored Q10 speed");
}

void random_stream() {
    struct Draw { std::uint32_t state, value; };
    constexpr std::array draws = {
        Draw{0x0029e2c0u, 41}, Draw{0xc823f683u, 18467}, Draw{0x18be873au, 6334},
        Draw{0xe7847115u, 26500}, Draw{0xcae1df84u, 19169}, Draw{0x3d6c1037u, 15724}
    };
    std::uint32_t state = 1;
    for (const auto& v : draws) {
        check(supercan::legacy_random_draw(state) == v.value, "CRT draw bits");
        check(state == v.state, "CRT state recurrence");
    }
    struct Range { std::uint32_t seed; GameValue range, result; std::uint32_t state; };
    constexpr std::array ranges = {
        Range{1, 1024, 1, 0x0029e2c0u}, Range{1, -1024, -2, 0x0029e2c0u},
        Range{1, 0, 0, 0x0029e2c0u}, Range{1, 8191, 10, 0x0029e2c0u},
        Range{1, -8191, -11, 0x0029e2c0u}, Range{1, 512, 0, 0x0029e2c0u},
        Range{1, -512, -1, 0x0029e2c0u}, Range{0, 1024, 1, 0x00269ec3u},
        Range{1024, 921600, 95118, 0x0d3692c3u},
        Range{0x0029e2c0u, 1073741824, -65961984, 0xc823f683u},
        Range{0x0029e2c0u, -1073741824, 65961984, 0xc823f683u},
        Range{0x0029e2c0u, maximum, 2293759, 0xc823f683u},
        Range{0x0029e2c0u, minimum, -2293760, 0xc823f683u},
        Range{0xc823f683u, maximum, 12451839, 0x18be873au}
    };
    for (const auto& v : ranges) {
        state = v.seed;
        check(supercan::legacy_random(state, v.range) == v.result, "signed wrapped random range");
        check(state == v.state, "range must consume exactly one draw");
    }
    state = 1;
    check(supercan::legacy_random(state, 0) == 0, "zero range value");
    check(supercan::legacy_random_draw(state) == 18467 && state == 0xc823f683u,
          "zero range must advance stream");
}

void random_seeding() {
    struct Seed {
        GameValue argument;
        std::uint32_t epoch, wall, state, next_draw, next_state;
    };
    constexpr std::array seeds = {
        Seed{1024, 17, 19, 0x0d3692c3u, 4039, 0x0fc7b27au},
        Seed{-1024, 17, 19, 0xf316aac3u, 11399, 0x2c876a7au},
        Seed{1, 17, 19, 0x0029e2c0u, 18467, 0xc823f683u},
        Seed{0, 0xfffffffeu, 5, 0x00306abau, 7196, 0x1c1cc695u},
        Seed{0, 1000, 200, 0x0f7550b3u, 27983, 0xed4f38aau},
        Seed{0, 0, 0, 0x00269ec3u, 7719, 0x1e278e7au},
        Seed{maximum, 0, 0, 0x80235ac6u, 29739, 0xf42b2671u}
    };
    for (const auto& v : seeds) {
        std::uint32_t state = 0xdeadbeefu;
        check(supercan::legacy_random_seed(state, v.argument, v.epoch, v.wall) == 125952,
              "public seed return123 Q10");
        check(state == v.state, "seed raw32 and one discarded draw");
        check(supercan::legacy_random_draw(state) == v.next_draw && state == v.next_state,
              "post-seed draw consumption");
    }
}

void indexed_angles_and_lerp() {
    struct Angle { GameValue raw, angle, sine, cosine; };
    // 10004a70/100042f0/10004340: QF store, truncating signed16 index,
    // then the original binary64 table scale and final binary32 store.
    constexpr std::array angles = {
        Angle{0, 0, 0, 1024}, Angle{1, 0, 0, 1024},
        Angle{5, 0, 0, 1024}, Angle{6, 5, 0, 1024},
        Angle{15, 11, 0, 1024}, Angle{1024, 1023, 17, 1023},
        Angle{46080, 46080, 724, 724},
        Angle{92160, 92160, 1024, 0}, Angle{-92160, -92160, -1024, 0},
        Angle{184319, 184314, 0, -1024},
        Angle{184320, -184320, 0, -1024},
        Angle{-184320, -184320, 0, -1024},
        Angle{184321, -184320, 0, -1024},
        Angle{276480, -92160, -1024, 0}, Angle{368640, 0, 0, 1024},
        Angle{460800, 92160, 1024, 0},
        Angle{16777217, -180225, -71, -1021},
        Angle{16777219, -180225, -71, -1021},
        Angle{maximum, 155643, 480, -904},
        Angle{minimum, -155643, -480, -904}
    };
    for (const auto& v : angles) {
        check(supercan::fixed_angle(v.raw) == v.angle, "signed16 indexed angle wrap");
        check(supercan::fixed_sine(v.raw) == v.sine, "indexed sine binary32 store");
        check(supercan::fixed_cosine(v.raw) == v.cosine, "indexed cosine binary32 store");
    }
    struct Lerp { GameValue a, b, weight, result; };
    constexpr std::array lerps = {
        Lerp{0, 1024, 512, 512}, Lerp{1024, -1024, 256, 512},
        Lerp{0, 1, 512, 1}, Lerp{0, -1, 512, 0},
        Lerp{maximum, minimum, 1024, minimum},
        Lerp{minimum, maximum, 512, minimum},
        Lerp{100, 200, 2048, 300}
    };
    for (const auto& v : lerps)
        check(supercan::fixed_lerp(v.a, v.b, v.weight) == v.result,
              "fixed lerp wraps subtraction and preserves half-up product");
}

void vector_distances() {
    using supercan::FixedVector;
    constexpr FixedVector origin{0, 0, 0};
    check(supercan::wrapped_vector_difference({maximum, minimum, 0}, {minimum, maximum, minimum})
              == FixedVector{-1, 1, minimum}, "component differences wrap raw signed32");
    check(supercan::fixed_distance({maximum, 0, 0}, {minimum, 0, 0}) == 1,
          "distance subtracts with raw wrapping before float conversion");
    check(supercan::squared_xy_distance({maximum, 0, 0}, {minimum, 0, 0}) == 0x1p-20f,
          "squaredXY also wraps raw subtraction before squaring");
    check(supercan::fixed_distance({3072, 4096, 12288}, origin) == 13312,
          "3D distance returns length, including z");
    check(supercan::squared_xy_distance({3072, 4096, 12288}, origin) == 25.0f,
          "nearest-node squaredXY ignores z and does not take sqrt");
    check(supercan::fixed_distance({12345, 23456, 34567}, origin) == 43559,
          "distance rounds sum and sqrt at source float stores");
    check(std::bit_cast<std::uint32_t>(
              supercan::squared_xy_distance({12345, 23462, 34567}, origin)) == 0x44279372u,
          "squaredXY stores each square before sum");
    check(supercan::fixed_distance({maximum, 0, 0}, origin) == minimum,
          "distance conversion retains CVTT positive overflow indefinite");
    check(supercan::fixed_distance({maximum, maximum, 0}, origin) == minimum,
          "distance length outside signed32 returns indefinite");
}

void vector_directions() {
    using supercan::FixedVector;
    struct Direction { FixedVector angles, vector; };
    // 10005b30 calls direct CRT trig on binary32 radians, not the indexed helpers.
    constexpr std::array directions = {
        Direction{{0, 0, 0}, {1024, 0, 0}},
        Direction{{15, 0, 0}, {1023, 0, 0}},
        Direction{{15, 0, maximum}, {1023, 0, 0}},
        Direction{{46080, 30720, 12345}, {627, 627, 512}},
        Direction{{12345, -23456, minimum}, {922, 197, -398}},
        Direction{{maximum, 16777217, 0}, {901, -479, -71}},
        Direction{{368640, 0, 0}, {1024, 0, 0}},
        Direction{{92160, 92160, 0}, {0, 0, 1024}}
    };
    for (const auto& v : directions)
        check(supercan::vec_for_angle(v.angles) == v.vector,
              "direction uses unindexed trig and ignores roll");
    struct Angles { FixedVector vector; GameValue length, pan, tilt; };
    constexpr std::array angles = {
        Angles{{2, 0, 0}, 2, 0, 0},
        Angles{{1024, 0, 0}, 1024, 0, 0},
        Angles{{-1024, 0, 0}, 1024, 184320, 0},
        Angles{{0, 1024, 0}, 1024, 92160, 0},
        Angles{{0, -1024, 0}, 1024, 276480, 0},
        Angles{{0, 0, 1024}, 1024, 276480, 92160},
        Angles{{0, 0, -1024}, 1024, 276480, -92160},
        Angles{{1024, 1024, 1024}, 1773, 46080, 36110},
        Angles{{-1024, 1024, 0}, 1448, 138240, 0},
        Angles{{-1024, -1024, 0}, 1448, -138240, 0},
        Angles{{12345, -23456, 34567}, 43559, -63731, 53779},
        Angles{{maximum, 0, 0}, minimum, 0, 0},
        Angles{{maximum, maximum, 0}, minimum, 46080, 0}
    };
    for (const auto& v : angles) {
        FixedVector output{111, 222, 333};
        check(supercan::vec_to_angle(output, v.vector) == v.length,
              "vec_to_angle returns Q10 length, not output identity");
        check(output == FixedVector{v.pan, v.tilt, 333},
              "axis pan bypasses index wrap and tilt preserves roll");
    }
    for (const FixedVector vector : {FixedVector{0, 0, 0}, FixedVector{1, 0, 0}}) {
        FixedVector output{111, -222, maximum};
        check(supercan::vec_to_angle(output, vector) == 0
                  && output == FixedVector{111, -222, maximum},
              "length below .001 retains every output field");
    }
    FixedVector aliased{1024, 1024, 1024};
    check(supercan::vec_to_angle(aliased, aliased) == 1773
              && aliased == FixedVector{46080, 36110, 1024},
          "vec_to_angle reads source before writing aliased destination");
}

void sdk_rotation_basis() {
    using supercan::FixedVector;
    using supercan::FloatVector;
    constexpr std::array<std::uint32_t, 9> expected = {
        0x3f1cc470u, 0x3eb504f3u, 0x3f3504f3u,
        0xbf47c3b6u, 0x3e01decau, 0x3f1cc471u,
        0x3e01ded1u, 0xbf6d413du, 0x3eb504f2u
    };
    // Independent 1004ae00 matrix equations with literal degree/radian constant,
    // stored trig operands, and only final matrix-element binary32 stores.
    const auto basis = supercan::float_basis_from_angles({30.0f, 45.0f, 60.0f});
    const auto fixed_basis = supercan::float_basis_from_fixed_angles({30720, 46080, 61440});
    for (std::size_t i = 0; i != expected.size(); ++i) {
        check(std::bit_cast<std::uint32_t>(basis[i]) == expected[i],
              "SDK mixed Euler basis exact float stores");
        check(std::bit_cast<std::uint32_t>(fixed_basis[i]) == expected[i],
              "fixed Euler conversion produces SDK basis");
    }
    const auto product = supercan::float_apply_basis({1.25f, -2.5f, 3.75f}, basis);
    constexpr std::array<std::uint32_t, 3> expected_product = {
        0x404c47eeu, 0xc0566f33u, 0x3f2dc45bu
    };
    for (std::size_t i = 0; i != expected_product.size(); ++i)
        check(std::bit_cast<std::uint32_t>(product[i]) == expected_product[i],
              "SDK basis applies products without intermediate float stores");
    check(supercan::float_apply_basis({1.25f, -2.5f, 3.75f},
              supercan::float_basis_from_angles({0.0f, 0.0f, 0.0f}))
              == FloatVector{1.25f, -2.5f, 3.75f}, "zero Euler basis is identity");
    check(supercan::rotate_fixed_vector({1024, 2048, 3072}, {30720, 46080, 61440})
              == FixedVector{-581, -2225, 3064}, "SDK mixed rotation vector");
    check(supercan::rotate_fixed_vector({12345, -23456, 34567}, {12345, -23456, 45678})
              == FixedVector{22776, -37033, 2690}, "SDK noninteger mixed rotation vector");
    constexpr FixedVector input{1024, 2048, 3072}, pan{92160, 0, 0}, tilt{0, 92160, 0};
    check(supercan::rotate_fixed_vector(supercan::rotate_fixed_vector(input, pan), tilt)
              == FixedVector{-3072, 1023, -2048}, "SDK pan then tilt is noncommuting");
    check(supercan::rotate_fixed_vector(supercan::rotate_fixed_vector(input, tilt), pan)
              == FixedVector{-2047, -3072, 1023}, "SDK tilt then pan preserves store stages");
    check(supercan::rotate_fixed_vector({maximum, 0, 0}, {0, 0, 0})
              == FixedVector{minimum, 0, 0}, "identity rotation still applies CVTT domain");
    const auto invalid_basis = supercan::float_basis_from_angles(
        {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f});
    const auto invalid_product = supercan::float_apply_basis({1.0f, 2.0f, 3.0f}, invalid_basis);
    check(std::isnan(invalid_product[0]) && std::isnan(invalid_product[1]),
          "SDK float basis propagates unordered trig domain, not identity fallback");
}

void scalar_smoothing() {
    struct Motion { GameValue current, target, speed, first, second, result; };
    // 002d6ead machine equations, not original-runtime captures. The run-state
    // normalized input uses speed10240; retain both rounded products before /16.
    constexpr std::array motions = {
        Motion{0, 1024, 10240, 1024, 1024, 640},
        Motion{0, -1024, 10240, 1024, 1024, -640},
        Motion{512, -1024, 10240, 1024, 1024, -448},
        Motion{0, 1024, -10240, 1024, 1024, -640},
        Motion{0, 1024, 10240, 7, 512, 320},
        Motion{0, 1024, 10240, 4096, 1024, 640},
        Motion{0, 1024, 10240, 1, 2048, 1024},
        Motion{0, 1024, 16384, 1, 1024, 1024},
        Motion{123, 456, 10240, 0, maximum, 456},
        Motion{123, 456, 10240, -1, maximum, 456},
        Motion{123, 456, 0, 1, 1024, 456},
        Motion{123, 456, 10240, 1, 0, 456},
        Motion{0, 1024, 10240, 1, -1024, -640},
        Motion{123, 123, maximum, 1, maximum, 123},
        // First-product half ties are rounded toward positive infinity.
        Motion{0, 31, 512, 1, 16384, 16},
        Motion{0, -33, 512, 1, 16384, -16},
        // Second-product carry can decide whether the integer /16 stalls.
        Motion{0, 31, 1024, 1, 511, 31},
        Motion{0, 31, 1024, 1, 512, 1},
        Motion{0, -31, 1024, 1, 512, -31},
        // SUB/ADD and both SHRD/ADC results keep low32, including sign tests.
        Motion{maximum, minimum + 31, 1024, 1, 1024, minimum + 1},
        Motion{0, 1073742000, 4096, 1, 1024, 44},
        Motion{0, 2048, 1024, 1, 1073741952, -134217712}
    };
    for (const auto& v : motions)
        check(supercan::smooth_varlerp(v.current, v.target, v.speed, v.first, v.second)
                  == v.result, "scalar smoother preserves rounded Q10 motion, wrapping, and source snaps");
}

void spatial_smoothing() {
    struct Angular { GameValue current, target, speed, first, second, result; };
    constexpr std::array angular = {
        Angular{0, 92160, 2048, 1024, 1024, 11520},
        Angular{0, 92160, 2048, 7, 512, 5760},
        Angular{0, 92160, 2048, 4096, 2048, 23040},
        Angular{0, 92160, 16384, 1024, 1024, 92160},
        Angular{0, 92160, 32768, 1024, 1024, 92160},
        Angular{0, 92160, 0, 1024, 1024, 92160},
        Angular{174080, -174080, 2048, 1024, 1024, 176640},
        Angular{0, 184320, 2048, 1024, 1024, -23040},
        Angular{0, 92160, -2048, 1024, 1024, -11520},
        Angular{0, 92160, 2048, 1024, -1024, -11520},
        Angular{0, 1, 1024, 1024, 1024, 1},
        Angular{123, 456, 1024, 0, 0, 456},
        Angular{123, 456, 1024, -1, 0, 456},
        Angular{123, 123, 1024, 1024, 1024, 123}
    };
    for (const auto& v : angular)
        check(supercan::smooth_anglerp(v.current, v.target, v.speed, v.first, v.second)
                  == v.result, "angular smoother samples distinct timesteps and snaps crossing/equality");
    rejects<std::domain_error>([] { supercan::smooth_anglerp(0, 0, 1024, 1, 0); },
                               "angular equal target must not bypass second-sample IDIV");
    rejects<std::domain_error>([] { supercan::smooth_anglerp(0, 92160, 2048, 1, 16777217); },
                               "angular rounded-zero denominator must fault");
    rejects<std::overflow_error>([] { supercan::smooth_anglerp(0, 92160, 32768, 1, 16777216); },
                                 "angular candidate IDIV overflow must precede overshoot snap");
    struct Linear { float current, target, speed; GameValue first, second; float result; };
    // 0040405e uses binary32 stages and ambient FISTP for sign, not CVTT.
    constexpr std::array linear = {
        Linear{0.0f, 16.0f, 2.0f, 1024, 1024, 2.0f},
        Linear{0.0f, 16.0f, 2.0f, 7, 512, 1.0f},
        Linear{0.0f, 16.0f, 2.0f, 4096, 2048, 4.0f},
        Linear{0.0f, 16.0f, 32.0f, 1024, 1024, 16.0f},
        Linear{0.0f, 16.0f, -2.0f, 1024, 1024, -2.0f},
        Linear{0.0f, 16.0f, 2.0f, 1024, -1024, -2.0f},
        Linear{0.0f, 16.0f, 0.0f, 1024, 1024, 16.0f},
        Linear{4.0f, 4.0f, 2.0f, 1024, 1024, 4.0f},
        Linear{0.0f, 0x1p-10f, 8.0f, 1024, 1024, 0x1p-10f},
        Linear{0.0f, -0x1p-10f, 8.0f, 1024, 1024, -0x1p-10f},
        Linear{0.0f, 0x1.8p-9f, 8.0f, 1024, 1024, 0x1.8p-10f},
        Linear{1.0f, 2.0f, 2.0f, 0, 0, 2.0f},
        Linear{1.0f, 2.0f, 2.0f, -1, 0, 2.0f}
    };
    for (const auto& v : linear)
        check(supercan::smooth_lerp_float(v.current, v.target, v.speed, v.first, v.second)
                  == v.result, "float smoother source stores, FISTP half ties, and candidate snap");
    check(std::bit_cast<std::uint32_t>(
              supercan::smooth_lerp_float(0.0f, 16.0f, 2.0f, 1, 768)) == 0x3fc000c0u,
          "float smoother truncates integer denominator before float division");
    rejects<std::domain_error>([] { supercan::smooth_lerp_float(4.0f, 4.0f, 2.0f, 1, 0); },
                               "float equal target must not suppress second-sample IDIV");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();
    check(supercan::smooth_lerp_float(1.0f, 2.0f, nan, 1, 1024) == 2.0f,
          "unordered candidate snaps finite target");
    check(supercan::smooth_lerp_float(nan, 2.0f, 1.0f, 1, 1024) == 2.0f,
          "unordered current and candidate compare equal in x87 C3 snap");
    check(supercan::smooth_lerp_float(4.0f, 4.0f, infinity, 1, 1024) == 4.0f,
          "zero times infinity produces unordered candidate and target snap");
    check(std::isnan(supercan::smooth_lerp_float(1.0f, nan, 1.0f, 1, 1024)),
          "unordered target is returned without invented finite fallback");
    check(supercan::smooth_lerp_float(0.0f, 16.0f, 2.0f, 1, 16777217) == 16.0f,
          "float zero denominator produces infinity then positive-delta overshoot snap");
    const float negative_infinite_candidate =
        supercan::smooth_lerp_float(0.0f, -16.0f, 2.0f, 1, 16777217);
    check(std::isinf(negative_infinite_candidate) && std::signbit(negative_infinite_candidate),
          "float positive-infinity residual FISTP indefinite retains negative candidate");
    check(supercan::smooth_lerp_float(0.0f, 16.0f, infinity, 1, 1024) == 16.0f,
          "FISTP infinity indefinite participates in overshoot sign");
}
}

int main() {
    try {
        fixed_arithmetic();
        float_stores();
        truncating_conversions();
        rounded_conversions();
        selected_catmull_rom();
        integer_and_clamp();
        acceleration();
        random_stream();
        random_seeding();
        indexed_angles_and_lerp();
        vector_distances();
        vector_directions();
        sdk_rotation_basis();
        spatial_smoothing();
        scalar_smoothing();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
