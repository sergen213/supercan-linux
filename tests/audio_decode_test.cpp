#ifdef NDEBUG
#undef NDEBUG
#endif
#include "audio/decode.hpp"

#include <array>
#include <cassert>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using Bytes = std::vector<std::uint8_t>;

void put16(Bytes& bytes, std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value);
    bytes[offset + 1] = static_cast<std::uint8_t>(value >> 8);
}

void put32(Bytes& bytes, std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
        bytes[offset + i] = static_cast<std::uint8_t>(value >> (8 * i));
}

constexpr std::uint32_t fourcc(char a, char b, char c, char d) {
    return std::uint32_t(a) | (std::uint32_t(b) << 8) |
           (std::uint32_t(c) << 16) | (std::uint32_t(d) << 24);
}

void riff_size(Bytes& bytes) {
    put32(bytes, 4, static_cast<std::uint32_t>(bytes.size() - 8));
}

Bytes wave(std::uint32_t payload_size, std::uint16_t channels = 2,
           std::uint16_t bits = 16, std::uint32_t rate = 44100) {
    Bytes bytes(44 + std::size_t(payload_size) + (payload_size & 1U), 0);
    put32(bytes, 0, fourcc('R', 'I', 'F', 'F'));
    riff_size(bytes);
    put32(bytes, 8, fourcc('W', 'A', 'V', 'E'));
    put32(bytes, 12, fourcc('f', 'm', 't', ' '));
    put32(bytes, 16, 16);
    put16(bytes, 20, 1);
    put16(bytes, 22, channels);
    put32(bytes, 24, rate);
    const auto align = static_cast<std::uint16_t>(channels * (bits / 8));
    put32(bytes, 28, rate * align);
    put16(bytes, 32, align);
    put16(bytes, 34, bits);
    put32(bytes, 36, fourcc('d', 'a', 't', 'a'));
    put32(bytes, 40, payload_size);
    return bytes;
}

void rejects(const Bytes& bytes) {
    bool rejected = false;
    try {
        (void)supercan::decode_audio(bytes);
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    assert(rejected);
}

void pcm_values() {
    // Three authored stereo frames: minima/maxima, zero/half-scale, then
    // asymmetric near-zero values to expose channel swapping or gain changes.
    auto bytes = wave(12);
    constexpr std::array<std::int16_t, 6> samples{-32768, 32767, 0, 16384, -1, 1};
    for (std::size_t i = 0; i < samples.size(); ++i)
        put16(bytes, 44 + 2 * i, static_cast<std::uint16_t>(samples[i]));
    const auto clip = supercan::decode_audio(bytes);
    assert(clip.codec == supercan::AudioCodec::pcm_wave);
    assert(clip.sample_rate == 44100);
    assert(clip.channels == 2);
    assert(clip.frame_count() == 3);
    assert(clip.samples.size() == samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i)
        assert(clip.samples[i] == static_cast<float>(samples[i]) / 32768.0f);
    // The returned PCM owns its data; it must not alias the encoded input.
    bytes.assign(bytes.size(), 0);
    assert(clip.samples[0] == -1.0f);
    assert(clip.samples[1] == 32767.0f / 32768.0f);

    // An odd-sized unknown RIFF chunk is skipped, including its padding byte.
    auto padded = wave(4);
    const Bytes junk{'J', 'U', 'N', 'K', 1, 0, 0, 0, 7, 0};
    padded.insert(padded.begin() + 12, junk.begin(), junk.end());
    riff_size(padded);
    const auto with_junk = supercan::decode_audio(padded);
    assert(with_junk.codec == supercan::AudioCodec::pcm_wave);
    assert(with_junk.sample_rate == 44100 && with_junk.channels == 2);
    assert(with_junk.frame_count() == 1);
    assert(with_junk.samples.size() == 2);
    assert(with_junk.samples[0] == 0.0f && with_junk.samples[1] == 0.0f);
    padded.erase(padded.begin() + 21); // Remove JUNK's required padding.
    riff_size(padded);
    rejects(padded);
}

void malformed_wave() {
    const auto valid = wave(12);
    // Every prefix is incomplete, including the RIFF header and last sample.
    for (std::size_t length = 0; length < valid.size(); ++length)
        rejects(Bytes(valid.begin(), valid.begin() + static_cast<Bytes::difference_type>(length)));

    for (const auto size : std::array<std::uint32_t, 5>{0, 3, 47, 49,
                                                      std::numeric_limits<std::uint32_t>::max()}) {
        auto bytes = valid;
        put32(bytes, 4, size); // Correct RIFF size is 48, not full-file size 56.
        rejects(bytes);
    }
    for (const auto offset : std::array<std::size_t, 2>{0, 8}) {
        auto bytes = valid;
        bytes[offset] = 'X';
        rejects(bytes);
    }
    for (const auto offset : std::array<std::size_t, 2>{16, 40}) {
        auto bytes = valid;
        put32(bytes, offset, std::numeric_limits<std::uint32_t>::max());
        rejects(bytes); // Chunk addition must not wrap or overrun the RIFF span.
    }
    auto bytes = valid;
    put32(bytes, 16, 15); // fmt payload cannot hold all PCM format fields.
    rejects(bytes);
    bytes = valid;
    bytes.resize(54);
    put32(bytes, 40, 10); // Whole chunk, but not a whole stereo frame.
    riff_size(bytes);
    rejects(bytes);
    bytes = valid;
    bytes.resize(54); // Truncated data, despite a self-consistent outer size.
    riff_size(bytes);
    rejects(bytes);
    bytes = valid;
    bytes.resize(35); // Truncated fmt, despite a self-consistent outer size.
    riff_size(bytes);
    rejects(bytes);
    bytes = valid;
    bytes.push_back(0); // Incomplete trailing chunk header inside RIFF.
    riff_size(bytes);
    rejects(bytes);
    for (const auto offset : std::array<std::size_t, 2>{12, 36}) {
        bytes = valid;
        put32(bytes, offset, fourcc('J', 'U', 'N', 'K')); // Missing fmt or data.
        rejects(bytes);
    }
    rejects(wave(0));
}

void unsupported_wave() {
    const auto valid = wave(12);
    for (const auto codec : std::array<std::uint16_t, 3>{0, 2, 3}) {
        auto bytes = codec == 3 ? wave(24, 2, 32) : valid;
        put16(bytes, 20, codec); // Not integer PCM: invalid, ADPCM, IEEE float.
        rejects(bytes);
    }
    for (const auto bits : std::array<std::uint16_t, 3>{0, 12, 64}) {
        auto bytes = wave(16, 2, bits);
        rejects(bytes);
    }
    for (const auto channels : std::array<std::uint16_t, 2>{0, 9})
        rejects(wave(channels == 0 ? 4U : static_cast<std::uint32_t>(channels) * 2U, channels));
    for (const auto rate : std::array<std::uint32_t, 3>{0, 7999, 192001})
        rejects(wave(12, 2, 16, rate));
    for (const auto align : std::array<std::uint16_t, 3>{0, 2, 8}) {
        auto bytes = valid;
        put16(bytes, 32, align);
        put32(bytes, 28, 44100U * align);
        rejects(bytes); // Even mutually consistent fields must match PCM layout.
    }
    for (const auto byte_rate : std::array<std::uint32_t, 4>{0, 176399, 176401,
                                                           std::numeric_limits<std::uint32_t>::max()}) {
        auto bytes = valid;
        put32(bytes, 28, byte_rate);
        rejects(bytes);
    }
    // 14.4 MB is enough to exceed 30 minutes without a huge fixture or a
    // declared-but-truncated chunk that would only exercise truncation checks.
    rejects(wave(8000U * 30U * 60U + 1U, 1, 8, 8000));
}

void ogg_checksum(Bytes& page) {
    put32(page, 22, 0);
    std::uint32_t crc = 0;
    for (const auto byte : page) {
        crc ^= std::uint32_t(byte) << 24;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc & 0x80000000U) != 0 ? (crc << 1) ^ 0x04c11db7U : crc << 1;
    }
    put32(page, 22, crc);
}

Bytes authored_vorbis(bool expanded_book = false, bool mapped_zero_dimension = false,
                      std::uint32_t serial = 0x51425548) {
    // A complete two-symbol, one-bit tree initializes every five-bit prefix,
    // including bit31. Optional books exercise real setup allocation/validation,
    // without recordings, private decoder entry points or synthetic PCM.
    Bytes identification{1, 'v', 'o', 'r', 'b', 'i', 's'};
    identification.resize(30, 0); // Version and all three bitrates are zero.
    identification[11] = 1;
    put32(identification, 12, 8000);
    identification[28] = 0x66; // Both block sizes are 64 samples.
    identification[29] = 1;
    Bytes comment{3, 'v', 'o', 'r', 'b', 'i', 's'};
    comment.resize(16, 0); // Empty vendor and no comments.
    comment[15] = 1;
    Bytes setup{5, 'v', 'o', 'r', 'b', 'i', 's'};
    std::size_t bit_offset = setup.size() * 8;
    const auto bits = [&](std::uint32_t value, unsigned count) {
        assert(count <= 32);
        for (unsigned bit = 0; bit < count; ++bit, ++bit_offset) {
            if (bit_offset % 8 == 0)
                setup.push_back(0);
            setup[bit_offset / 8] |= static_cast<std::uint8_t>(
                ((value >> bit) & 1U) << (bit_offset % 8));
        }
    };
    bits(expanded_book || mapped_zero_dimension ? 1U : 0U, 8);
    bits(0x564342, 24);
    bits(1, 16); // Dimension.
    bits(2, 24); // Two entries.
    bits(0, 1); // Unordered.
    bits(0, 1); // Not sparse.
    bits(0, 5); // First entry length minus one.
    bits(0, 5); // Second entry length minus one.
    bits(0, 4); // No value mapping.
    if (expanded_book || mapped_zero_dimension) {
        bits(0x564342, 24);
        bits(mapped_zero_dimension ? 0U : 1U, 16);
        bits(expanded_book ? (1U << 20) : 1U, 24);
        bits(expanded_book ? 1U : 0U, 1);
        if (expanded_book) {
            bits(19, 5); // All 2^20 entries have length20: a complete tree.
            bits(1U << 20, 21); // One compact ordered run, lookup type zero.
            bits(0, 4);
        } else {
            bits(0, 1); // Unordered, nonsparse, single length1 entry.
            bits(0, 5);
            bits(2, 4); // Mapped vector book with invalid zero dimension.
            bits(0, 32); // Quantization minimum/delta.
            bits(0, 32);
            bits(0, 4); // Quantization bits minus one.
            bits(0, 1); // No sequence; entries*dim gives no quant values.
        }
    }
    bits(0, 6); // One time transform.
    bits(0, 16); // Time type zero.
    bits(0, 6); // One floor.
    bits(1, 16); // Floor type one.
    bits(0, 5); // No partitions: only the two endpoint posts.
    bits(0, 2); // Floor multiplier minus one.
    bits(5, 4); // Range bits: end post at 32.
    bits(0, 6); // One residue.
    bits(mapped_zero_dimension ? 0U : 1U, 16); // Residue type.
    bits(0, 24); // Begin.
    bits(32, 24); // End.
    bits(31, 24); // Grouping minus one.
    bits(0, 6); // One classification.
    bits(0, 8); // Classification codebook.
    bits(mapped_zero_dimension ? 1U : 0U, 3); // Optional stage0 cascade.
    bits(0, 1);
    if (mapped_zero_dimension)
        bits(1, 8); // The residue references the zero-dimensional stage book.
    bits(0, 6); // One mapping.
    bits(0, 16); // Mapping type zero.
    bits(0, 1); // One submap.
    bits(0, 1); // No coupling.
    bits(0, 2); // Reserved.
    bits(0, 8); // Submap time.
    bits(0, 8); // Submap floor.
    bits(0, 8); // Submap residue.
    bits(0, 6); // One mode.
    bits(0, 1); // Short block.
    bits(0, 16); // Window type.
    bits(0, 16); // Transform type.
    bits(0, 8); // Mapping.
    bits(1, 1); // Framing; unused final-byte bits remain zero.

    Bytes bytes;
    const auto page = [&](std::uint8_t flags, std::uint32_t granule,
                          std::uint32_t sequence, const auto& packets) {
        Bytes encoded(27 + packets.size(), 0);
        put32(encoded, 0, fourcc('O', 'g', 'g', 'S'));
        encoded[5] = flags;
        put32(encoded, 6, granule); // High 32 granule bits remain zero.
        put32(encoded, 14, serial);
        put32(encoded, 18, sequence);
        encoded[26] = static_cast<std::uint8_t>(packets.size());
        std::size_t lace = 27;
        for (const auto* packet : packets) {
            assert(packet->size() < 255);
            encoded[lace++] = static_cast<std::uint8_t>(packet->size());
            encoded.insert(encoded.end(), packet->begin(), packet->end());
        }
        ogg_checksum(encoded);
        bytes.insert(bytes.end(), encoded.begin(), encoded.end());
    };
    page(2, 0, 0, std::array{&identification});
    page(0, 0, 1, std::array{&comment, &setup});
    const Bytes audio{0}; // Audio flag zero, single mode, absent floor.
    page(4, 32, 2, std::array{&audio, &audio});
    return bytes;
}

supercan::AudioClip decode_vorbis_fixture(const Bytes& bytes, std::string_view name) {
    try {
        return supercan::decode_audio(bytes);
    } catch (const std::runtime_error& error) {
        throw std::runtime_error(std::string(name) + ": " + error.what());
    }
}

void valid_vorbis_huffman_high_prefix() {
    auto bytes = authored_vorbis();

    const auto clip = decode_vorbis_fixture(bytes, "single high-prefix Vorbis");
    assert(clip.codec == supercan::AudioCodec::vorbis);
    assert(clip.sample_rate == 8000);
    assert(clip.channels == 1);
    assert(clip.frame_count() == 32);
    assert(clip.samples.size() == 32);
    for (const auto sample : clip.samples)
        assert(sample == 0.0f); // Actual synthesis and overlap of silent blocks.
    bytes.assign(bytes.size(), 0xff);
    for (const auto sample : clip.samples)
        assert(sample == 0.0f); // Returned PCM owns its storage.
}

void vorbis_setup_boundaries() {
    // An unused ordered book is still initialized. Its valid million-entry
    // full tree must decode normally without attacker-sized stack scratch.
    const auto clip = decode_vorbis_fixture(authored_vorbis(true),
                                          "single ordered-million-book Vorbis");
    assert(clip.codec == supercan::AudioCodec::vorbis);
    assert(clip.sample_rate == 8000 && clip.channels == 1);
    assert(clip.frame_count() == 32 && clip.samples.size() == 32);
    for (const auto sample : clip.samples)
        assert(sample == 0.0f);

    bool rejected = false;
    try {
        (void)supercan::decode_audio(authored_vorbis(false, true));
    } catch (const std::runtime_error& error) {
        rejected = std::string_view(error.what()).starts_with(
            "audio: opening Ogg/Vorbis failed (libvorbisfile code ");
    }
    assert(rejected); // Setup rejection, not CRC/packet framing or vector use.
}

void vorbis_chain_budget() {
    const auto chain = [](std::uint32_t count) {
        Bytes bytes;
        for (std::uint32_t link = 0; link < count; ++link) {
            const auto encoded = authored_vorbis(false, false, 0x51425548 + link);
            bytes.insert(bytes.end(), encoded.begin(), encoded.end());
        }
        return bytes;
    };
    for (const auto links : std::array<std::uint32_t, 2>{2, 64}) {
        const auto clip = decode_vorbis_fixture(
            chain(links), links == 2 ? "two-link Vorbis" : "64-link Vorbis");
        assert(clip.codec == supercan::AudioCodec::vorbis);
        assert(clip.sample_rate == 8000 && clip.channels == 1);
        assert(clip.frame_count() == 32 * links && clip.samples.size() == 32 * links);
        for (const auto sample : clip.samples)
            assert(sample == 0.0f);
    }
    bool rejected = false;
    try {
        (void)supercan::decode_audio(chain(65));
    } catch (const std::runtime_error& error) {
        rejected = std::string_view(error.what()) ==
            "audio: unsupported Ogg chain: exceeds 64 logical stream budget";
    }
    assert(rejected); // Rejected by public preflight before recursive opening.
}

void invalid_ogg() {
    // Authored Ogg page header, no segment table: deliberately invalid Vorbis,
    // not a copyrighted recording or a claim of successful Ogg decoding.
    Bytes ogg(27, 0);
    put32(ogg, 0, fourcc('O', 'g', 'g', 'S'));
    ogg[5] = 2; // Beginning-of-stream flag.
    ogg[26] = 1; // One lacing byte and a packet are required but absent.
    for (std::size_t length = 4; length <= ogg.size(); ++length)
        rejects(Bytes(ogg.begin(), ogg.begin() + static_cast<Bytes::difference_type>(length)));
    ogg.push_back(7);
    const Bytes invalid_packet{'n', 'o', 't', 'v', 'o', 'r', 'b'};
    ogg.insert(ogg.end(), invalid_packet.begin(), invalid_packet.end());
    rejects(ogg);
    // A complete, checksum-valid page reaches the Vorbis decoder but contains
    // our own non-Vorbis packet, so rejection is not just an Ogg framing check.
    ogg[5] = 6; // Beginning and end of this stream.
    ogg_checksum(ogg);
    rejects(ogg);
}
} // namespace

int main() {
    // Intentionally no SDL_Init, audio device, files, or external media.
    pcm_values();
    malformed_wave();
    unsupported_wave();
    valid_vorbis_huffman_high_prefix();
    vorbis_setup_boundaries();
    vorbis_chain_budget();
    invalid_ogg();
}
