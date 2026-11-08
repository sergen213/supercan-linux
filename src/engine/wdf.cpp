#include "engine/wdf.hpp"

#include <stdexcept>
#include <string>

namespace supercan::engine {
namespace {
[[noreturn]] void fail(const std::string& message) { throw std::runtime_error(message); }

class View {
public:
    explicit View(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    std::uint32_t u32(std::uint32_t offset) const {
        check(offset, 4);
        return std::uint32_t(bytes_[offset]) | std::uint32_t(bytes_[offset + 1]) << 8 |
               std::uint32_t(bytes_[offset + 2]) << 16 | std::uint32_t(bytes_[offset + 3]) << 24;
    }
    std::uint16_t u16(std::uint32_t offset) const {
        check(offset, 2);
        return static_cast<std::uint16_t>(bytes_[offset] | bytes_[offset + 1] << 8);
    }
    std::string string(std::uint32_t offset) const {
        std::string text;
        for (std::uint32_t i = offset;; ++i) {
            check(i, 1);
            if (bytes_[i] == 0) return text;
            text.push_back(static_cast<char>(bytes_[i]));
        }
    }
    std::span<const std::uint8_t> span(std::uint32_t offset, std::size_t size) const {
        check(offset, size);
        return bytes_.subspan(offset, size);
    }
    void check(std::uint32_t offset, std::size_t size) const {
        if (offset > bytes_.size() || size > bytes_.size() - offset)
            fail("WDF relocated field outside the file (the original would read past its buffer)");
    }
private:
    std::span<const std::uint8_t> bytes_;
};

WdfImage image(const View& view, std::uint32_t at) {
    WdfImage result;
    result.type = view.u32(at + 4) & 0xffffffu;
    result.x = static_cast<std::int32_t>(view.u32(at + 8));
    result.y = static_cast<std::int32_t>(view.u32(at + 0xc));
    result.width = view.u32(at + 0x10);
    result.height = view.u32(at + 0x14);
    result.tile_x = view.u16(at + 0x30);
    result.tile_y = view.u16(at + 0x32);
    const std::uint32_t info = view.u32(at + 0x1c), bits = view.u32(at + 0x20);
    if (info == 0 || bits == 0) fail("WDF image without BITMAPINFO/bits (SetDIBitsToDevice null input)");
    const std::uint32_t header = view.u32(info);
    result.dib_width = static_cast<std::int32_t>(view.u32(info + 4));
    result.dib_height = static_cast<std::int32_t>(view.u32(info + 8));
    result.bit_count = view.u16(info + 0xe);
    const std::uint32_t compression = view.u32(info + 0x10);
    result.colors = view.u32(info + 0x20);
    if (result.bit_count != 8 || compression != 0)
        fail("WDF image is not an uncompressed 8bpp DIB (only the shipped format is ported)");
    const std::uint32_t count = result.colors ? result.colors : 256u;
    if (count > 256) fail("WDF DIB palette exceeds 256 entries");
    for (std::uint32_t i = 0; i < count; ++i) result.palette.push_back(view.u32(info + header + 4 * i));
    const std::uint32_t width = static_cast<std::uint32_t>(result.dib_width < 0 ? -result.dib_width : result.dib_width);
    const std::uint32_t height = static_cast<std::uint32_t>(result.dib_height < 0 ? -result.dib_height : result.dib_height);
    result.bits = view.span(bits, static_cast<std::size_t>((width + 3u) & ~3u) * height);
    return result;
}
} // namespace

WdfFile load_wdf(std::vector<std::uint8_t> bytes) {
    WdfFile result;
    result.bytes = std::move(bytes);
    auto& b = result.bytes;
    if (b.empty()) fail("WDF buffer is empty");
    // 10037aa0 -> 10037740: header checks, then 10037700 XOR of the body with key
    // wdf[3]. Any failure returns [10229a38] == 0, which 10038580 treats as success.
    if (b[0] != 0 && b.size() >= 0x1c) {
        const View header(b);
        const std::uint32_t size = header.u32(0x10);
        if (size >= 0x84 && b[0] == 'W' && b[1] == 'D' && b[2] == 'F' && header.u32(4) <= 1) {
            if (size > b.size()) fail("WDF declared size exceeds the file (10037700 would read past it)");
            const std::uint8_t key = b[3];
            for (std::size_t i = 0x1c; i < size; ++i) b[i] = static_cast<std::uint8_t>(b[i] ^ key);
        }
    }
    const View view(b);
    // 100377c0: the window chain starts at file +0x1c regardless of [+0x18].
    for (std::uint32_t at = 0x1c; at != 0; at = view.u32(at + 0x64)) {
        WdfWindow window;
        window.type = view.u32(at) & 0xffffffu;
        window.style = view.u32(at + 4);
        window.width = static_cast<std::int32_t>(view.u32(at + 0x10));
        window.height = static_cast<std::int32_t>(view.u32(at + 0x14));
        if (const auto title = view.u32(at + 0x18)) window.title = view.string(title);
        window.background = view.u32(at + 0x20);
        window.text_color = view.u32(at + 0x30);
        if (const auto options = view.u32(at + 0x3c)) { window.options = view.string(options); window.has_option_string = true; }
        window.tiled_images = view.u32(at + 0x24);
        window.fonts = view.u32(at + 0x34);
        window.texts = view.u32(at + 0x38);
        window.buttons = view.u32(at + 0x40);
        window.rectangles = view.u32(at + 0x44);
        window.text_controls = view.u32(at + 0x48);
        window.progress = view.u32(at + 0x4c);
        window.callbacks = view.u32(at + 0x60);
        for (std::uint32_t button = window.buttons; button != 0; button = view.u32(button + 0x30)) {
            const auto type = view.u32(button + 8) & 0xffffffu;
            result.relocation_flags |= type == 0 ? 1u : type == 1 ? 0x20u : 0u;
        }
        for (std::uint32_t control = window.text_controls; control != 0; control = view.u32(control + 0x30))
            if ((view.u32(control + 4) & 0xffffffu) < 4) result.relocation_flags |= 4u;
        for (std::uint32_t bar = window.progress; bar != 0; bar = view.u32(bar + 0x24))
            if ((view.u32(bar + 4) & 0xffffffu) == 0) result.relocation_flags |= 0x10u;
        for (std::uint32_t entry = view.u32(at + 0x50); entry != 0; entry = view.u32(entry + 0x2c))
            window.images.push_back(image(view, entry));
        result.windows.push_back(std::move(window));
    }
    if (result.relocation_flags & 4u) fail("10030720: WDF text control class WrTextF is not ported");
    if (result.relocation_flags & 0x10u) fail("100302a0: WDF progress control class WrProgress is not ported");
    if (result.relocation_flags & 0x20u) fail("10030320: WDF bitmap button class WrBtn4 is not ported");
    return result;
}

const WdfWindow* find_wdf_window(const std::optional<WdfFile>& wdf, std::uint32_t type) {
    if (!wdf) return nullptr;
    for (const auto& window : wdf->windows) if (window.type == type) return &window;
    return nullptr;
}
} // namespace supercan::engine
