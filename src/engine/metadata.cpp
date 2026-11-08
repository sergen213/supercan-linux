#include "engine/metadata.hpp"

#include "audio/decode.hpp"
#include "assets/effect.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <unordered_map>

namespace supercan::engine {
namespace {
struct Checker {
    std::string name, type, source, init;
    std::uint32_t slot{}, priority{};
};
struct Constant { std::uint32_t position{}; std::string type, init; };
using Constants = std::unordered_map<std::string, Constant>;

std::string xml_text(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '&') { out.push_back(text[i]); continue; }
        const auto end = text.find(';', i + 1);
        if (end == std::string_view::npos) throw std::runtime_error("1010e130: unterminated XML entity");
        const auto entity = text.substr(i + 1, end - i - 1);
        if (entity == "lt") out.push_back('<');
        else if (entity == "gt") out.push_back('>');
        else if (entity == "amp") out.push_back('&');
        else if (entity == "quot") out.push_back('"');
        else if (entity == "apos") out.push_back('\'');
        else throw std::runtime_error("1010e130: unsupported XML entity");
        i = end;
    }
    return out;
}
std::string field(std::string_view record, std::string_view tag) {
    const std::string open = "<" + std::string(tag) + ">", close = "</" + std::string(tag) + ">";
    const auto begin = record.find(open);
    if (begin == std::string_view::npos) return {};
    const auto content = begin + open.size(), end = record.find(close, content);
    if (end == std::string_view::npos) throw std::runtime_error("1010e130: unclosed metadata field " + std::string(tag));
    return xml_text(record.substr(content, end - content));
}
std::vector<std::string> elements(std::string_view xml, std::string_view tag) {
    std::vector<std::string> out;
    const std::string open = "<" + std::string(tag) + ">", close = "</" + std::string(tag) + ">";
    std::size_t at = 0;
    while ((at = xml.find(open, at)) != std::string_view::npos) {
        const auto content = at + open.size(), end = xml.find(close, content);
        if (end == std::string_view::npos) throw std::runtime_error("1010e130: unclosed metadata element " + std::string(tag));
        out.emplace_back(xml.substr(content, end - content));
        at = end + close.size();
    }
    return out;
}
std::string trim(std::string_view value) {
    std::size_t first = 0, last = value.size();
    while (first < last && std::isspace(static_cast<unsigned char>(value[first]))) ++first;
    while (last > first && std::isspace(static_cast<unsigned char>(value[last - 1]))) --last;
    return std::string(value.substr(first, last - first));
}
std::string unquote(std::string_view value) {
    auto text = trim(value);
    if (text.size() >= 2 && text.front() == '"' && text.back() == '"') text = text.substr(1, text.size() - 2);
    return text;
}
std::int32_t integer(std::string_view value) {
    const auto text = trim(value);
    char* end = nullptr;
    const long result = std::strtol(text.c_str(), &end, 0);
    if (end == text.c_str()) throw std::runtime_error("100ff2b0: invalid integer initializer: " + text);
    return static_cast<std::int32_t>(result);
}
std::uint32_t word(const std::vector<std::uint8_t>& bytes, std::size_t at) {
    if (at + 4 > bytes.size()) throw std::runtime_error("100ff2b0: metadata read outside compiled image");
    return std::uint32_t(bytes[at]) | std::uint32_t(bytes[at + 1]) << 8 |
           std::uint32_t(bytes[at + 2]) << 16 | std::uint32_t(bytes[at + 3]) << 24;
}
std::vector<std::string> statements(std::string_view source) {
    std::vector<std::string> out;
    bool quoted = false;
    int parens = 0;
    std::size_t begin = 0;
    for (std::size_t i = 0; i <= source.size(); ++i) {
        const char c = i == source.size() ? ';' : source[i];
        if (c == '"') quoted = !quoted;
        if (!quoted) { if (c == '(') ++parens; else if (c == ')') --parens; }
        if ((c == ';' || (c == '\n' && parens <= 0)) && !quoted) {
            auto text = trim(source.substr(begin, i - begin));
            if (c == '\n' && !text.empty() && text.back() == '=') continue;
            std::string cleaned;
            cleaned.reserve(text.size());
            bool text_quoted = false;
            for (const char ch : text) {
                if (ch == '"') text_quoted = !text_quoted;
                if (!text_quoted && (ch == '{' || ch == '}')) continue;
                cleaned.push_back(ch);
            }
            text = trim(cleaned);
            if (!text.empty()) out.push_back(std::move(text));
            begin = i + 1;
        }
    }
    return out;
}
std::vector<std::string> arguments(std::string_view source, char delimiter = ',') {
    std::vector<std::string> out;
    bool quoted = false;
    int parens = 0;
    std::size_t begin = 0;
    for (std::size_t i = 0; i <= source.size(); ++i) {
        const char c = i == source.size() ? delimiter : source[i];
        if (c == '"') quoted = !quoted;
        if (!quoted) { if (c == '(') ++parens; else if (c == ')') --parens; }
        if (c == delimiter && !quoted && parens <= 0) {
            out.push_back(trim(source.substr(begin, i - begin)));
            begin = i + 1;
        }
    }
    return out;
}
std::pair<std::string, std::string> assignment(std::string_view statement, char separator) {
    const auto at = statement.find(separator);
    if (at == std::string_view::npos) return {trim(statement), {}};
    return {trim(statement.substr(0, at)), trim(statement.substr(at + 1))};
}
std::string call_arguments(std::string_view statement) {
    const auto open = statement.find('('), close = statement.rfind(')');
    if (open == std::string_view::npos || close == std::string_view::npos || close < open)
        throw std::runtime_error("100ff2b0: malformed initializer call: " + std::string(statement));
    return std::string(statement.substr(open + 1, close - open - 1));
}

struct Context {
    EngineCore& core;
    EngineState& state;
    ScriptRegistry& registry;
    FileLoader& loader;
    Constants constants;
    std::unordered_map<std::string, EngineObject*>& by_name = state.metadata_by_name;
    std::unordered_map<std::uint32_t, EngineObject*>& templates = state.metadata_templates;
};

StringObject* make_string(Context& c, std::string_view name, std::string_view text) {
    auto* object = c.state.objects.create<StringObject>(c.core, c.state.symbols, name, 2, 0x2000000, c.state.string_list);
    if (!object) throw std::runtime_error("1002afd0: metadata string rejected: " + std::string(name));
    object->owned.assign(text.begin(), text.end());
    object->owned.push_back(0);
    object->capacity = static_cast<std::int32_t>(object->owned.size());
    object->line_count = 1 + static_cast<std::int32_t>(std::count(text.begin(), text.end(), '\n'));
    object->cursor = -1;
    return object;
}
Bmap* make_bmap(Context& c, std::string_view name, std::string_view file) {
    auto* object = c.state.objects.create<Bmap>(c.core, c.state.symbols, name, 0xc, 0x0c000000, c.state.bmaps->sprite_list);
    if (!object) throw std::runtime_error("1001a470: BMAP allocation rejected: " + std::string(name));
    if (!file.empty() && bmap_load(c.core, *object, file, 0, 0, 0, 0, c.loader) != 0)
        throw std::runtime_error("10019ed0: BMAP parse/load failed: " + std::string(file));
    return object;
}
Font* make_font(Context& c, std::string_view name, std::string_view file) {
    auto* font = c.state.objects.create<Font>(c.core, c.state.symbols, name, 0xb, 0x0b000000, c.state.bmaps->font_list);
    if (!font) throw std::runtime_error("1001a2c0: FONT allocation rejected: " + std::string(name));
    if (bmap_load(c.core, font->bmap, file, 0, 0, 0, 0, c.loader) != 0)
        throw std::runtime_error("1001a2e0: FONT parse/load failed: " + std::string(file));
    const auto w = font->bmap.width, h = font->bmap.height;
    if (w % 11 == 0) { font->columns = font->glyphs = 11; font->cell_width = w / 11; font->cell_height = h; }
    else {
        font->columns = 32; font->cell_width = w / 32;
        if (w > 4 * h) { font->glyphs = 128; font->cell_height = h / 4; }
        else { font->glyphs = 256; font->cell_height = h / 8; }
    }
    if (!font->cell_width || !font->cell_height || w % font->cell_width || h % font->cell_height)
        throw std::runtime_error("1001a2e0: font size range over/underrun: " + std::string(name));
    return font;
}
void material_defaults(Material& material) {
    for (int offset : {0x0c, 0x10, 0x14, 0x18, 0x1c, 0x20, 0x3c, 0x40, 0x44}) material.i32(static_cast<std::size_t>(offset)) = 0x3fc00;
    material.i32(0x48) = 0x19000;
    material.i32(0x4c) = 0x800;
    material.i32(0x50) = 0x190df;
    material.i32(0x5c) = 0x78000;
}
std::uint32_t function_offset(Context& c, std::string_view name) {
    if (name.empty() || ascii_stricmp(name, "NULL") == 0) return 0;
    const auto* function = c.registry.find(name);
    if (!function) throw std::runtime_error("100ff2b0: initializer function not found: " + std::string(name));
    return function->code_offset;
}
Bmap* bitmap_named(Context& c, std::string_view name) {
    const auto found = c.by_name.find(std::string(name));
    if (found == c.by_name.end()) throw std::runtime_error("100ff2b0: BMAP reference not found: " + std::string(name));
    auto* bitmap = dynamic_cast<Bmap*>(found->second);
    if (!bitmap) throw std::runtime_error("100ff2b0: non-BMAP reference: " + std::string(name));
    return bitmap;
}
Font* font_named(Context& c, std::string_view name) {
    const auto found = c.by_name.find(std::string(name));
    if (found == c.by_name.end()) throw std::runtime_error("100ff2b0: FONT reference not found: " + std::string(name));
    auto* font = dynamic_cast<Font*>(found->second);
    if (!font) throw std::runtime_error("100ff2b0: non-FONT reference: " + std::string(name));
    return font;
}
void fixed_or_integer(std::array<std::uint8_t, 0x64>& data, std::size_t offset, std::string_view value, bool fixed) {
    const std::int32_t result = fixed ? static_cast<std::int32_t>(std::strtof(trim(value).c_str(), nullptr) * 1024.0f) : integer(value);
    std::memcpy(data.data() + offset, &result, 4);
}
void parse_panel(Context& c, PanelObject& panel, std::string_view source) {
    static const std::unordered_map<std::string, std::size_t> fields{
        {"layer", 0x10}, {"pos_x", 0x14}, {"pos_y", 0x18}, {"flags", 0x1c}, {"alpha", 0x20},
        {"scale_x", 0x28}, {"scale_y", 0x2c}, {"red", 0x30}, {"green", 0x34}, {"blue", 0x38},
        {"size_x", 0x3c}, {"size_y", 0x40}, {"angle", 0x44}, {"center_x", 0x48}, {"center_y", 0x4c},
        {"offset_y", 0x24}, {"offset_x", 0x54}, {"skill_x", 0x5c}, {"skill_y", 0x60}};
    for (const auto& statement : statements(source)) {
        if (statement == "{" || statement == "}") continue;
        if (statement.starts_with("button")) {
            const auto equals = statement.find('=');
            const auto args = arguments(equals == std::string::npos ? call_arguments(statement) : statement.substr(equals + 1));
            if (args.size() != 7 && args.size() != 8) throw std::runtime_error("1002b6d0: PANEL button argument count");
            PanelObject::Button button;
            button.x = integer(args[0]); button.y = integer(args[1]);
            for (std::size_t i = 0; i < 3; ++i) button.maps[i] = bitmap_named(c, trim(args[i + 2]));
            button.action = function_offset(c, trim(args[5]));
            button.event = function_offset(c, trim(args[6]));
            if (args.size() == 8) button.mouseover = function_offset(c, trim(args[7]));
            panel.buttons.push_back(std::move(button));
            continue;
        }
        if (statement.starts_with("digits")) {
            const auto equals = statement.find('=');
            const auto args = arguments(equals == std::string::npos ? call_arguments(statement) : statement.substr(equals + 1));
            if (args.size() != 6) throw std::runtime_error("1002b6d0: PANEL digits argument count");
            PanelObject::Digits digits;
            digits.x = integer(args[0]); digits.y = integer(args[1]);
            digits.format = unquote(args[2]);
            digits.font = font_named(c, trim(args[3]));
            digits.factor = std::strtof(args[4].c_str(), nullptr);
            digits.target = trim(args[5]);
            panel.digits.push_back(std::move(digits));
            continue;
        }
        if (statement.starts_with("window")) {
            const auto args = arguments(call_arguments(statement));
            if (args.size() != 7) throw std::runtime_error("1002b6d0: PANEL window argument count");
            PanelObject::Window window;
            window.x = integer(args[0]); window.y = integer(args[1]);
            window.width = integer(args[2]); window.height = integer(args[3]);
            window.bmap = bitmap_named(c, trim(args[4]));
            window.target_x = trim(args[5]); window.target_y = trim(args[6]);
            panel.windows.push_back(std::move(window));
            continue;
        }
        const auto [name, value] = assignment(statement, '=');
        if (name == "bmap") { panel.bmap = bitmap_named(c, trim(value)); continue; }
        if (name == "flags") continue; // exact compiled flag word copied from the object template
        const auto found = fields.find(name);
        if (found == fields.end()) throw std::runtime_error("1002b6d0: unsupported PANEL field: " + name);
        fixed_or_integer(panel.data, found->second, value,
                         !(name == "layer" || name == "type" || name == "length" || name == "strings"));
    }
}
void parse_text(Context& c, TextObject& text, std::string_view source) {
    for (const auto& statement : statements(source)) {
        if (statement == "{" || statement == "}") continue;
        if (statement.starts_with("string") && statement.find('(') != std::string::npos) {
            for (const auto& arg : arguments(call_arguments(statement))) {
                auto* value = make_string(c, "", unquote(arg));
                text.strings.push_back(value);
                if (!text.pstring) text.pstring = value;
            }
            continue;
        }
        const auto [name, value] = assignment(statement, '=');
        if (name == "strings") {
            const std::int32_t count = integer(value);
            std::memcpy(text.data.data() + 0x4c, &count, 4);
            continue;
        }
        throw std::runtime_error("1001b8e0: unsupported TEXT initializer: " + name);
    }
}
void parse_material(Context& c, Material& material, std::string_view source) {
    for (const auto& statement : statements(source)) {
        if (statement == "{" || statement == "}") continue;
        const auto [name, value] = assignment(statement, '=');
        if (name == "effect") {
            const auto effect = unquote(value);
            if (effect.empty()) { material.effect_name.clear(); continue; }
            if (effect.find("technique") != std::string::npos) {
                material.inline_effect_source = effect;
                continue;
            }
            material.effect_name = effect;
            const auto bytes = c.loader.load(effect, 1);
            if (!bytes) throw std::runtime_error("10024ff0: effect not found: " + effect);
            material.effect_program = std::make_shared<supercan::Effect>(load_effect(bytes->bytes));
            continue;
        }
        if (name == "event") { material.event_name = trim(value); static_cast<void>(function_offset(c, material.event_name)); continue; }
        if (name.starts_with("skin")) {
            const auto index = static_cast<std::size_t>(std::strtoul(name.c_str() + 4, nullptr, 10));
            if (index == 0 || index > material.skins.size()) throw std::runtime_error("10024ff0: material skin index");
            material.skins[index - 1] = bitmap_named(c, trim(value));
            continue;
        }
        if (name == "flags" && trim(value) == "ENABLE_RENDER") {
            const std::uint32_t bits = 0x80000;
            std::memcpy(material.data.data() + 0xf0, &bits, 4);
            continue;
        }
        throw std::runtime_error("10024ff0: unsupported MATERIAL initializer: " + name);
    }
}
void parse_view_init(Context& c, ViewObject& view, std::string_view init) {
    static const std::unordered_map<std::string, std::size_t> fields{{"layer", 0x10}, {"flags", 0x1c}, {"size_x", 0x20}, {"size_y", 0x24}};
    for (const auto& part : statements(init)) {
        for (const auto& piece : arguments(part, '|')) {
            const auto [name, value] = assignment(piece, ':');
            if (name.empty()) continue;
            if (name == "material" || name == "bmap") {
                const auto ref = trim(value);
                const auto constant_name = ref.starts_with("ADDROF:") ? trim(ref.substr(7)) : ref;
                const auto found = c.constants.find(constant_name);
                if (found == c.constants.end()) throw std::runtime_error("10033550: unknown view template: " + constant_name);
                const auto position = found->second.position;
                if (c.templates.find(position) == c.templates.end()) {
                    if (name == "bmap") {
                        auto* bitmap = make_bmap(c, "", unquote(found->second.init));
                        c.templates[position] = bitmap;
                    } else throw std::runtime_error("10033550: material template was not allocated: " + constant_name);
                }
                if (name == "material") view.material = dynamic_cast<Material*>(c.templates.at(position));
                else view.bmap = dynamic_cast<Bmap*>(c.templates.at(position));
                continue;
            }
            const auto found = fields.find(name);
            if (found == fields.end()) throw std::runtime_error("10033550: unsupported VIEW initializer: " + name);
            const std::int32_t number = (name == "size_x" || name == "size_y")
                ? static_cast<std::int32_t>(std::strtof(value.c_str(), nullptr) * 1024.0f) : integer(value);
            std::memcpy(view.data.data() + found->second, &number, 4);
        }
    }
}
void allocate(Context& c, const Checker& item) {
    EngineObject* object = nullptr;
    if (item.type == "BMAP") object = make_bmap(c, item.name, unquote(item.source));
    else if (item.type == "FONT") object = make_font(c, item.name, unquote(item.source));
    else if (item.type == "STRING") object = make_string(c, item.name, unquote(item.source));
    else if (item.type == "SOUND") {
        const auto file = unquote(item.source);
        auto* sound = c.state.objects.create<SoundObject>(c.core, c.state.symbols, item.name, 0xe, 0x0e000000, c.state.sound_list);
        if (!sound) throw std::runtime_error("10030bf0: SOUND allocation rejected: " + item.name);
        const auto bytes = c.loader.load(file, 1);
        if (!bytes) throw std::runtime_error("10030c10: SOUND parse/load failed: " + file);
        sound->clip = std::make_shared<supercan::AudioClip>(decode_audio(bytes->bytes));
        const std::uint32_t frames = static_cast<std::uint32_t>(sound->clip->frame_count());
        const std::uint32_t codec = sound->clip->codec == AudioCodec::pcm_wave ? 2u : 5u;
        std::memcpy(sound->data.data() + 0x0c, &frames, 4);
        std::memcpy(sound->data.data() + 0x14, &codec, 4);
        object = sound;
    } else if (item.type == "MATERIAL") {
        auto* material = c.state.objects.create<Material>(c.core, c.state.symbols, item.name, 0xd, 0x0d000000, c.state.material_list);
        if (!material) throw std::runtime_error("100247a0: MATERIAL allocation rejected: " + item.name);
        material_defaults(*material);
        object = material;
    } else if (item.type == "PANEL") object = c.state.objects.create<PanelObject>(c.core, c.state.symbols, item.name, 0x10, 0x10000000, c.state.panel_list);
    else if (item.type == "TEXT") object = c.state.objects.create<TextObject>(c.core, c.state.symbols, item.name, 0xf, 0x0f000000, c.state.text_list);
    else if (item.type == "VIEW") {
        auto* view = c.state.objects.create<ViewObject>(c.core, c.state.symbols, item.name, 0x16, 0x16000000, c.state.view_list);
        if (!view) throw std::runtime_error("100334f0: VIEW allocation rejected: " + item.name);
        object = view;
    } else if (item.type == "VECTOR") object = c.state.objects.create<VectorObject>(c.core, c.state.symbols, item.name, 3, 0x13000000, c.state.loc_list);
    else throw std::runtime_error("100ff2b0: unknown CheckerItem type: " + item.type);
    if (!object) throw std::runtime_error("100ff2b0: allocation rejected: " + item.name);
    c.by_name[item.name] = object;
    c.state.metadata_objects.push_back({item.slot, item.type, object});
}
} // namespace

void initialize_compiled_metadata(EngineCore& core, EngineState& state, ScriptImage& image,
                                  ScriptRegistry& registry, FileLoader& loader) {
    const std::size_t metadata = word(image.bytes, 61), size = word(image.bytes, 65);
    if (metadata > image.bytes.size() || size > image.bytes.size() - metadata)
        throw std::runtime_error("100ff2b0: metadata XML outside compiled image");
    const std::string xml(reinterpret_cast<const char*>(image.bytes.data() + metadata), size);
    Context context{core, state, registry, loader, {}};
    for (const auto& record : elements(xml, "VarInfo_Item")) {
        const auto name = field(record, "Name");
        context.constants[name] = {static_cast<std::uint32_t>(std::strtoul(field(record, "Pos").c_str(), nullptr, 16)),
                                   field(record, "Type"), field(record, "Init")};
        state.compiled_variables.push_back({name, field(record, "Type"),
            static_cast<std::uint32_t>(std::strtoul(field(record, "Pos").c_str(), nullptr, 16))});
    }
    std::vector<Checker> items;
    for (const auto& record : elements(xml, "CheckerItem")) {
        Checker item{field(record, "strName"), field(record, "strType"), field(record, "strSourceCode"),
                     field(record, "strInitString"),
                     static_cast<std::uint32_t>(std::strtoul(field(record, "dwDataPos").c_str(), nullptr, 16)),
                     static_cast<std::uint32_t>(std::strtoul(field(record, "iPriority").c_str(), nullptr, 16))};
        items.push_back(std::move(item));
    }
    if (items.size() != 820) throw std::runtime_error("100ff2b0: incomplete DataChecker metadata");
    state.metadata_objects.clear();
    state.metadata_objects.reserve(items.size());
    for (std::uint32_t priority = 0; priority < 3; ++priority) {
        for (const auto& item : items) {
            if (item.priority != priority) continue;
            allocate(context, item);
            const auto slot = word(image.bytes, word(image.bytes, 5) + item.slot);
            if (slot > image.bytes.size() - word(image.bytes, 5)) throw std::runtime_error("100ff2b0: template outside image");
            state.metadata_templates.emplace(slot, state.metadata_objects.back().object);
            if (item.type == "MATERIAL") parse_material(context, static_cast<Material&>(*state.metadata_objects.back().object), item.source);
            else if (item.type == "PANEL") {
                auto& panel = static_cast<PanelObject&>(*state.metadata_objects.back().object);
                const auto base = word(image.bytes, 5) + slot;
                for (std::size_t offset = 0; offset < panel.data.size(); offset += 4) {
                    const auto value = word(image.bytes, base + offset);
                    std::memcpy(panel.data.data() + offset, &value, 4);
                }
                parse_panel(context, panel, item.source);
            }
            else if (item.type == "TEXT") parse_text(context, static_cast<TextObject&>(*state.metadata_objects.back().object), item.source);
            else if (item.type == "VIEW") {
                auto& view = static_cast<ViewObject&>(*state.metadata_objects.back().object);
                const auto base = word(image.bytes, 5) + slot;
                const auto copy = [&](std::size_t offset) { view.u32(offset) = word(image.bytes, base + offset); };
                copy(0x10); copy(0x1c); copy(0x20); copy(0x24); copy(0x88); copy(0x94);
                parse_view_init(context, view, item.init);
                if (!view.i32(0x4c)) view.i32(0x4c) = 0x400;
                if (!view.i32(0x58)) view.i32(0x58) = 0xc8df;
                if (!view.i32(0x48)) view.i32(0x48) = 0xf0df;
                if (!view.i32(0x74)) view.i32(0x74) = 0x190df;
                if (!view.i32(0x78)) view.i32(0x78) = 0xfa0df;
                if (!view.i32(0x8c)) view.i32(0x8c) = 0x28df;
                if (!view.i32(0x90)) view.i32(0x90) = 0x30d40df;
                if (!view.i32(0x7c)) view.i32(0x7c) = 0x400;
                view.i32(0x70) = 1;
            } else if (item.type == "VECTOR") {
                auto& vector = static_cast<VectorObject&>(*state.metadata_objects.back().object);
                for (const auto& piece : arguments(item.init, '|')) {
                    const auto [name, value] = assignment(piece, ':');
                    if (name == "x") vector.value[0] = integer(value);
                    else if (name == "y") vector.value[1] = integer(value);
                    else if (name == "z") vector.value[2] = integer(value);
                    else if (!name.empty()) throw std::runtime_error("100ff2b0: unsupported VECTOR initializer: " + name);
                }
            }
        }
    }
}
} // namespace supercan::engine
