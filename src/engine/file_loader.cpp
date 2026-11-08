#include "engine/file_loader.hpp"

#include "engine/engine_core.hpp"

#include <algorithm>
#include <stdexcept>
#include <span>

namespace supercan::engine {
namespace {
namespace fs = std::filesystem;
std::string basename(std::string_view name) {
    const auto slash = name.rfind('\\');
    return std::string(slash == std::string_view::npos ? name : name.substr(slash + 1));
}
std::string extension(std::string_view name) {
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || name.size() - dot > 4) return {};
    std::string ext(name.substr(dot + 1));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return c >= 'a' && c <= 'z' ? char(c - 32) : char(c); });
    return ext;
}
}

std::optional<LoadedFile> FileLoader::load(std::string_view name, std::uint32_t flags) {
    // 1002a790/1002a6a0. The memory-registry table is empty until a script
    // registers a buffer; WDL class 3 needs the caller's flags&8 override.
    std::string current(name);
    for (bool retry = true;;) {
        const std::string ext = extension(current);
        unsigned cls = ext == "PAK" ? 5 : ext == "WDL" ? 3 : 0;
        if (flags & 8) cls = 0;
        const std::string base = basename(current);
        const bool loose = !(flags & 4) && (cls == 0 || cls == 2 || cls == 5);
        const bool archives = (!(flags & 2) && (cls == 0 || cls == 1 || cls == 2 || cls == 5)) ||
                              ((flags & 2) && cls == 5);
        if (loose) {
            borrowed_ = 0;
            fs::path path;
            bool found = false;
            const fs::path direct(current);
            if (direct.is_absolute() && fs::is_regular_file(direct)) { path = direct; found = true; }
            if (!found) found = resolve_path(core_.work_dir, current, path);
            if (!found && base != current) found = resolve_path(core_.work_dir, base, path);
            for (const auto& prefix : paths_) {
                if (found) break;
                found = resolve_path(prefix, base, path);
            }
            if (found) {
                if (flags & 0x20) return LoadedFile{{}, path.string(), false};
                return LoadedFile{read_asset_file(path), path.string(), false};
            }
        }
        if (archives && resources_.resources.contains(base)) {
            if (flags & 0x20) return LoadedFile{{}, "", true};
            auto data = resources_.resources.get(base);
            return LoadedFile{std::move(data.bytes), "", true};
        }
        if (retry && !current.empty() && current[0] == '_') {
            current.erase(current.begin());
            retry = false;
            continue;
        }
        return std::nullopt;
    }
}

int FileLoader::add_path(std::string_view directory) {
    if (directory.empty() || paths_.size() >= 0x1f) return 0;
    std::string expanded(directory);
    const auto replace = [&](std::string_view marker, const fs::path& value) {
        if (const auto at = expanded.find(marker); at != std::string::npos)
            expanded.replace(at, marker.size(), value.string());
    };
    replace("%EXE_DIR%", core_.exe_dir);
    replace("%SAVE_DIR%", core_.script.save_dir);
    if (expanded.empty()) return 0;
    if (expanded.back() != '\\' && expanded.back() != '/') expanded += '\\';
    for (const auto& path : paths_) if (ascii_stricmp(path, expanded) == 0) return 1;
    core_.log_printf("\nPATH %s", expanded.c_str());
    paths_.push_back(std::move(expanded));
    return 1;
}

void FileLoader::clear_paths() { paths_.clear(); }
} // namespace supercan::engine
