#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Guarded read-only views of the original Windows binaries the native host
// replaces. Only static data is read (never executed); each file must match the
// verified SHA-256 or construction throws.
namespace supercan::engine {

inline constexpr std::string_view acknex_sha256 =
    "83b39f0e1136b5d4664036f1b5360ece041a51b5c1ab417e4ec82cd8b3bc71d3";
inline constexpr std::string_view supercan_exe_sha256 =
    "aa91bd3b6d5ef81d82e4748c14e18a260e6090998b1ad3698dbd7a34ebb0c3b4";

std::string sha256_hex(std::span<const std::uint8_t> bytes);
// 1002ee90: first AA 55 01 4A 43 02 00 {00|07} header in a file image, or npos.
std::size_t find_compiled_header(std::span<const std::uint8_t> bytes);

// acknex.dll preferred-base image. Sections (raw file layout): .text 10001000,
// .rdata 1018b000 (raw 0x53000), .data 101de000 (raw 0x23000; beyond is zero bss).
class EngineImage {
public:
    explicit EngineImage(const std::filesystem::path& acknex_dll);
    const std::vector<std::uint8_t>& file() const noexcept { return file_; }
    // Raw initialized bytes at a preferred VA; throws outside .rdata/.data raw data.
    std::span<const std::uint8_t> bytes(std::uint32_t va, std::size_t size) const;
    std::uint32_t u32(std::uint32_t va) const;
    std::uint16_t u16(std::uint32_t va) const;
    std::uint8_t u8(std::uint32_t va) const;
    // NUL-terminated string at a preferred VA (bounded by the section).
    std::string string(std::uint32_t va) const;
    std::size_t file_offset(std::uint32_t va, std::size_t size) const;
private:
    std::vector<std::uint8_t> file_;
};

// supercan.exe as a data file (load_compiled_application 10010890 reads it).
struct ExeImage {
    explicit ExeImage(const std::filesystem::path& supercan_exe);
    std::vector<std::uint8_t> file;
};
} // namespace supercan::engine
