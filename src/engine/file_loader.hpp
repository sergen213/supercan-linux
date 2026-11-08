#pragma once

#include "engine/startup.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// load_resource_or_file 1002a790 with its PATH table (102283a0: 1002a3c0 add,
// 1002a290 %EXE_DIR%/%SAVE_DIR% expansion, 10029c40 clear) and the WRS archives
// registered in StartupResources. Name matching is ASCII case-insensitive; only
// '\' separates the basename; a leading '_' retries without it.
namespace supercan::engine {

struct EngineCore;

struct LoadedFile {
    std::vector<std::uint8_t> bytes;  // decoded/read bytes (source appends NUL/0xff; not included)
    std::string path;                 // 10228288 resolved loose path, "" for WRS hits
    bool from_archive{};
};

class FileLoader {
public:
    FileLoader(EngineCore& core, StartupResources& resources) : core_(core), resources_(resources) {}
    // flags: 1 report open failures, 2 archive-only for PAK, 4 WRS only, 8 force
    // class 0, 0x10 (+[[1020becc]]&0x4000) WRS first, 0x20 existence probe.
    // Returns nullopt where the source returns 0.
    std::optional<LoadedFile> load(std::string_view name, std::uint32_t flags);
    // 1002a3c0: 1 added/present, 0 table full or empty name.
    int add_path(std::string_view directory);
    void clear_paths();                                       // 10029c40
    const std::vector<std::string>& paths() const noexcept { return paths_; }
    // 10228278: 1 when the last hit was a borrowed memory-registry record.
    std::uint32_t borrowed() const noexcept { return borrowed_; }
private:
    EngineCore& core_;
    StartupResources& resources_;
    std::vector<std::string> paths_;  // 102283a0 (max 0x1f entries, each ends in '\')
    std::uint32_t borrowed_{};
};
} // namespace supercan::engine
