#include "engine/engine_image.hpp"

#include "assets/resource.hpp"

#include <openssl/evp.h>

#include <array>
#include <cstring>
#include <stdexcept>

namespace supercan::engine {
namespace {
[[noreturn]] void fail(const std::string& message) { throw std::runtime_error(message); }

struct Section { std::uint32_t va, raw_size, file_offset; };
constexpr std::array<Section, 2> data_sections{{{0x1018b000u, 0x53000u, 0x18b000u}, {0x101de000u, 0x23000u, 0x1de000u}}};
} // namespace

std::string sha256_hex(std::span<const std::uint8_t> bytes) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned length = 0;
    if (EVP_Digest(bytes.data(), bytes.size(), digest.data(), &length, EVP_sha256(), nullptr) != 1)
        fail("SHA-256 failed");
    static constexpr char hex[] = "0123456789abcdef";
    std::string text;
    for (unsigned i = 0; i < length; ++i) { text.push_back(hex[digest[i] >> 4]); text.push_back(hex[digest[i] & 15]); }
    return text;
}

std::size_t find_compiled_header(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 0xb1) return std::numeric_limits<std::size_t>::max();
    for (std::size_t i = 0; i + 0xb1 < bytes.size(); ++i) {
        if (bytes[i] == 0xaa && bytes[i + 1] == 0x55 && bytes[i + 2] == 0x01 && bytes[i + 3] == 0x4a &&
            bytes[i + 4] == 0x43 && bytes[i + 5] == 0x02 && bytes[i + 6] == 0x00 &&
            (bytes[i + 7] == 0x00 || bytes[i + 7] == 0x07))
            return i;
    }
    return std::numeric_limits<std::size_t>::max();
}

EngineImage::EngineImage(const std::filesystem::path& acknex_dll) : file_(read_asset_file(acknex_dll)) {
    if (sha256_hex(file_) != acknex_sha256)
        fail("engine module is not the verified original acknex.dll: " + acknex_dll.string());
}

std::size_t EngineImage::file_offset(std::uint32_t va, std::size_t size) const {
    for (const auto& section : data_sections)
        if (va >= section.va && va - section.va <= section.raw_size && size <= section.raw_size - (va - section.va))
            return section.file_offset + (va - section.va);
    fail("acknex read outside initialized .rdata/.data: " + std::to_string(va));
}

std::span<const std::uint8_t> EngineImage::bytes(std::uint32_t va, std::size_t size) const {
    return std::span(file_).subspan(file_offset(va, size), size);
}

std::uint32_t EngineImage::u32(std::uint32_t va) const {
    const auto b = bytes(va, 4);
    return std::uint32_t(b[0]) | std::uint32_t(b[1]) << 8 | std::uint32_t(b[2]) << 16 | std::uint32_t(b[3]) << 24;
}
std::uint16_t EngineImage::u16(std::uint32_t va) const {
    const auto b = bytes(va, 2);
    return static_cast<std::uint16_t>(b[0] | b[1] << 8);
}
std::uint8_t EngineImage::u8(std::uint32_t va) const { return bytes(va, 1)[0]; }

std::string EngineImage::string(std::uint32_t va) const {
    const auto offset = file_offset(va, 1);
    std::size_t end = offset;
    while (true) {
        file_offset(static_cast<std::uint32_t>(va + (end - offset)), 1);
        if (file_[end] == 0) break;
        ++end;
    }
    return std::string(reinterpret_cast<const char*>(file_.data() + offset), end - offset);
}

ExeImage::ExeImage(const std::filesystem::path& supercan_exe) : file(read_asset_file(supercan_exe)) {
    if (sha256_hex(file) != supercan_exe_sha256)
        fail("starter is not the verified original supercan.exe: " + supercan_exe.string());
}
} // namespace supercan::engine
