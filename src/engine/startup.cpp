#include "engine/startup.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <limits>
#include <stdexcept>

namespace supercan::engine {
namespace {
namespace fs = std::filesystem;
[[noreturn]] void fail(const std::string& message) { throw std::runtime_error(message); }

unsigned char upper(unsigned char c) { return c >= 'a' && c <= 'z' ? static_cast<unsigned char>(c - 32) : c; }

// MSVC strncpy_s(dst, capacity, src, count): copies min(strlen, count); the CRT
// invalid-parameter handler fires when that does not fit.
std::string strncpy_s(std::size_t capacity, std::string_view source, std::size_t count) {
    const auto n = std::min(source.size(), count);
    if (n >= capacity) fail("strncpy_s destination overflow (CRT invalid parameter)");
    return std::string(source.substr(0, n));
}

// VS2005 atol on a 32-bit long: whitespace, sign, decimal digits, clamped.
std::int32_t atol32(const char* text) {
    while (*text == ' ' || (*text >= '\t' && *text <= '\r')) ++text;
    const bool negative = *text == '-';
    if (*text == '-' || *text == '+') ++text;
    std::int64_t value = 0;
    for (; *text >= '0' && *text <= '9'; ++text) {
        value = value * 10 + (*text - '0');
        if (value > std::int64_t{std::numeric_limits<std::int32_t>::max()} + 1) break;
    }
    if (negative) return value > std::int64_t{std::numeric_limits<std::int32_t>::max()} + 1
        ? std::numeric_limits<std::int32_t>::min() : static_cast<std::int32_t>(-value);
    return value > std::numeric_limits<std::int32_t>::max() ? std::numeric_limits<std::int32_t>::max()
                                                            : static_cast<std::int32_t>(value);
}

bool prefix(std::string_view token, std::string_view head) {
    return token.size() >= head.size() && ascii_stricmp(token.substr(0, head.size()), head) == 0;
}

// _strtok(.., " ") over a mutable buffer.
class Tokens {
public:
    explicit Tokens(std::string text) : text_(std::move(text)) {}
    const char* next() {
        while (pos_ < text_.size() && text_[pos_] == ' ') ++pos_;
        if (pos_ >= text_.size()) return nullptr;
        const std::size_t start = pos_;
        while (pos_ < text_.size() && text_[pos_] != ' ') ++pos_;
        if (pos_ < text_.size()) text_[pos_++] = 0;
        return text_.c_str() + start;
    }
private:
    std::string text_;
    std::size_t pos_{};
};

template <class Opener>
std::int64_t register_named(StartupResources& out, const std::string& name, Opener&& opener) {
    // register_wrs_archive 1002a4a0: empty name or a _stricmp-equal record -> 0.
    if (name.empty()) return 0;
    for (const auto& archive : out.archives) if (ascii_stricmp(archive.name, name) == 0) return 0;
    const auto entries = opener();
    if (entries < 0) return -1;
    out.archives.push_back({name.substr(0, 0x1f), static_cast<std::size_t>(entries)});
    return entries;
}
} // namespace

bool resolve_path(const fs::path& base, std::string_view relative, fs::path& out) {
    fs::path current = base;
    std::size_t start = 0;
    while (start <= relative.size()) {
        const auto end = relative.find_first_of("\\/", start);
        const auto part = relative.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        start = end == std::string_view::npos ? relative.size() + 1 : end + 1;
        if (part.empty() || part == ".") continue;
        if (part == "..") fail("parent traversal in engine file path: " + std::string(relative));
        std::error_code error;
        if (fs::exists(current / part, error)) { current /= part; continue; }
        fs::path found;
        for (const auto& entry : fs::directory_iterator(current, error))
            if (ascii_stricmp(entry.path().filename().string(), part) == 0) { found = entry.path(); break; }
        if (found.empty()) return false;
        current = found;
    }
    out = current;
    return fs::is_regular_file(current);
}

void parse_command_line(std::string_view command, CommandLineCells& out, ScriptCells& cells) {
    out = {};
    out.nexus_mb = 0x28;
    out.sound = out.video = out.joystick = 1;
    out.render_flags = 0x1001;     // 1006a630
    cells.defines.clear();          // 10024c70
    cells.error_count = 0;
    cells.print_enabled = 1;
    Tokens tokens(std::string(command.substr(0, std::min<std::size_t>(command.size(), 0x3ff))));
    for (const char* token = tokens.next(); token; token = tokens.next()) {
        const std::string_view t(token);
        const auto argument = [&](std::size_t skip) -> const char* {
            return token[skip] ? token + skip : tokens.next();
        };
        if (t[0] == '-' || t[0] == '/' || !out.app_file.empty()) {
            if (ascii_stricmp(t, "-EMU") == 0) out.emulation = 1;
            else if (prefix(t, "-E")) { const char* a = argument(2); if (!a) break; out.error_limit = atol32(a); }
            else if (prefix(t, "-DIR")) { const char* a = argument(4); if (!a) break;
                if (std::strlen(a) >= 0x100) fail("1001af00 -DIR copy overruns 1022b6f4");
                cells.save_dir = a; }
            else if (ascii_stricmp(t, "-SV") == 0) out.network |= 1;
            else if (ascii_stricmp(t, "-CL") == 0) out.network |= 2;
            else if (prefix(t, "-PORT")) { const char* a = argument(5); if (!a) break; out.port = atol32(a); }
            else if (prefix(t, "-PL")) { const char* a = argument(3); if (!a) break; out.player_name = strncpy_s(0x20, a, 0x1f); }
            else if (ascii_stricmp(t, "-SIM") == 0) out.simulation = 1;
            else if (prefix(t, "-SN")) { const char* a = argument(3); if (!a) break; out.session_name = strncpy_s(0x40, a, 0x1f); }
            else if (prefix(t, "-IP")) { const char* a = argument(3); if (!a) break; out.server_ip = strncpy_s(0x100, a, 0xff); }
            else if (ascii_stricmp(t, "-NC") == 0) out.no_check = 1;
            else if (ascii_stricmp(t, "-DIAG") == 0) out.diagnostics = 1;
            else if (prefix(t, "-NX")) { const char* a = argument(3); if (!a) break; out.nexus_mb = atol32(a); }
            else if (ascii_stricmp(t, "-NS") == 0) out.sound = 0;
            else if (ascii_stricmp(t, "-NV") == 0) { out.no_video_window = 1; out.video = 0; }
            else if (ascii_stricmp(t, "-NJ") == 0) { out.input_devices &= 0xfffffff1u; out.joystick = 0; }
            else if (ascii_stricmp(t, "-NM") == 0) out.input_devices &= 0xfffffffeu;
            else if (ascii_stricmp(t, "-W3D") == 0) out.render_flags &= 0xffffefffu;
            else if (ascii_stricmp(t, "-S3D") == 0) out.stereo = 1;
            else if (prefix(t, "-MON")) { const char* a = argument(4); if (!a) break;
                out.monitor = std::max(static_cast<std::int32_t>(static_cast<std::uint32_t>(atol32(a)) - 1u), 0); }
            else if (ascii_stricmp(t, "-WND") == 0) out.windowed = 1;
            else if (ascii_stricmp(t, "-BLACK") == 0) out.black = 1;
            else if (ascii_stricmp(t, "-NWND") == 0) out.no_window = 1;
            else if (ascii_stricmp(t, "-d") == 0) {
                const char* a = tokens.next();
                if (!a) break;
                std::string name(a), value; // 102208e8 copy, split at '=' or else ','
                auto split = name.find('=');
                if (split == std::string::npos) split = name.find(',');
                if (split == std::string::npos) value = name;
                else { value = name.substr(split + 1); name.resize(split); }
                cells.defines.define(name, value, 3);
            }
        } else {
            std::string file;
            if (t[0] == '"') {
                file = strncpy_s(0x100, t.substr(1), 0x80);
                for (char last = t.back(); last != '"';) {
                    const char* more = tokens.next();
                    if (!more) break;
                    file += ' ';
                    file += more;
                    if (file.size() >= 0x100) fail("1001af00 quoted file name overruns 1022b8f4");
                    last = std::string_view(more).back();
                }
                if (!file.empty() && file.back() == '"') file.pop_back();
            } else file = strncpy_s(0x100, t, 0x7b);
            for (char& c : file) c = static_cast<char>(upper(static_cast<unsigned char>(c)));
            out.app_file = file;
        }
    }
    if (out.network == 1) {
        out.input_devices &= 0xfffffff0u;
        out.sound = out.video = 0;
        out.no_video_window = 1;
    }
}

std::int64_t register_archive(StartupResources& out, const std::string& name, const fs::path& directory) {
    return register_named(out, name, [&]() -> std::int64_t {
        fs::path file;
        if (!resolve_path(directory, name, file)) return -1; // fopen failure
        return static_cast<std::int64_t>(out.resources.add_file(file));
    });
}

std::int64_t register_embedded_archive(StartupResources& out, const EngineImage& image) {
    // engine_open 1003dd85..1003ddb9: *101e428c starts "WRS" -> in-memory archive.
    const std::uint32_t embedded = image.u32(0x101e428c);
    if (embedded == 0) return 0; // pointer null: engine_open skips registration
    const auto& file = image.file();
    const std::size_t start = image.file_offset(embedded, 4);
    std::size_t end = start + 4;
    // 10029ef0 WRS3 directory walk: stops at a record whose first raw name byte is 0.
    while (file.at(end) != 0) {
        image.file_offset(static_cast<std::uint32_t>(embedded + (end - start)), 40);
        const std::size_t packed = std::size_t(file[end + 32]) << 24 | std::size_t(file[end + 33]) << 16 |
                                   std::size_t(file[end + 34]) << 8 | file[end + 35];
        end += 40 + packed;
    }
    const std::string name(reinterpret_cast<const char*>(file.data() + start),
                           strnlen(reinterpret_cast<const char*>(file.data() + start), end - start));
    if (name.empty()) return 0;
    if (name.size() < 3 || ascii_stricmp(name.substr(0, 3), "WRS") != 0)
        throw std::runtime_error("1003ddb9: 101e428c names a file archive (unported embedded-name path)");
    return register_named(out, name, [&] {
        return static_cast<std::int64_t>(out.resources.add_memory(
            "acknex.dll:101e428c", std::vector<std::uint8_t>(file.begin() + static_cast<std::ptrdiff_t>(start),
                                                             file.begin() + static_cast<std::ptrdiff_t>(end))));
    });
}

int load_wdl_resources(StartupResources& out, const fs::path& directory, std::string_view wdl_name,
                       ScriptCells& cells, const ScriptServices& diagnostics) {
    // load_script_text(name,1) -> 1002a790 flags 9: registry/loose file/PATH, then WRS.
    fs::path wdl_path;
    if (!resolve_path(directory, wdl_name, wdl_path)) {
        if (out.resources.contains(wdl_name))
            throw std::runtime_error("1002a790: WDL found only inside a WRS archive (unported archive script path)");
        return -1;
    }
    const auto bytes = read_asset_file(wdl_path);
    if (bytes.empty() || bytes[0] == 0) return -1;
    ScriptServices services = diagnostics;
    services.register_archive = [&](const std::string& name) { register_archive(out, name, directory); };
    return interpret_wdl(std::string(bytes.begin(), bytes.end()), 0, cells, services);
}
} // namespace supercan::engine
