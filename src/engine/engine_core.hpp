#pragma once

#include "engine/script_text.hpp"
#include "engine/startup.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>

// Cross-cutting acknex.dll startup cells shared by every engine slice. Values
// are engine-owned state named by their original addresses; nothing here is a
// default invented for convenience: initial values are the zeroed engine_open
// memsets (1020bbc0/1022ab80) or .data initializers read from acknex.dll.
namespace supercan::engine {

class Platform;

// Win32 window message as dispatched to the ported window procedure 1003d170.
struct WindowMessage {
    std::uint32_t message{};
    std::uint32_t wparam{};
    std::int32_t lparam{};
};

struct EngineCore {
    // ---- engine_open / frame state ----
    std::uint32_t closed{1};            // 101f4db0 (.data initial 1: not open)
    std::uint32_t phase{};              // 1022bd5c
    std::uint32_t window_flags{};       // 1022af94
    std::uint32_t app_flags{};          // 1022af98
    std::uint32_t exit_code{};          // 1022b0ec
    std::uint32_t secondary{};          // 1022aff0 (engine_open 2nd argument)
    std::uint32_t window_style{};       // 1022ab8c (0x90000000)
    std::uint32_t start_window_shown{}; // 1022bd48
    std::uint32_t end_window_state{};   // 1022bd50
    std::uint32_t progress_count{};     // 1022bd4c
    std::uint32_t com_count{};          // 1022bd64
    std::uint32_t loaded_acknex_wdf{};  // 1022afdc
    std::uint32_t frame_index{};        // 10210f1c
    std::uint32_t first_frame_log{};    // 10210f14
    std::uint32_t exit_requests{};      // 102252b0
    std::uint32_t input_override{};     // 10228a64 (1002c7f0)

    // ---- command line and script interpreter (10024c70/1001af00) ----
    std::string command;                // 1022ab94 (cap 0x400)
    CommandLineCells options;
    ScriptCells script;                 // 10223140 defines, 10210fa0 errors, 1022afec flags
    std::uint32_t error_once{1};        // 101e13b8 (.data 1)
    std::int32_t error_line{-1};        // 10223100 (10024c70 sets -1)
    std::int32_t last_error_line{};     // 10210fac
    std::uint32_t error_window{1};      // 101e13c0
    std::uint32_t error_stage{};        // 1021e7c8 (10016170 sets 2, 10015390/10029100 set 3; 1001cae0 prints value-1)
    std::uint32_t startup_print{1};     // 101e1e54 byte (10024c70 sets 1)
    std::uint32_t startup_print_word{1}; // 101e1e50

    // ---- paths (engine_open 1003dc6b.., 1001baa0 1001bef0..) ----
    std::filesystem::path exe_path;     // 1022b2f4
    std::filesystem::path exe_dir;      // 1022b3f4 (with trailing separator in source)
    std::string exe_name;               // 1022b0f4 (cap 0x40)
    std::filesystem::path module_path;  // 1022b1f4 (acknex.dll)
    std::filesystem::path work_dir;     // 1022b5f4
    std::string app_file;               // 1022b8f4 (cap 0x100)
    std::string archive_name;           // 1022b9f4 (cap 0x100)
    std::string script_file;            // 10210fb0 -> name of the file being parsed

    // ---- edition / publish key (10019790/10019740, 1002ac50) ----
    std::uint32_t publish_key{};        // 101e4360
    std::int32_t edition{};             // 10210d80
    std::uint32_t team{};               // 10210e08
    std::uint32_t edition_flag{};       // 10210f24
    std::array<std::uint32_t, 4> edition_row{}; // 101e1300/04/08/0c (101e130c runtime caps)
    std::string edition_name;           // *101e1310
    std::string publish_message;        // 10210d88
    std::array<char, 20> author{};      // 1022bd14..1022bd27
    std::uint32_t checksum{}, checksum_stored{}; // 1022aff4 / 1022aff8
    std::string title;                  // 10210f28

    // ---- diagnostics ----
    std::FILE* log{};                   // 10210e0c (-diag only)
    std::string status_text;            // 1022a660
    // Native observer of status prints (startup window text sink); optional.
    std::function<void(const std::string&)> status_observer;

    std::uint32_t runtime_caps() const noexcept { return edition_row[3]; } // 101e130c

    // 10019520: printf to the -diag log (no log open -> nothing).
    void log_printf(const char* format, ...) __attribute__((format(printf, 2, 3)));
    // 1003d090 -> 1003d030: status text (0x1516 to the start window) then 10019520.
    void status(const char* format, ...) __attribute__((format(printf, 2, 3)));
    // 1001cae0(category, a2, a3, a4, a5): 0 when suppressed; increments 10210fa0.
    bool script_error(const char* category, const char* a2 = nullptr, const char* a3 = nullptr,
                      const char* a4 = nullptr, const char* a5 = nullptr);
};

// Script-interpreter services bound to the core's error/status reporters.
ScriptServices core_script_services(EngineCore& core);
} // namespace supercan::engine
