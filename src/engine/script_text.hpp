#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// acknex.dll WDL text interpreter: define list (100247d0/10024ae0/10024980/
// 10024b30), statement tokenizer (10024e80/10024460/10024250), token cursor
// (10024d60/10025340/10025370/10025420), conditional stack (10025660) and the
// statement loop 10025880. Paths the source reaches but this port does not
// implement throw std::runtime_error naming their address.
namespace supercan::engine {

// One 10223140 list node: +4 name, +8 value, +0c type, +10 flag byte.
struct Define {
    std::string name, value;
    std::uint32_t type{};
    std::uint8_t flag{};
};

// 10223140 singly linked list, newest node first (stored front = newest).
class DefineTable {
public:
    // 100247d0: 0 on define/redefine/locked, -1 for empty name or value.
    int define(std::string_view name, std::string_view value, std::uint32_t type);
    // 10024ae0: the node whose name _stricmp-matches, or null.
    const Define* find(std::string_view name) const;
    // 10024b30: unlink every matching node.
    void undefine(std::string_view name);
    // 10024c70 zeroes the list head (nodes are abandoned, not freed).
    void clear() { nodes_.clear(); }
    const std::vector<Define>& nodes() const { return nodes_; }
private:
    std::vector<Define> nodes_; // index 0 = head
};

// Engine-owned cells the WDL interpreter reads and writes.
struct ScriptCells {
    DefineTable defines;                 // 10223140
    std::uint32_t error_count{};         // 10210fa0
    std::uint32_t parse_flags{};         // 1022afec
    std::uint32_t abort_parse{};         // 1022312c
    std::uint8_t print_enabled{1};       // 101e1e54 (10024c70 sets 1)
    std::string save_dir;                // 1022b6f4 (also -DIR), capacity 0x100
    std::string plugin_dir;              // 1022b7f4, capacity 0x100
    std::uint32_t plugin_dir_set{};      // 1022b0f0
};

// Engine services a WDL statement invokes. Each is required.
struct ScriptServices {
    std::function<void(const char* message, const char* detail, const char* extra)> error; // 1001cae0
    std::function<void(const std::string&)> status;          // 1003d090 "%s" (DAT_1018da1c)
    std::function<void(const std::string&)> add_path;        // 1002a3c0
    std::function<void(const std::string&)> register_archive; // register_wrs_archive 1002a4a0
};

// 10025880(text, mode). Returns the source's local status (0, or -2 when a
// handler ended the script).
int interpret_wdl(std::string text, std::uint32_t mode, ScriptCells& cells, const ScriptServices& services);

// _stricmp of the installed "C" locale (10153d55): ASCII folding.
int ascii_stricmp(std::string_view left, std::string_view right);
} // namespace supercan::engine
