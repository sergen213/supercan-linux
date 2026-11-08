#include "audio/decode.hpp"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_stdinc.h>
#define OV_EXCLUDE_STATIC_CALLBACKS
#include "audio/vendor/original_numeric_vorbis/include/vorbis/vorbisfile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>

namespace supercan {
namespace {

constexpr std::size_t byte_limit = 256U * 1024U * 1024U;
constexpr std::uint64_t duration_limit_seconds = 30U * 60U;
constexpr std::size_t ogg_chain_limit = 64;
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);

[[noreturn]] void fail(std::string_view reason) {
    throw std::runtime_error("audio: " + std::string(reason));
}

[[noreturn]] void sdl_fail(std::string_view operation) {
    fail(std::string(operation) + ": " + SDL_GetError());
}

bool magic(std::span<const std::uint8_t> bytes, std::size_t at, std::string_view value) {
    return at <= bytes.size() && value.size() <= bytes.size() - at &&
           std::memcmp(bytes.data() + at, value.data(), value.size()) == 0;
}

std::uint16_t u16(std::span<const std::uint8_t> bytes, std::size_t at) {
    return static_cast<std::uint16_t>(static_cast<unsigned>(bytes[at]) |
                                      (static_cast<unsigned>(bytes[at + 1]) << 8));
}

std::uint32_t u32(std::span<const std::uint8_t> bytes, std::size_t at) {
    return static_cast<std::uint32_t>(bytes[at]) |
           (static_cast<std::uint32_t>(bytes[at + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[at + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[at + 3]) << 24);
}

void validate_format(std::uint64_t rate, std::uint64_t channels) {
    if (rate < 8000 || rate > 192000 || channels == 0 || channels > 8) {
        fail("unsupported sample rate/channel count (8000..192000 Hz, 1..8 channels required)");
    }
}

std::size_t sample_count(std::uint64_t frames, std::uint64_t rate, std::uint64_t channels) {
    validate_format(rate, channels);
    if (frames == 0) fail("empty decoded audio");
    if (frames > rate * duration_limit_seconds) fail("decoded duration exceeds 30 minutes");
    if (frames > byte_limit / sizeof(float) / channels) fail("decoded PCM exceeds 256 MiB");
    return static_cast<std::size_t>(frames * channels);
}

struct WaveInfo {
    std::uint32_t rate{};
    std::uint16_t channels{};
    std::uint16_t bits{};
    std::uint16_t block_align{};
    std::size_t data_size{};
};

WaveInfo validate_wave(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 12 || !magic(bytes, 8, "WAVE")) fail("truncated or unsupported RIFF WAVE header");
    const auto declared_size = static_cast<std::uint64_t>(u32(bytes, 4)) + 8;
    if (declared_size != bytes.size()) fail("WAVE RIFF size does not match input length");
    WaveInfo result;
    bool have_format = false;
    bool have_data = false;
    for (std::size_t at = 12; at < bytes.size();) {
        if (bytes.size() - at < 8) fail("truncated WAVE chunk header");
        const std::size_t length = u32(bytes, at + 4);
        const std::size_t payload = at + 8;
        if (length > bytes.size() - payload) fail("truncated WAVE chunk payload");
        const std::size_t padding = length & 1U;
        if (padding > bytes.size() - payload - length) fail("missing WAVE chunk padding");
        if (magic(bytes, at, "fmt ")) {
            if (have_format || length < 16) fail("duplicate or truncated WAVE fmt chunk");
            if (u16(bytes, payload) != 1) fail("unsupported WAVE encoding (integer PCM required)");
            if (length != 16 && (length < 18 || u16(bytes, payload + 16) != length - 18)) {
                fail("malformed WAVE fmt extension length");
            }
            result.channels = u16(bytes, payload + 2);
            result.rate = u32(bytes, payload + 4);
            result.block_align = u16(bytes, payload + 12);
            result.bits = u16(bytes, payload + 14);
            validate_format(result.rate, result.channels);
            if (result.bits != 8 && result.bits != 16 && result.bits != 24 && result.bits != 32) {
                fail("unsupported integer PCM WAVE bit depth");
            }
            const auto align = static_cast<std::uint32_t>(result.channels) * (result.bits / 8U);
            if (result.block_align != align || u32(bytes, payload + 8) != result.rate * align) {
                fail("inconsistent WAVE block alignment/byte rate");
            }
            have_format = true;
        } else if (magic(bytes, at, "data")) {
            if (have_data || !have_format) fail("duplicate WAVE data chunk or data before fmt");
            result.data_size = length;
            have_data = true;
        }
        at = payload + length + padding;
    }
    if (!have_format || !have_data) fail("WAVE requires fmt and data chunks");
    if (result.data_size % result.block_align != 0) fail("partial WAVE sample frame");
    (void)sample_count(result.data_size / result.block_align, result.rate, result.channels);
    return result;
}

AudioClip decode_wave(std::span<const std::uint8_t> bytes) {
    const auto info = validate_wave(bytes);
    const auto frames = info.data_size / info.block_align;
    SDL_IOStream* io = SDL_IOFromConstMem(bytes.data(), bytes.size());
    if (!io) sdl_fail("opening WAVE memory input");
    SDL_AudioSpec source{};
    Uint8* raw = nullptr;
    Uint32 raw_size = 0;
    const bool loaded = SDL_LoadWAV_IO(io, true, &source, &raw, &raw_size);
    const std::unique_ptr<Uint8, decltype(&SDL_free)> buffer(raw, SDL_free);
    if (!loaded) sdl_fail("decoding PCM WAVE");
    const auto decoded_frame_size = SDL_AUDIO_FRAMESIZE(source);
    if (!raw || source.freq != static_cast<int>(info.rate) ||
        source.channels != static_cast<int>(info.channels) || decoded_frame_size <= 0 ||
        static_cast<std::uint64_t>(raw_size) != frames * static_cast<unsigned>(decoded_frame_size) ||
        raw_size > static_cast<Uint32>(std::numeric_limits<int>::max())) {
        fail("SDL WAVE output disagrees with validated PCM layout");
    }
    AudioClip clip;
    clip.sample_rate = info.rate;
    clip.channels = info.channels;
    clip.codec = AudioCodec::pcm_wave;
    clip.samples.resize(sample_count(frames, info.rate, info.channels));
    const SDL_AudioSpec destination{SDL_AUDIO_F32, source.channels, source.freq};
    const std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> stream(
        SDL_CreateAudioStream(&source, &destination), SDL_DestroyAudioStream);
    if (!stream) sdl_fail("creating WAVE float32 conversion stream");
    // SDL 3.4 borrows the WAV buffer until stream destruction; no extra input copy.
    if (!SDL_PutAudioStreamDataNoCopy(stream.get(), buffer.get(), static_cast<int>(raw_size), nullptr, nullptr) ||
        !SDL_FlushAudioStream(stream.get())) {
        sdl_fail("queueing WAVE float32 conversion");
    }
    const int output_size = static_cast<int>(clip.samples.size() * sizeof(float));
    if (SDL_GetAudioStreamAvailable(stream.get()) != output_size) {
        fail("unexpected WAVE float32 conversion length");
    }
    const int received = SDL_GetAudioStreamData(stream.get(), clip.samples.data(), output_size);
    if (received < 0) sdl_fail("reading WAVE float32 conversion");
    if (received != output_size) fail("incomplete WAVE float32 conversion");
    return clip;
}

constexpr auto ogg_crc_table = [] {
    std::array<std::uint32_t, 256> table{};
    for (std::size_t i = 0; i < table.size(); ++i) {
        auto value = static_cast<std::uint32_t>(i) << 24;
        for (int bit = 0; bit < 8; ++bit) {
            value = (value << 1) ^ ((value & 0x80000000U) ? 0x04c11db7U : 0U);
        }
        table[i] = value;
    }
    return table;
}();

// libvorbisfile may recover from damaged pages or a missing tail. The asset
// boundary instead requires complete CRC-valid, non-multiplexed logical streams.
void validate_ogg(std::span<const std::uint8_t> bytes) {
    bool ended = true;
    bool continued = false;
    std::uint32_t serial = 0;
    std::uint32_t sequence = 0;
    std::size_t chains = 0;
    for (std::size_t at = 0; at < bytes.size();) {
        if (bytes.size() - at < 27 || !magic(bytes, at, "OggS")) fail("truncated or malformed Ogg page");
        const auto flags = bytes[at + 5];
        const std::size_t segments = bytes[at + 26];
        if (bytes[at + 4] != 0 || (flags & 0xf8U) != 0) fail("unsupported Ogg page header");
        if (segments > bytes.size() - at - 27) fail("truncated Ogg segment table");
        std::size_t body_size = 0;
        for (std::size_t i = 0; i < segments; ++i) body_size += bytes[at + 27 + i];
        const std::size_t header_size = 27 + segments;
        if (body_size > bytes.size() - at - header_size) fail("truncated Ogg page body");
        const std::size_t page_size = header_size + body_size;
        std::uint32_t crc = 0;
        for (std::size_t i = 0; i < page_size; ++i) {
            const auto value = (i >= 22 && i < 26) ? 0U : static_cast<unsigned>(bytes[at + i]);
            crc = (crc << 8) ^ ogg_crc_table[((crc >> 24) ^ value) & 0xffU];
        }
        if (crc != u32(bytes, at + 22)) fail("Ogg page checksum mismatch");
        if (ended) {
            if ((flags & 2U) == 0 || (flags & 1U) != 0 || u32(bytes, at + 18) != 0) {
                fail("Ogg logical stream requires an initial BOS page");
            }
            if (++chains > ogg_chain_limit) fail("unsupported Ogg chain: exceeds 64 logical stream budget");
            serial = u32(bytes, at + 14);
            sequence = 0;
            continued = false;
            ended = false;
        } else if ((flags & 2U) != 0 || u32(bytes, at + 14) != serial) {
            fail("unsupported multiplexed Ogg streams or missing EOS");
        }
        if (u32(bytes, at + 18) != sequence || ((flags & 1U) != 0) != continued) {
            fail("Ogg page sequence/packet continuation mismatch");
        }
        ++sequence;
        if (segments != 0) continued = bytes[at + 27 + segments - 1] == 255;
        if ((flags & 4U) != 0) {
            if (continued) fail("Ogg EOS ends with an incomplete packet");
            ended = true;
        }
        at += page_size;
    }
    if (!ended) fail("truncated Ogg stream: missing EOS page");
}

struct MemoryInput {
    std::span<const std::uint8_t> bytes;
    std::size_t position{};
};

std::size_t vorbis_read(void* target, std::size_t size, std::size_t count, void* opaque) {
    auto& input = *static_cast<MemoryInput*>(opaque);
    if (size == 0) return 0;
    const auto elements = std::min(count, (input.bytes.size() - input.position) / size);
    const auto length = elements * size;
    if (length != 0) std::memcpy(target, input.bytes.data() + input.position, length);
    input.position += length;
    return elements;
}

int vorbis_seek(void* opaque, ogg_int64_t offset, int whence) {
    auto& input = *static_cast<MemoryInput*>(opaque);
    ogg_int64_t base = 0;
    if (whence == SEEK_CUR) base = static_cast<ogg_int64_t>(input.position);
    else if (whence == SEEK_END) base = static_cast<ogg_int64_t>(input.bytes.size());
    else if (whence != SEEK_SET) return -1;
    // Input is <=256 MiB, so these comparisons avoid signed addition overflow.
    if (offset < -base || offset > static_cast<ogg_int64_t>(input.bytes.size()) - base) return -1;
    input.position = static_cast<std::size_t>(base + offset);
    return 0;
}

long vorbis_tell(void* opaque) {
    return static_cast<long>(static_cast<MemoryInput*>(opaque)->position);
}

struct VorbisFile {
    OggVorbis_File value{};
    bool opened{};
    ~VorbisFile() { if (opened) sc_original_numeric_ov_clear(&value); }
};

AudioClip decode_vorbis(std::span<const std::uint8_t> bytes) {
    validate_ogg(bytes);
    MemoryInput input{bytes};
    VorbisFile file;
    const ov_callbacks callbacks{vorbis_read, vorbis_seek, nullptr, vorbis_tell};
    const int result = sc_original_numeric_ov_open_callbacks(&input, &file.value, nullptr, 0, callbacks);
    if (result != 0) fail("opening Ogg/Vorbis failed (libvorbisfile code " + std::to_string(result) + ")");
    file.opened = true;
    const long links = sc_original_numeric_ov_streams(&file.value);
    if (links <= 0 || links > std::numeric_limits<int>::max()) fail("invalid Vorbis logical stream count");
    const auto* first = sc_original_numeric_ov_info(&file.value, 0);
    if (!first || first->rate <= 0 || first->channels <= 0) fail("invalid Vorbis format");
    const auto rate = static_cast<std::uint64_t>(first->rate);
    const auto channels = static_cast<std::uint64_t>(first->channels);
    validate_format(rate, channels);
    std::uint64_t total = 0;
    for (int link = 0; link < links; ++link) {
        const auto* info = sc_original_numeric_ov_info(&file.value, link);
        if (!info || info->rate != first->rate || info->channels != first->channels) {
            fail("chained Vorbis changes sample rate/channel count");
        }
        const auto frames = sc_original_numeric_ov_pcm_total(&file.value, link);
        if (frames <= 0) fail("empty or invalid Vorbis logical stream");
        // Validate each link before accumulation, avoiding libvorbisfile's
        // signed whole-chain total on adversarial granule positions.
        (void)sample_count(static_cast<std::uint64_t>(frames), rate, channels);
        total += static_cast<std::uint64_t>(frames);
        (void)sample_count(total, rate, channels);
    }
    AudioClip clip;
    clip.sample_rate = static_cast<std::uint32_t>(rate);
    clip.channels = static_cast<std::uint32_t>(channels);
    clip.codec = AudioCodec::vorbis;
    clip.samples.resize(sample_count(total, rate, channels));
    std::size_t written = 0;
    while (true) {
        float** planar = nullptr;
        int link = -1;
        const long frames = sc_original_numeric_ov_read_float(&file.value, &planar, 4096, &link);
        if (frames < 0) fail("decoding Vorbis failed (libvorbisfile code " + std::to_string(frames) + ")");
        if (frames == 0) break;
        if (link < 0 || link >= links || !planar) fail("invalid Vorbis decoded packet");
        const auto* info = sc_original_numeric_ov_info(&file.value, link);
        if (!info || info->rate != static_cast<long>(rate) || info->channels != static_cast<int>(channels)) {
            fail("Vorbis decoded packet changes format");
        }
        const auto count = static_cast<std::size_t>(frames);
        if (count > (clip.samples.size() - written) / clip.channels) fail("Vorbis exceeds declared frame count");
        for (std::uint32_t channel = 0; channel < clip.channels; ++channel) {
            if (!planar[channel]) fail("missing Vorbis channel data");
        }
        for (std::size_t frame = 0; frame < count; ++frame) {
            for (std::uint32_t channel = 0; channel < clip.channels; ++channel) {
                const float sample = planar[channel][frame];
                if (!std::isfinite(sample)) fail("non-finite Vorbis PCM sample");
                clip.samples[written++] = sample;
            }
        }
    }
    if (written != clip.samples.size()) fail("truncated Vorbis PCM (decoded frame count mismatch)");
    return clip;
}

} // namespace

AudioClip decode_audio(std::span<const std::uint8_t> bytes) {
    if (bytes.empty()) fail("empty input");
    if (bytes.size() > byte_limit) fail("encoded input exceeds 256 MiB");
    if (magic(bytes, 0, "OggS")) return decode_vorbis(bytes);
    if (magic(bytes, 0, "RIFF")) return decode_wave(bytes);
    fail("unsupported audio signature (Ogg/Vorbis or integer PCM RIFF WAVE required)");
}

} // namespace supercan
