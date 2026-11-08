#pragma once

#include "engine/engine_objects.hpp"
#include "engine/file_loader.hpp"

#include <array>
#include <functional>
#include <string_view>
#include <cstdint>
#include <vector>

// 2D bitmap/font objects: bmap_load 10014d50, font 10015360/10015390/100155b0,
// sprite 10015770, default font 10011bf0. The bmap record fields are named by
// their source offsets (+0xc width, +0x10 height, +0x14 bytes/pixel, +0x1c
// pixels, +0x20 flags, +0x24 texture, +0x28..+0x34 rectangle floats).
namespace supercan::engine {

struct Bmap : EngineObject {
    std::int32_t width{}, height{}, bytes_per_pixel{};
    std::vector<std::uint8_t> pixels;
    std::vector<std::uint8_t> palette;      // 768-byte PCX palette when indexed
    std::uint32_t flags{};
    std::uintptr_t texture{};               // +0x24 (no D3D texture at startup)
    std::array<float, 4> rectangle{};
};

struct Font : EngineObject {
    std::int32_t cell_width{}, cell_height{}; // +0xc, +0x10
    std::int32_t glyphs{}, columns{};         // +0x14, +0x18
    Bmap bmap;                                // embedded at +0x20
};

struct BmapState {
    ObjectList font_list;       // 10210ac0
    ObjectList sprite_list;     // 10210ae8
    Font* default_font{};       // 102109dc (_a4font)
    Bmap* default_sprite{};     // 102109d8 (_a4spr)
    Bmap* default_font_bmap{};  // 10210a68 (= default_font + 0x20 when loaded)
};

// 10014d50: 0 on success; a nonzero error string pointer on failure. Supports the
// PCX image path used by the shipped ackfont.pcx; other decoders throw their address.
int bmap_load(EngineCore& core, Bmap& bmap, std::string_view file, std::int32_t x, std::int32_t y,
              std::int32_t w, std::int32_t h, FileLoader& loader);
// 100155b0(file, "_a4font", 0, 0) and 10015770(file, "_a4spr", 100, 56, 16, 16, 0, 0).
Font* load_font(EngineCore& core, BmapState& state, ObjectStore& objects, SymbolTable& symbols,
                std::string_view file, FileLoader& loader);
Bmap* load_sprite(EngineCore& core, BmapState& state, ObjectStore& objects, SymbolTable& symbols,
                  std::string_view file, FileLoader& loader, const std::function<void()>& progress);
// 10011bf0: installs _a4font/_a4spr from ackfont.pcx and the 102109xx cells.
void load_default_font(EngineCore& core, BmapState& state, ObjectStore& objects, SymbolTable& symbols,
                       FileLoader& loader, const std::function<void()>& progress);
} // namespace supercan::engine
