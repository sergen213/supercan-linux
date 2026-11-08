#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace supercan {

struct AudioClip;

// Explicitly the original mode6 interleaved PCM16 software path, not an SDK handle.
struct SoftwareSample {
    std::vector<std::int16_t> storage; // payload starts at word8; S+72 bytes total
    std::uint32_t frames{};
    std::uint32_t channels{};
    std::uint32_t sample_rate{};
    std::uint32_t effective_flags{};
    std::uint32_t loop_start{};
    std::uint32_t loop_length{};
    std::int32_t saved_seam_index{-1};
};

struct SoftwareVoice {
    SoftwareSample* playing_sample{}; // sample and its storage must outlive the voice
    std::uint32_t effective_flags{};
    std::uint32_t index{}, fraction{}, integer_step{}, fraction_step{};
    std::uint32_t direction{1};
    std::uint32_t current_left_q8{}, current_right_q8{};
    std::int32_t target_left{}, target_right{}, last_left{}, last_right{};
    std::int32_t delta_left{}, delta_right{};
    std::uint32_t ramp_remaining{};
    std::int32_t requested_hz{}, volume{255}, master_volume{255};
    std::int32_t effective_volume{255}, public_pan{128}, pan{128};
    std::int32_t distance_gain{255}, importance{}, priority{255};
    float doppler{1.0F}, pan_separation{1.0F};
    bool paused{}, muted{};
};

SoftwareSample make_software_sample(const AudioClip& clip);
// Public mode normalization prefers normal2 over pingpong4; nonloop1 is retained.
void set_software_sample_loop(SoftwareSample& sample, std::uint32_t loop_flags,
                              std::int32_t start, std::int32_t inclusive_end);
// Writable payload access restores the previous seam; unlock applies literal helper precedence.
std::span<std::int16_t> lock_software_sample_pcm16(SoftwareSample& sample);
void unlock_software_sample_pcm16(SoftwareSample& sample);
void prepare_software_voice(SoftwareVoice& voice, SoftwareSample& sample,
                            std::uint32_t output_rate, std::int32_t requested_hz,
                            int volume = 255, int pan = 128);
void set_software_frequency(SoftwareVoice& voice, std::uint32_t output_rate,
                            std::int32_t requested_hz);
void set_software_volume(SoftwareVoice& voice, int volume);
void set_software_pan(SoftwareVoice& voice, int pan);
// Clears exactly the output span, then PADDSW-mixes each voice in supplied list order.
void mix_software_pcm16(std::span<std::int16_t> interleaved_stereo_output,
                        std::span<SoftwareVoice> ordered_voices,
                        std::uint32_t output_rate);

} // namespace supercan
