#include "audio/software_mixer.hpp"
#include "audio/decode.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cfenv>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace supercan {
namespace {
// Immutable bytes at FMOD100425a0, not a recomputed equal-power curve.
constexpr auto pan_table = std::to_array<std::uint8_t>({
    0,16,22,27,32,35,39,42,45,48,50,53,55,57,59,61,
    64,65,67,69,71,73,75,76,78,80,81,83,84,86,87,89,
    90,91,93,94,96,97,98,99,101,102,103,104,106,107,108,109,
    110,112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,
    128,128,129,130,131,132,133,134,135,136,137,138,139,140,141,142,
    143,144,144,145,146,147,148,149,150,150,151,152,153,154,155,155,156,
    157,158,159,160,160,161,162,163,163,164,165,166,167,167,168,169,
    170,170,171,172,173,173,174,175,176,176,177,178,178,179,180,181,
    181,182,183,183,184,185,185,186,187,187,188,189,189,190,191,192,
    192,193,193,194,195,195,196,197,197,198,199,199,200,201,201,202,
    203,203,204,204,205,206,206,207,208,208,209,209,210,211,211,212,
    212,213,214,214,215,215,216,217,217,218,218,219,219,220,221,221,
    222,222,223,224,224,225,225,226,226,227,227,228,229,229,230,230,
    231,231,232,232,233,234,234,235,235,236,236,237,237,238,238,239,
    240,240,241,241,242,242,243,243,244,244,245,245,246,246,247,247,
    248,248,249,249,250,250,251,251,252,252,253,253,254,254,255
});
static_assert(pan_table.size() == 256);
std::int32_t signed32(std::uint32_t x) noexcept { return std::bit_cast<std::int32_t>(x); }
std::int16_t signed16(std::uint16_t x) noexcept { return std::bit_cast<std::int16_t>(x); }
std::int32_t asr(std::int32_t x, unsigned n) noexcept {
    const auto u = std::bit_cast<std::uint32_t>(x);
    return signed32((u >> n) | (x < 0 ? (~std::uint32_t{0} << (32 - n)) : 0));
}
std::int16_t saturate(std::int32_t x) noexcept {
    return static_cast<std::int16_t>(std::clamp(x, -32768, 32767));
}
std::uint64_t position(const SoftwareVoice& v) noexcept {
    return (std::uint64_t{v.index} << 32) | v.fraction;
}
void store_position(SoftwareVoice& v, std::uint64_t p) noexcept {
    v.index = static_cast<std::uint32_t>(p >> 32);
    v.fraction = static_cast<std::uint32_t>(p);
}
std::uint64_t step(const SoftwareVoice& v) noexcept {
    const auto magnitude = (std::uint64_t{v.integer_step} << 32) | v.fraction_step;
    return v.direction == 1 ? magnitude : std::uint64_t{0} - magnitude;
}
std::uint32_t ftol_low32(long double x) {
    // Imported _ftol consumes a signed64 result, not the game's SSE int32 converter.
    // Original Windows CRT exceptional semantics are unknown; only finite signed64 is closed.
    if (!std::isfinite(x) || x < -0x1p63L || x >= 0x1p63L)
        throw std::invalid_argument("software frequency/pan is outside the closed _ftol domain");
    return static_cast<std::uint32_t>(static_cast<std::int64_t>(std::trunc(x)));
}
std::int16_t quantize(float x) {
    // 10036860..1003688b: FMUL32768 -> FSTP64 -> active-RC FISTP32 -> signed clamp.
    // This power-of-two product of finite float32 is exact in double, including subnormals.
    const double stored64 = static_cast<double>(x) * 32768.0;
    const double rounded = std::nearbyint(stored64);
    if (rounded < -2147483648.0 || rounded >= 2147483648.0) {
        // Explicit masked-invalid integer-indefinite route, never float preclipping.
        std::feraiseexcept(FE_INVALID);
        return -32768;
    }
    if (rounded != stored64) std::feraiseexcept(FE_INEXACT);
    return saturate(static_cast<std::int32_t>(rounded));
}
void validate_sample(const SoftwareSample& s) {
    if (s.frames == 0 || s.frames > static_cast<std::uint32_t>(INT32_MAX) ||
        (s.channels != 1 && s.channels != 2) || s.loop_length == 0 ||
        s.loop_start >= s.frames || s.loop_length > s.frames - s.loop_start ||
        s.storage.size() != std::size_t{s.frames} * s.channels + 36)
        throw std::invalid_argument("invalid mode6 PCM16 sample storage/loop");
}
void restore_seam(SoftwareSample& s) noexcept {
    if (s.saved_seam_index < 0) return;
    const std::size_t backup = 8 + std::size_t{s.frames} * s.channels + 2;
    const std::size_t old = 8 + std::size_t{static_cast<std::uint32_t>(s.saved_seam_index)} * s.channels;
    for (std::uint32_t c = 0; c != s.channels; ++c) s.storage[old + c] = s.storage[backup + c];
    s.saved_seam_index = -1;
}
void apply_seam(SoftwareSample& s) noexcept {
    restore_seam(s);
    const auto b = s.loop_start + s.loop_length;
    const std::size_t end = 8 + std::size_t{b} * s.channels;
    const std::size_t backup = 8 + std::size_t{s.frames} * s.channels + 2;
    // 1002a59b backup is payloadEnd+4 bytes; exactly one interleaved frame is patched.
    for (std::uint32_t c = 0; c != s.channels; ++c) s.storage[backup + c] = s.storage[end + c];
    s.saved_seam_index = static_cast<std::int32_t>(b);
    if ((s.effective_flags & 1U) != 0) {
        for (std::uint32_t c = 0; c != s.channels; ++c)
            s.storage[8 + std::size_t{s.frames} * s.channels + c] = 0;
    } else {
        const auto from = (s.effective_flags & 4U) != 0 ? b - 1 : s.loop_start;
        for (std::uint32_t c = 0; c != s.channels; ++c)
            s.storage[end + c] = s.storage[8 + std::size_t{from} * s.channels + c];
    }
}
void update_targets(SoftwareVoice& v) {
    if (v.distance_gain < 0 || v.distance_gain > 255)
        throw std::invalid_argument("mode6 distance gain must be in [0,255]");
    if (v.pan == -1) {
        v.target_left = v.target_right = v.importance = v.effective_volume;
    } else {
        const auto gain = (v.distance_gain * v.effective_volume) / 255;
        v.target_left = (pan_table[255 - v.pan] * gain) / 255;
        v.target_right = (pan_table[v.pan] * gain) / 255;
        v.importance = (v.target_left + v.target_right) / 2;
    }
}
std::uint32_t ramp_duration(std::uint32_t rate) {
    // Original 32-bit SHL followed by signed integer division (10012b52).
    if (rate == 0 || rate > static_cast<std::uint32_t>(INT32_MAX))
        throw std::invalid_argument("invalid mode6 output rate");
    const auto duration = signed32(rate << 7) / 44100;
    if (duration <= 0) throw std::invalid_argument("mode6 output rate produces an invalid ramp divisor");
    return static_cast<std::uint32_t>(duration);
}
struct Ramp {
    std::uint32_t remaining{};
    std::int32_t left{}, right{};
};
Ramp prepare_ramp(SoftwareVoice& v, std::uint32_t duration) noexcept {
    if (v.ramp_remaining != 0 && v.last_left == v.target_left && v.last_right == v.target_right)
        return {v.ramp_remaining, v.delta_left, v.delta_right};
    v.last_left = v.target_left;
    v.last_right = v.target_right;
    Ramp ramp;
    // 10033180/1be use logical SHR; the subtraction and SHL wrap before signed IDIV.
    const auto dl = static_cast<std::uint32_t>(v.target_left) - (v.current_left_q8 >> 8);
    const auto dr = static_cast<std::uint32_t>(v.target_right) - (v.current_right_q8 >> 8);
    // Scratch deltas start zero, but a matching lane does NOT overwrite its stored delta.
    if (dl != 0) {
        ramp.left = v.delta_left = signed32(dl << 8) / static_cast<std::int32_t>(duration);
        ramp.remaining = duration;
    }
    if (dr != 0) {
        ramp.right = v.delta_right = signed32(dr << 8) / static_cast<std::int32_t>(duration);
        ramp.remaining = duration;
    }
    if (ramp.remaining != 0) v.ramp_remaining = ramp.remaining;
    return ramp;
}
std::int16_t contribution(std::int32_t x, std::uint32_t q8) noexcept {
    const auto word = signed16(static_cast<std::uint16_t>(q8));
    // PMULHW + PAND(signW) + PADDW: signed gain word, with modulo16 result.
    const auto value = asr(x * word, 16) + (word < 0 ? x : 0);
    return signed16(static_cast<std::uint16_t>(value));
}
std::uint32_t boundary_chunk(const SoftwareVoice& v, const SoftwareSample& s,
                             std::uint32_t remaining, bool& boundary) {
    const auto b = s.loop_start + s.loop_length;
    std::uint64_t distance;
    if (v.direction == 1) {
        // Actual10033066 is signed JLE, not unsigned; reflected index -1 matters.
        const auto end = signed32(v.index) > signed32(b) ? s.frames : b;
        distance = (std::uint64_t{end} << 32) - position(v);
    } else {
        distance = position(v) - (std::uint64_t{s.loop_start} << 32);
    }
    boundary = false;
    if ((distance >> 32) >= 0x1000000U) return remaining;
    auto df = v.fraction_step;
    if (v.integer_step == 0 && df == 0) df = 0x017c6f8cU; // divisor substitution only
    const auto divisor = (v.integer_step << 24) | (df >> 8);
    if (divisor == 0) throw std::invalid_argument("mode6 wrapped step divisor is zero");
    const auto numerator = distance >> 8;
    const auto quotient = numerator / divisor;
    if (quotient > UINT32_MAX) throw std::invalid_argument("mode6 chunk DIV overflows");
    auto count = static_cast<std::uint32_t>(quotient);
    if (numerator % divisor != 0) ++count; // original INC wraps
    if (count > remaining) return remaining;
    boundary = true;
    return count;
}
void finish_boundary(SoftwareVoice& v, const SoftwareSample& s) noexcept {
    const auto b = s.loop_start + s.loop_length;
    if ((v.effective_flags & 2U) != 0) {
        // Equivalent repeated SUB: the first subtraction is unconditional even in reverse.
        v.index -= s.loop_length;
        if (v.index >= b)
            v.index = s.loop_start + (v.index - s.loop_start) % s.loop_length;
    } else if ((v.effective_flags & 4U) != 0) {
        constexpr std::uint64_t quantum = 65536;
        for (;;) {
            if (v.direction != 1) {
                store_position(v, (std::uint64_t{s.loop_start} << 33) - quantum - position(v));
                v.direction = 1;
                if (signed32(v.index) < signed32(b)) break;
            }
            store_position(v, (std::uint64_t{b} << 33) - quantum - position(v));
            v.direction = 2;
            if (signed32(v.index) >= signed32(s.loop_start)) break;
        }
    } else {
        v.playing_sample = nullptr;
        v.priority = 0;
        v.index = v.fraction = 0;
    }
}
} // namespace

SoftwareSample make_software_sample(const AudioClip& clip) {
    const auto frames = clip.frame_count();
    if ((clip.channels != 1 && clip.channels != 2) || clip.sample_rate == 0 ||
        frames == 0 || frames > static_cast<std::size_t>(INT32_MAX) ||
        clip.samples.size() % clip.channels != 0 ||
        clip.samples.size() > (std::numeric_limits<std::size_t>::max() / 2) - 36)
        throw std::invalid_argument("mode6 requires nonempty mono/stereo float PCM");
    if (std::any_of(clip.samples.begin(), clip.samples.end(), [](float x) { return !std::isfinite(x); }))
        throw std::invalid_argument("mode6 source PCM must be finite");
    SoftwareSample s;
    s.frames = static_cast<std::uint32_t>(frames);
    s.channels = clip.channels;
    s.sample_rate = clip.sample_rate;
    s.effective_flags = clip.channels == 1 ? 0x131U : 0x151U;
    s.loop_length = s.frames;
    s.storage.resize(clip.samples.size() + 36, 0);
    // Original writer is channel-outer, frame-inner; all PCM16 WAVE words reconstruct exactly.
    for (std::uint32_t c = 0; c != s.channels; ++c)
        for (std::size_t i = c; i < clip.samples.size(); i += s.channels)
            s.storage[8 + i] = quantize(clip.samples[i]);
    apply_seam(s);
    return s;
}
void set_software_sample_loop(SoftwareSample& s, std::uint32_t flags,
                              std::int32_t start, std::int32_t end) {
    validate_sample(s);
    // 1002a4f0 checks end>start BEFORE clamping an oversized inclusive end.
    if (start < 0 || end < 0 || static_cast<std::uint32_t>(start) >= s.frames || end <= start)
        throw std::invalid_argument("invalid software sample loop points");
    restore_seam(s);
    s.loop_start = static_cast<std::uint32_t>(start);
    const auto bounded_end = std::min(static_cast<std::uint32_t>(end), s.frames - 1);
    s.loop_length = bounded_end - s.loop_start + 1;
    if ((flags & 7U) != 0) {
        const auto loop = (flags & 2U) != 0 ? 2U : (flags & 4U);
        s.effective_flags = (s.effective_flags & ~7U) | loop | (flags & 1U);
    }
    apply_seam(s);
}
std::span<std::int16_t> lock_software_sample_pcm16(SoftwareSample& s) {
    validate_sample(s);
    restore_seam(s);
    return {s.storage.data() + 8, std::size_t{s.frames} * s.channels};
}
void unlock_software_sample_pcm16(SoftwareSample& s) {
    validate_sample(s);
    apply_seam(s);
}
void prepare_software_voice(SoftwareVoice& v, SoftwareSample& s, std::uint32_t rate,
                            std::int32_t hz, int volume, int pan) {
    validate_sample(s);
    (void)ramp_duration(rate);
    v = SoftwareVoice{};
    v.playing_sample = &s;
    v.effective_flags = s.effective_flags;
    set_software_frequency(v, rate, hz);
    set_software_volume(v, volume);
    set_software_pan(v, pan);
}
void set_software_frequency(SoftwareVoice& v, std::uint32_t rate, std::int32_t hz) {
    (void)ramp_duration(rate);
    v.requested_hz = hz;
    const auto scaled = signed32(ftol_low32(static_cast<long double>(hz) * v.doppler));
    v.direction = scaled < 0 ? 2U : 1U;
    const auto magnitude = std::max(200U, scaled < 0 ? 0U - static_cast<std::uint32_t>(scaled)
                                                   : static_cast<std::uint32_t>(scaled));
    v.integer_step = magnitude / rate;
    const auto remainder = magnitude % rate;
    // 10013903..1b: wide quotient/product, no extra float32 store, consume low32 only.
    v.fraction_step = ftol_low32((static_cast<long double>(remainder) / rate) * 0x1p32L);
}
void set_software_volume(SoftwareVoice& v, int volume) {
    if (v.master_volume < 0 || v.master_volume > 255)
        throw std::invalid_argument("mode6 master gain must be in [0,255]");
    v.volume = std::clamp(volume, 0, 255);
    v.effective_volume = v.muted ? 0 : (v.master_volume * v.volume) / 255;
    update_targets(v);
}
void set_software_pan(SoftwareVoice& v, int pan) {
    if (!std::isfinite(v.pan_separation) || v.pan_separation < 0 || v.pan_separation > 1)
        throw std::invalid_argument("mode6 pan separation must be in [0,1]");
    const int requested = pan == -1 ? -1 : std::clamp(pan, 0, 255);
    const float offset = static_cast<float>(requested - 128);
    v.public_pan = signed32(ftol_low32(static_cast<long double>(offset) * v.pan_separation + 128.0L));
    v.pan = v.public_pan;
    update_targets(v);
}
void mix_software_pcm16(std::span<std::int16_t> output, std::span<SoftwareVoice> voices,
                        std::uint32_t rate) {
    if ((output.size() & 1U) != 0 || output.size() / 2 > static_cast<std::size_t>(INT32_MAX))
        throw std::invalid_argument("mode6 output requires whole stereo frames");
    const auto duration = ramp_duration(rate);
    std::fill(output.begin(), output.end(), std::int16_t{0}); // 10031b53 exactly4N bytes
    if (output.empty()) return;
    const auto frames = static_cast<std::uint32_t>(output.size() / 2);
    for (auto& v : voices) {
        if (v.playing_sample == nullptr || v.paused) continue;
        const auto& s = *v.playing_sample;
        v.fraction &= 0xffff0000U;
        v.fraction_step &= 0xffff0000U;
        const auto* pcm = s.storage.data() + 8;
        std::uint32_t done = 0;
        while (done < frames && v.playing_sample != nullptr) {
            bool boundary;
            const auto before_ramp = boundary_chunk(v, s, frames - done, boundary);
            const auto ramp = prepare_ramp(v, duration);
            const auto chunk = ramp.remaining == 0 ? before_ramp : std::min(before_ramp, ramp.remaining);
            const bool ramping = ramp.remaining != 0;
            auto p = position(v);
            const auto increment = step(v);
            if (v.ramp_remaining == 0 && v.target_left == 0 && v.target_right == 0) {
                p += increment * chunk; // Original zero-gain bulk two-word advance, no reads.
            } else {
                for (std::uint32_t i = 0; i != chunk; ++i) {
                    const auto index = static_cast<std::ptrdiff_t>(signed32(static_cast<std::uint32_t>(p >> 32)));
                    std::int32_t left, right;
                    if (s.channels == 1) {
                        const auto weight = static_cast<std::uint32_t>(p) >> 17;
                        left = right = asr(pcm[index] * static_cast<std::int32_t>(32768 - weight) +
                                           pcm[index + 1] * static_cast<std::int32_t>(weight), 15);
                    } else {
                        left = pcm[index * 2];
                        right = pcm[index * 2 + 1];
                    }
                    const auto gl = s.channels == 1 && ramping ? v.current_left_q8
                                                              : static_cast<std::uint32_t>(v.target_left) << 8;
                    const auto gr = s.channels == 1 && ramping ? v.current_right_q8
                                                              : static_cast<std::uint32_t>(v.target_right) << 8;
                    const auto dst = std::size_t{done + i} * 2;
                    output[dst] = saturate(output[dst] + contribution(left, gl));
                    output[dst + 1] = saturate(output[dst + 1] + contribution(right, gr));
                    if (s.channels == 1 && ramping) {
                        v.current_left_q8 = static_cast<std::uint16_t>(v.current_left_q8 + static_cast<std::uint32_t>(ramp.left));
                        v.current_right_q8 = static_cast<std::uint16_t>(v.current_right_q8 + static_cast<std::uint32_t>(ramp.right));
                    }
                    p += increment;
                }
            }
            store_position(v, p);
            done += chunk;
            bool ramp_finished = false;
            if (ramping) {
                // Stereo16 does not update current scratch Q8; only remaining and the final snap.
                v.ramp_remaining -= chunk;
                if (v.ramp_remaining == 0) {
                    v.current_left_q8 = static_cast<std::uint32_t>(v.target_left) << 8;
                    v.current_right_q8 = static_cast<std::uint32_t>(v.target_right) << 8;
                    v.delta_left = v.delta_right = 0;
                    ramp_finished = true;
                }
            }
            // 10033a3a: a ramp-only cap must restart chunk calculation, not take old boundary.
            if (ramp_finished && before_ramp != chunk) continue;
            if (boundary) finish_boundary(v, s);
        }
    }
    // Default FMUSIC list is empty; mode6's1003216a endpoint preserves these word bits.
}
} // namespace supercan
