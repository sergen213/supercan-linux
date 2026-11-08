#pragma once

#include "assets/resource.hpp"
#include "engine/engine_image.hpp"
#include "engine/script_text.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Source-ordered startup slices of acknex.dll that are ported so far:
// the 1001af00 option parser and resource registration (engine_open's embedded
// WRS3 1003ddb9, then 1001baa0's compiled-mode "<app>.WDL" RESOURCE statements).
// engine_open/engine_frame themselves are not wired yet.
namespace supercan::engine {

// Cells written by 1001af00 (option parser) and its 1006a630 call.
struct CommandLineCells {
    std::int32_t nexus_mb{};          // 1022af9c (0x28 default)
    std::uint32_t sound{}, video{}, joystick{}; // 1022afb4/afb8/afbc (1 default)
    std::uint32_t emulation{};        // 1022afc4 -EMU
    std::int32_t error_limit{4};      // 101e13bc -E (10024c70 sets 4)
    std::uint32_t network{};          // 1022afe8 -SV|1, -CL|2
    std::int32_t port{};              // 1022afa0 -PORT
    std::string player_name;          // 1022baf4 -PL (cap 0x20)
    std::uint32_t simulation{};       // 1022afa8 -SIM
    std::string session_name;         // 1022b134 -SN (cap 0x40)
    std::string server_ip;            // 1022bb14 -IP (cap 0x100)
    std::uint32_t no_check{};         // 1022afb0 -NC
    std::uint32_t diagnostics{};      // 1022afac -DIAG
    std::uint32_t no_video_window{};  // 1022afe0 -NV
    std::uint32_t input_devices{0xf}; // 101e4270 (.data initial 0x0f) -NJ/-NM
    std::uint32_t render_flags{};     // 105bc958 (1006a630 sets 0x1001) -W3D
    std::uint32_t stereo{};           // 1022afc0 -S3D
    std::int32_t monitor{};           // 1022b05c -MON
    std::uint32_t windowed{};         // 1022afc8 -WND
    std::uint32_t black{};            // 1022afcc -BLACK
    std::uint32_t no_window{};        // 1022afd0 -NWND
    std::string app_file;             // 1022b8f4 first non-option token (cap 0x100), uppercased
};

// 1001af00 over the 1022ab94 command string (bounded to 0x3ff chars). Defines
// (-d) go through 100247d0 type 3 into cells.defines, after 10024c70 cleared them.
// Diagnostic-only side effects (timeGetTime seed 10210e00) are not modelled.
void parse_command_line(std::string_view command, CommandLineCells& out, ScriptCells& cells);

struct RegisteredArchive {
    std::string name;     // register_wrs_archive record name (first 0x1f chars)
    std::size_t entries;  // 1022838c after registration
};

struct StartupResources {
    Resources resources;
    std::vector<RegisteredArchive> archives; // registration order
};

// Win32-style case-insensitive resolution of a '\'- or '/'-separated relative
// name under base (findfirst/fopen equivalent). True only for a regular file.
bool resolve_path(const std::filesystem::path& base, std::string_view relative, std::filesystem::path& out);

// register_wrs_archive 1002a4a0 for a file name relative to directory: 0 for an
// empty or already registered name, -1 when fopen fails, else 1022838c.
std::int64_t register_archive(StartupResources& out, const std::string& name, const std::filesystem::path& directory);
// engine_open 1003dd85..1003ddb9: the in-memory WRS3 named by acknex 101e428c.
std::int64_t register_embedded_archive(StartupResources& out, const EngineImage& image);
// load_script_text(wdl_name, 1) 10024750 for the compiled branch of 1001baa0:
// -1 when the file is missing/empty, else the 10025880 status. RESOURCE
// statements register through register_archive relative to directory.
int load_wdl_resources(StartupResources& out, const std::filesystem::path& directory, std::string_view wdl_name,
                       ScriptCells& cells, const ScriptServices& diagnostics);
} // namespace supercan::engine
