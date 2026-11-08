#include "audio/decode.hpp"
#include "audio/software_mixer.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cfenv>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>

namespace {
using namespace supercan;
SoftwareSample sample(std::initializer_list<std::int16_t> words, std::uint32_t channels = 1) {
    SoftwareSample s;
    s.frames = static_cast<std::uint32_t>(words.size() / channels);
    s.channels = channels;
    s.sample_rate = 44100;
    s.effective_flags = channels == 1 ? 0x131U : 0x151U;
    s.loop_length = s.frames;
    s.storage.resize(words.size() + 36);
    std::copy(words.begin(), words.end(), s.storage.begin() + 8);
    unlock_software_sample_pcm16(s);
    return s;
}
void steady(SoftwareVoice& v) {
    v.current_left_q8 = static_cast<std::uint32_t>(v.target_left) << 8;
    v.current_right_q8 = static_cast<std::uint32_t>(v.target_right) << 8;
}
void pcm_writer_rounding() {
    std::fenv_t saved_environment;
    const auto saved = std::feholdexcept(&saved_environment);
    assert(saved == 0);
    AudioClip clip;
    clip.sample_rate = 44100;
    clip.channels = 1;
    clip.samples = {0.5F / 32768, 1.5F / 32768, 2.5F / 32768,
                    -0.5F / 32768, -1.5F / 32768, -2.5F / 32768};
    constexpr std::array modes{FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    constexpr std::array<std::array<std::int16_t, 6>, 4> expected{{
        {0, 2, 2, 0, -2, -2},
        {0, 1, 2, -1, -2, -3},
        {1, 2, 3, 0, -1, -2},
        {0, 1, 2, 0, -1, -2},
    }};
    for (std::size_t mode = 0; mode != modes.size(); ++mode) {
        const auto changed = std::fesetround(modes[mode]);
        assert(changed == 0);
        auto s = make_software_sample(clip);
        assert(s.frames == 6 && s.channels == 1 && s.sample_rate == 44100);
        const auto words = lock_software_sample_pcm16(s);
        assert(std::equal(words.begin(), words.end(), expected[mode].begin(), expected[mode].end()));
        assert(std::fegetround() == modes[mode]);
    }
    const auto changed = std::fesetround(FE_TONEAREST);
    assert(changed == 0);
    // Finite scaled values outside int32 produce x87's masked-invalid indefinite,
    // which clamps negative even for a positive input; ordinary excess clamps normally.
    clip.samples = {1.0F, -1.0F, 2.0F, -2.0F, 65535.0F, 65536.0F, -131072.0F,
                    32767.5F / 32768, -32768.5F / 32768};
    auto s = make_software_sample(clip);
    const auto words = lock_software_sample_pcm16(s);
    constexpr std::array<std::int16_t, 9> clamped{
        32767, -32768, 32767, -32768, 32767, -32768, -32768, 32767, -32768};
    assert(std::equal(words.begin(), words.end(), clamped.begin(), clamped.end()));
    const auto restored = std::fesetenv(&saved_environment);
    assert(restored == 0);
}
void pcm16_source_reconstruction() {
    std::fenv_t saved_environment;
    const auto saved = std::fegetenv(&saved_environment);
    assert(saved == 0);
    const auto changed = std::fesetround(FE_TONEAREST);
    assert(changed == 0);
    AudioClip clip;
    clip.sample_rate = 48000;
    clip.channels = 2;
    clip.samples.resize(65536);
    for (std::int32_t word = -32768; word <= 32767; ++word)
        clip.samples[static_cast<std::size_t>(word + 32768)] = static_cast<float>(word) / 32768.0F;
    auto s = make_software_sample(clip);
    assert(s.frames == 32768 && s.channels == 2 && s.sample_rate == 48000);
    const auto words = lock_software_sample_pcm16(s);
    assert(words.size() == 65536);
    for (std::int32_t word = -32768; word <= 32767; ++word)
        assert(words[static_cast<std::size_t>(word + 32768)] == word);
    const auto restored = std::fesetenv(&saved_environment);
    assert(restored == 0);
}
void witnesses() {
    auto s = sample({0, 32767, 0});
    SoftwareVoice v;
    prepare_software_voice(v, s, 44100, 22050, 255, -1);
    assert(v.integer_step == 0 && v.fraction_step == 0x80000000U);
    steady(v);
    std::array<std::int16_t, 8> out{};
    mix_software_pcm16(out, std::span(&v, 1), 44100);
    assert((out == std::array<std::int16_t, 8>{0, 0, 16319, 16319, 32639, 32639, 16319, 16319}));
    auto stereo = sample({0, 0, 32767, 32767, 0, 0}, 2);
    prepare_software_voice(v, stereo, 44100, 22050, 255, -1);
    mix_software_pcm16(out, std::span(&v, 1), 44100);
    assert((out == std::array<std::int16_t, 8>{0, 0, 0, 0, 32639, 32639, 32639, 32639}));
    prepare_software_voice(v, s, 44100, 44100);
    assert(v.target_left == 180 && v.target_right == 181);
    v.distance_gain = 128;
    set_software_volume(v, 128);
    assert(v.target_left == 45 && v.target_right == 45);
    set_software_pan(v, -1);
    assert(v.target_left == 128 && v.target_right == 128);
    v.pan_separation = 0.5F;
    set_software_pan(v, -1);
    assert(v.public_pan == 63 && v.pan == 63);
}
void seams_and_end() {
    auto s = sample({100, 200, 300, 400});
    assert(s.storage.size() * 2 == 8 + 72);
    assert(s.storage[12] == 0 && s.saved_seam_index == 4);
    set_software_sample_loop(s, 2, 0, 2);
    assert(s.storage[11] == 100 && s.storage[14] == 400);
    set_software_sample_loop(s, 4, 1, 3);
    assert(s.storage[11] == 400 && s.storage[12] == 400);
    auto writable = lock_software_sample_pcm16(s);
    assert(s.saved_seam_index == -1 && writable[3] == 400);
    writable[3] = 500;
    unlock_software_sample_pcm16(s);
    assert(s.storage[12] == 500);
    // Public SetMode prefers normal2; literal unlock helper prefers pingpong4.
    set_software_sample_loop(s, 6, 0, 2);
    assert((s.effective_flags & 7U) == 2 && s.storage[11] == 100);
    s.effective_flags |= 4;
    unlock_software_sample_pcm16(s);
    assert(s.storage[11] == 300);
    set_software_sample_loop(s, 1, 0, 3);
    SoftwareVoice v;
    prepare_software_voice(v, s, 44100, 44100, 255, -1);
    v.paused = true;
    std::array<std::int16_t, 12> out;
    out.fill(123);
    mix_software_pcm16(out, std::span(&v, 1), 44100);
    assert(std::all_of(out.begin(), out.end(), [](auto x) { return x == 0; }));
    assert(v.playing_sample == &s && v.index == 0 && v.ramp_remaining == 0);
    v.paused = false;
    steady(v);
    mix_software_pcm16(out, std::span(&v, 1), 44100);
    assert(v.playing_sample == nullptr && v.index == 0 && v.fraction == 0 && v.priority == 0);
    assert(out[6] == 498 && out[8] == 0 && out[10] == 0);
}
void reverse_launch_ends_before_read() {
    auto s = sample({32767, 32767, 32767, 32767});
    SoftwareVoice v;
    prepare_software_voice(v, s, 44100, -44100, 255, -1);
    assert(v.index == 0 && v.fraction == 0 && v.direction == 2);
    steady(v);
    std::array<std::int16_t, 4> out{123, 123, 123, 123};
    mix_software_pcm16(out, std::span(&v, 1), 44100);
    assert((out == std::array<std::int16_t, 4>{0, 0, 0, 0}));
    assert(v.playing_sample == nullptr && v.index == 0 && v.fraction == 0 && v.priority == 0);
}
void loop_point_validation_before_clamp() {
    auto s = sample({100, 200, 300, 400});
    set_software_sample_loop(s, 2, 1, 2);
    constexpr std::array<std::array<std::int32_t, 2>, 6> invalid{{
        {-1, 2}, {0, -1}, {4, 99}, {1, 1}, {3, 3}, {2, 1},
    }};
    for (const auto& points : invalid) {
        bool rejected = false;
        try {
            set_software_sample_loop(s, 4, points[0], points[1]);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        assert(rejected);
        assert(s.loop_start == 1 && s.loop_length == 2 && (s.effective_flags & 7U) == 2);
        assert(s.storage[11] == 200 && s.saved_seam_index == 3);
    }
    // end==start is invalid, but end>start can become L1 only AFTER end clamping.
    set_software_sample_loop(s, 4, 3, 99);
    assert(s.loop_start == 3 && s.loop_length == 1 && (s.effective_flags & 7U) == 4);
    assert(s.storage[11] == 400 && s.storage[12] == 400);
}
void pingpong_quantum_and_signed_prefix() {
    auto s = sample({32767, 1000, 2000, 3000});
    set_software_sample_loop(s, 4, 0, 2);
    SoftwareVoice v;
    prepare_software_voice(v, s, 44100, 22050, 255, -1);
    steady(v);
    v.index = 3;
    std::array<std::int16_t, 2> out;
    mix_software_pcm16(out, std::span(&v, 1), 44100);
    assert((out == std::array<std::int16_t, 2>{1992, 1992}));
    assert(v.index == 2 && v.fraction == 0x7fff0000U && v.direction == 2);
    prepare_software_voice(v, s, 44100, -22050, 255, -1);
    steady(v);
    // Lower reflection reads index -1 at fraction ffff0000 from the original
    // zeroed 16-byte prefix, rather than clamping the source cursor to index0.
    assert(s.storage[7] == 0);
    mix_software_pcm16(out, std::span(&v, 1), 44100);
    assert((out == std::array<std::int16_t, 2>{32638, 32638}));
    assert(v.index == 0 && v.fraction == 0x7fff0000U && v.direction == 1);
}
void normal_wrap_wins_over_literal_helper_flags6() {
    auto s = sample({100, 1000, 2000, 3000});
    set_software_sample_loop(s, 6, 1, 2);
    assert((s.effective_flags & 7U) == 2 && s.storage[11] == 1000);
    SoftwareVoice v;
    prepare_software_voice(v, s, 44100, 22050, 255, -1);
    steady(v);
    v.index = 2;
    v.fraction = 0x80000000U;
    std::array<std::int16_t, 2> out;
    mix_software_pcm16(out, std::span(&v, 1), 44100);
    assert((out == std::array<std::int16_t, 2>{1494, 1494}));
    assert(v.index == 1 && v.fraction == 0 && v.direction == 1);
    s.effective_flags |= 4;
    unlock_software_sample_pcm16(s);
    assert((s.effective_flags & 7U) == 6 && s.storage[11] == 2000);
    prepare_software_voice(v, s, 44100, 22050, 255, -1);
    steady(v);
    v.index = 2;
    v.fraction = 0x80000000U;
    mix_software_pcm16(out, std::span(&v, 1), 44100);
    assert((out == std::array<std::int16_t, 2>{1992, 1992}));
    assert(v.index == 1 && v.fraction == 0 && v.direction == 1);
}
void saturation_order() {
    auto a = sample({30118, 30118, 30118, 30118}, 2);
    auto b = sample({-30117, -30117, -30117, -30117}, 2);
    std::array<SoftwareVoice, 3> v;
    prepare_software_voice(v[0], a, 44100, 44100, 255, -1);
    prepare_software_voice(v[1], a, 44100, 44100, 255, -1);
    prepare_software_voice(v[2], b, 44100, 44100, 255, -1);
    std::array<std::int16_t, 2> out;
    mix_software_pcm16(out, v, 44100);
    assert(out[0] == 2767 && out[1] == 2767);
    std::swap(v[0], v[2]);
    mix_software_pcm16(out, v, 44100);
    assert(out[0] == 30000 && out[1] == 30000);
}
void ramp_and_q16() {
    auto mono = sample({32767, 32767, 32767, 32767});
    SoftwareVoice v;
    prepare_software_voice(v, mono, 44100, 44100, 255, -1);
    std::array<std::int16_t, 4> out;
    mix_software_pcm16(out, std::span(&v, 1), 44100);
    assert(out[0] == 0 && out[2] == 254);
    assert(v.current_left_q8 == 1020 && v.ramp_remaining == 126);
    auto stereo = sample({32767, -32768, 32767, -32768}, 2);
    prepare_software_voice(v, stereo, 44100, 44100, 255, -1);
    mix_software_pcm16(std::span(out).first(2), std::span(&v, 1), 44100);
    assert(out[0] == 32639 && out[1] == -32640);
    assert(v.current_left_q8 == 0 && v.ramp_remaining == 127);
    prepare_software_voice(v, mono, 44100, 200, 0, -1);
    const auto raw_step = v.fraction_step;
    v.fraction = 0x1234ffffU;
    mix_software_pcm16(std::span(out).first(2), std::span(&v, 1), 44100);
    assert(v.fraction_step == (raw_step & 0xffff0000U));
    assert(v.fraction == 0x12340000U + (raw_step & 0xffff0000U));
    prepare_software_voice(v, mono, 44100, 0);
    assert(v.direction == 1 && v.requested_hz == 0 && v.fraction_step != 0);
    set_software_frequency(v, 44100, -1);
    assert(v.direction == 2 && v.integer_step == 0);
}
void persistent_ramp_cap_matches_split_render() {
    for (const std::uint32_t channels : {1U, 2U}) {
        AudioClip clip;
        clip.sample_rate = 44100;
        clip.channels = channels;
        clip.samples.resize(300 * channels, 32767.0F / 32768);
        if (channels == 2)
            for (std::size_t i = 1; i < clip.samples.size(); i += 2) clip.samples[i] = -1.0F;
        auto s = make_software_sample(clip);
        SoftwareVoice full, split;
        prepare_software_voice(full, s, 44100, 44100, 255, -1);
        split = full;
        std::array<std::int16_t, 640> unsplit_out, split_out;
        // The 128-frame ramp cap precedes the 300-frame end boundary. Taking
        // the old boundary after the ramp cap would terminate 172 frames early.
        mix_software_pcm16(unsplit_out, std::span(&full, 1), 44100);
        mix_software_pcm16(std::span(split_out).first(2), std::span(&split, 1), 44100);
        assert(split.ramp_remaining == 127);
        assert(split.current_left_q8 == (channels == 1 ? 510U : 0U));
        assert(split.current_right_q8 == split.current_left_q8);
        mix_software_pcm16(std::span(split_out).subspan(2, 252), std::span(&split, 1), 44100);
        assert(split.index == 127 && split.ramp_remaining == 1);
        assert(split.current_left_q8 == (channels == 1 ? 64770U : 0U));
        assert(split.current_right_q8 == split.current_left_q8);
        mix_software_pcm16(std::span(split_out).subspan(254, 2), std::span(&split, 1), 44100);
        assert(split.index == 128 && split.ramp_remaining == 0);
        assert(split.current_left_q8 == 65280 && split.current_right_q8 == 65280);
        assert(split.delta_left == 0 && split.delta_right == 0);
        mix_software_pcm16(std::span(split_out).subspan(256), std::span(&split, 1), 44100);
        assert(unsplit_out == split_out);
        assert(unsplit_out[0] == (channels == 1 ? 0 : 32639));
        assert(unsplit_out[2] == (channels == 1 ? 254 : 32639));
        for (std::size_t frame = 128; frame != 300; ++frame) {
            assert(unsplit_out[frame * 2] == 32639);
            assert(unsplit_out[frame * 2 + 1] == (channels == 1 ? 32639 : -32640));
        }
        assert(std::all_of(unsplit_out.begin() + 600, unsplit_out.end(), [](auto x) { return x == 0; }));
        assert(full.playing_sample == nullptr && split.playing_sample == nullptr);
        assert(full.index == 0 && split.index == 0 && full.fraction == 0 && split.fraction == 0);
        assert(full.ramp_remaining == 0 && full.current_left_q8 == 65280 && full.current_right_q8 == 65280);
    }
}
void boundary_chunks_match_split_render() {
    auto s = sample({0, 32767, 0, -32768});
    set_software_sample_loop(s, 2, 0, 3);
    SoftwareVoice full, split;
    prepare_software_voice(full, s, 44100, 22050, 255, -1);
    steady(full);
    split = full;
    std::array<std::int16_t, 80> unsplit_out, split_out;
    mix_software_pcm16(unsplit_out, std::span(&full, 1), 44100);
    std::size_t offset = 0;
    for (const std::size_t frames : {3U, 4U, 1U, 32U}) {
        mix_software_pcm16(std::span(split_out).subspan(offset, frames * 2), std::span(&split, 1), 44100);
        offset += frames * 2;
    }
    assert(unsplit_out == split_out);
    constexpr std::array<std::int16_t, 8> cycle{0, 16319, 32639, 16319, 0, -16320, -32640, -16320};
    for (std::size_t frame = 0; frame != 40; ++frame) {
        assert(unsplit_out[frame * 2] == cycle[frame % cycle.size()]);
        assert(unsplit_out[frame * 2 + 1] == cycle[frame % cycle.size()]);
    }
    assert(full.index == 0 && split.index == 0 && full.fraction == 0 && split.fraction == 0);
    assert(full.direction == 1 && split.direction == 1);
}
void changed_target_preserves_matched_lane_delta() {
    auto s = sample({10000, 10000, 10000, 10000});
    SoftwareVoice v;
    prepare_software_voice(v, s, 44100, 44100, 255, -1);
    v.current_left_q8 = 25600;
    v.current_right_q8 = 0;
    v.target_left = 100;
    v.target_right = 200;
    v.last_left = 90;
    v.last_right = 100;
    v.delta_left = 256;
    v.delta_right = 256;
    v.ramp_remaining = 20;
    std::array<std::int16_t, 2> out;
    mix_software_pcm16(out, std::span(&v, 1), 44100);
    assert((out == std::array<std::int16_t, 2>{3906, 0}));
    assert(v.current_left_q8 == 25600 && v.current_right_q8 == 400 && v.ramp_remaining == 127);
    assert(v.delta_left == 256 && v.delta_right == 400);
    mix_software_pcm16(out, std::span(&v, 1), 44100);
    assert((out == std::array<std::int16_t, 2>{3906, 61}));
    assert(v.current_left_q8 == 25856 && v.current_right_q8 == 800 && v.ramp_remaining == 126);
    mix_software_pcm16(out, std::span(&v, 1), 44100);
    assert((out == std::array<std::int16_t, 2>{3945, 122}));
    assert(v.current_left_q8 == 26112 && v.current_right_q8 == 1200 && v.ramp_remaining == 125);
}
void pan_callback_uses_stored_effective_volume() {
    auto s = sample({10000, 10000, 10000, 10000});
    SoftwareVoice v;
    prepare_software_voice(v, s, 44100, 44100, 128, -1);
    assert(v.effective_volume == 128 && v.target_left == 128 && v.target_right == 128);
    v.master_volume = 0;
    v.muted = true;
    set_software_pan(v, 128);
    assert(v.effective_volume == 128 && v.target_left == 90 && v.target_right == 90);
    set_software_volume(v, 128);
    assert(v.effective_volume == 0 && v.target_left == 0 && v.target_right == 0);
}
} // namespace

int main() {
    pcm_writer_rounding();
    pcm16_source_reconstruction();
    witnesses();
    seams_and_end();
    reverse_launch_ends_before_read();
    loop_point_validation_before_clamp();
    pingpong_quantum_and_signed_prefix();
    normal_wrap_wins_over_literal_helper_flags6();
    saturation_order();
    ramp_and_q16();
    persistent_ramp_cap_matches_split_render();
    boundary_chunks_match_split_render();
    changed_target_preserves_matched_lane_delta();
    pan_callback_uses_stored_effective_volume();
}
