#include "assets/model.hpp"
#include "assets/resource.hpp"
#include "game/actor_runtime.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using namespace supercan;
constexpr std::array<std::string_view, 16> archive_order{
    "editor_v0", "doku_tg", "doku_mg", "update_v0", "doku_pfg", "doku_pf1",
    "doku_pg", "model_v0", "ses_v0", "harita_v0", "video_p0", "shader_fs",
    "shader_f3", "doku_p1", "doku_t2", "doku_m2"};

void check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
// Authored installation values, not Original defaults.
ActorMemoryConfig memory_config() {
    return {
        .arena_extent = 16u * 1024u * 1024u,
        .reserved = 0, .used = 0, .overflow_count = 0, .shortage_threshold = 0,
        .capacity_q10 = 8u * 1024u, .divisor_policy_q10 = 4096, .accounting = 0,
        .heap_mode = ActorHeapMode::direct, .retry_new_handler = false,
        .platform = {
            .locale_name = "C", .codepage = "UTF-8", .title = "Actor sprite format test",
            .overflow_format = "Actor sprite test arena overflow: %d\n",
            .log = stderr, .window = nullptr, .report_mode = ActorReportMode::console,
            .status = 0, .edition_q10 = 0, .console_sleep = false}};
}
ActorResourceConfig resource_config(const std::filesystem::path& root) {
    return {
        .root = root,
        .ordered_archive_stems = {archive_order.begin(), archive_order.end()},
        .cache_configuration = 0, .persistent_prefix = 0,
        .initial_cache_count = 0, .model_flags = 0x20, .engine_flags = 0, .bone_weight_limit_raw = 4096,
        .math_runtime_mode = 1, // authored 105d39a8 word (as previously passed to ActorRuntime)
        .vector_copy = false, .dds_formats = {}, .dds_format_info = {}, .dds_fallback = nullptr};
}
std::uint32_t field(std::uint32_t value, unsigned shift, unsigned bits) { return (value >> shift) & ((1u << bits) - 1u); }

struct Case {
    std::string_view name;
    std::int32_t alpha_depth, convert;   // *102254a8, *1020be24 (Q10)
    std::uint32_t quantity, flag;         // descriptor +14, decoder F
    SDL_PixelFormat format;
    std::uint32_t width, height;
};

void run(const std::filesystem::path& root, const Case& c) {
    const auto label = std::string(c.name) + " s" + std::to_string(c.quantity);
    // Independent oracle: the asset inspector's TGA reader (honours the origin bits).
    Resources files(root, archive_order);
    const auto file = files.get(c.name);
    check(file.bytes.size() >= 18 && !(file.bytes[17] & 0x30u), label + ": fixture is bottom-left origin");
    const auto oracle = load_image(file.bytes, c.name);
    check(oracle.width == c.width && oracle.height == c.height, label + ": fixture dimensions");

    std::shared_ptr<const ActorMemoryLedger> ledger;
    {
        ActorRuntime runtime(memory_config(), resource_config(root));
        ledger = runtime.memory().ledger();
        std::uint32_t option = 1;
        auto& sprite = runtime.resources().import_sprite(c.name, {
            .initial_flags = 0, .texture_option = &option, .retain_acquisition = false,
            .alpha_depth = &c.alpha_depth, .v1020be24 = &c.convert});
        check(sprite.ready() && sprite.acquisition().bytes.empty(), label + ": ready, acquisition released");
        const auto t = sprite.words();
        check((t[0] & 0x40u) && t[0x4c / 4] == 1, label + ": T flags/frame count");
        check(bool(t[0] & 0x100000u) == bool(c.flag & 0x100u), label + ": T alpha flag 100000");
        const auto* d = sprite.descriptor();
        check(d && d->words[0] == UINT32_MAX && d->words[3] == c.width && d->words[4] == c.height &&
              d->words[5] == c.quantity && d->words[7] == 0, label + ": descriptor words");
        check(d->words[8] == (c.flag | ((t[0] & 2u) ? 0x4000u : 0u) | 0x40000u), label + ": descriptor F");
        check(sprite.pixel_format() == c.format, label + ": decoded pixel format");
        const auto& m = sprite.metadata();
        check(m.width == c.width && m.height == c.height && !m.depth && !m.mip_levels && !m.format &&
              !m.resource_type && !m.file_type, label + ": no D3DX metadata on the acknex TGA path");

        const auto* pixels = static_cast<const std::uint8_t*>(d->pixels);
        const auto& image = sprite.image();
        check(image.width == c.width && image.height == c.height, label + ": receiver image dimensions");
        for (std::size_t i = 0; i < std::size_t(c.width) * c.height; ++i) {
            std::array<std::uint32_t, 4> o{}, r{}; // oracle and receiver RGBA
            for (std::size_t k = 0; k < 4; ++k) { o[k] = oracle.rgba[i * 4 + k]; r[k] = image.rgba[i * 4 + k]; }
            const auto* p = pixels + i * c.quantity;
            bool raw, receiver;
            if (c.format == SDL_PIXELFORMAT_BGRA32 || c.format == SDL_PIXELFORMAT_BGR24) {
                raw = std::uint32_t{p[0]} == o[2] && std::uint32_t{p[1]} == o[1] && std::uint32_t{p[2]} == o[0] &&
                      (c.quantity == 3 || std::uint32_t{p[3]} == o[3]);
                receiver = r == o;
            } else {
                const auto word = std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8;
                if (c.format == SDL_PIXELFORMAT_ARGB4444) {
                    raw = word == ((o[3] >> 4) << 12 | (o[0] >> 4) << 8 | (o[1] >> 4) << 4 | o[2] >> 4);
                    receiver = r[0] >> 4 == field(word, 8, 4) && r[1] >> 4 == field(word, 4, 4) &&
                               r[2] >> 4 == field(word, 0, 4) && r[3] >> 4 == field(word, 12, 4);
                } else { // 10076650: green bit0 lands in the 565 green LSB
                    raw = word == ((o[0] >> 3) << 11 | (o[1] >> 3) << 6 | (o[1] & 1u) << 5 | o[2] >> 3);
                    receiver = r[0] >> 3 == field(word, 11, 5) && r[1] >> 2 == field(word, 5, 6) &&
                               r[2] >> 3 == field(word, 0, 5) && r[3] == 255;
                }
            }
            check(raw, label + ": raw descriptor pixel " + std::to_string(i));
            check(receiver, label + ": receiver RGBA pixel " + std::to_string(i));
        }
        check(runtime.resources().receiver(sprite) != nullptr, label + ": SDL receiver");
    }
    check(ledger && ledger->live_heap_allocations == 0 && ledger->live_arena_allocations == 0 &&
          ledger->mappings == 0 && ledger->heap_allocations == ledger->heap_releases,
          label + ": teardown returns the ledger to zero");
}

void pcx_decoding() {
    std::vector<std::uint8_t> bytes(128, 0);
    bytes[0] = 10; bytes[1] = 5; bytes[2] = 1; bytes[3] = 8;
    bytes[65] = 3; bytes[66] = 4; // one pixel, three padded plane rows
    bytes.insert(bytes.end(), {0xc4, 1, 0xc4, 2, 0xc4, 3});
    ActorPcxImage decoded;
    check(pcx_size(bytes) == 3 && decode_pcx(bytes, decoded), "24-bit PCX RLE scanlines");
    check(decoded.width == 1 && decoded.height == 1 && decoded.planes == 3 &&
          decoded.pixels == std::vector<std::uint8_t>({3, 2, 1}),
          "PCX planar RGB becomes interleaved BGR");

    bytes.assign(128, 0);
    bytes[0] = 10; bytes[1] = 5; bytes[2] = 1; bytes[3] = 8; bytes[65] = 1;
    bytes[8] = 1; bytes[66] = 2;
    bytes.insert(bytes.end(), {0xc2, 7, 12});
    bytes.resize(bytes.size() + 768);
    bytes[bytes.size() - 768] = 1; bytes[bytes.size() - 767] = 2; bytes[bytes.size() - 766] = 3;
    check(pcx_size(bytes) == 2 && decode_pcx(bytes, decoded), "indexed PCX RLE");
    check(decoded.pixels == std::vector<std::uint8_t>({7, 7}) &&
          decoded.palette.size() == 768 && std::equal(decoded.palette.begin(), decoded.palette.begin() + 3,
                                                       std::array<std::uint8_t, 3>{1, 2, 3}.begin()), "indexed PCX pixels and RGB palette");
    bytes[1] = 4;
    check(pcx_size(bytes) == 0 && !decode_pcx(bytes, decoded), "PCX rejects invalid version");
}

void boundaries(const std::filesystem::path& root) {
    ActorRuntime runtime(memory_config(), resource_config(root));
    std::uint32_t option = 0;
    bool missing = false;
    try {
        runtime.resources().import_sprite("BULUT_B.TGA", {.initial_flags = 0, .texture_option = &option,
                                                          .retain_acquisition = false,
                                                          .alpha_depth = nullptr, .v1020be24 = nullptr});
    } catch (const std::invalid_argument&) { missing = true; }
    check(missing, "32-bit TGA must read the live *102254a8 cell");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2 || !std::filesystem::is_directory(std::filesystem::path(argv[1]) / "Data")) {
            std::fputs("actor sprite format real-asset suite skipped (provide native root/Data)\n", stderr);
            return 77;
        }
        check(argc == 2, "usage: actor_sprite_formats_test NATIVE_ASSET_ROOT");
        const std::filesystem::path root = argv[1];
        // BULUT_B: 32-bit uncompressed; ORMAN_ARKA: 24-bit RLE (type 10).
        run(root, {"BULUT_B.TGA", 0x8000, 0x8000, 4, 0x100, SDL_PIXELFORMAT_BGRA32, 256, 256});
        run(root, {"BULUT_B.TGA", 0x4000, 0x8000, 2, 0x100, SDL_PIXELFORMAT_ARGB4444, 256, 256});
        run(root, {"ORMAN_ARKA.TGA", 0x8000, 0x4000, 3, 0, SDL_PIXELFORMAT_BGR24, 512, 128});
        run(root, {"ORMAN_ARKA.TGA", 0x4000, 0x4001, 3, 0, SDL_PIXELFORMAT_BGR24, 512, 128});
        run(root, {"ORMAN_ARKA.TGA", 0x4000, 0x4000, 2, 0, SDL_PIXELFORMAT_RGB565, 512, 128});
        boundaries(root);
        pcx_decoding();
        std::puts("actor TGA/PCX sprite acquisition passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "actor_sprite_formats_test: %s\n", error.what());
        return 1;
    }
}
