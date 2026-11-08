#include "assets/model.hpp"

#include <array>
#include <cassert>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace supercan::detail {
Image decode_skin(const std::uint8_t* bytes, std::size_t size, unsigned width,
                  unsigned height, unsigned format, const std::string& source);
}

namespace {
using Bytes = std::vector<std::uint8_t>;
using Pixel = std::array<std::uint8_t, 4>;
constexpr const char* source = "synthetic-image-regression";
constexpr Pixel red{255, 0, 0, 255}, green{0, 255, 0, 255};
constexpr Pixel blue{0, 0, 255, 255}, white{255, 255, 255, 255};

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
constexpr auto dxt1 = fourcc('D', 'X', 'T', '1');
constexpr auto dxt3 = fourcc('D', 'X', 'T', '3');
constexpr auto dxt5 = fourcc('D', 'X', 'T', '5');

Bytes dds(unsigned width, unsigned height, std::uint32_t format, const Bytes& payload) {
    Bytes bytes(128, 0);
    put32(bytes, 0, fourcc('D', 'D', 'S', ' '));
    put32(bytes, 4, 124);
    put32(bytes, 8, 0x1007);
    put32(bytes, 12, height);
    put32(bytes, 16, width);
    put32(bytes, 76, 32);
    put32(bytes, 80, 4);
    put32(bytes, 84, format);
    put32(bytes, 108, 0x1000);
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    return bytes;
}

Bytes raw_dds(unsigned width, unsigned height, unsigned pitch, const Bytes& payload,
              unsigned depth = 32, bool alpha = true) {
    auto bytes = dds(width, height, 0, payload);
    put32(bytes, 8, 0x100f);
    put32(bytes, 20, pitch);
    put32(bytes, 80, depth == 32 && alpha ? 0x41 : 0x40);
    put32(bytes, 88, depth);
    put32(bytes, 92, 0x00ff0000);
    put32(bytes, 96, 0x0000ff00);
    put32(bytes, 100, 0x000000ff);
    put32(bytes, 104, depth == 32 && alpha ? 0xff000000 : 0);
    return bytes;
}

Bytes color_block(std::uint16_t first, std::uint16_t second, std::uint32_t indices = 0) {
    Bytes bytes(8, 0);
    put16(bytes, 0, first);
    put16(bytes, 2, second);
    put32(bytes, 4, indices);
    return bytes;
}

supercan::Image decode(const Bytes& bytes) {
    return supercan::load_image(bytes, "synthetic-image-regression.tga");
}

void shape(const supercan::Image& image, unsigned width, unsigned height) {
    assert(image.width == width && image.height == height);
    assert(image.rgba.size() == std::size_t(width) * height * 4);
}

void pixel(const supercan::Image& image, unsigned x, unsigned y, Pixel expected) {
    assert(x < image.width && y < image.height);
    for (unsigned channel = 0; channel < 4; ++channel)
        assert(image.rgba[(std::size_t(y) * image.width + x) * 4 + channel] == expected[channel]);
}

template<class F> void rejects(F action) {
    bool rejected = false;
    try {
        action();
    } catch (const std::runtime_error& error) {
        rejected = true;
        assert(std::string(error.what()).find(source) != std::string::npos);
    }
    assert(rejected);
}

void rejects_image(const Bytes& bytes) {
    rejects([&] { (void)decode(bytes); });
}

void dxt_tests() {
    // Each row chooses endpoints and both four-color interpolants.
    auto image = decode(dds(4, 4, dxt1, color_block(0xf800, 0x001f, 0xe4e4e4e4)));
    shape(image, 4, 4);
    for (unsigned y = 0; y < 4; ++y) {
        pixel(image, 0, y, red);
        pixel(image, 1, y, blue);
        pixel(image, 2, y, {170, 0, 85, 255});
        pixel(image, 3, y, {85, 0, 170, 255});
    }
    image = decode(dds(4, 4, dxt1, color_block(0x001f, 0xf800, 0xe4e4e4e4)));
    for (unsigned y = 0; y < 4; ++y) {
        pixel(image, 0, y, blue);
        pixel(image, 1, y, red);
        pixel(image, 2, y, {127, 0, 127, 255});
        pixel(image, 3, y, {0, 0, 0, 0});
    }
    image = decode(dds(1, 1, dxt1, color_block(0xf800, 0xf800, 3)));
    pixel(image, 0, 0, {0, 0, 0, 0});

    Bytes alpha3(8);
    for (unsigned i = 0; i < 8; ++i)
        alpha3[i] = static_cast<std::uint8_t>((2 * i) | ((2 * i + 1) << 4));
    // DXT3/5 must use four-color interpolation even when first <= second.
    const auto colors = color_block(0x001f, 0xf800, 0xffffffff);
    alpha3.insert(alpha3.end(), colors.begin(), colors.end());
    image = decode(dds(4, 4, dxt3, alpha3));
    for (unsigned i = 0; i < 16; ++i)
        pixel(image, i % 4, i / 4, {170, 0, 85, static_cast<std::uint8_t>(17 * i)});

    for (bool seven_steps : {true, false}) {
        Bytes alpha5(8, 0);
        alpha5[0] = seven_steps ? 210 : 0;
        alpha5[1] = seven_steps ? 0 : 200;
        std::uint64_t indices = 0;
        for (unsigned i = 0; i < 16; ++i)
            indices |= std::uint64_t(i % 8) << (3 * i);
        for (unsigned i = 0; i < 6; ++i)
            alpha5[2 + i] = static_cast<std::uint8_t>(indices >> (8 * i));
        alpha5.insert(alpha5.end(), colors.begin(), colors.end());
        image = decode(dds(4, 4, dxt5, alpha5));
        const std::array<std::uint8_t, 8> expected = seven_steps
            ? std::array<std::uint8_t, 8>{210, 0, 180, 150, 120, 90, 60, 30}
            : std::array<std::uint8_t, 8>{0, 200, 40, 80, 120, 160, 0, 255};
        for (unsigned i = 0; i < 16; ++i)
            pixel(image, i % 4, i / 4, {170, 0, 85, expected[i % 8]});
        auto truncated = dds(4, 4, dxt5, alpha5);
        truncated.pop_back();
        rejects_image(truncated);
    }

    // Both horizontal and vertical edge blocks are clipped, not written out of bounds.
    auto blocks = color_block(0xf800, 0);
    const auto last = color_block(0x07e0, 0);
    blocks.insert(blocks.end(), last.begin(), last.end());
    image = decode(dds(5, 3, dxt1, blocks));
    shape(image, 5, 3);
    for (unsigned y = 0; y < 3; ++y)
        for (unsigned x = 0; x < 5; ++x)
            pixel(image, x, y, x < 4 ? red : green);
    blocks.pop_back();
    rejects_image(dds(5, 3, dxt1, blocks));
    alpha3.pop_back();
    rejects_image(dds(4, 4, dxt3, alpha3));
}

void raw_dds_tests() {
    const Bytes padded{3, 2, 1, 4, 99, 99, 99, 99, 7, 6, 5, 8, 88, 88, 88, 88};
    auto bytes = raw_dds(1, 2, 8, padded);
    auto image = decode(bytes);
    shape(image, 1, 2);
    pixel(image, 0, 0, {1, 2, 3, 4});
    pixel(image, 0, 1, {5, 6, 7, 8});
    put32(bytes, 92, 0x000000ff);
    put32(bytes, 100, 0x00ff0000);
    image = decode(bytes);
    pixel(image, 0, 0, {3, 2, 1, 4});
    pixel(image, 0, 1, {7, 6, 5, 8});
    image = decode(raw_dds(1, 2, 8, padded, 32, false));
    pixel(image, 0, 0, {1, 2, 3, 255});
    pixel(image, 0, 1, {5, 6, 7, 255});

    image = decode(raw_dds(1, 2, 4, {3, 2, 1, 99, 7, 6, 5, 88}, 24));
    shape(image, 1, 2);
    pixel(image, 0, 0, {1, 2, 3, 255});
    pixel(image, 0, 1, {5, 6, 7, 255});
    bytes = raw_dds(1, 2, 6, {3, 2, 1, 7, 6, 5}, 24);
    put32(bytes, 8, 0xa1007); // LINEARSIZE is total byte count, not row pitch.
    put32(bytes, 28, 1);
    image = decode(bytes);
    pixel(image, 0, 1, {5, 6, 7, 255});

    bytes = raw_dds(1, 2, 8, padded);
    bytes.resize(128 + 11); // Incomplete second pixel, even before trailing row padding.
    rejects_image(bytes);
    bytes = raw_dds(1, 2, 3, padded);
    rejects_image(bytes);
    bytes = raw_dds(1, 1, 4, {3, 2, 1, 4});
    put32(bytes, 92, 0x0000ff00); // Overlaps green.
    rejects_image(bytes);
    bytes = raw_dds(1, 1, 4, {3, 2, 1, 4});
    put32(bytes, 92, 0x00550000); // Noncontiguous mask.
    rejects_image(bytes);
    bytes = raw_dds(1, 1, 3, {3, 2, 1}, 24);
    put32(bytes, 92, 0xff000000); // Mask extends outside the pixel depth.
    rejects_image(bytes);
}

void malformed_dds_tests() {
    rejects_image({});
    auto valid = dds(4, 4, dxt1, color_block(0xf800, 0));
    for (std::size_t size : {std::size_t(3), std::size_t(127), std::size_t(135)}) {
        auto bytes = valid;
        bytes.resize(size);
        rejects_image(bytes);
    }
    for (const auto& change : std::array<std::array<std::uint32_t, 2>, 9>{{
             {4, 123}, {76, 31}, {8, 0}, {16, 0}, {12, 0},
             {16, 16385}, {12, 16385}, {84, fourcc('D', 'X', '1', '0')},
             {84, fourcc('N', 'O', 'P', 'E')}}}) {
        auto bytes = valid;
        put32(bytes, change[0], change[1]);
        rejects_image(bytes);
    }
    put32(valid, 16, 4097);
    put32(valid, 12, 4096); // Within dimension bound, over 16,777,216 pixels.
    rejects_image(valid);
}

void skin_tests() {
    const Bytes bgr{0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255};
    const auto skin = [&](const Bytes& bytes, unsigned format, unsigned width = 2,
                          unsigned height = 2) {
        return supercan::detail::decode_skin(bytes.data(), bytes.size(), width, height,
                                             format, source);
    };
    auto image = skin(bgr, 4);
    shape(image, 2, 2);
    pixel(image, 0, 0, red);
    pixel(image, 1, 0, green);
    pixel(image, 0, 1, blue);
    pixel(image, 1, 1, white);
    const Bytes bgra{0, 0, 255, 1, 0, 255, 0, 2, 255, 0, 0, 3, 255, 255, 255, 4};
    image = skin(bgra, 5);
    pixel(image, 0, 0, {255, 0, 0, 1});
    pixel(image, 1, 0, {0, 255, 0, 2});
    pixel(image, 0, 1, {0, 0, 255, 3});
    pixel(image, 1, 1, {255, 255, 255, 4});
    const Bytes rgb565{0x00, 0xf8, 0xe0, 0x07, 0x1f, 0x00};
    image = skin(rgb565, 2, 3, 1);
    shape(image, 3, 1);
    pixel(image, 0, 0, red);
    pixel(image, 1, 0, green);
    pixel(image, 2, 0, blue);
    const auto embedded = dds(4, 4, dxt1, color_block(0xf800, 0));
    image = skin(embedded, 6, 999, 777); // DDS dimensions, not skin metadata, are authoritative.
    shape(image, 4, 4);
    pixel(image, 3, 3, red);
    for (unsigned format : {0u, 1u, 3u, 7u})
        rejects([&] { (void)skin(bgr, format); });
    for (unsigned format : {2u, 4u, 5u}) {
        Bytes short_skin(format == 2 ? 7 : format == 4 ? 11 : 15, 0);
        rejects([&] { (void)skin(short_skin, format); });
    }
    rejects([&] { (void)skin(bgr, 4, 0, 2); });
    rejects([&] { (void)skin(bgr, 4, 16385, 1); });
    rejects([&] { (void)skin(bgr, 4, 4097, 4096); });
    rejects([&] { (void)skin(Bytes{}, 6); });
}

Bytes tga(unsigned type, unsigned depth, unsigned descriptor, const Bytes& payload,
          unsigned id_size = 0) {
    Bytes bytes(18 + id_size, 0);
    bytes[0] = static_cast<std::uint8_t>(id_size);
    bytes[2] = static_cast<std::uint8_t>(type);
    put16(bytes, 12, 2);
    put16(bytes, 14, 2);
    bytes[16] = static_cast<std::uint8_t>(depth);
    bytes[17] = static_cast<std::uint8_t>(descriptor);
    for (unsigned i = 0; i < id_size; ++i)
        bytes[18 + i] = static_cast<std::uint8_t>('A' + i);
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    return bytes;
}

void tga_tests() {
    const std::array<Pixel, 4> expected{red, green, blue, white};
    for (unsigned descriptor : {0u, 0x10u, 0x20u, 0x30u}) {
        Bytes payload;
        for (unsigned row = 0; row < 2; ++row)
            for (unsigned col = 0; col < 2; ++col) {
                const auto p = expected[((descriptor & 0x20) ? row : 1 - row) * 2 +
                                        ((descriptor & 0x10) ? 1 - col : col)];
                payload.insert(payload.end(), {p[2], p[1], p[0]});
            }
        const auto image = decode(tga(2, 24, descriptor, payload, 3));
        shape(image, 2, 2);
        for (unsigned i = 0; i < 4; ++i)
            pixel(image, i % 2, i / 2, expected[i]);
    }
    auto image = decode(tga(2, 32, 8,
        {255, 0, 0, 3, 255, 255, 255, 4, 0, 0, 255, 1, 0, 255, 0, 2}));
    pixel(image, 0, 0, {255, 0, 0, 1});
    pixel(image, 1, 0, {0, 255, 0, 2});
    pixel(image, 0, 1, {0, 0, 255, 3});
    pixel(image, 1, 1, {255, 255, 255, 4});

    // A three-pixel raw packet crosses a row, followed by a one-pixel run packet.
    image = decode(tga(10, 24, 0x20,
        {2, 0, 0, 255, 0, 255, 0, 255, 0, 0, 0x80, 255, 255, 255}));
    for (unsigned i = 0; i < 4; ++i)
        pixel(image, i % 2, i / 2, expected[i]);
    // A repeat packet crosses a bottom-origin row, followed by a raw packet.
    image = decode(tga(10, 32, 8, {0x82, 0, 0, 255, 7, 0, 0, 255, 0, 9}));
    pixel(image, 0, 0, {255, 0, 0, 7});
    pixel(image, 1, 0, {0, 255, 0, 9});
    pixel(image, 0, 1, {255, 0, 0, 7});
    pixel(image, 1, 1, {255, 0, 0, 7});

    rejects_image(tga(10, 24, 0, {0x84, 0, 0, 255})); // Run overruns image.
    rejects_image(tga(10, 24, 0, {4, 0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 255}));
    rejects_image(tga(10, 24, 0, {0x83, 0, 0}));
    rejects_image(tga(10, 24, 0, {3, 0, 0, 255}));
    rejects_image(tga(10, 24, 0, {}));
    rejects_image(tga(2, 24, 0, {0, 0, 255}));
    auto bytes = tga(2, 24, 0, {}, 3);
    bytes.resize(20); // Truncated image ID.
    rejects_image(bytes);
    bytes = tga(2, 24, 0, Bytes(12));
    put16(bytes, 12, 0);
    rejects_image(bytes);
    bytes = tga(2, 24, 0, Bytes(12));
    put16(bytes, 14, 16385);
    rejects_image(bytes);
}
void load_image_tests() {
    const auto bytes = raw_dds(1, 2, 8,
        {3, 2, 1, 4, 99, 99, 99, 99, 7, 6, 5, 8, 88, 88, 88, 88});
    const auto image = supercan::load_image(bytes, "synthetic-image-regression.DDS");
    shape(image, 1, 2);
    pixel(image, 0, 0, {1, 2, 3, 4});
    pixel(image, 0, 1, {5, 6, 7, 8});
    const auto magic_image = supercan::load_image(bytes, source);
    pixel(magic_image, 0, 1, {5, 6, 7, 8});
    auto bad = bytes; bad[0] = 0;
    rejects([&] { (void)supercan::load_image(bad, "synthetic-image-regression.dds"); });
    rejects([&] { (void)supercan::load_image(Bytes{}, "synthetic-image-regression.tga"); });
    rejects([&] { (void)supercan::load_image(Bytes{}, "synthetic-image-regression.dds"); });
    rejects([&] { (void)supercan::load_image(bad, source); });
    const auto tga_image = supercan::load_image(tga(2, 24, 0x20,
        {0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255}), "synthetic-image-regression.TGA");
    pixel(tga_image, 0, 0, red);
    pixel(tga_image, 1, 1, white);
}
} // namespace

int main() {
    dxt_tests();
    raw_dds_tests();
    malformed_dds_tests();
    skin_tests();
    tga_tests();
    load_image_tests();
}
