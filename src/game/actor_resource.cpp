#include "game/actor_resource.hpp"
#include "game/actor.hpp"
#include "game/actor_canonical.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <bit>
#include <clocale>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <new>
#include <stdexcept>
#include <utility>

namespace supercan {
namespace {
std::uint32_t& word(std::byte* record, std::size_t offset) {
    return *reinterpret_cast<std::uint32_t*>(record + offset);
}
std::uint32_t read_word(const std::uint8_t* bytes) {
    return std::uint32_t(bytes[0]) | (std::uint32_t(bytes[1]) << 8) |
           (std::uint32_t(bytes[2]) << 16) | (std::uint32_t(bytes[3]) << 24);
}
std::uint8_t byte_at(const char* pointer) {
    return *reinterpret_cast<const volatile std::uint8_t*>(pointer);
}
std::uint32_t name_word(const char* pointer) {
    std::uint32_t value;
    asm volatile("movl (%1), %0" : "=r"(value) : "r"(pointer) : "memory");
    return value;
}
const char* character_search(const char* text, std::uint8_t target) {
    while (reinterpret_cast<std::uintptr_t>(text) & 3u) {
        const auto value = byte_at(text);
        if (value == target) return text;
        ++text;
        if (!value) return nullptr;
    }
    const std::uint32_t broadcast = target * 0x01010101u;
    for (;;) {
        const auto value = name_word(text);
        const auto matches = value ^ broadcast;
        const auto zero_screen = (~value ^ (value + 0x7efefeffu));
        const auto match_screen = (~matches ^ (matches + 0x7efefeffu));
        if (match_screen & 0x81010100u) {
            const auto reread = name_word(text);
            for (unsigned shift = 0; shift < 32; shift += 8) {
                const auto cell = static_cast<std::uint8_t>(reread >> shift);
                if (cell == target) return text + shift / 8;
                if (!cell) return nullptr;
            }
        } else if ((zero_screen & 0x81010100u) &&
                   ((zero_screen & 0x01010100u) || !((value + 0x7efefeffu) & 0x80000000u))) {
            return nullptr;
        }
        text += 4;
    }
}
const char* substring_search(const char* text, const char* needle) {
    const auto first = byte_at(needle);
    if (!first) return text;
    if (!byte_at(needle + 1)) return character_search(text, first);
    for (;;) {
        auto value = byte_at(text);
        do {
            while (++text, value != first) {
                if (!value) return nullptr;
                value = byte_at(text);
            }
            value = byte_at(text);
        } while (value != byte_at(needle + 1));
        const auto* source = text + 1;
        const auto* pattern = needle;
        for (;;) {
            if (!byte_at(pattern + 2)) return text - 1;
            if (byte_at(source) != byte_at(pattern + 2)) break;
            if (!byte_at(pattern + 3)) return text - 1;
            const auto second = byte_at(pattern + 3);
            pattern += 2;
            const auto actual = byte_at(source + 1);
            source += 2;
            if (second != actual) break;
        }
    }
}
void retain(std::uint32_t& count) {
    if (count == UINT32_MAX) throw std::overflow_error("actor resource borrower overflow");
    ++count;
}
void drop(std::uint32_t& count) {
    if (!count) throw std::logic_error("actor resource borrower underflow");
    --count;
}
unsigned char folded(unsigned char value) {
    return value >= 'A' && value <= 'Z' ? static_cast<unsigned char>(value + ('a' - 'A')) : value;
}
bool cache_name_matches(const char* stored, std::string_view name) {
    // Same ASCII name convention as Resources, bounded like source __strnicmp(...,31).
    for (std::size_t i = 0; i < 31; ++i) {
        const auto left = static_cast<unsigned char>(stored[i]);
        const auto right = i < name.size() ? static_cast<unsigned char>(name[i]) : 0u;
        if (folded(left) != folded(static_cast<unsigned char>(right))) return false;
        if (!left) return true;
    }
    return true;
}
void move_word(std::uint8_t* destination, const std::uint8_t* source) {
    std::uint32_t value;
    asm volatile("movl (%1), %0\n\tmovl %0, (%2)"
                 : "=&r"(value) : "r"(source), "r"(destination) : "memory");
}
void move_byte(std::uint8_t* destination, const std::uint8_t* source) {
    const auto value = *static_cast<const volatile std::uint8_t*>(source);
    *static_cast<volatile std::uint8_t*>(destination) = value;
}
void rep_words(std::uint8_t*& destination, const std::uint8_t*& source, std::uint32_t count) {
    std::size_t quantity = count;
    asm volatile("rep movsl" : "+D"(destination), "+S"(source), "+c"(quantity) : : "memory");
}
void rep_bytes(std::uint8_t*& destination, const std::uint8_t*& source, std::uint32_t count) {
    std::size_t quantity = count;
    asm volatile("rep movsb" : "+D"(destination), "+S"(source), "+c"(quantity) : : "memory");
}
void vector_block(std::uint8_t* destination, const std::uint8_t* source) {
    // Two ordered 64-byte groups; loads precede stores only inside each group.
    asm volatile(
        "movdqa 0(%0), %%xmm0\n\tmovdqa 16(%0), %%xmm1\n\t"
        "movdqa 32(%0), %%xmm2\n\tmovdqa 48(%0), %%xmm3\n\t"
        "movdqa %%xmm0, 0(%1)\n\tmovdqa %%xmm1, 16(%1)\n\t"
        "movdqa %%xmm2, 32(%1)\n\tmovdqa %%xmm3, 48(%1)\n\t"
        "movdqa 64(%0), %%xmm4\n\tmovdqa 80(%0), %%xmm5\n\t"
        "movdqa 96(%0), %%xmm6\n\tmovdqa 112(%0), %%xmm7\n\t"
        "movdqa %%xmm4, 64(%1)\n\tmovdqa %%xmm5, 80(%1)\n\t"
        "movdqa %%xmm6, 96(%1)\n\tmovdqa %%xmm7, 112(%1)"
        : : "r"(source), "r"(destination)
        : "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "memory");
}
void vector_copy(std::uint8_t* dst, const std::uint8_t* src, std::uint32_t count) {
    const auto s = reinterpret_cast<std::uintptr_t>(src);
    const auto d = reinterpret_cast<std::uintptr_t>(dst);
    const auto sr = std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(s)) % 16;
    const auto dr = std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(d)) % 16;
    if (!sr && !dr) {
        const auto bulk = count & ~127u;
        for (std::uint32_t offset = 0; offset < bulk; offset += 128u) vector_block(dst + offset, src + offset);
        dst += bulk;
        src += bulk;
        rep_bytes(dst, src, count - bulk);
    } else if (sr == dr) {
        const auto prefix = static_cast<std::uint32_t>(16 - sr);
        rep_bytes(dst, src, prefix);
        vector_copy(dst, src, count - prefix);
    } else {
        rep_words(dst, src, count >> 2);
        rep_bytes(dst, src, count & 3u);
    }
}
std::vector<std::string> archive_names(std::span<const std::string_view> names) {
    std::vector<std::string> result;
    result.reserve(names.size());
    for (auto name : names) result.emplace_back(name);
    return result;
}
std::vector<std::string_view> archive_views(const std::vector<std::string>& names) {
    std::vector<std::string_view> result;
    result.reserve(names.size());
    for (const auto& name : names) result.emplace_back(name);
    return result;
}
struct DdsNode {
    std::uint32_t format;
    const std::uint8_t* payload;
    const std::uint8_t* palette;
    std::uint32_t width, height, depth, row, plane, resource_type;
    DdsNode* mip;
    DdsNode* face;
};
void initialize(DdsNode& node) {
    node.format = 0;
    node.payload = nullptr;
    node.palette = nullptr;
    node.mip = nullptr;
    node.face = nullptr;
}
void cleanup(ActorMemory& memory, DdsNode& node) {
    auto* mip = node.mip;
    if (mip) {
        cleanup(memory, *mip);
        memory.release(mip);
    }
    auto* face = node.face;
    if (face) {
        cleanup(memory, *face);
        memory.release(face);
    }
}
std::uint32_t projected_format(std::uint32_t format) {
    return format == 0x36314c41u ? 0x33u : format == 0x36315220u ? 0x24u : format;
}
bool alpha_format(std::uint32_t format) {
    return format == 0x15u || format == 0x1au || format == 0x71u ||
           format == 0x32545844u || format == 0x33545844u ||
           format == 0x34545844u || format == 0x35545844u;
}
// 10078450: _strrchr '.', accept iff the dot-to-NUL extent (dot included) is <= 4.
const char* image_extension(const char* name) {
    const char* dot = std::strrchr(name, '.');
    return dot && std::strlen(dot) < 5 ? dot + 1 : nullptr;
}
bool extension_is(const char* extension, const char* literal) { // __stricmp == 0, C locale
    for (;; ++extension, ++literal) {
        const auto left = folded(static_cast<unsigned char>(*extension));
        if (left != folded(static_cast<unsigned char>(*literal))) return false;
        if (!left) return true;
    }
}
[[noreturn]] void unported(const std::string& what) { throw std::runtime_error(what + " is not ported"); }
std::int32_t live_cell(const std::int32_t* cell, const char* address) {
    if (!cell) throw std::invalid_argument(std::string("TGA sprite requires the live *DAT_") + address + " cell");
    return *cell;
}
// 10077130/10077230 header fields (globals 105be240..105be253).
struct TgaHeader {
    std::uint8_t id_length, colormap_type, image_type;
    std::uint16_t width, height;
    std::uint8_t depth;
};
TgaHeader tga_header(std::span<const std::uint8_t> source) {
    if (source.size() < 18) throw std::out_of_range("10077130 reads the 18-byte TGA header past the acquisition end");
    return {source[0], source[1], source[2], static_cast<std::uint16_t>(source[12] | source[13] << 8),
            static_cast<std::uint16_t>(source[14] | source[15] << 8), source[16]};
}
// 10077230's type/colormap/depth acceptance.
bool tga_supported(const TgaHeader& header) {
    return (header.image_type == 2 || header.image_type == 10) && !header.colormap_type &&
           (header.depth == 32 || header.depth == 24);
}
// 10077230(source, A, &w, &h, mode): false where the source returns 0. Output rows are
// written bottom-up (descriptor byte 17 is read but never consulted).
bool tga_decode(std::span<const std::uint8_t> source, std::uint8_t* out, std::uint32_t mode) {
    const auto header = tga_header(source);
    if (!tga_supported(header)) return false;
    std::size_t cursor = 18u + header.id_length;
    auto take = [&]() -> std::uint8_t {
        // The source reads are unchecked; the native port stops at the real backing.
        if (cursor >= source.size()) throw std::out_of_range("10077230 TGA reader passes the acquisition end");
        return source[cursor++];
    };
    std::array<std::uint8_t, 4> bgra{};
    auto read = [&]() {
        bgra[0] = take(); bgra[1] = take(); bgra[2] = take();
        bgra[3] = header.depth == 32 ? take() : std::uint8_t{0xff};
    };
    auto put = [&](std::uint8_t*& d) {
        if (mode == 2) { // A4R4G4B4 little-endian word
            d[0] = static_cast<std::uint8_t>((bgra[1] & 0xf0u) | (bgra[0] >> 4));
            d[1] = static_cast<std::uint8_t>((bgra[3] & 0xf0u) | (bgra[2] >> 4));
            d += 2;
            return;
        }
        d[0] = bgra[0]; d[1] = bgra[1]; d[2] = bgra[2];
        d += 3;
        if (mode != 3) *d++ = bgra[3];
    };
    const std::size_t width = header.width, stride = width * mode;
    std::int32_t row = std::int32_t{header.height} - 1;
    if (header.image_type == 2) {
        for (; row >= 0; --row) {
            auto* d = out + std::size_t(row) * stride;
            for (std::size_t x = 0; x < width; ++x) { read(); put(d); }
        }
        return true;
    }
    if (!width) return true; // 1007751c: rows advance without reads
    // Packets cross rows; the wrap past row 0 abandons the rest of the packet.
    auto* d = row >= 0 ? out + std::size_t(row) * stride : nullptr;
    for (std::size_t x = 0; row >= 0;) {
        const auto packet = take();
        const bool run = packet & 0x80u;
        if (run) read();
        for (unsigned i = 0, count = (packet & 0x7fu) + 1u; i < count; ++i) {
            if (!run) read();
            put(d);
            if (++x != width) continue;
            x = 0;
            if (row <= 0) return true;
            d = out + std::size_t(--row) * stride;
        }
    }
    return true;
}
// 10076f70 for *s 3/4: in place, each pixel through 10076650 (DWORD load; SHR 3, SHL AL 2,
// SHL AX 3, SHR 5): R5 G6 B5 whose green is G[7:3]:G[0], then *s = 2.
void rgb16_convert(std::uint8_t* pixels, std::uint32_t count, std::uint32_t stride) {
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t value;
        std::memcpy(&value, pixels + std::size_t(i) * stride, 4);
        value >>= 3;
        value = (value & ~0xffu) | ((value << 2) & 0xffu);
        value = (value & ~0xffffu) | ((value << 3) & 0xffffu);
        const auto packed = static_cast<std::uint16_t>(value >> 5);
        std::memcpy(pixels + std::size_t(i) * 2, &packed, 2);
    }
}
struct PcxHeader {
    std::uint32_t width, height, row_bytes, size;
    std::uint8_t planes, encoding;
    std::uint16_t bytes_per_line;
};
std::uint16_t pcx_u16(std::span<const std::uint8_t> source, std::size_t at) {
    return static_cast<std::uint16_t>(source[at] | source[at + 1] << 8);
}
bool pcx_header(std::span<const std::uint8_t> source, PcxHeader& h) noexcept {
    if (source.size() < 128 || source[0] != 10 || source[1] != 5 || source[3] != 8 ||
        (source[2] != 0 && source[2] != 1) || (source[65] != 1 && source[65] != 3) ||
        (source[2] == 0 && source[65] != 1)) return false;
    const std::uint32_t width = std::uint32_t(pcx_u16(source, 8)) - pcx_u16(source, 4) + 1;
    const std::uint32_t height = std::uint32_t(pcx_u16(source, 10)) - pcx_u16(source, 6) + 1;
    const std::uint32_t row = width;
    const std::uint16_t stored_row = pcx_u16(source, 66);
    if (!width || !height || stored_row < row || row > UINT32_MAX / (height * source[65])) return false;
    h = {width, height, row, row * height * source[65], source[65], source[2], stored_row};
    return true;
}

struct HeapRelease {
    ActorMemory* memory;
    void operator()(void* pointer) const { memory->release(pointer); }
};
}
std::uint32_t pcx_size(std::span<const std::uint8_t> source) noexcept {
    PcxHeader h{};
    return pcx_header(source, h) ? h.size : 0;
}

bool decode_pcx(std::span<const std::uint8_t> source, ActorPcxImage& out) {
    PcxHeader h{};
    if (!pcx_header(source, h)) return false;
    std::size_t cursor = 128;
    auto take = [&](std::uint8_t& value) {
        if (cursor == source.size()) return false;
        value = source[cursor++];
        return true;
    };
    std::vector<std::uint8_t> planar(h.size);
    if (h.encoding == 0) {
        for (std::uint32_t row = 0; row < h.height; ++row) {
            auto* destination = planar.data() + std::size_t(row) * h.row_bytes;
            if (h.bytes_per_line > source.size() - cursor) return false;
            std::memcpy(destination, source.data() + cursor, h.row_bytes);
            cursor += h.bytes_per_line;
        }
    } else {
        std::uint8_t run_value = 0;
        std::uint32_t run_left = 0;
        const auto next = [&](std::uint8_t& value) {
            while (!run_left) {
                if (!take(value)) return false;
                if ((value & 0xc0u) == 0xc0u) {
                    run_left = value & 0x3fu;
                    if (!take(value)) return false;
                    if (!run_left) continue; // 100769d6: a zero run emits nothing.
                } else run_left = 1;
                run_value = value;
            }
            --run_left;
            value = run_value;
            return true;
        };
        // 10076870: RLE packets may cross stored scanlines. Decode (and discard)
        // bytes_per_line-width padding with the same packet state, once per plane row.
        for (std::uint32_t row = 0; row < h.height * h.planes; ++row) {
            for (std::uint32_t x = 0; x < h.width; ++x)
                if (!next(planar[std::size_t(row) * h.width + x])) return false;
            for (std::uint32_t padding = h.bytes_per_line - h.width; padding; --padding) {
                std::uint8_t ignored = 0;
                if (!next(ignored)) return false;
            }
        }
    }
    ActorPcxImage decoded{.width = h.width, .height = h.height, .planes = h.planes, .pixels = {}, .palette = {}};
    if (h.planes == 3) {
        decoded.pixels.resize(h.size);
        const std::size_t plane = std::size_t(h.width) * h.height;
        for (std::size_t i = 0; i < plane; ++i) {
            decoded.pixels[i * 3] = planar[plane * 2 + i];
            decoded.pixels[i * 3 + 1] = planar[plane + i];
            decoded.pixels[i * 3 + 2] = planar[i];
        }
    } else {
        decoded.pixels = std::move(planar);
        std::uint8_t marker = 0;
        if (!take(marker) || marker != 12 || source.size() - cursor < 768) return false;
        decoded.palette.assign(source.begin() + static_cast<std::ptrdiff_t>(cursor),
                               source.begin() + static_cast<std::ptrdiff_t>(cursor + 768));
    }
    out = std::move(decoded);
    return true;
}


std::uint32_t ActorModelResource::flags() const noexcept { return word(identity_, 0); }
const std::byte* ActorModelResource::geometry() const noexcept {
    return actor_word_pointer(actor_record_word(identity_, 0x78));
}
void ActorModelResource::borrow() {
    if (!ready_) throw std::logic_error("actor model acquisition is incomplete");
    retain(borrowers_);
}
void ActorModelResource::unborrow() { drop(borrowers_); }
std::span<const std::uint32_t, 31> ActorSpriteResource::words() const noexcept {
    return std::span<const std::uint32_t, 31>(reinterpret_cast<const std::uint32_t*>(identity_), 31);
}
void ActorSpriteResource::borrow() {
    if (!ready_) throw std::logic_error("actor sprite acquisition is incomplete");
    retain(borrowers_);
}
void ActorSpriteResource::unborrow() { drop(borrowers_); }
const Image& ActorSpriteResource::image() const {
    if (!ready_ || !published_) throw std::logic_error("actor sprite acquisition is incomplete");
    if (!image_) {
        if (published_->words[8] & 0x80000000u) {
            image_ = load_image({static_cast<const std::uint8_t*>(published_->pixels), published_->words[5]},
                                acquisition_name_);
            return *image_;
        }
        if (!pixel_format_) throw std::logic_error("actor sprite has no decoded pixel image");
        const auto width = published_->words[3], height = published_->words[4];
        const auto pitch = std::uint64_t(published_->words[5]) * width;
        if (!width || !height || width > INT_MAX / 4u || height > INT_MAX || pitch > INT_MAX)
            throw std::length_error("decoded sprite exceeds native SDL dimensions");
        Image decoded{width, height, std::vector<std::uint8_t>(std::size_t(width) * height * 4u)};
        if (pixel_format_ == SDL_PIXELFORMAT_INDEX8) {
            if (palette_.size() != 768) throw std::logic_error("indexed sprite has no PCX palette");
            const auto* indices = static_cast<const std::uint8_t*>(published_->pixels);
            for (std::size_t i = 0; i < std::size_t(width) * height; ++i) {
                decoded.rgba[i * 4] = palette_[indices[i] * 3];
                decoded.rgba[i * 4 + 1] = palette_[indices[i] * 3 + 1];
                decoded.rgba[i * 4 + 2] = palette_[indices[i] * 3 + 2];
                decoded.rgba[i * 4 + 3] = 0xff;
            }
            image_ = std::move(decoded);
            return *image_;
        }
        if (!SDL_ConvertPixels(static_cast<int>(width), static_cast<int>(height),
                               static_cast<SDL_PixelFormat>(pixel_format_), published_->pixels,
                               static_cast<int>(pitch), SDL_PIXELFORMAT_RGBA32, decoded.rgba.data(),
                               static_cast<int>(width * 4u)))
            throw std::runtime_error(SDL_GetError());
        image_ = std::move(decoded);
    }
    return *image_;
}

ActorResources::ActorResources(ActorMemory& memory, ActorResourceConfig config)
    : memory_(memory), config_(std::move(config)),
      archive_names_(archive_names(config_.ordered_archive_stems)),
      archive_views_(archive_views(archive_names_)),
      owned_resources_(config_.root, archive_views_), resources_(owned_resources_) {
    config_.ordered_archive_stems = archive_views_;
    const std::uint32_t slots = config_.cache_configuration * 100u + 1024u;
    const std::uint32_t bytes = slots * 124u;
    if (std::uint64_t(slots) * 124u != bytes || config_.initial_cache_count > slots ||
        config_.persistent_prefix > config_.initial_cache_count)
        throw std::invalid_argument("actor cache configuration exceeds its native storage");
    cache_.configuration = config_.cache_configuration;
    cache_.persistent_prefix = config_.persistent_prefix;
    cache_.count = config_.initial_cache_count;
    cache_.base = static_cast<std::byte*>(memory_.allocate(bytes, 0));
    if (!cache_.base) throw std::bad_alloc();
}
ActorResources::ActorResources(ActorMemory& memory, ActorResourceConfig config, Resources& registered)
    : memory_(memory), config_(std::move(config)),
      archive_names_(archive_names(config_.ordered_archive_stems)),
      archive_views_(archive_views(archive_names_)),
      owned_resources_(), resources_(registered) {
    config_.ordered_archive_stems = archive_views_;
    const std::uint32_t slots = config_.cache_configuration * 100u + 1024u;
    const std::uint32_t bytes = slots * 124u;
    if (std::uint64_t(slots) * 124u != bytes || config_.initial_cache_count > slots ||
        config_.persistent_prefix > config_.initial_cache_count)
        throw std::invalid_argument("actor cache configuration exceeds its native storage");
    cache_.configuration = config_.cache_configuration;
    cache_.persistent_prefix = config_.persistent_prefix;
    cache_.count = config_.initial_cache_count;
    cache_.base = static_cast<std::byte*>(memory_.allocate(bytes, 0));
    if (!cache_.base) throw std::bad_alloc();
}
ActorDdsFormatInfo& ActorResources::dds_fallback() {
    if (!config_.dds_fallback) throw std::logic_error("DDS fallback format was not installed");
    return *config_.dds_fallback;
}
ActorResources::~ActorResources() {
    for (auto& resource : models_) {
        if (resource->borrowers_) std::terminate();
        destroy(*resource);
    }
    for (auto& resource : sprites_) {
        if (resource->borrowers_) std::terminate();
        destroy(*resource);
    }
    for (auto& resource : worlds_) {
        if (resource->borrowers_) std::terminate();
        destroy(*resource);
    }
    memory_.release(cache_.base);
}
std::byte* ActorResources::find_record(std::string_view name) const noexcept {
    for (std::uint32_t i = 0; i < cache_.count; ++i) {
        auto* record = cache_.base + std::uint64_t(i) * 124u;
        if (!(word(record, 0) & 0x400u) &&
            cache_name_matches(reinterpret_cast<const char*>(record + 16), name)) return record;
    }
    return nullptr;
}
std::byte* ActorResources::cache_record(std::string_view name, std::uint32_t flags) {
    if (name.empty() || name.size() >= 60 || name.find('\0') != std::string_view::npos)
        throw std::invalid_argument("actor cache name must fit the inline source identity");
    if (auto* existing = find_record(name)) {
        for (const auto& resource : models_)
            if (resource->identity_ == existing) throw std::logic_error("actor cache name is owned by a model");
        for (const auto& resource : sprites_)
            if (resource->identity_ == existing) throw std::logic_error("actor cache name is owned by a sprite");
        for (const auto& resource : worlds_)
            if (resource->identity_ == existing) throw std::logic_error("actor cache name is owned by a world");
        return existing;
    }
    const auto extent = memory_.provenance(cache_.base).requested;
    const auto offset = std::uint64_t(cache_.count) * 124u;
    if (offset + 124u > extent) throw std::length_error("actor resource cache is full");
    auto* record = cache_.base + offset;
    // Reset only erases source bytes. Reclaim backing at actual reuse, never
    // while a Body still borrows its old source identity.
    for (const auto& resource : models_)
        if (resource->identity_ == record && resource->borrowers_)
            throw std::logic_error("actor cache slot still has model borrowers after reset");
    for (const auto& resource : sprites_)
        if (resource->identity_ == record && resource->borrowers_)
            throw std::logic_error("actor cache slot still has sprite borrowers after reset");
    for (const auto& resource : worlds_)
        if (resource->identity_ == record && resource->borrowers_)
            throw std::logic_error("actor cache slot still has world borrowers after reset");
    std::erase_if(models_, [&](const auto& resource) {
        if (resource->identity_ != record) return false;
        destroy(*resource);
        return true;
    });
    std::erase_if(sprites_, [&](const auto& resource) {
        if (resource->identity_ != record) return false;
        destroy(*resource);
        return true;
    });
    std::erase_if(worlds_, [&](const auto& resource) {
        if (resource->identity_ != record) return false;
        destroy(*resource);
        return true;
    });
    const auto quantity = std::min(name.size(), std::size_t{31});
    for (std::size_t i = 0; i < quantity; ++i) {
        const auto value = static_cast<unsigned char>(name[i]);
        record[16 + i] = static_cast<std::byte>(value >= 'a' && value <= 'z' ? value - ('a' - 'A') : value);
    }
    record[16 + quantity] = std::byte{};
    word(record, 0) = flags;
    ++cache_.count;
    if (!cache_.clear_flag) {
        word(record, 0) |= 2u;
        ++cache_.persistent_prefix;
    }
    return record;
}
ActorModelResource* ActorResources::find_model(std::string_view name) noexcept {
    auto* record = find_record(name);
    for (auto& resource : models_) if (resource->identity_ == record) return resource.get();
    return nullptr;
}
ActorSpriteResource* ActorResources::find_sprite(std::string_view name) noexcept {
    auto* record = find_record(name);
    for (auto& resource : sprites_) if (resource->identity_ == record) return resource.get();
    return nullptr;
}
ActorSpriteResource* ActorResources::find_sprite(const std::uint32_t* descriptor_words) noexcept {
    for (auto& resource : sprites_)
        if (resource->published_ && resource->published_->words == descriptor_words) return resource.get();
    return nullptr;
}
ActorWorldResource* ActorResources::find_world(std::string_view name) noexcept {
    auto* record = find_record(name);
    for (auto& resource : worlds_) if (resource->identity_ == record) return resource.get();
    return nullptr;
}
ActorModelResource& ActorResources::import_model(std::string_view name) {
    if (auto* existing = find_model(name)) {
        if (!existing->ready_) throw std::logic_error("actor model retains an incomplete acquisition");
        return *existing;
    }
    auto resource = std::make_unique<ActorModelResource>();
    auto& result = *resource;
    result.identity_ = cache_record(name, config_.model_flags);
    result.acquisition_name_ = name;
    models_.push_back(std::move(resource));
    result.source_ = resources_.get(name);
    build_actor_canonical_model(memory_, {
        .file = result.source_.bytes,
        .type_record = result.identity_,
        .engine_flags = config_.engine_flags,
        .bone_weight_limit_raw = config_.bone_weight_limit_raw,
        .math_runtime_mode = config_.math_runtime_mode,
        // 1006f750: external skin descriptor +0c/+10 come from the native DDS
        // load_geometry_resource port (create_sprite words[3]/[4]).
        .external_skin_dimensions = [this](std::string_view skin) {
            const auto bytes = resources_.get(skin).bytes;
            // 1006f750 -> 1006ded0 -> 100149c0 dispatches on the extension as import_sprite:
            // TGA words[3]/[4] are the 10077130 header extent, published only when decodable.
            const std::string skin_name(skin);
            if (const char* extension = image_extension(skin_name.c_str()); extension && extension_is(extension, "TGA")) {
                const auto header = tga_header(bytes);
                if (std::uint32_t{header.width} * header.height - 1u >= 0x20000000u)
                    unported("100149c0 TGA pixel count outside 1..0x20000000: the 1006ded0 NULL-source publication");
                if (!tga_supported(header))
                    unported("10077230 rejected TGA '" + skin_name + "' (type/colormap/depth): 1001ba60 diagnostic 0x45b");
                return std::array<std::uint32_t, 2>{header.width, header.height};
            }
            const auto metadata = dds_metadata(bytes);
            return std::array<std::uint32_t, 2>{metadata.width, metadata.height};
        },
        .embedded_dds_dimensions = [this](std::span<const std::uint8_t> bytes) {
            const auto metadata = dds_metadata(bytes);
            return std::array<std::uint32_t, 2>{metadata.width, metadata.height};
        }}, result.allocations_);
    result.ready_ = true;
    return result;
}
std::int32_t ActorResources::parse_count(const char* first_plus) const {
    return memory_.platform().parse_count(first_plus);
}
void ActorResources::reset_cache() {
    const auto configuration = cache_.configuration;
    const auto prefix = cache_.persistent_prefix;
    const std::uint32_t extent = (configuration * 100u - prefix + 1024u) * 124u;
    cache_.count = prefix;
    const std::uint32_t offset = prefix * 124u;
    auto* base = cache_.base;
    cache_.clear_flag = 1;
    if (std::uint64_t(offset) + extent > memory_.provenance(base).requested)
        throw std::out_of_range("actor cache clear exceeds actual backing");
    std::memset(base + offset, 0, extent);
    cache_.temporary_first = 0;
    cache_.temporary_second = 0;
}
void* ActorResources::copy_bytes(void* destination, const void* source, std::uint32_t count) const {
    auto* dst = static_cast<std::uint8_t*>(destination);
    auto* src = static_cast<const std::uint8_t*>(source);
    const auto d = reinterpret_cast<std::uintptr_t>(dst);
    const auto s = reinterpret_cast<std::uintptr_t>(src);
    if (s < d && d - s < count) {
        dst += count;
        src += count;
        while (count && (reinterpret_cast<std::uintptr_t>(dst) & 3u)) {
            move_byte(--dst, --src);
            --count;
        }
        auto quantity = count >> 2;
        if (quantity >= 8) {
            dst -= 4;
            src -= 4;
            std::size_t q = quantity;
            asm volatile("std\n\trep movsl\n\tcld"
                         : "+D"(dst), "+S"(src), "+c"(q) : : "memory", "cc");
            dst += 4;
            src += 4;
        } else {
            while (quantity--) { dst -= 4; src -= 4; move_word(dst, src); }
        }
        for (auto tail = count & 3u; tail; --tail) move_byte(--dst, --src);
        return destination;
    }
    if (count >= 256u && config_.vector_copy && ((s ^ d) & 15u) == 0) {
        vector_copy(dst, src, count);
        return destination;
    }
    while (count >= 4 && (reinterpret_cast<std::uintptr_t>(dst) & 3u)) {
        move_byte(dst++, src++);
        --count;
    }
    auto quantity = count >> 2;
    if (quantity >= 8) rep_words(dst, src, quantity);
    else while (quantity--) { move_word(dst, src); dst += 4; src += 4; }
    for (auto tail = count & 3u; tail; --tail) move_byte(dst++, src++);
    return destination;
}

ActorDdsMetadata ActorResources::dds_metadata(std::span<const std::uint8_t> source) {
    if (source.empty() || source.size() > UINT32_MAX)
        throw std::invalid_argument("DDS metadata requires a nonempty DWORD-sized acquisition");
    if (!config_.dds_fallback || config_.dds_formats.empty())
        throw std::invalid_argument("DDS metadata requires explicit native format tables");
    DdsNode root;
    initialize(root);
    const char* current = std::setlocale(LC_NUMERIC, nullptr);
    char* saved = current ? ::strdup(current) : nullptr;
    if (!saved || std::strcmp(saved, "C") != 0) std::setlocale(LC_NUMERIC, "C");
    auto parse = [&]() -> std::uint32_t {
        if (source.size() < 128 || read_word(source.data()) != 0x20534444u) return 0x80004005u;
        const auto* header = source.data() + 4;
        root.width = read_word(header + 12);
        root.height = read_word(header + 8);
        root.depth = (read_word(header + 4) & 0x800000u) ? read_word(header + 20) : 1u;
        if (!root.depth) root.depth = 1;
        const auto faces_bits = read_word(header + 108) & 0xfc00u;
        if (faces_bits && faces_bits != 0xfc00u) return 0x80004005u;
        const auto faces = faces_bits ? 6u : 1u;
        auto mips = read_word(header + 24);
        if (!mips) mips = 1;
        const auto raw_flags = read_word(header + 76);
        const auto flags = (raw_flags & 4u) ? 4u : raw_flags;
        std::uint32_t format = 0;
        for (auto& candidate : config_.dds_formats) {
            auto* row = static_cast<volatile std::uint32_t*>(candidate.words.data());
            if (!row[0]) break;
            if (read_word(header + 72) != 32 || row[2] != flags) continue;
            if ((flags & 4u) && read_word(header + 80) != row[3]) continue;
            if ((flags & 0xc4462u) && read_word(header + 84) != row[4]) continue;
            if ((flags & 0xe4040u) && read_word(header + 88) != row[5]) continue;
            if ((flags & 0xc4440u) && read_word(header + 92) != row[6]) continue;
            if ((flags & 0xc4040u) && read_word(header + 96) != row[7]) continue;
            if ((flags & 0x80003u) && read_word(header + 100) != row[8]) continue;
            format = row[0];
            break;
        }
        if (!format) return 0x80004005u;
        ActorDdsFormatInfo* info = config_.dds_fallback;
        for (auto& candidate : config_.dds_format_info) {
            if (candidate.format == format) { info = &candidate; break; }
        }
        root.resource_type = (read_word(header + 4) & 0x800000u) ? 4u : faces == 6 ? 5u : 3u;
        auto* cursor = source.data() + 128;
        auto remaining = static_cast<std::uint32_t>(source.size() - 128);
        const std::uint8_t* palette = nullptr;
        if (info->category == 1u) {
            if (remaining < 1024u) return 0x80004005u;
            palette = cursor;
            cursor += 1024;
            remaining -= 1024;
        }
        const auto width = root.width, height = root.height, depth = root.depth;
        DdsNode* previous_face = &root;
        for (std::uint32_t face = 0; face < faces; ++face) {
            auto w = width, h = height, z = depth;
            DdsNode* head = &root;
            if (face) {
                head = static_cast<DdsNode*>(memory_.heap_allocate(sizeof(DdsNode)));
                if (!head) return 0x8007000eu;
                initialize(*head);
                previous_face->face = head;
            }
            previous_face = head;
            DdsNode* previous_mip = nullptr;
            for (std::uint32_t mip = 0; mip < mips; ++mip) {
                std::uint32_t row, plane;
                if (format == 0x31545844u) { row = ((w + 3u) >> 2) << 3; plane = row * ((h + 3u) >> 2); }
                else if (format >= 0x32545844u && format <= 0x35545844u && (format & 0xffffffu) == 0x545844u) {
                    row = ((w + 3u) >> 2) << 4; plane = row * ((h + 3u) >> 2);
                } else if (format == 0x32595559u || format == 0x59565955u || format == 0x47424752u || format == 0x42475247u) {
                    row = ((w + 1u) >> 1) << 2; plane = row * h;
                } else { row = (info->bits_per_pixel >> 3) * w; plane = row * h; }
                const auto size = plane * z;
                auto* node = head;
                if (previous_mip) {
                    node = static_cast<DdsNode*>(memory_.heap_allocate(sizeof(DdsNode)));
                    if (!node) return 0x8007000eu;
                    initialize(*node);
                    previous_mip->mip = node;
                }
                node->format = format;
                node->payload = cursor;
                node->width = w; node->height = h; node->depth = z;
                node->row = row; node->plane = plane;
                node->palette = palette;
                previous_mip = node;
                if (remaining < size) return 0x80004005u;
                cursor += size;
                remaining -= size;
                if (w != 1) w >>= 1;
                if (h != 1) h >>= 1;
                if (z != 1) z >>= 1;
            }
        }
        return 0;
    };
    const auto status = parse();
    ActorDdsMetadata result{};
    if (!status) {
        result.width = root.width; result.height = root.height; result.depth = root.depth;
        result.mip_levels = 1;
        result.format = projected_format(root.format);
        result.resource_type = root.resource_type;
        result.file_type = 4;
        for (auto* node = root.mip; node; node = node->mip) ++result.mip_levels;
    }
    cleanup(memory_, root);
    if (saved) {
        if (std::strcmp(saved, "C") != 0) std::setlocale(LC_NUMERIC, saved);
        std::free(saved);
    }
    // d3dx9_42 100d02ff probes BMP, PPM, DDS, JPG, PNG, PFM, HDR, TGA, DIB; only DDS is ported.
    if (status)
        throw std::runtime_error("DDS metadata reader failed: " + std::to_string(status) +
                                 "; the later d3dx9_42 100d02ff JPG/PNG/PFM/HDR/TGA/DIB probes are not ported");
    return result;
}

ActorSpriteResource& ActorResources::import_sprite(std::string_view name, ActorSpriteInput input) {
    return create_sprite(name, input, nullptr);
}
ActorSpriteResource& ActorResources::import_sprite_pixels(std::string_view name, ActorSpriteInput input,
                                                         const ActorSpritePixels& pixels) {
    return create_sprite(name, input, &pixels);
}
ActorSpriteResource& ActorResources::create_sprite(std::string_view name, ActorSpriteInput input,
                                                  const ActorSpritePixels* pixels) {
    if (!input.texture_option) throw std::invalid_argument("sprite requires a live texture-option cell");
    if (auto* existing = find_sprite(name)) {
        if (!existing->ready_) throw std::logic_error("actor sprite retains an incomplete acquisition");
        return *existing;
    }
    auto resource = std::make_unique<ActorSpriteResource>();
    auto& result = *resource;
    result.identity_ = cache_record(name, input.initial_flags);
    result.acquisition_name_ = name;
    sprites_.push_back(std::move(resource));
    word(result.identity_, 0) |= 0x40u;
    word(result.identity_, 0x4c) = 1;
    if (auto* plus = character_search(result.name(), '+')) {
        const auto count = parse_count(plus);
        word(result.identity_, 0x4c) = static_cast<std::uint32_t>(count < 1 ? 1 : count);
    }
    if (substring_search(result.name(), "_X2")) word(result.identity_, 0) |= 0x2000u;
    else if (substring_search(result.name(), "_X3")) word(result.identity_, 0) |= 0x4000u;
    std::uint32_t flags = 0;
    std::span<const std::uint8_t> source;
    std::uint32_t source_quantity;
    std::unique_ptr<void, HeapRelease> decoded(nullptr, HeapRelease{&memory_}); // 100149c0 A
    if (pixels) {
        source = pixels->source;
        source_quantity = pixels->bytes_per_pixel;
        result.metadata_.width = static_cast<std::uint32_t>(pixels->width);
        result.metadata_.height = static_cast<std::uint32_t>(pixels->height);
    } else {
        // 100149c0(identity+10, &w, &h, &s, &F)
        const char* image_name = result.name();
        if (image_name[0] == '\n') unported("100149c0 newline-marker PCX path 10077890/100778d0");
        const char* extension = image_extension(image_name);
        if (!extension)
            unported("100149c0: 10078450 rejected '" + std::string(image_name) + "'; the 1006ded0 NULL-source publication");
        if (extension_is(extension, "BMP")) unported("100149c0 BMP decoder 10077950/10077990");
        result.acquisition_ = resources_.get(name);
        source = result.acquisition_.bytes;
        if (extension_is(extension, "TGA")) {
            const auto header = tga_header(source); // 10077130: *s = depth >> 3, n = w * h
            const std::uint32_t count = std::uint32_t{header.width} * header.height;
            if (count - 1u >= 0x20000000u)
                unported("100149c0 TGA pixel count outside 1..0x20000000: the 1006ded0 NULL-source publication");
            std::uint32_t mode = 3; // every *s other than 4 decodes as mode 3, *s = 3
            if (header.depth >> 3 == 4) {
                mode = live_cell(input.alpha_depth, "102254a8") <= 0x4000 ? 2u : 4u;
                flags = 0x100u;
            }
            // 100387a0: ECX = mode * n + mode, rounded to (ECX + 4) & ~3.
            decoded.reset(memory_.heap_allocate((mode * (count + 1u) + 4u) & ~3u));
            if (!decoded) throw std::bad_alloc();
            auto* buffer = static_cast<std::uint8_t*>(decoded.get());
            if (!tga_decode(source, buffer, mode))
                unported("10077230 rejected TGA '" + std::string(image_name) +
                         "' (type/colormap/depth): 1001ba60 diagnostic 0x45b and the empty 1006ded0 publication");
            source_quantity = mode;
            result.pixel_format_ = mode == 2 ? SDL_PIXELFORMAT_ARGB4444 :
                                   mode == 3 ? SDL_PIXELFORMAT_BGR24 : SDL_PIXELFORMAT_BGRA32;
            // 10014ce2: F highbit clear, *s > 2, TGA *102254a8 <= 0x4000, *1020be24 <= 0x4000.
            if (source_quantity > 2 && live_cell(input.alpha_depth, "102254a8") <= 0x4000 &&
                live_cell(input.v1020be24, "1020be24") <= 0x4000) {
                rgb16_convert(buffer, count, source_quantity);
                source_quantity = 2;
                result.pixel_format_ = SDL_PIXELFORMAT_RGB565;
            }
            result.metadata_.width = header.width;
            result.metadata_.height = header.height;
            source = {buffer, std::size_t(source_quantity) * count};
        } else if (extension_is(extension, "PCX")) {
            ActorPcxImage pcx;
            if (!decode_pcx(source, pcx))
                unported("100778d0 rejected PCX '" + std::string(image_name) +
                         "' (100149c0 empty 1006ded0 publication)");
            result.metadata_.width = pcx.width;
            result.metadata_.height = pcx.height;
            source_quantity = pcx.planes;
            result.palette_ = std::move(pcx.palette);
            result.pixel_format_ = pcx.planes == 1 ? SDL_PIXELFORMAT_INDEX8 : SDL_PIXELFORMAT_BGR24;
            if (source_quantity > 2 && live_cell(input.alpha_depth, "102254a8") <= 0x4000 &&
                live_cell(input.v1020be24, "1020be24") <= 0x4000) {
                pcx.pixels.resize(pcx.pixels.size() + source_quantity); // 100387a0(mode*n+mode) sentinel
                rgb16_convert(pcx.pixels.data(), pcx.width * pcx.height, source_quantity);
                source_quantity = 2;
                result.pixel_format_ = SDL_PIXELFORMAT_RGB565;
            }
            source = pcx.pixels;
        } else { // 1009332e D3DXGetImageInfoFromFileInMemory: A stays the encoded source
            result.metadata_ = dds_metadata(source);
            source_quantity = static_cast<std::uint32_t>(source.size());
            flags = 0x80000000u;
            if (alpha_format(result.metadata_.format)) flags |= 0x100u;
        }
    }
    if (flags & 0x100u) word(result.identity_, 0) |= 0x100000u;
    if (word(result.identity_, 0) & 2u) flags |= 0x4000u;
    if (*input.texture_option) flags |= 0x40000u;
    result.descriptors_.reserve(1);
    result.allocations_.reserve(2);
    auto descriptor = std::make_unique<ActorSpriteDescriptor>();
    auto& target = *descriptor;
    result.descriptors_.push_back(std::move(descriptor));
    target.words = static_cast<std::uint32_t*>(memory_.allocate(100, 0));
    if (!target.words) throw std::bad_alloc();
    result.allocations_.push_back(target.words);
    target.words[0] = UINT32_MAX;
    target.name = result.name();
    target.words[0] = UINT32_MAX;
    target.words[3] = result.metadata_.width;
    target.words[4] = result.metadata_.height;
    target.words[5] = source_quantity;
    target.words[7] = 0;
    target.words[8] = flags;
    const std::uint32_t allocation_size = flags & 0x80000000u ? target.words[5] :
        target.words[5] * target.words[4] * target.words[3];
    target.pixels = memory_.allocate(allocation_size, 0);
    if (!target.pixels) throw std::bad_alloc();
    result.allocations_.push_back(target.pixels);
    if (flags & 0x80000000u) {
        copy_bytes(target.pixels, source.data(), target.words[5]);
    } else {
        const std::uint32_t row = target.words[5] * target.words[3];
        const auto rows = std::bit_cast<std::int32_t>(target.words[4]);
        if (rows > 0 && (std::uint64_t(row) * static_cast<std::uint32_t>(rows) > source.size() ||
                         std::uint64_t(row) * static_cast<std::uint32_t>(rows) > allocation_size))
            throw std::out_of_range("sprite row copy exceeds actual native backing");
        auto* destination = static_cast<std::uint8_t*>(target.pixels);
        auto* current = source.data();
        for (std::int32_t remaining = rows; remaining > 0; --remaining) {
            copy_bytes(destination, current, row);
            current += row;
            destination += row;
        }
    }
    if (!pixels && !input.retain_acquisition) {
        std::vector<std::uint8_t> released;
        result.acquisition_.bytes.swap(released);
    }
    result.published_ = &target;
    sprite_resource_bounds(std::span<std::uint32_t, 31>(reinterpret_cast<std::uint32_t*>(result.identity_), 31),
                           std::span<const std::uint32_t, 5>(target.words, 5));
    result.ready_ = true;
    if (pixels) {
        // Raw native pixels need an explicit format conversion, not encoded DDS decoding.
        if (pixels->width <= 0 || pixels->height <= 0 || pixels->width > INT_MAX / 4)
            throw std::invalid_argument("native sprite decoding requires positive SDL dimensions");
        if (SDL_BYTESPERPIXEL(static_cast<SDL_PixelFormat>(pixels->native_pixel_format)) != source_quantity)
            throw std::invalid_argument("native sprite pixel format does not match its source byte stride");
        result.pixel_format_ = pixels->native_pixel_format;
        receiver(result);
    }
    return result;
}
void ActorResources::release_acquisition(ActorModelResource& resource) {
    const auto found = std::find_if(models_.begin(), models_.end(), [&](const auto& item) { return item.get() == &resource; });
    if (found == models_.end()) throw std::invalid_argument("actor model belongs to another resource owner");
    if (!resource.ready_) throw std::logic_error("actor model acquisition is incomplete");
    std::vector<std::uint8_t> released;
    resource.source_.bytes.swap(released);
}
const std::byte* ActorResources::lock_model(ActorModelResource& resource, void* entity) {
    if (!resource.ready_) throw std::logic_error("actor model acquisition is incomplete");
    resource.allocations_.reserve(resource.allocations_.size() + 1);
    if (auto* created = lock_actor_canonical_model(memory_, resource.identity_, static_cast<std::byte*>(entity)))
        resource.allocations_.push_back(created);
    const auto* receiver = actor_word_pointer(actor_record_word(resource.geometry(), 0x58));
    if (!receiver) throw std::runtime_error("1005d9f0 left G+58 null; source factory faults reading it");
    return receiver;
}
void ActorResources::retire(ActorModelResource& resource) {
    if (resource.borrowers_) throw std::logic_error("actor model still has live bodies");
    const auto found = std::find_if(models_.begin(), models_.end(), [&](const auto& item) { return item.get() == &resource; });
    if (found == models_.end()) throw std::invalid_argument("actor model belongs to another resource owner");
    destroy(resource);
    models_.erase(found);
}
SDL_Surface* ActorResources::receiver(ActorSpriteResource& resource) {
    const auto found = std::find_if(sprites_.begin(), sprites_.end(), [&](const auto& item) { return item.get() == &resource; });
    if (found == sprites_.end()) throw std::invalid_argument("actor sprite belongs to another resource owner");
    const auto& image = resource.image();
    auto* descriptor = resource.published_;
    if (descriptor->receiver) return descriptor->receiver;
    if (image.width > INT_MAX || image.height > INT_MAX || image.width > INT_MAX / 4u)
        throw std::length_error("sprite RGBA surface exceeds native SDL dimensions");
    descriptor->receiver = SDL_CreateSurfaceFrom(static_cast<int>(image.width), static_cast<int>(image.height),
                                                SDL_PIXELFORMAT_RGBA32, const_cast<std::uint8_t*>(image.rgba.data()),
                                                static_cast<int>(image.width * 4u));
    if (!descriptor->receiver) throw std::runtime_error(SDL_GetError());
    return descriptor->receiver;
}
void ActorResources::retire(ActorSpriteResource& resource, std::uint32_t mode) {
    if (resource.borrowers_) throw std::logic_error("actor sprite still has live bodies");
    const auto found = std::find_if(sprites_.begin(), sprites_.end(), [&](const auto& item) { return item.get() == &resource; });
    if (found == sprites_.end()) throw std::invalid_argument("actor sprite belongs to another resource owner");
    auto* descriptor = resource.published_;
    if (!descriptor || (descriptor->words[8] & mode) || !descriptor->receiver) return;
    SDL_DestroySurface(descriptor->receiver);
    descriptor->receiver = nullptr;
    descriptor->words[8] &= 0xff9d6fffu;
    // Source retirement retires the receiver, not descriptor, encoded copy, name or R+78.
}
void ActorResources::destroy(ActorModelResource& resource) {
    // Arena records are retired in creation order; T+78 is left as a stale word.
    for (auto* allocation : resource.allocations_) memory_.release(allocation);
    resource.allocations_.clear();
    resource.ready_ = false;
}
void ActorResources::destroy(ActorSpriteResource& resource) {
    for (auto& descriptor : resource.descriptors_) {
        if (descriptor->receiver) {
            SDL_DestroySurface(descriptor->receiver);
            descriptor->receiver = nullptr;
        }
    }
    resource.published_ = nullptr;
    for (auto* allocation : resource.allocations_) memory_.release(allocation);
    resource.allocations_.clear();
    resource.ready_ = false;
}

} // namespace supercan
