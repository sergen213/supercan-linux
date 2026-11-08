#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace supercan {
struct ArchiveMember {
    std::string name;
    std::size_t decoded_size{}, packed_size{}, offset{};
};
std::vector<ArchiveMember> inspect_archive(std::span<const std::uint8_t> bytes);
std::vector<std::uint8_t> decode_member(std::span<const std::uint8_t> packed, std::size_t decoded_size);
std::vector<std::uint8_t> read_asset_file(const std::filesystem::path& path);

struct ResourceData {
    std::string origin;
    std::vector<std::uint8_t> bytes;
};
class Resources {
public:
    Resources(const std::filesystem::path& root, std::span<const std::string_view> ordered_archive_stems);
    // Empty table for source-ordered registration (register_wrs_archive 1002a4a0).
    Resources();
    // Register one more archive after the existing ones; returns the total
    // member-record count (1022838c). First registered member name wins.
    std::size_t add_file(const std::filesystem::path& path);
    std::size_t add_memory(std::string origin, std::vector<std::uint8_t> bytes);
    std::size_t entry_count() const;
    bool contains(std::string_view full_name) const;
    ~Resources();
    Resources(const Resources&) = delete;
    Resources& operator=(const Resources&) = delete;
    ResourceData get(std::string_view full_name) const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace supercan
