#include "engine/script_image.hpp"

#include "assets/resource.hpp"
#include "engine/metadata.hpp"

#include <cstdio>

namespace supercan::engine {
namespace {
std::uint32_t word(const std::vector<std::uint8_t>& image, std::size_t offset) {
    if (offset > image.size() || image.size() - offset < 4)
        throw std::runtime_error("compiled image field outside the decoded image");
    return std::uint32_t(image[offset]) | std::uint32_t(image[offset + 1]) << 8 |
           std::uint32_t(image[offset + 2]) << 16 | std::uint32_t(image[offset + 3]) << 24;
}
std::string text(const std::vector<std::uint8_t>& image, std::size_t offset) {
    std::string result;
    for (std::size_t i = offset;; ++i) {
        if (i >= image.size()) throw std::runtime_error("compiled image name outside the decoded image");
        if (image[i] == 0) return result;
        result.push_back(static_cast<char>(image[i]));
    }
}
std::string hex8(std::uint32_t value) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%08x", value);
    return buffer;
}
std::unordered_map<std::string, std::uint32_t> registered_targets(const EngineImage& engine) {
    std::unordered_map<std::string, std::uint32_t> result;
    for (std::uint32_t at = 0x101dee98; engine.u32(at); at += 16) {
        const auto name = engine.string(engine.u32(at));
        if (!name.empty() && name[0] > 'Z') result[name] = engine.u32(at + 4);
    }
    const std::pair<const char*, std::uint32_t> special[] = {
        {"abs@1", 0x10004940}, {"sin@1", 0x100042f0}, {"cos@1", 0x10004340}, {"tan@1", 0x10004390},
        {"asin@1", 0x10004530}, {"acos@1", 0x100045a0}, {"atan@1", 0x10004610}, {"atan2@1", 0x10004650},
        {"txt_str@1", 0x1000b860}, {"beep", 0x10007690}, {"max", 0x10004a10}, {"min", 0x10004a20},
        {"inkey", 0x1000fa00}, {"wait", 0x1000fa00}, {"inchar", 0x1000fbd0}};
    for (const auto& [name, target] : special) result[name] = target;
    for (std::uint32_t i = 0; i < 38; ++i) {
        const auto name = engine.string(engine.u32(0x101fe5c8 + i * 8));
        if (!result.contains(name)) result[name] = engine.u32(0x101fe5cc + i * 8);
    }
    return result;
}
void enumerate_imports(ScriptImage& image, const EngineImage& engine) {
    const auto targets = registered_targets(engine);
    const auto table = word(image.bytes, 21), data = word(image.bytes, 5);
    for (std::size_t at = table;; at += 8) {
        const auto name = word(image.bytes, at);
        if (!name) break;
        const auto packed = text(image.bytes, table + name);
        const auto slot = word(image.bytes, at + 4);
        const auto separator = packed.find(';');
        ScriptImport import{packed.substr(0, separator), packed, data + slot, 0};
        if (const auto found = targets.find(import.name); found != targets.end()) import.engine_target = found->second;
        image.imports.push_back(std::move(import));
    }
}

} // namespace

void ScriptRegistry::enumerate(const std::vector<std::uint8_t>& image) {
    functions_.clear();
    native_.clear();
    const std::uint32_t slots = word(image, 5), code = word(image, 13), records = word(image, 29);
    for (std::size_t record = records;; record += 8) {
        const std::uint32_t name_offset = word(image, record);
        if (name_offset == 0) break;
        const std::uint32_t slot = word(image, record + 4);
        ScriptFunction function;
        function.name = text(image, static_cast<std::size_t>(records) + name_offset);
        function.slot_offset = slots + slot;
        function.code_offset = code + word(image, function.slot_offset);
        functions_.push_back(std::move(function));
    }
    if (functions_.empty()) throw std::runtime_error("100fe2e0: compiled image has no function records");
}

const ScriptFunction* ScriptRegistry::find(std::string_view name) const {
    for (const auto& function : functions_) if (function.name == name) return &function;
    return nullptr;
}

std::vector<std::size_t> ScriptRegistry::startups() const {
    std::vector<std::size_t> result;
    for (std::size_t i = 0; i < functions_.size(); ++i)
        if (functions_[i].name.find("_startup") != std::string::npos) result.push_back(i);
    return result;
}

void ScriptRegistry::bind_native(std::uint32_t code_offset, std::function<std::int32_t()> entry) {
    native_[code_offset] = std::move(entry);
}

std::int32_t ScriptRegistry::invoke(std::size_t index) const {
    const auto& function = at(index);
    const auto native = native_.find(function.code_offset);
    if (native != native_.end()) return native->second();
    throw std::runtime_error(hex8(function.code_offset) + " " + function.name + ": compiled script function not ported");
}

int load_compiled_application(EngineCore& core, const ExeImage& exe, ScriptImage& out) {
    if (out.present) return 1;
    const auto& file = exe.file;
    const auto header = find_compiled_header(file);
    if (header == std::numeric_limits<std::size_t>::max()) return 0;
    core.log_printf("\nLinking %s", core.exe_path.string().c_str());
    for (int i = 0; i < 19; ++i)
        if ((file[header + 0x8c + static_cast<std::size_t>(i)] ^ 0xa5) !=
            static_cast<std::uint8_t>(core.author[static_cast<std::size_t>(i)]))
            return 0;
    out.declared_size = word(file, header + 0xa0);
    if (static_cast<std::int32_t>(out.declared_size) < 0x28) return 0;
    out.bytes = decode_member(std::span(file).subspan(header + 0xa4), out.declared_size);
    out.present = true;
    return 1;
}

void load_link_application(EngineCore& core, EngineState& state, ScriptImage& image, ScriptRegistry& registry,
                          FileLoader& loader, const EngineImage& engine_image) {
    // 100fe130 native callback cells.
    state.cells[0x105c05fc] = 0x1000fe30;
    state.cells[0x105d3568] = 0x10011770;
    state.cells[0x105c0600] = 0x10010a70;
    state.cells[0x105d349c] = 0x1000feb0;
    if (!image.present)
        throw std::runtime_error("100117a0: no compiled image and native script-text compilation is not ported");
    if (core.app_flags & 8u)
        throw std::runtime_error("100fe920: compiled WinMain image entry lookup is not ported");
    registry.enumerate(image.bytes);
    enumerate_imports(image, engine_image);
    initialize_compiled_metadata(core, state, image, registry, loader);
    // 10010ac0 (reached once metadata objects exist): main offset and _event cells.
    if (const auto* main = registry.find("main")) image.main_offset = main->code_offset;
    else image.main_offset = 0;
    for (std::size_t i = 0; i < registry.size(); ++i) {
        const auto& function = registry.at(i);
        const auto marker = function.name.find("_event");
        if (marker == std::string::npos) continue;
        const std::string prefix = function.name.substr(0, marker);
        const auto cell = event_cell_for_name(state, engine_image, prefix);
        if (cell) state.events[cell] = i + 1;
    }
}

int start_main(EngineCore& core, ScriptImage& image, ScriptRegistry& registry) {
    if (core.script.parse_flags & 8u) return 1;
    if (!image.present) return (core.app_flags >> 1) & 1;
    if (core.app_flags & 8u)
        throw std::runtime_error("100fe920: compiled WinMain image entry lookup is not ported");
    if (image.main_offset != 0) {
        for (std::size_t i = 0; i < registry.size(); ++i)
            if (registry.at(i).code_offset == image.main_offset) {
                registry.invoke(i); // 005bb0bd main until its first wait
                break;
            }
        for (const auto index : registry.startups()) registry.invoke(index);
    }
    return 0;
}

std::uint32_t event_cell_for_name(EngineState& state, const EngineImage& image, std::string_view name) {
    (void)state;
    static constexpr std::array<std::pair<std::string_view, std::uint32_t>, 32> named{{
        {"frame", 0x10200a48}, {"exit", 0x10200a58}, {"mouse_left", 0x10200a50},
        {"mouse_middle", 0x10200a7c}, {"mouse_right", 0x10200c54}, {"anykey", 0x10200a8c},
        {"click", 0x10200f68}, {"mouse_stop", 0x10200cb0}, {"close", 0x10200c5c},
        {"load", 0x10200b40}, {"level", 0x10200a84}, {"server", 0x10200d34},
        {"client", 0x10200af0}, {"d3d_lost", 0x10200af8}, {"d3d_reset", 0x10200b38},
        {"string", 0x10200b30}, {"join", 0x10200af4}, {"leave", 0x10200afc},
        {"sendpacket", 0x1020c5e0}, {"receivepacket", 0x1020c5e4}, {"scanmessage", 0x1020c5e8},
        {"maximize", 0x10200d08}, {"minimize", 0x10200b3c}, {"resize", 0x10200cb4},
        {"level_load", 0x10200a54}, {"ent_remove", 0x10200b08}, {"render_sky", 0x10200a80},
        {"render_world", 0x10200d0c}, {"render_entities", 0x10200a88}, {"render_solid", 0x10200f6c},
        {"on_frame", 0x10200a48}, {"on_exit", 0x10200a58}}};
    for (const auto& [key, cell] : named) if (ascii_stricmp(name, key) == 0) return cell;
    std::string_view suffix = name;
    if (suffix.size() >= 3 && ascii_stricmp(suffix.substr(0, 3), "on_") == 0) suffix.remove_prefix(3);
    else return 0;
    // on_joy1..12 and on_joy2_1..12
    const auto joy = [&](std::string_view prefix, std::uint32_t base) -> std::uint32_t {
        if (suffix.size() <= prefix.size() || ascii_stricmp(suffix.substr(0, prefix.size()), prefix) != 0) return 0;
        const auto digits = suffix.substr(prefix.size());
        if (digits.empty() || digits.find_first_not_of("0123456789") != std::string_view::npos) return 0;
        const int index = std::atoi(std::string(digits).c_str());
        return index >= 1 && index <= 12 ? base + 4u * static_cast<std::uint32_t>(index - 1) : 0;
    };
    if (const auto cell = joy("joy2_", 0x10200f38)) return cell;
    if (const auto cell = joy("joy", 0x10200a94)) return cell;
    // on_<key> through the 101de050 (name, scancode) table.
    for (std::uint32_t row = 0x101de050u; image.u32(row) != 0; row += 8) {
        if (ascii_stricmp(image.string(image.u32(row)), suffix) == 0)
            return 0x10200d38u + 4u * image.u32(row + 4);
    }
    return 0;
}
} // namespace supercan::engine
