#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace supercan {

enum class AudioCodec { pcm_wave, vorbis };

struct AudioClip {
    // Owned, native-endian IEEE float32 PCM, interleaved in source channel order.
    // PCM WAVE retains its channel order; Vorbis retains Vorbis channel order.
    std::vector<float> samples;
    std::uint32_t sample_rate{};
    std::uint32_t channels{};
    AudioCodec codec{};

    [[nodiscard]] std::size_t frame_count() const noexcept {
        return channels == 0 ? 0 : samples.size() / channels;
    }
};

[[nodiscard]] constexpr std::string_view audio_codec_name(AudioCodec codec) noexcept {
    return codec == AudioCodec::vorbis ? "vorbis" : "pcm_wave";
}

// Dispatches on bytes, never filename/extension. Borrows input only during this
// call; no audio-device/system initialization is needed. Throws std::runtime_error
// for unsupported, malformed, truncated, empty or over-limit media.
// Supports integer PCM RIFF WAVE (8/16/24/32-bit) and Ogg/Vorbis; chained Vorbis
// links must keep the same rate/channel count. Limits: 256 MiB encoded and decoded
// PCM, 30 minutes, 1..8 channels, 8000..192000 Hz. WAVE signed 16-bit samples
// convert exactly to sample / 32768.0f; no gain, resampling or channel remixing.
// Vorbis uses the privately named BSD original-numeric decoder; system libogg
// supplies transport. Original-library numeric evidence is scoped separately
// from original Windows game/backend or audible waveform parity.
[[nodiscard]] AudioClip decode_audio(std::span<const std::uint8_t> bytes);

} // namespace supercan
