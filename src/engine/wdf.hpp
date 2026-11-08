#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

// Starter window definitions (acknex.wdf, "WDF\0"): validation 10037aa0/10037740,
// relocation 100377c0, built-in default 10038580, lookup 10037c50. Relocated
// records are decoded into native structures; pointer fields are file offsets.
namespace supercan::engine {

struct WdfImage {
    std::uint32_t type{};          // +4 & 0xffffff (0 = drawn)
    std::int32_t x{}, y{};         // +8, +0xc
    std::uint32_t width{}, height{}; // +0x10, +0x14
    std::uint16_t tile_x{}, tile_y{}; // +0x30, +0x32
    // BITMAPINFOHEADER at +0x1c, bits at +0x20.
    std::int32_t dib_width{}, dib_height{};
    std::uint16_t bit_count{};
    std::uint32_t colors{};
    std::vector<std::uint32_t> palette;   // RGBQUAD words
    std::span<const std::uint8_t> bits;
};

struct WdfWindow {
    std::uint32_t type{};          // +0 & 0xffffff (0 start, 1 end)
    std::uint32_t style{};         // +4
    std::int32_t width{}, height{}; // +0x10, +0x14
    std::string title;             // +0x18
    std::uint32_t background{};    // +0x20 COLORREF
    std::uint32_t text_color{};    // +0x30
    std::string options;           // +0x3c (appended to 1022ab94)
    bool has_option_string{};
    // Lists the shipped WDF leaves empty; nonzero offsets are kept to throw at use.
    std::uint32_t tiled_images{}, fonts{}, texts{}, buttons{}, rectangles{}, text_controls{}, progress{},
        callbacks{};
    std::vector<WdfImage> images;  // +0x50 chain (+0x2c next)
};

// Image bit spans point into bytes: move-only so they never dangle.
struct WdfFile {
    WdfFile() = default;
    WdfFile(WdfFile&&) = default;
    WdfFile& operator=(WdfFile&&) = default;
    WdfFile(const WdfFile&) = delete;
    WdfFile& operator=(const WdfFile&) = delete;
    std::vector<std::uint8_t> bytes;    // owned, XOR-decoded in place (10037700)
    std::vector<WdfWindow> windows;     // +0x18 chain (+0x64 next)
    std::uint32_t relocation_flags{};   // 100377c0 return (class registrations 10037ad0)
};

// 10038580 with a loaded file (validated, decoded, relocated). Validation failures
// return [10229a38] (the untouched DirectSound result cell, 0) and so are accepted
// exactly as the source does. Relocation flags 4/0x10/0x20 make 10037ad0 register
// the unported WrTextF/WrProgress/WrBtn4 control classes: that throws.
WdfFile load_wdf(std::vector<std::uint8_t> bytes);
// 10037c50: first window with (type & 0xffffff) == type.
const WdfWindow* find_wdf_window(const std::optional<WdfFile>& wdf, std::uint32_t type);
} // namespace supercan::engine
