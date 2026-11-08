#include "numeric.hpp"

#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <xmmintrin.h>

namespace supercan {
static_assert(std::numeric_limits<float>::is_iec559 &&
              std::numeric_limits<float>::digits == 24 &&
              std::numeric_limits<float>::max_exponent == 128);
namespace {
constexpr double angle_index_scale = 182.04444444444445;
constexpr double degrees_per_index = 0.0054931640625;
constexpr double indexed_radians = 9.587379913330079e-05;
constexpr double direct_radians = 0.01745329238474369;
constexpr double degrees_per_radian = 57.29577951308232;

float stored(long double value) noexcept {
    volatile float result = static_cast<float>(value);
    return result;
}
GameValue angle_index(float degrees) noexcept {
    // 10153b20 stores to binary64 before CVTTSD2SI; MOVSX then keeps low16.
    const auto integer = truncate_game_integer(
        static_cast<double>(static_cast<long double>(degrees) * angle_index_scale));
    return std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(integer));
}
FloatVector float_vector(const FixedVector& vector) noexcept {
    return {fixed_to_float(vector[0]),fixed_to_float(vector[1]),fixed_to_float(vector[2])};
}
FixedVector fixed_vector(const FloatVector& vector) noexcept {
    return {float_to_fixed_truncated(vector[0]),float_to_fixed_truncated(vector[1]),
            float_to_fixed_truncated(vector[2])};
}
float vector_length(const FloatVector& vector) noexcept {
    // 100053b0 / 10005880: one squared-sum FSTP, then one sqrt-result FSTP.
    const long double x=vector[0], y=vector[1], z=vector[2];
    const auto squared=stored((x*x+y*y)+z*z);
    return stored(std::sqrt(static_cast<double>(squared)));
}

// Fixed destination/source identity matters for NaN payloads. Intrinsics alone may commute operands.
__m128 multiply_scalar(__m128 destination, __m128 source) noexcept {
    __asm__ volatile("mulss %1, %0" : "+x"(destination) : "x"(source));
    return destination;
}
__m128 multiply_packed(__m128 destination, __m128 source) noexcept {
    __asm__ volatile("mulps %1, %0" : "+x"(destination) : "x"(source));
    return destination;
}
__m128 add_packed(__m128 destination, __m128 source) noexcept {
    __asm__ volatile("addps %1, %0" : "+x"(destination) : "x"(source));
    return destination;
}
__m128 packed_point(const FloatVector& point) noexcept {
    // Original MOVSS z / MOVHPS xy: [z,+0,x,y], without a 16-byte source read.
    return _mm_set_ps(point[1],point[0],0.0f,point[2]);
}
} // namespace

GameValue fixed_multiply(GameValue a, GameValue b) noexcept {
    const auto product = static_cast<std::int64_t>(a) * b;
    const auto bits = static_cast<std::uint64_t>(product);
    // SHRD10/ADC: logical and arithmetic shifts have identical low32 here.
    return std::bit_cast<GameValue>(static_cast<std::uint32_t>((bits >> 10) + ((bits >> 9) & 1u)));
}

GameValue fixed_divide(GameValue a, GameValue b) {
    if (b == 0) throw std::domain_error("Q10 division by zero");
    const auto quotient = (static_cast<std::int64_t>(a) * 1024) / b;
    if (quotient < std::numeric_limits<GameValue>::min() ||
        quotient > std::numeric_limits<GameValue>::max())
        throw std::overflow_error("Q10 division quotient exceeds signed32");
    return static_cast<GameValue>(quotient);
}

GameValue fixed_add(GameValue a, GameValue b) noexcept {
    return std::bit_cast<GameValue>(static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(b));
}

GameValue fixed_subtract(GameValue a, GameValue b) noexcept {
    return std::bit_cast<GameValue>(static_cast<std::uint32_t>(a) - static_cast<std::uint32_t>(b));
}

float fixed_to_float(GameValue value) noexcept {
    return static_cast<float>(static_cast<double>(value) / 1024.0);
}

GameValue float_to_fixed(float value) {
    const double scaled = static_cast<double>(value) * 1024.0;
    if (!std::isfinite(scaled) || scaled < std::numeric_limits<GameValue>::min() ||
        scaled > std::numeric_limits<GameValue>::max())
        throw std::domain_error("Q10 float conversion outside recovered finite signed32 domain; x87/SSE exception behavior unsupported");
    return static_cast<GameValue>(scaled); // Truncation toward zero, not nearest rounding.
}

GameValue truncate_game_integer(double value) noexcept {
    // 10153b35 CVTTSD2SI checks the truncated result, not the fractional input.
    if (!(value > -2147483649.0 && value < 2147483648.0))
        return std::numeric_limits<GameValue>::min();
    return static_cast<GameValue>(value);
}

GameValue float_to_fixed_truncated(float value) noexcept {
    return truncate_game_integer(static_cast<double>(value) * 1024.0);
}

GameValue stored_double_to_signed(long double st0, bool sse2) noexcept {
    if (sse2) {
        double stored;
        GameValue result;
        asm volatile("fldt %1; fstpl %0" : "=m"(stored) : "m"(st0) : "st");
        asm volatile("cvttsd2si %1,%0" : "=r"(result) : "m"(stored) : "xmm0");
        return result;
    }
    // 10153b56: ambient FISTP64, sign probe, residual-bit carry correction.
    // The low word of invalid int64 is zero, unlike the selected SSE2 INT_MIN.
    float sign_probe;
    std::int64_t rounded;
    long double integer;
    asm volatile("fldt %3; fld %%st(0); fsts %0; fistpq %1; fildq %1; fstpt %2; fstp %%st(0)"
                 : "=m"(sign_probe),"=m"(rounded),"=m"(integer) : "m"(st0) : "st","st(1)");
    auto bits=std::bit_cast<std::uint64_t>(rounded);
    const auto low=static_cast<std::uint32_t>(bits);
    const auto high=static_cast<std::uint32_t>(bits>>32);
    float discarded;
    if (low==0 && (high&0x7fffffffu)==0) {
        // Original zero/indefinite branch stores both copies, even though discarded.
        asm volatile("fldt %1; fstps %0" : "=m"(discarded) : "m"(integer) : "st");
        asm volatile("fldt %1; fstps %0" : "=m"(discarded) : "m"(st0) : "st");
        return std::bit_cast<GameValue>(low);
    }
    float residual;
    asm volatile("fldt %1; fldt %2; .byte 0xde,0xe9; fstps %0"
                 : "=m"(residual) : "m"(st0),"m"(integer) : "st","st(1)");
    auto residual_bits=std::bit_cast<std::uint32_t>(residual);
    const bool negative=(std::bit_cast<std::uint32_t>(sign_probe)&0x80000000u)!=0;
    if (negative) residual_bits^=0x80000000u;
    const bool carry=std::uint64_t(residual_bits)+0x7fffffffu>0xffffffffu;
    if (carry) bits=negative ? bits+1 : bits-1;
    return std::bit_cast<GameValue>(static_cast<std::uint32_t>(bits));
}

GameValue float_to_fixed_rounded(float value) noexcept {
    constexpr double scale=1024.0;
    GameValue result;
    // Multiplication is exact for every finite binary32 at all x87 precision settings.
    // Do not touch CW or clear SW: FISTP's indefinite value and flags are the original behavior.
    __asm__ volatile("flds %1\n\tfmull %2\n\tfistpl %0"
                     : "=m"(result) : "m"(value), "m"(scale) : "st");
    return result;
}

FloatVector catmull_rom(const FloatVector& p0, const FloatVector& p1,
                       const FloatVector& p2, const FloatVector& p3, float t) noexcept {
    // D3DX9_30 0061189e: separate original binary32 stages, no reassociation or FMA.
    const auto scalar_t=_mm_set_ss(t);
    const auto scalar_u=multiply_scalar(scalar_t,scalar_t);
    const auto scalar_v=multiply_scalar(scalar_t,scalar_u);
    auto c=multiply_packed(_mm_shuffle_ps(scalar_t,scalar_t,0),
                           _mm_setr_ps(-0.5f,0.0f,0.5f,0.0f));
    const auto b=multiply_packed(_mm_shuffle_ps(scalar_u,scalar_u,0),
                                 _mm_setr_ps(1.0f,-2.5f,2.0f,-0.5f));
    c=add_packed(c,_mm_setr_ps(0.0f,1.0f,0.0f,0.0f));
    const auto a=multiply_packed(_mm_shuffle_ps(scalar_v,scalar_v,0),
                                 _mm_setr_ps(-0.5f,1.5f,-1.5f,0.5f));
    c=add_packed(c,b);
    const auto weights=add_packed(c,a);
    const auto point0=packed_point(p0), point1=packed_point(p1);
    const auto point2=packed_point(p2), point3=packed_point(p3);
    auto sum=multiply_packed(point0,_mm_shuffle_ps(weights,weights,0x00));
    const auto term1=multiply_packed(point1,_mm_shuffle_ps(weights,weights,0x55));
    sum=add_packed(sum,term1);
    const auto term2=multiply_packed(point2,_mm_shuffle_ps(weights,weights,0xaa));
    sum=add_packed(sum,term2);
    const auto term3=multiply_packed(point3,_mm_shuffle_ps(weights,weights,0xff));
    sum=add_packed(sum,term3); // The unused +0 lane executes every operation too.
    return {_mm_cvtss_f32(_mm_shuffle_ps(sum,sum,0xaa)),
            _mm_cvtss_f32(_mm_shuffle_ps(sum,sum,0xff)),_mm_cvtss_f32(sum)};
}

GameValue fixed_integer(GameValue value) noexcept {
    // Equivalent to 10004860's wrapped NEG/AND/NEG, including INT_MIN.
    return (value / 1024) * 1024;
}

GameValue fixed_clamp(GameValue value, GameValue minimum, GameValue maximum) noexcept {
    if (value > maximum) return maximum;
    if (value < minimum) return minimum;
    return value;
}

GameValue fixed_accelerate(GameValue& speed, GameValue acceleration,
                           GameValue friction, GameValue time_step) noexcept {
    // 10005000: binary32 locals, with x87 intermediates kept wide until FSTP.
    const float velocity = fixed_to_float(speed);
    const float force = fixed_to_float(acceleration);
    const float dt = fixed_to_float(time_step);
    const long double wide_dt = dt;
    float displacement;
    float new_velocity;
    if (friction > 0) {
        const float drag = fixed_to_float(friction);
        const float exponent = static_cast<float>(-static_cast<long double>(drag) * wide_dt);
        // 10163de0 stores the _CIexp input to binary64; 10005048 stores its result to binary32.
        const float decay = static_cast<float>(std::exp(static_cast<double>(exponent)));
        const float terminal = static_cast<float>(static_cast<long double>(force) / drag);
        const float difference = static_cast<float>(static_cast<long double>(velocity) - terminal);
        const float integral = static_cast<float>((1.0L - decay) / drag);
        displacement = static_cast<float>(static_cast<long double>(integral) * difference +
                                          wide_dt * terminal);
        new_velocity = static_cast<float>(static_cast<long double>(difference) * decay + terminal);
    } else {
        // Nonpositive friction is ignored; 100050b6 stores half*dt*dt before integration.
        const float half_square = static_cast<float>((0.5L * wide_dt) * wide_dt);
        displacement = static_cast<float>(static_cast<long double>(half_square) * force +
                                          wide_dt * velocity);
        new_velocity = static_cast<float>(static_cast<long double>(velocity) + wide_dt * force);
    }
    speed = float_to_fixed_truncated(new_velocity);
    return float_to_fixed_truncated(displacement);
}

GameValue fixed_angle(GameValue angle) noexcept {
    // 10004a70 -> 1000d900; signed16 quantization precedes inclusive comparisons.
    float degrees=stored(static_cast<double>(angle_index(fixed_to_float(angle))) * degrees_per_index);
    if (degrees>180.0f) degrees=stored(static_cast<double>(degrees)-360.0);
    else if (degrees<-180.0f) degrees=stored(static_cast<double>(degrees)+360.0);
    return float_to_fixed_truncated(degrees);
}

GameValue fixed_sine(GameValue angle) noexcept {
    const auto radians=stored(static_cast<long double>(angle_index(fixed_to_float(angle))) * indexed_radians);
    return float_to_fixed_truncated(stored(std::sin(static_cast<double>(radians))));
}

GameValue fixed_cosine(GameValue angle) noexcept {
    const auto radians=stored(static_cast<long double>(angle_index(fixed_to_float(angle))) * indexed_radians);
    return float_to_fixed_truncated(stored(std::cos(static_cast<double>(radians))));
}

GameValue fixed_lerp(GameValue current, GameValue target, GameValue fraction) noexcept {
    return fixed_add(current,fixed_multiply(fraction,fixed_subtract(target,current)));
}

FixedVector wrapped_vector_difference(const FixedVector& a, const FixedVector& b) noexcept {
    return {fixed_subtract(a[0],b[0]),fixed_subtract(a[1],b[1]),fixed_subtract(a[2],b[2])};
}

GameValue fixed_distance(const FixedVector& a, const FixedVector& b) noexcept {
    return float_to_fixed_truncated(vector_length(float_vector(wrapped_vector_difference(a,b))));
}

float squared_xy_distance(const FixedVector& a, const FixedVector& b) noexcept {
    // vec2d_dist002d7907: each squared component has its own binary32 store.
    const auto x=fixed_to_float(fixed_subtract(a[0],b[0]));
    const auto y=fixed_to_float(fixed_subtract(a[1],b[1]));
    const auto xx=stored(static_cast<long double>(x)*x);
    const auto yy=stored(static_cast<long double>(y)*y);
    return stored(static_cast<long double>(xx)+yy);
}

FixedVector vec_for_angle(const FixedVector& angles) noexcept {
    // 10005b30 -> 1004ab40: direct radians, no SDK indexed-angle quantization.
    const auto pan=stored(static_cast<double>(fixed_to_float(angles[0]))*direct_radians);
    const auto tilt=stored(static_cast<double>(fixed_to_float(angles[1]))*direct_radians);
    const auto cp=stored(std::cos(static_cast<double>(pan)));
    const auto sp=stored(std::sin(static_cast<double>(pan)));
    const auto ct=stored(std::cos(static_cast<double>(tilt)));
    const auto st=stored(std::sin(static_cast<double>(tilt)));
    return fixed_vector({stored(static_cast<double>(cp)*ct),
                         stored(static_cast<double>(sp)*ct),st});
}

GameValue vec_to_angle(FixedVector& angles, const FixedVector& vector) noexcept {
    // 10005880 copies input before writes: alias-safe; zero preserves the entire destination.
    const auto point=float_vector(vector);
    const auto length=vector_length(point);
    if (static_cast<double>(length)<0.001) return 0;
    float pan;
    if (point[0]==0) pan=point[1]>0 ? 90.0f : 270.0f;
    else if (point[1]==0) pan=point[0]>0 ? 0.0f : 180.0f;
    else {
        const auto radians=stored(std::atan2(static_cast<double>(point[1]),
                                            static_cast<double>(point[0])));
        const auto degrees=stored(static_cast<long double>(radians)*degrees_per_radian);
        pan=stored(static_cast<double>(angle_index(degrees))*degrees_per_index);
    }
    angles[0]=float_to_fixed_truncated(pan);
    float tilt=0;
    if (point[2]!=0 && length!=0) {
        const auto ratio=stored(static_cast<long double>(point[2])/length);
        const auto radians=stored(std::asin(static_cast<double>(ratio)));
        tilt=stored(static_cast<long double>(radians)*degrees_per_radian);
    }
    angles[1]=float_to_fixed_truncated(tilt);
    return float_to_fixed_truncated(length);
}

FloatBasis float_basis_from_angles(const FloatVector& angles) noexcept {
    FloatVector sine{}, cosine{1,1,1};
    for (std::size_t axis=0; axis<3; ++axis) {
        const auto degrees=angles[axis];
        if (degrees==0) continue;
        const auto radians=stored(static_cast<double>(degrees)*direct_radians);
        sine[axis]=stored(std::sin(static_cast<double>(radians)));
        cosine[axis]=stored(std::cos(static_cast<double>(radians)));
    }
    const double sp=sine[0], st=sine[1], sr=sine[2];
    const double cp=cosine[0], ct=cosine[1], cr=cosine[2];
    // SDK 1004ae00; preserve the preexisting bone-query operand/store order.
    return {stored(cp*ct),stored(sp*ct),sine[1],
            stored((-sr*st)*cp-cr*sp),stored(cr*cp-(sr*st)*sp),stored(sr*ct),
            stored(sr*sp-(cr*st)*cp),stored((-cr*st)*sp-sr*cp),stored(cr*ct)};
}

FloatBasis float_basis_from_fixed_angles(const FixedVector& angles) noexcept {
    return float_basis_from_angles(float_vector(angles));
}

FloatVector float_apply_basis(const FloatVector& point, const FloatBasis& basis) noexcept {
    // 1004b3b0 stores only the outputs, with y-term first for x.
    return {stored((static_cast<double>(basis[3])*point[1]+static_cast<double>(basis[0])*point[0])+
                   static_cast<double>(basis[6])*point[2]),
            stored((static_cast<double>(basis[1])*point[0]+static_cast<double>(basis[4])*point[1])+
                   static_cast<double>(basis[7])*point[2]),
            stored((static_cast<double>(basis[2])*point[0]+static_cast<double>(basis[5])*point[1])+
                   static_cast<double>(basis[8])*point[2])};
}

FixedVector rotate_fixed_vector(const FixedVector& vector, const FixedVector& angles) noexcept {
    return fixed_vector(float_apply_basis(float_vector(vector),float_basis_from_fixed_angles(angles)));
}

GameValue smooth_varlerp(GameValue current, GameValue target, GameValue speed,
                        GameValue first_time_step, GameValue second_time_step) noexcept {
    // ground-closure-evidence/supercan-overlay.bin/decompiled/002d6ead.c:38-66.
    // Machine002d6f4c..52/002d6f7a..80: IMUL/SHRD10/ADC twice;
    // 002d6fac: signed IDIV by Q10(16), from literal00293995=16.
    if (first_time_step<=0) return target; // Literal00293991=0.
    const auto delta=fixed_subtract(target,current);
    const auto scaled=fixed_multiply(speed,delta);
    const auto scaled_time=fixed_multiply(scaled,second_time_step);
    const auto candidate=fixed_add(current,fixed_divide(scaled_time,16*1024));
    const auto remaining=fixed_subtract(target,candidate);
    const auto sign=[](GameValue value) { return (value>0)-(value<0); };
    return sign(delta)!=sign(remaining) || candidate==current ? target : candidate;
}

GameValue smooth_anglerp(GameValue current, GameValue target, GameValue speed,
                        GameValue first_time_step, GameValue second_time_step) {
    // 002d727d: two separate time_step reads; no second-sample guard.
    if (first_time_step<=0) return target;
    const auto delta=fixed_angle(fixed_subtract(target,current));
    const auto scaled=fixed_multiply(speed,delta);
    const auto denominator=fixed_divide(16*1024,second_time_step);
    const auto candidate=fixed_add(current,fixed_divide(scaled,denominator));
    const auto remaining=fixed_angle(fixed_subtract(target,candidate));
    const auto sign=[](GameValue value) { return (value>0)-(value<0); };
    return sign(delta)!=sign(remaining) || candidate==current ? target : candidate;
}

float smooth_lerp_float(float current, float target, float speed,
                        GameValue first_time_step, GameValue second_time_step) {
    // 0040405e: the second sample feeds integer IDIV before the float denominator.
    if (first_time_step<=0) return target;
    const auto delta=stored(static_cast<long double>(target)-current);
    const auto scaled=stored(static_cast<long double>(speed)*delta);
    const auto denominator=fixed_to_float(fixed_divide(16*1024,second_time_step));
    const auto increment=stored(static_cast<long double>(scaled)/denominator);
    const auto candidate=stored(static_cast<long double>(current)+increment);
    const auto initial=stored(static_cast<long double>(target)-current);
    const auto sign=[](float value) {
        // Overlay FISTP follows ambient rounding, unlike the SDK CVTT converter.
        // Masked NaN/overflow produces integer-indefinite INT_MIN.
        const auto raw=truncate_game_integer(std::nearbyint(static_cast<double>(value)*1024.0));
        return (raw>0)-(raw<0);
    };
    // Both FISTP signs and FCOM run before the original OR, without short-circuiting.
    const auto initial_sign=sign(initial);
    const auto residual=stored(static_cast<long double>(target)-candidate);
    const auto residual_sign=sign(residual);
    // FCOM C3 is set for equality AND unordered; do not let a NaN candidate escape.
    const bool stalled_or_unordered=!(candidate<current || candidate>current);
    return initial_sign!=residual_sign || stalled_or_unordered ? target : candidate;
}

std::uint32_t legacy_random_draw(std::uint32_t& state) noexcept {
    state = state * 0x343fdu + 0x269ec3u;
    return (state >> 16) & 0x7fffu;
}

GameValue legacy_random(std::uint32_t& state, GameValue range_raw) noexcept {
    const auto draw = static_cast<GameValue>(legacy_random_draw(state));
    const auto bits = static_cast<std::uint32_t>(fixed_multiply(draw, range_raw));
    // SAR5 occurs AFTER rounded multiplication's signed32 wrap.
    return std::bit_cast<GameValue>((bits >> 5) | ((bits & 0x80000000u) ? 0xf8000000u : 0u));
}

GameValue legacy_random_seed(std::uint32_t& state, GameValue argument_raw,
                             std::uint32_t epoch_seconds_low,
                             std::uint32_t elapsed_wall_milliseconds_low) noexcept {
    state = argument_raw != 0 ? static_cast<std::uint32_t>(argument_raw)
                             : epoch_seconds_low + elapsed_wall_milliseconds_low;
    legacy_random_draw(state);
    return 123 * 1024;
}
} // namespace supercan
