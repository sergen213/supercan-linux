#include "engine/bmap.hpp"

#include "engine/engine_core.hpp"

#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include <freetype/ftsynth.h>
#include <fontconfig/fontconfig.h>
#include <array>

#include "game/actor_resource.hpp"

namespace supercan::engine {
namespace {
std::string_view extension_of(std::string_view name) {
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || name.size() - dot > 4) return {};
    return name.substr(dot + 1);
}
struct DecodedBitmap {
    std::int32_t width{}, height{}, bpp{};
    std::vector<std::uint8_t> pixels, palette;
};
std::uint32_t little16(const std::vector<std::uint8_t>& b, std::size_t at) {
    if (at + 2 > b.size()) throw std::runtime_error("10077950: truncated BMP header");
    return std::uint32_t(b[at]) | std::uint32_t(b[at + 1]) << 8;
}
std::uint32_t little32(const std::vector<std::uint8_t>& b, std::size_t at) {
    return little16(b, at) | little16(b, at + 2) << 16;
}
DecodedBitmap decode_bmp(std::span<const std::uint8_t> source) {
    std::vector<std::uint8_t> b(source.begin(), source.end());
    if (b.size() < 54 || little16(b, 0) != 0x4d42 || little32(b, 10) >= b.size() ||
        little32(b, 14) != 40 || little16(b, 26) != 1 || little32(b, 30) != 0)
        throw std::runtime_error("10077950: unsupported BMP header");
    const std::int32_t width = static_cast<std::int32_t>(little32(b, 18));
    const std::int32_t signed_height = static_cast<std::int32_t>(little32(b, 22));
    const std::uint32_t depth = little16(b, 28);
    if (width <= 0 || signed_height == 0 || (depth != 24 && depth != 32))
        throw std::runtime_error("10077950: unsupported BMP dimensions/depth");
    const std::uint32_t height = static_cast<std::uint32_t>(signed_height < 0 ? -signed_height : signed_height);
    const std::size_t bpp = depth / 8, stride = (std::size_t(width) * bpp + 3) & ~std::size_t(3);
    const std::size_t offset = little32(b, 10);
    if (stride > (b.size() - offset) / height) throw std::runtime_error("10077990: truncated BMP pixels");
    DecodedBitmap out{.width = width, .height = static_cast<std::int32_t>(height),
                      .bpp = static_cast<std::int32_t>(bpp), .pixels = std::vector<std::uint8_t>(std::size_t(width) * height * bpp), .palette = {}};
    for (std::uint32_t row = 0; row < height; ++row) {
        const std::size_t source_row = signed_height > 0 ? height - 1 - row : row;
        std::copy_n(b.begin() + static_cast<std::ptrdiff_t>(offset + source_row * stride), std::size_t(width) * bpp,
                    out.pixels.begin() + static_cast<std::ptrdiff_t>(std::size_t(row) * width * bpp));
    }
    return out;
}
DecodedBitmap decode_rgba_image(std::span<const std::uint8_t> source, std::string_view name, bool alpha) {
    const Image image = load_image(source, name);
    DecodedBitmap out{.width = static_cast<std::int32_t>(image.width), .height = static_cast<std::int32_t>(image.height),
                      .bpp = alpha ? 4 : 3, .pixels = {}, .palette = {}};
    out.pixels.resize(std::size_t(out.width) * out.height * out.bpp);
    for (std::size_t i = 0; i < std::size_t(out.width) * out.height; ++i) {
        out.pixels[i * out.bpp] = image.rgba[i * 4 + 2];
        out.pixels[i * out.bpp + 1] = image.rgba[i * 4 + 1];
        out.pixels[i * out.bpp + 2] = image.rgba[i * 4];
        if (alpha) out.pixels[i * 4 + 3] = image.rgba[i * 4 + 3];
    }
    return out;
}
DecodedBitmap generated_bitmap(std::string_view file) {
    const auto hash = file.rfind('#');
    const std::string spec(file.substr(hash + 1));
    int width = 0, height = 0, depth = 32;
    if (std::sscanf(spec.c_str(), "%dx%dx%d", &width, &height, &depth) < 2) {
        width = height = std::atoi(spec.c_str());
        if (!file.empty() && file.front() != '#') { width *= 32; height *= 8; }
    }
    if (width <= 0 || height <= 0 || (depth != 24 && depth != 32))
        throw std::runtime_error("10014d50: invalid generated/font bitmap specification: " + std::string(file));
    return {.width = width, .height = height, .bpp = depth / 8, .pixels = {}, .palette = {}};
}

std::uint32_t font_unicode(std::uint8_t value) {
    static constexpr std::array<char32_t, 32> high{
        0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0, 0,
        0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0, 0x0178};
    if (value < 0x80) return value;
    if (value < 0xa0) return high[value - 0x80];
    switch (value) {
    case 0xd0: return 0x011e; case 0xdd: return 0x0130; case 0xde: return 0x015e;
    case 0xf0: return 0x011f; case 0xfd: return 0x0131; case 0xfe: return 0x015f;
    default: return value;
    }
}
std::vector<std::uint8_t> rasterize_font(std::string_view file, std::int32_t width, std::int32_t height) {
    const std::string spec(file.substr(file.rfind('#') + 1));
    const int cell = height / 8;
    FcPattern* pattern = FcPatternCreate();
    if (!pattern) throw std::runtime_error("fontconfig: FcPatternCreate failed");
    FcPatternAddString(pattern, FC_FAMILY, reinterpret_cast<const FcChar8*>("Arial"));
    if (spec.find('b') != std::string::npos) FcPatternAddInteger(pattern, FC_WEIGHT, FC_WEIGHT_BOLD);
    if (spec.find('i') != std::string::npos) FcPatternAddInteger(pattern, FC_SLANT, FC_SLANT_ITALIC);
    FcConfigSubstitute(nullptr, pattern, FcMatchPattern);
    FcDefaultSubstitute(pattern);
    FcResult result{};
    FcPattern* match = FcFontMatch(nullptr, pattern, &result);
    FcPatternDestroy(pattern);
    if (!match) throw std::runtime_error("fontconfig: Arial match failed");
    FcChar8* filename = nullptr;
    if (FcPatternGetString(match, FC_FILE, 0, &filename) != FcResultMatch || !filename) {
        FcPatternDestroy(match);
        throw std::runtime_error("fontconfig: Arial font file missing");
    }
    FT_Library library{};
    if (FT_Init_FreeType(&library)) { FcPatternDestroy(match); throw std::runtime_error("FreeType initialization failed"); }
    FT_Face face{};
    const int error = FT_New_Face(library, reinterpret_cast<const char*>(filename), 0, &face);
    FcPatternDestroy(match);
    if (error) { FT_Done_FreeType(library); throw std::runtime_error("FreeType Arial open failed"); }
    if (FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(cell))) {
        FT_Done_Face(face); FT_Done_FreeType(library);
        throw std::runtime_error("FreeType pixel size failed");
    }
    std::vector<std::uint8_t> pixels(std::size_t(width) * height * 4);
    for (unsigned code = 0; code < 256; ++code) {
        if (FT_Load_Char(face, font_unicode(static_cast<std::uint8_t>(code)), FT_LOAD_DEFAULT)) continue;
        if (spec.find('b') != std::string::npos) FT_GlyphSlot_Embolden(face->glyph);
        if (spec.find('i') != std::string::npos) FT_GlyphSlot_Oblique(face->glyph);
        if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL)) continue;
        const auto& bitmap = face->glyph->bitmap;
        const int left = face->glyph->bitmap_left, top = face->glyph->bitmap_top;
        const int x0 = static_cast<int>(code % 32) * cell + left;
        const int baseline = static_cast<int>(code / 32) * cell + (cell * 3) / 4;
        for (unsigned row = 0; row < bitmap.rows; ++row) {
            const int y = baseline - top + static_cast<int>(row);
            if (y < 0 || y >= height) continue;
            for (unsigned col = 0; col < bitmap.width; ++col) {
                const int x = x0 + static_cast<int>(col);
                if (x < 0 || x >= width) continue;
                const auto alpha = bitmap.buffer[row * bitmap.pitch + col];
                const auto at = (static_cast<std::size_t>(y) * width + x) * 4;
                pixels[at] = pixels[at + 1] = pixels[at + 2] = 0xff;
                pixels[at + 3] = alpha;
            }
        }
    }
    FT_Done_Face(face);
    FT_Done_FreeType(library);
    return pixels;
}

} // namespace

int bmap_load(EngineCore& core, Bmap& bmap, std::string_view file, std::int32_t x, std::int32_t y,
              std::int32_t w, std::int32_t h, FileLoader& loader) {
    if (file.empty()) { core.script_error("Bad or missing parameter"); return 1; }
    const auto extension = extension_of(file);
    if (file.find('#') != std::string_view::npos) {
        auto generated = generated_bitmap(file);
        if (generated.pixels.empty() && file.front() != '#' && file.find('x') == std::string_view::npos)
            generated.pixels = rasterize_font(file, generated.width, generated.height);
        bmap.width = generated.width; bmap.height = generated.height; bmap.bytes_per_pixel = generated.bpp;
        bmap.pixels = std::move(generated.pixels);
        bmap.flags = 0x40004000;
        return 0;
    }
    const auto acquisition = loader.load(file, 1);
    if (!acquisition) {
        if ((core.script.parse_flags & 1u) == 0) core.script_error("Can't open", file.data());
        return 1;
    }
    DecodedBitmap decoded;
    if (ascii_stricmp(extension, "PCX") == 0) {
        ActorPcxImage pcx;
        if (!decode_pcx(acquisition->bytes, pcx)) { core.script_error("Can't open", file.data()); return 1; }
        decoded = {.width = static_cast<std::int32_t>(pcx.width), .height = static_cast<std::int32_t>(pcx.height),
                   .bpp = static_cast<std::int32_t>(pcx.planes), .pixels = std::move(pcx.pixels),
                   .palette = std::move(pcx.palette)};
    } else if (ascii_stricmp(extension, "BMP") == 0) decoded = decode_bmp(acquisition->bytes);
    else if (ascii_stricmp(extension, "TGA") == 0)
        decoded = decode_rgba_image(acquisition->bytes, file, acquisition->bytes.size() >= 18 && acquisition->bytes[16] == 32);
    else if (ascii_stricmp(extension, "DDS") == 0) decoded = decode_rgba_image(acquisition->bytes, file, true);
    else throw std::runtime_error("10014d50: unsupported bitmap extension in " + std::string(file));
    bmap.bytes_per_pixel = decoded.bpp;
    bmap.palette = std::move(decoded.palette);
    const auto bpp = static_cast<std::size_t>(decoded.bpp);
    if (w != 0 && h != 0) {
        if (y + h > decoded.height || x + w > decoded.width) {
            core.script_error("Range over/underrun", file.data());
            return 1;
        }
        bmap.width = w; bmap.height = h;
        bmap.pixels.resize(bpp * static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
        for (std::int32_t row = 0; row < h; ++row)
            std::copy_n(decoded.pixels.begin() + static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y + row) * decoded.width + x) * bpp),
                        bpp * static_cast<std::size_t>(w),
                        bmap.pixels.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(row) * w * bpp));
    } else {
        bmap.width = decoded.width; bmap.height = decoded.height; bmap.pixels = std::move(decoded.pixels);
    }
    bmap.flags = 0x4000; // (10210af8 & 0x80004100) | 0x4000 with PCX flags 0
    if (bmap.texture != 0)
        throw std::runtime_error("10033720: bmap texture creation requires the render device");
    return 0;
}

Font* load_font(EngineCore& core, BmapState& state, ObjectStore& objects, SymbolTable& symbols,
                std::string_view file, FileLoader& loader) {
    auto* font = objects.create<Font>(core, symbols, "_a4font", 0xb, 0x0b000000, state.font_list);
    if (!font) return nullptr;
    font->cell_width = 0;
    font->cell_height = 0;
    if ((core.script.parse_flags & 8u) != 0) return font;
    core.error_stage = 3; // 10015390
    core.error_once = 1;
    if (bmap_load(core, font->bmap, file, 0, 0, 0, 0, loader) != 0) return nullptr;
    const std::int32_t w = font->bmap.width, h = font->bmap.height;
    if (w % 11 == 0) {
        font->columns = font->glyphs = 11;
        font->cell_width = w / 11;
        font->cell_height = h;
    } else {
        font->cell_width = w / 32;
        font->columns = 32;
        if (w > 4 * h) { font->glyphs = 128; font->cell_height = h / 4; }
        else { font->glyphs = 256; font->cell_height = h / 8; }
    }
    if (font->cell_width == 0 || font->cell_height == 0 || w % font->cell_width != 0 || h % font->cell_height != 0) {
        core.script_error("Range over/underrun", "font size");
        return nullptr;
    }
    return font;
}

Bmap* load_sprite(EngineCore& core, BmapState& state, ObjectStore& objects, SymbolTable& symbols,
                  std::string_view file, FileLoader& loader, const std::function<void()>& progress) {
    auto* sprite = objects.create<Bmap>(core, symbols, "_a4spr", 0xc, 0x0c000000, state.sprite_list);
    if (!sprite) return nullptr;
    if ((core.script.parse_flags & 8u) == 0 && sprite->pixels.empty()) {
        core.error_once = 1;
        core.error_stage = 3;
        if (bmap_load(core, *sprite, file, 100, 56, 16, 16, loader) != 0) return nullptr;
        progress(); // 10024100
    }
    return sprite;
}

void load_default_font(EngineCore& core, BmapState& state, ObjectStore& objects, SymbolTable& symbols,
                       FileLoader& loader, const std::function<void()>& progress) {
    // 102109e0/10210a60/10210a68/102109d8/102109dc are cleared first.
    state.default_font = nullptr;
    state.default_sprite = nullptr;
    state.default_font_bmap = nullptr;
    // *101e428c starts "WRS", so the font comes from the embedded archive by name.
    state.default_font = load_font(core, state, objects, symbols, "ackfont.pcx", loader);
    state.default_sprite = load_sprite(core, state, objects, symbols, "ackfont.pcx", loader, progress);
    if (state.default_font) state.default_font_bmap = &state.default_font->bmap;
}
} // namespace supercan::engine
