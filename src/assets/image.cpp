#include "model.hpp"

#include <array>
#include <stdexcept>

namespace supercan {
namespace {
constexpr std::size_t max_input = 256u * 1024u * 1024u;
constexpr std::size_t max_pixels = 16u * 1024u * 1024u;

[[noreturn]] void fail(std::string_view source, const char* message) {
    throw std::runtime_error(std::string(source) + ": " + message);
}

struct Bytes {
    const std::uint8_t* data;
    std::size_t size;
    std::string_view source;
    void require(std::size_t offset, std::size_t count) const {
        if (offset > size || count > size - offset || (count && !data))
            fail(source, "truncated image payload");
    }
    std::uint8_t u8(std::size_t offset) const {
        require(offset, 1); return data[offset];
    }
    std::uint16_t u16(std::size_t offset) const {
        require(offset, 2);
        return std::uint16_t(data[offset]) | (std::uint16_t(data[offset + 1]) << 8);
    }
    std::uint32_t u32(std::size_t offset) const {
        require(offset, 4);
        return std::uint32_t(data[offset]) | (std::uint32_t(data[offset + 1]) << 8) |
               (std::uint32_t(data[offset + 2]) << 16) | (std::uint32_t(data[offset + 3]) << 24);
    }
};

std::size_t pixel_count(unsigned width, unsigned height, std::string_view source) {
    if (!width || !height || width > 16384 || height > 16384 ||
        std::size_t(width) * height > max_pixels)
        fail(source, "invalid or excessive image dimensions");
    return std::size_t(width) * height;
}

using Color = std::array<std::uint8_t, 4>;
Color rgb565(std::uint16_t value) {
    const unsigned r = value >> 11, g = (value >> 5) & 63, b = value & 31;
    return {std::uint8_t((r << 3) | (r >> 2)), std::uint8_t((g << 2) | (g >> 4)),
            std::uint8_t((b << 3) | (b >> 2)), 255};
}

void put(Image& image, std::size_t pixel, const Color& color) {
    for (unsigned channel = 0; channel != 4; ++channel)
        image.rgba[pixel * 4 + channel] = color[channel];
}

struct Mask {
    std::uint32_t bits;
    unsigned shift{};
    std::uint32_t maximum{};
    explicit Mask(std::uint32_t value, std::string_view source) : bits(value) {
        if (!value) return;
        while (!(value & 1)) { value >>= 1; ++shift; }
        if (value & (value + 1u)) fail(source, "noncontiguous DDS channel mask");
        maximum = value;
    }
    std::uint8_t channel(std::uint32_t value, std::uint8_t absent) const {
        if (!bits) return absent;
        return std::uint8_t((std::uint64_t((value & bits) >> shift) * 255 + maximum / 2) / maximum);
    }
};

Image decode_dds(const Bytes& bytes) {
    bytes.require(0, 128);
    if (bytes.u32(0) != 0x20534444u || bytes.u32(4) != 124 || bytes.u32(76) != 32)
        fail(bytes.source, "invalid DDS header");
    const auto flags = bytes.u32(8);
    if ((flags & 0x1007u) != 0x1007u) fail(bytes.source, "incomplete DDS header flags");
    if ((flags & 0x800000u) || bytes.u32(24) > 1 || bytes.u32(112))
        fail(bytes.source, "unsupported DDS volume or cubemap");
    const unsigned width = bytes.u32(16), height = bytes.u32(12);
    const auto pixels = pixel_count(width, height, bytes.source);
    const auto pf = bytes.u32(80);
    if (pf & 4u) {
        const auto fourcc = bytes.u32(84);
        const bool dxt1 = fourcc == 0x31545844u;
        const bool dxt3 = fourcc == 0x33545844u;
        const bool dxt5 = fourcc == 0x35545844u;
        if (!dxt1 && !dxt3 && !dxt5) fail(bytes.source, "unsupported DDS compression");
        const std::size_t block_size = dxt1 ? 8 : 16;
        const std::size_t blocks_x = (width + 3u) / 4u, blocks_y = (height + 3u) / 4u;
        bytes.require(128, blocks_x * blocks_y * block_size);
        Image image{width, height, std::vector<std::uint8_t>(pixels * 4)};
        std::size_t offset = 128;
        for (unsigned y = 0; y < height; y += 4) {
            for (unsigned x = 0; x < width; x += 4, offset += block_size) {
                const auto color_offset = offset + (dxt1 ? 0 : 8);
                const auto first = bytes.u16(color_offset), second = bytes.u16(color_offset + 2);
                std::array<Color, 4> colors{rgb565(first), rgb565(second), Color{}, Color{}};
                if (!dxt1 || first > second) {
                    for (unsigned c = 0; c != 3; ++c) {
                        colors[2][c] = std::uint8_t((2 * colors[0][c] + colors[1][c]) / 3);
                        colors[3][c] = std::uint8_t((colors[0][c] + 2 * colors[1][c]) / 3);
                    }
                    colors[2][3] = colors[3][3] = 255;
                } else {
                    for (unsigned c = 0; c != 3; ++c)
                        colors[2][c] = std::uint8_t((colors[0][c] + colors[1][c]) / 2);
                    colors[2][3] = 255; // Fourth entry remains transparent black.
                }
                const auto selectors = bytes.u32(color_offset + 4);
                std::array<std::uint8_t, 8> alpha{};
                std::uint64_t alpha_selectors = 0;
                if (dxt5) {
                    alpha[0] = bytes.u8(offset); alpha[1] = bytes.u8(offset + 1);
                    if (alpha[0] > alpha[1]) {
                        for (unsigned i = 1; i <= 6; ++i)
                            alpha[i + 1] = std::uint8_t(((7 - i) * alpha[0] + i * alpha[1]) / 7);
                    } else {
                        for (unsigned i = 1; i <= 4; ++i)
                            alpha[i + 1] = std::uint8_t(((5 - i) * alpha[0] + i * alpha[1]) / 5);
                        alpha[6] = 0; alpha[7] = 255;
                    }
                    for (unsigned i = 0; i != 6; ++i)
                        alpha_selectors |= std::uint64_t(bytes.u8(offset + 2 + i)) << (8 * i);
                }
                for (unsigned row = 0; row != 4 && y + row < height; ++row) {
                    for (unsigned column = 0; column != 4 && x + column < width; ++column) {
                        const unsigned index = row * 4 + column;
                        auto color = colors[(selectors >> (2 * index)) & 3];
                        if (dxt3) color[3] = std::uint8_t(((bytes.u8(offset + index / 2) >> (4 * (index % 2))) & 15) * 17);
                        if (dxt5) color[3] = alpha[(alpha_selectors >> (3 * index)) & 7];
                        put(image, std::size_t(y + row) * width + x + column, color);
                    }
                }
            }
        }
        return image;
    }
    if (!(pf & 0x40u) || (pf & ~0x41u) || bytes.u32(84))
        fail(bytes.source, "unsupported DDS pixel format");
    const auto depth = bytes.u32(88);
    if (depth != 24 && depth != 32) fail(bytes.source, "unsupported DDS pixel depth");
    const Mask red(bytes.u32(92), bytes.source), green(bytes.u32(96), bytes.source),
               blue(bytes.u32(100), bytes.source), alpha(bytes.u32(104), bytes.source);
    const auto combined = red.bits | green.bits | blue.bits | alpha.bits;
    if (!red.bits || !green.bits || !blue.bits ||
        (red.bits & green.bits) || (red.bits & blue.bits) || (green.bits & blue.bits) ||
        (alpha.bits & (red.bits | green.bits | blue.bits)) ||
        (depth == 24 && (combined >> 24)) || ((pf & 1u) && !alpha.bits))
        fail(bytes.source, "invalid DDS channel masks");
    const std::size_t pixel_bytes = depth / 8, row_bytes = std::size_t(width) * pixel_bytes;
    // Original files mark the field as LINEARSIZE, not PITCH.
    const std::size_t pitch = (flags & 8u) ? bytes.u32(20) : row_bytes;
    if (pitch < row_bytes || pitch > max_input / height) fail(bytes.source, "invalid DDS row pitch");
    bytes.require(128, pitch * height);
    Image image{width, height, std::vector<std::uint8_t>(pixels * 4)};
    for (unsigned y = 0; y != height; ++y) {
        for (unsigned x = 0; x != width; ++x) {
            const auto offset = 128 + std::size_t(y) * pitch + std::size_t(x) * pixel_bytes;
            const auto value = depth == 32 ? bytes.u32(offset) :
                std::uint32_t(bytes.u16(offset)) | (std::uint32_t(bytes.u8(offset + 2)) << 16);
            put(image, std::size_t(y) * width + x,
                {red.channel(value, 0), green.channel(value, 0), blue.channel(value, 0), alpha.channel(value, 255)});
        }
    }
    return image;
}

Image decode_tga(const Bytes& bytes) {
    bytes.require(0, 18);
    const auto type = bytes.u8(2), depth = bytes.u8(16), descriptor = bytes.u8(17);
    if (bytes.u8(1) || (type != 2 && type != 10) || (depth != 24 && depth != 32) ||
        (descriptor & 0xc0u) || (descriptor & 15u) != (depth == 32 ? 8u : 0u))
        fail(bytes.source, "unsupported TGA format");
    const unsigned width = bytes.u16(12), height = bytes.u16(14);
    const auto pixels = pixel_count(width, height, bytes.source);
    const std::size_t pixel_bytes = depth / 8;
    std::size_t offset = 18 + bytes.u8(0);
    bytes.require(18, bytes.u8(0));
    if (type == 2) bytes.require(offset, pixels * pixel_bytes);
    Image image{width, height, std::vector<std::uint8_t>(pixels * 4)};
    const auto read_color = [&]() {
        bytes.require(offset, pixel_bytes);
        Color color{bytes.data[offset + 2], bytes.data[offset + 1], bytes.data[offset],
                    depth == 32 ? bytes.data[offset + 3] : std::uint8_t(255)};
        offset += pixel_bytes;
        return color;
    };
    const auto write_color = [&](std::size_t index, const Color& color) {
        auto x = index % width, y = index / width;
        if (descriptor & 0x10u) x = width - 1 - x;
        if (!(descriptor & 0x20u)) y = height - 1 - y;
        put(image, y * width + x, color);
    };
    std::size_t written = 0;
    while (written < pixels) {
        const auto packet = type == 10 ? bytes.u8(offset++) : std::uint8_t(0);
        const std::size_t count = type == 10 ? (packet & 127u) + 1u : pixels;
        if (count > pixels - written) fail(bytes.source, "TGA packet exceeds image dimensions");
        if (packet & 128u) {
            const auto color = read_color();
            for (std::size_t i = 0; i != count; ++i) write_color(written++, color);
        } else {
            bytes.require(offset, count * pixel_bytes);
            for (std::size_t i = 0; i != count; ++i) write_color(written++, read_color());
        }
    }
    return image;
}
} // namespace

namespace detail {
Image decode_skin(const std::uint8_t* bytes, std::size_t size, unsigned width,
                  unsigned height, unsigned format, const std::string& source) {
    if (size > max_input) fail(source, "image input exceeds size limit");
    const Bytes view{bytes, size, source};
    const auto type = format & 15u;
    if (type == 6) return decode_dds(view); // MDL7 width stores DDS byte length, not image width.
    if (type == 0) fail(source, "indexed model skin requires an external palette");
    if (type != 2 && type != 4 && type != 5) fail(source, "unsupported model skin format");
    const auto pixels = pixel_count(width, height, source);
    const std::size_t pixel_bytes = type == 2 ? 2 : type == 4 ? 3 : 4;
    view.require(0, pixels * pixel_bytes);
    Image image{width, height, std::vector<std::uint8_t>(pixels * 4)};
    for (std::size_t pixel = 0; pixel != pixels; ++pixel) {
        const auto offset = pixel * pixel_bytes;
        if (type == 2) put(image, pixel, rgb565(view.u16(offset)));
        else put(image, pixel, {bytes[offset + 2], bytes[offset + 1], bytes[offset],
                               type == 5 ? bytes[offset + 3] : std::uint8_t(255)});
    }
    return image;
}
} // namespace detail

Image load_image(std::span<const std::uint8_t> bytes, std::string_view logical_name) {
    if (bytes.size() > max_input) fail(logical_name, "image input exceeds size limit");
    const Bytes view{bytes.data(), bytes.size(), logical_name};
    if (bytes.size() >= 4 && view.u32(0) == 0x20534444u) return decode_dds(view);
    const auto dot = logical_name.find_last_of('.');
    auto extension = dot == std::string_view::npos ? std::string_view{} : logical_name.substr(dot);
    const auto matches = [&](std::string_view expected) {
        if (extension.size() != expected.size()) return false;
        for (std::size_t i = 0; i < extension.size(); ++i) {
            const auto ch = extension[i];
            if ((ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch) != expected[i]) return false;
        }
        return true;
    };
    if (matches(".dds")) return decode_dds(view);
    if (matches(".tga")) return decode_tga(view);
    fail(logical_name, "unsupported image name (expected DDS or TGA)");
}
} // namespace supercan
