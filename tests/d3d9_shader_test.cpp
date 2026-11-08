#include "assets/d3d9_shader.hpp"

#include <array>
#include <cstdint>
#include <iostream>
#include <initializer_list>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
using Bytes = std::vector<std::uint8_t>;
using namespace supercan;
constexpr std::uint32_t end = 0xffff, ctab = 0x42415443, pres = 0x53455250;
constexpr std::uint32_t clit = 0x54494c43, fxlc = 0x434c5846, prsi = 0x49535250;
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void u16(Bytes& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value)); out.push_back(static_cast<std::uint8_t>(value >> 8));
}
void u32(Bytes& out, std::uint32_t value) {
    u16(out, static_cast<std::uint16_t>(value)); u16(out, static_cast<std::uint16_t>(value >> 16));
}
void patch32(Bytes& out, std::size_t at, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) out.at(at + i) = static_cast<std::uint8_t>(value >> (8 * i));
}
void patch16(Bytes& out, std::size_t at, std::uint16_t value) {
    out.at(at) = static_cast<std::uint8_t>(value); out.at(at + 1) = static_cast<std::uint8_t>(value >> 8);
}
Bytes words(std::initializer_list<std::uint32_t> values) {
    Bytes out; for (const auto value : values) u32(out, value); return out;
}
std::uint32_t reg(unsigned type, unsigned index, unsigned fields) {
    return 0x80000000u | ((type & 7u) << 28) | ((type & 24u) << 8) | index | fields;
}
std::uint32_t dst(unsigned type = 0, unsigned index = 0) { return reg(type, index, 0xf0000); }
std::uint32_t src(unsigned type = 2, unsigned index = 0) { return reg(type, index, 0xe40000); }
void instruction(Bytes& out, unsigned major, unsigned opcode, std::initializer_list<std::uint32_t> args,
                 std::uint32_t flags = 0) {
    u32(out, opcode | flags | (major >= 2 ? static_cast<std::uint32_t>(args.size()) << 24 : 0));
    for (const auto value : args) u32(out, value);
}
std::size_t comment(Bytes& out, std::uint32_t fourcc, const Bytes& data = {}) {
    require(data.size() % 4 == 0, "authored comment alignment");
    const auto start = out.size(); u32(out, 0xfffe | (static_cast<std::uint32_t>(data.size() / 4 + 1) << 16));
    u32(out, fourcc); out.insert(out.end(), data.begin(), data.end()); return start + 8;
}
Bytes shader_comment(std::uint32_t fourcc, const Bytes& payload, std::uint32_t version = 0xfffe0200) {
    auto out = words({version}); comment(out, fourcc, payload); u32(out, end); return out;
}
void rejects(const Bytes& bytes, const char* message) {
    bool rejected = false;
    try { static_cast<void>(load_d3d9_shader(bytes)); } catch (const std::runtime_error&) { rejected = true; }
    require(rejected, message);
}
void borrowed(const D3d9Shader& shader, const D3d9Words& view, const char* message) {
    require(view.offset <= shader.source.size() && view.bytes.size() <= shader.source.size() - view.offset, message);
    if (!view.bytes.empty()) require(view.bytes.data() == shader.source.data() + view.offset, message);
}
void borrowed(const D3d9Shader& shader, const D3d9String& view, const char* message) {
    require(view.present && view.offset < shader.source.size(), message);
    require(reinterpret_cast<const std::uint8_t*>(view.text.data()) == shader.source.data() + view.offset, message);
}
void exact_words(const D3d9Shader& shader, const D3d9Words& raw, std::size_t offset,
                 std::initializer_list<std::uint32_t> expected) {
    require(raw.offset == offset && raw.size() == expected.size(), "exact word span extent");
    borrowed(shader, raw, "exact word span borrowed");
    std::size_t i = 0;
    for (const auto value : expected) require(raw[i++] == value, "exact authored raw word");
}

void versions_and_grammar() {
    constexpr std::array<std::uint32_t, 7> versions{0xfffe0101, 0xfffe0200, 0xfffe0300,
                                                 0xffff0101, 0xffff0200, 0xffff0201, 0xffff0300};
    for (const auto version : versions) {
        const unsigned major = (version >> 8) & 255;
        auto bytes = words({version});
        instruction(bytes, major, 1, {dst(), src(1, 3)});
        comment(bytes, 0x12345678, words({end, 0x03000001}));
        const auto end_offset = bytes.size(); u32(bytes, end); u32(bytes, 0xdeadbeef);
        const auto shader = load_d3d9_shader(bytes);
        require(shader.source.data() == bytes.data() && shader.source.size() == bytes.size(), "root input borrowed");
        require(shader.streams.size() == 1 && shader.streams[0].version_token == version, "seven exact version tokens");
        const auto& stream = shader.streams[0];
        require(stream.stage == ((version >> 16) == 0xfffe ? D3d9Stage::vertex : D3d9Stage::pixel), "shader stage");
        require(stream.major == major && stream.minor == (version & 255), "shader version fields");
        require(stream.offset == 0 && stream.ended && stream.end_offset == end_offset + 4, "root END offset");
        require(stream.trailing_words.offset == end_offset + 4 && stream.trailing_words.size() == 1 &&
                stream.trailing_words[0] == 0xdeadbeef, "post-END words retained, not instructions");
        borrowed(shader, stream.raw, "stream span borrowed"); borrowed(shader, stream.trailing_words, "tail span borrowed");
        require(shader.instructions.size() == 1 && shader.comments.size() == 1, "unknown comment never scanned");
        const auto& mov = shader.instructions[0];
        require(mov.offset == 4 && mov.end_offset == 16 && mov.stream == 0 && mov.name == "mov", "instruction extent/name");
        require(mov.raw.size() == 3 && mov.raw[1] == dst() && mov.raw[2] == src(1, 3), "raw instruction words");
        require(mov.operands[0].offset == 8 && mov.operands[1].offset == 12, "operand root-relative byte offsets");
        require(mov.operands[0].role == D3d9OperandRole::destination && mov.operands[1].role == D3d9OperandRole::source,
                "ordinary operand order");
        borrowed(shader, mov.raw, "instruction borrowed");
        const auto& unknown = shader.comments[0];
        require(unknown.offset == 16 && unknown.raw.offset == 20 && unknown.raw.size() == 3 &&
                unknown.raw[0] == 0x12345678 && unknown.raw[1] == end, "unknown comment exact raw and offsets");
        require(unknown.kind == D3d9CommentKind::unknown && !shader.unknown_records.empty(), "unknown comment qualified");
        require(shader.records.size() == 3, "ordered root record count");
        require(shader.records[0].kind == D3d9RecordKind::instruction && shader.records[0].offset == 4 &&
                shader.records[1].kind == D3d9RecordKind::comment && shader.records[1].offset == 16 &&
                shader.records[2].kind == D3d9RecordKind::end && shader.records[2].offset == end_offset,
                "instruction/comment/END traversal order");
    }

    // The observed 23-opcode union; this checks token grammar, not shader execution or profile legality.
    struct Grammar { unsigned opcode, count; std::string_view name; };
    constexpr std::array<Grammar, 23> grammar{{{35,2,"abs"}, {2,3,"add"}, {88,4,"cmp"}, {31,2,"dcl"},
        {81,5,"def"}, {90,4,"dp2add"}, {8,3,"dp3"}, {9,3,"dp4"}, {43,0,"endif"}, {19,2,"frc"},
        {40,1,"if"}, {18,4,"lrp"}, {4,4,"mad"}, {11,3,"max"}, {10,3,"min"}, {1,2,"mov"},
        {5,3,"mul"}, {36,2,"nrm"}, {32,3,"pow"}, {6,2,"rcp"}, {7,2,"rsq"}, {37,4,"sincos"}, {66,3,"tex"}}};
    auto bytes = words({0xffff0200});
    std::array<std::size_t, grammar.size()> offsets{};
    for (std::size_t i = 0; i < grammar.size(); ++i) {
        const auto& g = grammar[i]; offsets[i] = bytes.size(); u32(bytes, g.opcode | (g.count << 24));
        for (unsigned j = 0; j < g.count; ++j) {
            const auto token = g.opcode == 31 ? (j == 0 ? 0x90050005u : dst(10)) :
                g.opcode == 81 && j > 0 ? 0x7fc00100u + j :
                g.opcode == 40 ? src(14) : j == 0 ? dst() : src(2, j);
            u32(bytes, token);
        }
    }
    u32(bytes, end); const auto shader = load_d3d9_shader(bytes);
    require(shader.instructions.size() == grammar.size(), "23-opcode union instruction count");
    for (std::size_t i = 0; i < grammar.size(); ++i) {
        const auto& decoded = shader.instructions[i]; const auto& expected = grammar[i];
        require(decoded.opcode == expected.opcode && decoded.name == expected.name && decoded.operand_count == expected.count,
                "observed opcode name and grammar count");
        require(decoded.offset == offsets[i] && decoded.end_offset == offsets[i] + 4 * (expected.count + 1) &&
                decoded.raw.size() == expected.count + 1, "union exact forward extent");
        for (unsigned j = 0; j < expected.count; ++j)
            require(decoded.operands[j].offset == offsets[i] + 4 * (j + 1), "union operand byte offsets");
    }
    for (const auto version : std::array<std::uint32_t, 3>{0xffff0101, 0xffff0200, 0xffff0300}) {
        const unsigned major = (version >> 8) & 255; auto texture = words({version});
        if (major == 1) { instruction(texture, major, 64, {dst(3)}); instruction(texture, major, 66, {dst(3)}); }
        else { instruction(texture, major, 64, {dst(3), src(3)}); instruction(texture, major, 66, {dst(), src(3), src(10)}); }
        u32(texture, end); const auto decoded = load_d3d9_shader(texture);
        require(decoded.instructions[0].operand_count == (major == 1 ? 1 : 2) &&
                decoded.instructions[1].operand_count == (major == 1 ? 1 : 3), "SM1 versus SM2/3 texture grammar");
        require(decoded.instructions[1].operands[0].reg.type == (major == 1 ? 3 : 0), "texture destination class");
    }
    for (unsigned opcode : {34u, 37u}) {
        auto bytes3 = words({0xfffe0300}); instruction(bytes3, 3, opcode, {dst(), src()}); u32(bytes3, end);
        require(load_d3d9_shader(bytes3).instructions[0].operand_count == 2, "SM3 sgn/sincos shortened grammar");
    }
}

void register_and_literal_bits() {
    auto bytes = words({0xfffe0300});
    const auto destination = reg(0, 7, (5u << 16) | (7u << 20) | (13u << 24));
    const auto predicate = reg(19, 0, 13u << 24);
    const auto first = reg(11, 17, (0x1bu << 16) | (12u << 24));
    instruction(bytes, 3, 2, {destination, predicate, first, src(13, 2047)}, 0x50000000);
    for (unsigned type : {2u, 11u, 12u, 13u}) instruction(bytes, 3, 1, {dst(), src(type, 5)});
    for (unsigned modifier = 0; modifier < 14; ++modifier)
        instruction(bytes, 3, 1, {dst(), reg(1, 2, (0xe4u << 16) | (modifier << 24))});
    instruction(bytes, 3, 31, {0x80000000u | 5u | (9u << 16) | (3u << 27), dst(10, 2)});
    instruction(bytes, 3, 81, {dst(2, 9), 0x80000000, 0x7f800000, 0xff800000, 0x7fc12345});
    instruction(bytes, 3, 47, {dst(14, 2), 0xffffffff});
    instruction(bytes, 3, 48, {dst(7, 4), 0xffffffff, 0x80000000, 0x7fffffff, 0x12345678});
    u32(bytes, end); const auto shader = load_d3d9_shader(bytes);
    const auto& add = shader.instructions[0];
    require(add.predicated && add.coissue && add.operand_count == 4, "predicate and coissue bits");
    require(add.operands[0].role == D3d9OperandRole::destination && add.operands[1].role == D3d9OperandRole::predicate &&
            add.operands[2].role == D3d9OperandRole::source && add.operands[3].role == D3d9OperandRole::source,
            "destination then predicate then ordinary sources");
    require(add.operands[1].token == predicate && add.operands[1].offset == 12 && add.operands[1].reg.type == 19,
            "predicate split register class and position");
    const auto& d = add.operands[0].reg;
    require(d.index == 7 && d.write_mask == 5 && d.destination_modifier == 7 && d.destination_shift_bits == 13 &&
            d.destination_shift == -3 && d.parameter_bit, "destination mask/modifiers/signed shift");
    const auto& s = add.operands[2].reg;
    require(s.type == 11 && s.index == 17 && s.is_constant && s.constant_index == 2065 && s.source_modifier == 12 &&
            s.swizzle_bits == 0x1b && s.swizzle == std::array<std::uint8_t,4>{3,2,1,0}, "source split bank/swizzle/modifier");
    require(add.operands[3].reg.type == 13 && add.operands[3].reg.constant_index == 8191, "highest split constant bank");
    for (std::size_t i = 0; i < 4; ++i) {
        const auto& bank = shader.instructions[1 + i].operands[1].reg;
        require(bank.type == (i == 0 ? 2 : 10 + i) && bank.index == 5 && bank.constant_index == 5 + 2048 * i,
                "four constant banks normalize without replacing encoded index");
    }
    for (std::size_t i = 0; i < 14; ++i)
        require(shader.instructions[5 + i].operands[1].reg.source_modifier == i, "all fourteen source modifiers retained");
    const auto& declaration = shader.instructions[19].operands[0];
    require(declaration.role == D3d9OperandRole::declaration && declaration.usage == 5 && declaration.usage_index == 9 &&
            declaration.texture_type == 3 && shader.instructions[19].operands[1].reg.type == 10,
            "DCL usage/index/texture bits and sampler register");
    const auto& def = shader.instructions[20];
    constexpr std::array<std::uint32_t, 4> literals{0x80000000, 0x7f800000, 0xff800000, 0x7fc12345};
    for (std::size_t i = 0; i < literals.size(); ++i)
        require(def.operands[i + 1].role == D3d9OperandRole::float_literal && def.operands[i + 1].token == literals[i] &&
                def.raw[i + 2] == literals[i], "DEF signed-zero/infinity/NaN payload bits");
    require(shader.instructions[21].operands[1].role == D3d9OperandRole::boolean_literal &&
            shader.instructions[21].operands[1].token == 0xffffffff, "DEFB retains raw noncanonical true bits");
    require(shader.instructions[22].operands[1].role == D3d9OperandRole::integer_literal &&
            shader.instructions[22].operands[1].token == 0xffffffff &&
            shader.instructions[22].operands[2].token == 0x80000000, "DEFI signed literal words not register tokens");

    for (const auto version : std::array<std::uint32_t, 3>{0xfffe0200, 0xfffe0300, 0xffff0300})
        for (unsigned relative_type : {3u,15u}) {
            auto relative = words({version});
            instruction(relative, (version >> 8) & 255, 1, {dst(), src(2, 23) | 0x2000, reg(relative_type, 0, 0xaau << 16)});
            u32(relative, end); const auto decoded = load_d3d9_shader(relative); const auto& operand = decoded.instructions[0].operands[1];
            require(operand.reg.relative && operand.has_relative_register && !operand.implicit_relative_register &&
                    operand.reg.index == 23 && operand.relative_register.type == relative_type && operand.relative_register.offset == 16 &&
                    operand.relative_register.swizzle == std::array<std::uint8_t,4>{2,2,2,2}, "explicit address/loop-relative operand");
            require(decoded.instructions[0].operand_count == 2 && decoded.instructions[0].raw.size() == 4,
                    "relative token belongs to operand, not an extra source");
        }
    auto implicit = words({0xfffe0101}); instruction(implicit, 1, 1, {dst(), src(2, 23) | 0x2000}); u32(implicit, end);
    const auto old = load_d3d9_shader(implicit); const auto& operand = old.instructions[0].operands[1];
    require(operand.reg.relative && operand.implicit_relative_register && !operand.has_relative_register &&
            old.instructions[0].raw.size() == 3, "VS1 implicit a0.x consumes no relative token");
    for (unsigned controls : {1u, 2u, 3u}) {
        auto texture = words({0xffff0300}); instruction(texture, 3, 66, {dst(), src(), src(10)}, controls << 16); u32(texture, end);
        const auto decoded = load_d3d9_shader(texture); const auto& tex = decoded.instructions[0];
        require(tex.control_bits == controls && tex.texture_project == bool(controls & 1) && tex.texture_bias == bool(controls & 2),
                "TEX project/bias controls independent bits");
    }
}

std::size_t text(Bytes& out, std::string_view value) {
    const auto offset = out.size(); out.insert(out.end(), value.begin(), value.end()); out.push_back(0);
    while (out.size() % 4) out.push_back(0);
    return offset;
}
std::size_t type(Bytes& out, unsigned cls, unsigned scalar, unsigned rows, unsigned columns,
                 unsigned elements, unsigned members = 0, unsigned member_info = 0) {
    const auto offset = out.size();
    for (unsigned value : {cls, scalar, rows, columns, elements, members}) u16(out, static_cast<std::uint16_t>(value));
    u32(out, member_info); return offset;
}
struct Table {
    Bytes bytes;
    std::size_t outer{}, vector{}, inner{}, rows{}, columns{}, object{}, outer_members{}, inner_members{}, defaults{};
};
Table table() {
    Table f; auto& b = f.bytes; b.resize(28 + 4 * 20);
    f.vector = type(b, 1, 3, 1, 3, 2);
    f.rows = type(b, 2, 3, 2, 3, 2); f.columns = type(b, 3, 2, 2, 3, 1);
    f.object = type(b, 4, 12, 1, 1, 0);
    f.inner_members = b.size(); b.resize(b.size() + 16);
    f.inner = type(b, 5, 0, 1, 1, 1, 2, static_cast<unsigned>(f.inner_members));
    f.outer_members = b.size(); b.resize(b.size() + 16);
    f.outer = type(b, 5, 0, 1, 1, 2, 2, static_cast<unsigned>(f.outer_members));
    const auto creator = text(b, "synthetic-author"), target = text(b, "vs_2_0");
    const auto vector_name = text(b, "vector-array"), inner_name = text(b, "nested");
    const auto row_name = text(b, "row-matrix"), column_name = text(b, "column-matrix");
    patch32(b, f.outer_members, static_cast<std::uint32_t>(vector_name)); patch32(b, f.outer_members + 4, static_cast<std::uint32_t>(f.vector));
    patch32(b, f.outer_members + 8, static_cast<std::uint32_t>(inner_name)); patch32(b, f.outer_members + 12, static_cast<std::uint32_t>(f.inner));
    patch32(b, f.inner_members, static_cast<std::uint32_t>(row_name)); patch32(b, f.inner_members + 4, static_cast<std::uint32_t>(f.rows));
    patch32(b, f.inner_members + 8, static_cast<std::uint32_t>(column_name)); patch32(b, f.inner_members + 12, static_cast<std::uint32_t>(f.columns));
    patch32(b, 0, 28); patch32(b, 4, static_cast<std::uint32_t>(creator)); patch32(b, 8, 0xfffe0200);
    patch32(b, 12, 4); patch32(b, 16, 28); patch32(b, 20, 0xa5a51234); patch32(b, 24, static_cast<std::uint32_t>(target));
    const std::array<std::size_t,4> types{f.outer, f.vector, f.columns, f.object};
    constexpr std::array<unsigned,4> sets{2,0,1,3}, indices{7,2,4,9}, counts{18,6,3,1}, default_counts{72,6,12,1};
    const std::array<std::string_view,4> names{"aggregate", "bool-array", "int-columns", "sampler"};
    for (std::size_t i = 0; i < 4; ++i) {
        const auto name = text(b, names[i]), info = 28 + i * 20;
        patch32(b, info, static_cast<std::uint32_t>(name)); patch16(b, info + 4, static_cast<std::uint16_t>(sets[i]));
        patch16(b, info + 6, static_cast<std::uint16_t>(indices[i])); patch16(b, info + 8, static_cast<std::uint16_t>(counts[i]));
        patch16(b, info + 10, 0xface); patch32(b, info + 12, static_cast<std::uint32_t>(types[i]));
        patch32(b, info + 16, static_cast<std::uint32_t>(b.size())); if (i == 0) f.defaults = b.size();
        for (unsigned j = 0; j < default_counts[i]; ++j) u32(b, j == 0 ? 0x80000000 : 0x7fc00000u + j + static_cast<unsigned>(i * 256));
    }
    return f;
}
void ctab_layouts() {
    const auto f = table(); const auto bytes = shader_comment(ctab, f.bytes); const auto shader = load_d3d9_shader(bytes);
    require(shader.constant_tables.size() == 1, "CTAB recognized"); const auto& table = shader.constant_tables[0];
    constexpr std::size_t base = 12;
    require(table.offset == base && table.stream == 0 && table.constant_info_offset == base + 28 &&
            table.header_size == 28 && table.version == 0xfffe0200 && table.flags == 0xa5a51234, "CTAB header metadata");
    require(table.creator.text == "synthetic-author" && table.target.text == "vs_2_0", "CTAB creator and target strings");
    borrowed(shader, table.creator, "creator borrowed"); borrowed(shader, table.target, "target borrowed");
    require(table.constants.size() == 4, "CTAB declaration count"); const auto& constant = table.constants[0];
    require(constant.name.text == "aggregate" && constant.register_set == 2 && constant.register_index == 7 &&
            constant.register_count == 18 && constant.reserved == 0xface, "CTAB declared register range and reserved bits");
    require(constant.offset == base + 28 && constant.raw.size() == 5 && constant.has_defaults &&
            constant.defaults.offset == base + f.defaults && constant.defaults.size() == 72, "CTAB default layout span");
    borrowed(shader, constant.name, "constant name borrowed"); borrowed(shader, constant.raw, "constant record borrowed");
    borrowed(shader, constant.defaults, "defaults borrowed");
    for (std::size_t i = 0; i < 72; ++i)
        require(constant.defaults[i] == (i == 0 ? 0x80000000 : 0x7fc00000u + i), "CTAB exact defaults including nonfinite bits");
    const auto& outer = table.types.at(constant.type);
    require(outer.offset == base + f.outer && outer.type_class == 5 && outer.elements == 2 && outer.member_count == 2 &&
            outer.member_info_offset == base + f.outer_members, "nested struct type and array metadata");
    for (unsigned set : {1u,2u}) {
        const auto& layout = outer.layouts[set];
        require(layout.supported && layout.element_register_stride == 9 && layout.element_default_word_stride == 36 &&
                layout.register_span == 18 && layout.default_word_span == 72, "int4/float4 recursive array layout");
    }
    require(outer.layouts[0].supported && outer.layouts[0].element_register_stride == 24 &&
            outer.layouts[0].register_span == 48 && outer.layouts[0].default_word_span == 48, "bool component layout differs from float4");
    require(!outer.layouts[3].supported, "numeric struct cannot be mapped to sampler registers");
    const auto& vector_edge = table.members.at(outer.member_begin); const auto& inner_edge = table.members.at(outer.member_begin + 1);
    require(vector_edge.name.text == "vector-array" && vector_edge.offset == base + f.outer_members &&
            inner_edge.name.text == "nested" && inner_edge.register_offset[2] == 2 && inner_edge.default_word_offset[2] == 8 &&
            inner_edge.register_offset[0] == 6 && inner_edge.default_word_offset[0] == 6, "outer member offsets by register set");
    const auto& vector = table.types.at(vector_edge.type); const auto& inner = table.types.at(inner_edge.type);
    require(vector.elements == 2 && vector.rows == 1 && vector.columns == 3 && vector.layouts[2].register_span == 2 &&
            vector.layouts[2].default_word_span == 8 && vector.layouts[0].register_span == 6, "vector array packed register stride");
    const auto& row_edge = table.members.at(inner.member_begin); const auto& column_edge = table.members.at(inner.member_begin + 1);
    const auto& row = table.types.at(row_edge.type); const auto& column = table.types.at(column_edge.type);
    require(row.type_class == 2 && row.layouts[2].element_register_stride == 2 && row.layouts[2].register_span == 4 &&
            row.layouts[2].default_word_span == 16, "row-major matrix array spans");
    require(column.type_class == 3 && column.layouts[2].element_register_stride == 3 && column.layouts[2].default_word_span == 12 &&
            column_edge.register_offset[2] == 4 && column_edge.default_word_offset[2] == 16 &&
            column_edge.register_offset[0] == 12 && column_edge.default_word_offset[0] == 12, "column-major matrix and member offsets");
    borrowed(shader, row.raw, "type raw borrowed"); borrowed(shader, column_edge.name, "member name borrowed");
    require(table.constants[1].defaults.size() == 6 && table.constants[2].defaults.size() == 12 &&
            table.types.at(table.constants[3].type).layouts[3].register_span == 1 && table.constants[3].defaults.size() == 1,
            "bool/int/sampler declaration defaults use selected mapping");

    auto no_defaults = f.bytes; patch32(no_defaults, 44, 0);
    const auto no_bytes = shader_comment(ctab, no_defaults); const auto no = load_d3d9_shader(no_bytes);
    require(!no.constant_tables[0].constants[0].has_defaults && no.constant_tables[0].constants[0].defaults.size() == 0,
            "absent defaults distinct from borrowed zero-valued words");
    auto unsupported = f.bytes; patch16(unsupported, f.vector + 2, 0xffff); patch32(unsupported, 44, 0); patch32(unsupported, 64, 0);
    const auto unknown_bytes = shader_comment(ctab, unsupported); const auto unknown = load_d3d9_shader(unknown_bytes);
    require(!unknown.unknown_records.empty() && !unknown.streams[0].mapping_complete,
            "unknown CTAB type explicitly qualifies mapping");
    bool retained = false;
    for (const auto& record : unknown.unknown_records) {
        borrowed(unknown, record.raw, "unknown CTAB raw borrowed");
        retained |= record.offset == base + f.vector && !record.reason.empty();
    }
    require(retained, "unknown CTAB type source offset retained");
    auto bad_mapping = f.bytes; patch16(bad_mapping, 32, 7); patch32(bad_mapping, 44, 0);
    const auto map_bytes = shader_comment(ctab, bad_mapping); const auto map = load_d3d9_shader(map_bytes);
    require(map.constant_tables[0].constants[0].register_set == 7 && !map.unknown_records.empty() && !map.streams[0].mapping_complete,
            "unknown CTAB register mapping retained rather than inferred");
}

Bytes program() {
    auto b = words({3, 0x90000003, 1, 1, 7, 9, 2, 11, 0, 5, 12,
                   0x50000004, 2, 0, 1, 4, 0, 3, 7, 0, 4, 10,
                   0x70e00002, 6});
    for (unsigned i = 0; i < 6; ++i) { u32(b, 0); u32(b, i % 2 ? 3 : 1); u32(b, i); }
    for (auto value : {0u,6u,9u,0xffffffffu,0xdeadbeefu}) u32(b, value);
    return b;
}
void preshader_graph() {
    const auto f = table(); auto expression = words({0x46580200});
    const auto table_base = comment(expression, ctab, f.bytes);
    const auto literal_base = comment(expression, clit, words({3, 0, 0x80000000, 0x12345678, 0x7ff81234, 0, 0x7ff00000, 0xabcdef01}));
    const auto program_base = comment(expression, fxlc, program());
    const auto prsi_base = comment(expression, prsi, words({10,11,12,13,14,15,2,3,2,20,1,0,0,0xfeedface}));
    auto bytes = words({0xfffe0200}); comment(bytes, pres); const auto child_base = comment(bytes, pres, expression);
    instruction(bytes, 2, 1, {dst(), src()}); u32(bytes, end);
    const auto shader = load_d3d9_shader(bytes);
    require(shader.streams.size() == 2 && shader.comments.size() == 6 && shader.programs.size() == 1, "empty marker versus nonempty PRES graph");
    require(shader.comments[0].kind == D3d9CommentKind::pres && shader.comments[0].empty_pres &&
            shader.comments[0].raw.size() == 1 && shader.comments[0].raw[0] == pres, "FourCC-only PRES marker has no child program");
    const auto& child = shader.streams[1];
    require(child.stage == D3d9Stage::preshader && child.version_token == 0x46580200 && child.has_parent && child.parent_comment == 1 &&
            child.offset == child_base && child.end_offset == child_base + expression.size() && !child.ended,
            "nested PRES stream version/parent/root-relative extent");
    borrowed(shader, child.raw, "nested stream borrowed");
    require(shader.instructions.size() == 1 && shader.instructions[0].stream == 0 &&
            shader.instructions[0].offset == child_base + expression.size(), "GPU resumes at exact outer comment end");
    std::vector<std::size_t> root_offsets, child_offsets;
    for (const auto& record : shader.records) (record.stream == 0 ? root_offsets : child_offsets).push_back(record.offset);
    require(root_offsets == std::vector<std::size_t>{4,12,child_base + expression.size(),child_base + expression.size() + 12},
            "filtering flat records preserves outer order");
    require(child_offsets == std::vector<std::size_t>{child_base + table_base - 8, child_base + literal_base - 8,
            child_base + program_base - 8, child_base + prsi_base - 8}, "nested comments in original source order");
    const auto& literals = shader.literal_tables[0];
    require(literals.stream == 1 && literals.offset == child_base + literal_base && literals.declared_count == 3 &&
            literals.literal_words.size() == 6 && literals.bits(0) == 0x8000000000000000ull &&
            literals.bits(1) == 0x7ff8123412345678ull && literals.bits(2) == 0x7ff0000000000000ull,
            "CLIT binary64 signed zero/NaN payload/infinity exact bits");
    require(literals.unassigned_tail.size() == 1 && literals.unassigned_tail[0] == 0xabcdef01, "CLIT authoritative count retains raw tail");
    borrowed(shader, literals.literal_words, "CLIT literal words borrowed");
    const auto& cpu = shader.programs[0];
    require(cpu.stream == 1 && cpu.offset == child_base + program_base && cpu.declared_instruction_count == 3 &&
            cpu.instructions.size() == 3 && cpu.inputs.size() == 9, "FXLC declared count and shared operand arena");
    const auto& mov = cpu.instructions[0]; const auto& input = cpu.inputs.at(mov.input_begin);
    require(mov.opcode == 0x100 && mov.name == "mov" && mov.component_count == 3 && mov.scalar_first_input && mov.input_count == 1,
            "FXLC opcode/components/scalar-first bits");
    require(input.relative_begin == 0 && input.relative_count == 1 && input.raw.size() == 5 &&
            input.offset == cpu.offset + 12 && cpu.relative_registers.size() == 1,
            "FXLC relative source references the flat ordered arena");
    const auto& index = cpu.relative_registers.at(input.relative_begin);
    require(index.offset == cpu.offset + 16 && index.table == 7 && index.encoded_component_offset == 9 &&
            input.reg.offset == cpu.offset + 24 && input.reg.table == 2 && input.reg.encoded_component_offset == 11,
            "FXLC relative and terminal pairs retain only raw encoded indices");
    exact_words(shader, input.raw, cpu.offset + 12, {1,7,9,2,11});
    require(mov.output.relative_begin == 1 && mov.output.relative_count == 0 &&
            mov.output.reg.offset == cpu.offset + 36 && mov.output.reg.table == 5 &&
            mov.output.reg.encoded_component_offset == 12, "bool destination index is not normalized");
    exact_words(shader, mov.output.raw, cpu.offset + 32, {0,5,12});
    require(cpu.instructions[1].opcode == 0x500 && cpu.instructions[1].all_components_reduction &&
            cpu.instructions[1].input_begin == 1 && cpu.instructions[1].input_count == 2 &&
            cpu.instructions[1].output.relative_begin == 1 && cpu.instructions[1].output.relative_count == 0 &&
            cpu.instructions[1].output.reg.table == 4 && cpu.instructions[1].output.reg.encoded_component_offset == 10,
            "dot reduction metadata and global input range");
    require(cpu.instructions[2].opcode == 0x70e && cpu.instructions[2].name == "d3ds_dotswiz" &&
            cpu.instructions[2].dotswiz_dimension == 3 && cpu.instructions[2].input_begin == 3 && cpu.instructions[2].input_count == 6 &&
            cpu.instructions[2].output.relative_begin == 1 && cpu.instructions[2].output.relative_count == 0 &&
            cpu.instructions[2].output.reg.table == 6 && cpu.instructions[2].output.reg.encoded_component_offset == 9,
            "dotswiz dimension and raw int output index");
    require(cpu.unexecuted_tail.offset == cpu.end_offset && cpu.unexecuted_tail.size() == 2 &&
            cpu.unexecuted_tail[0] == 0xffffffff && cpu.unexecuted_tail[1] == 0xdeadbeef,
            "invalid-looking tail not executed past authoritative FXLC count");
    for (const auto& ins : cpu.instructions) {
        require(ins.raw.offset == ins.offset && ins.raw.bytes.size() == ins.end_offset - ins.offset, "FXLC raw exact extent");
        borrowed(shader, ins.raw, "FXLC instruction raw borrowed"); borrowed(shader, ins.output.raw, "FXLC output borrowed");
    }
    require(shader.bindings.size() == 4, "all CTAB constants exposed as bindings");
    constexpr std::array<unsigned,3> tables{2,5,6}, starts{7,2,4}, counts{18,6,3};
    for (std::size_t i = 0; i < 3; ++i) {
        const auto& binding = shader.bindings[i];
        require(binding.stream == 1 && binding.constant_table == 0 && binding.constant == i && binding.supported &&
                binding.table == tables[i] && binding.register_start == starts[i] && binding.register_count == counts[i] &&
                binding.components_per_register == (i == 1 ? 1 : 4), "bool/int/float register-to-preshader table binding");
    }
    require(!shader.bindings[3].supported, "sampler has no invented CPU register table");
    const auto& mapping = shader.prsi_records[0];
    require(mapping.stream == 1 && mapping.offset == child_base + prsi_base && mapping.structure_complete &&
            !mapping.mapping_complete && !child.mapping_complete && mapping.header.size() == 6 &&
            mapping.header.bytes.size() == 24 && mapping.header.offset == mapping.offset &&
            mapping.header[0] == 10 && mapping.header[5] == 15,
            "PRSI header borrows exactly six raw capacity/gate terms");
    const auto& float_map = mapping.output_maps[0];
    require(float_map.register_set == D3d9PrsiRegisterSet::float4 &&
            float_map.raw_window_tokens == std::array<std::uint32_t,2>{10,13} && float_map.output_enabled &&
            float_map.count_offset == mapping.offset + 24 && float_map.end_offset == mapping.offset + 44 &&
            float_map.range_count == 2 && float_map.output_ranges.size() == 2 &&
            float_map.output_ranges[0].offset == mapping.offset + 28 &&
            float_map.output_ranges[0].register_start == 3 && float_map.output_ranges[0].register_count == 2 &&
            float_map.output_ranges[0].source_double_start == 12 && float_map.output_ranges[0].source_double_count == 8 &&
            float_map.output_ranges[0].source_double_stride == 1 && float_map.output_ranges[0].destination_word_start == 12 &&
            float_map.output_ranges[0].destination_word_count == 8 &&
            float_map.output_ranges[1].register_start == 20 && float_map.output_ranges[1].register_count == 1 &&
            float_map.output_ranges[1].source_double_start == 80 && float_map.output_ranges[1].source_double_count == 4 &&
            float_map.output_ranges[1].destination_word_start == 80 && float_map.output_ranges[1].destination_word_count == 4,
            "PRSI float map preserves gapped ordered pairs and double-to-word layout");
    require(mapping.output_maps[1].register_set == D3d9PrsiRegisterSet::boolean &&
            mapping.output_maps[1].raw_window_tokens == std::array<std::uint32_t,2>{11,14} &&
            mapping.output_maps[1].output_enabled && mapping.output_maps[1].count_offset == mapping.offset + 44 &&
            mapping.output_maps[1].end_offset == mapping.offset + 48 && mapping.output_maps[1].range_count == 0 &&
            mapping.output_maps[1].output_ranges.empty() &&
            mapping.output_maps[2].register_set == D3d9PrsiRegisterSet::int4 &&
            mapping.output_maps[2].raw_window_tokens == std::array<std::uint32_t,2>{12,15} &&
            mapping.output_maps[2].output_enabled && mapping.output_maps[2].count_offset == mapping.offset + 48 &&
            mapping.output_maps[2].end_offset == mapping.offset + 52 && mapping.output_maps[2].range_count == 0 &&
            mapping.output_maps[2].output_ranges.empty(), "PRSI two zero count words are empty bool/int maps");
    require(mapping.end_offset == mapping.offset + 52 && mapping.unassigned_tail.offset == mapping.end_offset &&
            mapping.unassigned_tail.size() == 1 && mapping.unassigned_tail[0] == 0xfeedface,
            "only genuine post-third-map suffix remains unassigned");
    std::size_t prsi_unknown_count = 0;
    for (const auto& unknown : shader.unknown_records) {
        if (unknown.offset < mapping.offset || unknown.offset >= mapping.offset + mapping.raw.bytes.size()) continue;
        ++prsi_unknown_count;
        require(unknown.offset == mapping.unassigned_tail.offset && unknown.raw.size() == 1 &&
                unknown.raw[0] == 0xfeedface, "PRSI unknown record identifies only genuine raw suffix");
    }
    require(prsi_unknown_count == 1, "PRSI operational header and map words have no unknown diagnostics");
    borrowed(shader, mapping.raw, "PRSI raw borrowed"); borrowed(shader, mapping.header, "PRSI header borrowed");
    borrowed(shader, mapping.unassigned_tail, "PRSI tail borrowed");
    const auto root = load_d3d9_shader(expression);
    require(root.streams[0].stage == D3d9Stage::expression && root.programs[0].offset == program_base &&
            root.literal_tables[0].bits(1) == literals.bits(1), "root expression shares exact comment grammar without offset rebasing errors");
    auto pure_pres = words({0x54580100}); comment(pure_pres, fxlc, words({0,0xffffffff}));
    const auto marker = load_d3d9_shader(pure_pres);
    require(marker.streams[0].stage == D3d9Stage::preshader && marker.programs[0].instructions.empty() &&
            marker.programs[0].unexecuted_tail.size() == 1, "pure PRES version and zero authoritative instruction count");
}
void preshader_structural_grammar() {
    // Source100e17f6 skips the instruction token; execution100e0e80 extracts all low20 bits.
    const auto component_bytes = shader_comment(fxlc, words({
        4, 0x50000000,2,0,1,0xffffffff,0,5,13,0,4,0xfffffffe,
        0x10000005,1,0,5,13,0,5,13,
        0x90010000,1,0,6,0x80000001,0,6,0xffffffff,
        0x500fffff,2,0,2,0xfffffffe,0,3,0x80000000,0,7,0xffffffff}));
    const auto components = load_d3d9_shader(component_bytes);
    const auto& cp = components.programs.at(0);
    require(cp.declared_instruction_count == 4 && cp.instructions.size() == 4 && cp.inputs.size() == 6 &&
            cp.relative_registers.empty() && components.streams[0].mapping_complete && components.unknown_records.empty(),
            "N0/N5/full low20 components retain structurally complete typed instructions without profile diagnostics");
    constexpr std::array<std::uint32_t,4> tokens{0x50000000,0x10000005,0x90010000,0x500fffff};
    constexpr std::array<std::uint32_t,4> widths{0,5,0x10000,0xfffff};
    constexpr std::array<std::size_t,4> offsets{16,60,92,124}, ends{60,92,124,168}, begins{0,2,3,4}, counts{2,1,1,2};
    constexpr std::array<std::uint32_t,4> output_tables{4,5,6,7}, output_indices{0xfffffffe,13,0xffffffff,0xffffffff};
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const auto& ins = cp.instructions.at(i);
        require(ins.token == tokens[i] && ins.component_count == widths[i] && ins.offset == offsets[i] &&
                ins.end_offset == ends[i] && ins.input_begin == begins[i] && ins.input_count == counts[i] &&
                ins.name == (i == 0 || i == 3 ? "dot" : "mov") && ins.scalar_first_input == (i == 2) &&
                ins.all_components_reduction == (i == 0 || i == 3) &&
                ins.output.relative_begin == 0 && ins.output.relative_count == 0 &&
                ins.output.reg.offset == ends[i] - 8 && ins.output.reg.table == output_tables[i] &&
                ins.output.reg.encoded_component_offset == output_indices[i],
                "component token bitfields, operand arenas and unrestricted destination indices remain exact");
    }
    exact_words(components, cp.instructions[0].raw, 16, {0x50000000,2,0,1,0xffffffff,0,5,13,0,4,0xfffffffe});
    exact_words(components, cp.instructions[1].raw, 60, {0x10000005,1,0,5,13,0,5,13});
    exact_words(components, cp.instructions[2].raw, 92, {0x90010000,1,0,6,0x80000001,0,6,0xffffffff});
    exact_words(components, cp.instructions[3].raw, 124, {0x500fffff,2,0,2,0xfffffffe,0,3,0x80000000,0,7,0xffffffff});
    constexpr std::array<std::uint32_t,6> input_tables{1,5,5,6,2,3};
    constexpr std::array<std::uint32_t,6> input_indices{0xffffffff,13,13,0x80000001,0xfffffffe,0x80000000};
    constexpr std::array<std::size_t,6> input_offsets{24,36,68,100,132,144};
    for (std::size_t i = 0; i < input_tables.size(); ++i) {
        const auto& operand = cp.inputs.at(i);
        require(operand.offset == input_offsets[i] && operand.relative_begin == 0 && operand.relative_count == 0 &&
                operand.reg.offset == input_offsets[i] + 4 && operand.reg.table == input_tables[i] &&
                operand.reg.encoded_component_offset == input_indices[i],
                "direct component indices including unaligned bool/high unsigned values are never normalized");
        exact_words(components, operand.raw, input_offsets[i], {0,input_tables[i],input_indices[i]});
    }

    const auto chain_bytes = shader_comment(fxlc, words({
        2,0x20400005,2,3,7,9,5,13,2,0xffffffff,9,0xfffffffe,
        2,1,0x80000000,6,17,8,13,0,4,0xffffffff,
        0x10000001,1,1,3,0x40000001,5,13,0,7,0xfffffffe}));
    const auto chains = load_d3d9_shader(chain_bytes);
    const auto& p = chains.programs.at(0);
    require(p.instructions.size() == 2 && p.inputs.size() == 3 && p.relative_registers.size() == 6 &&
            p.end_offset == 140 && p.unexecuted_tail.size() == 0, "multistep chains own their entire exact instruction extents");
    constexpr std::array<D3d9PresRegister,6> relative{{
        {28,7,9},{36,5,13},{44,2,0xffffffff},{64,1,0x80000000},{72,6,17},{112,3,0x40000001}}};
    for (std::size_t i = 0; i < relative.size(); ++i) {
        const auto& actual = p.relative_registers.at(i); const auto& expected = relative[i];
        require(actual.offset == expected.offset && actual.table == expected.table &&
                actual.encoded_component_offset == expected.encoded_component_offset,
                "flat relative arena preserves every ordered raw pair across source/output boundaries");
    }
    require(p.inputs[0].offset == 24 && p.inputs[0].relative_begin == 0 && p.inputs[0].relative_count == 3 &&
            p.inputs[0].reg.offset == 52 && p.inputs[0].reg.table == 9 && p.inputs[0].reg.encoded_component_offset == 0xfffffffe &&
            p.inputs[1].offset == 60 && p.inputs[1].relative_begin == 3 && p.inputs[1].relative_count == 2 &&
            p.inputs[1].reg.offset == 80 && p.inputs[1].reg.table == 8 && p.inputs[1].reg.encoded_component_offset == 13 &&
            p.inputs[2].offset == 108 && p.inputs[2].relative_begin == 5 && p.inputs[2].relative_count == 1 &&
            p.inputs[2].reg.offset == 120 && p.inputs[2].reg.table == 5 && p.inputs[2].reg.encoded_component_offset == 13,
            "multistep operands retain chain slice and exact terminal source9/source8/bool pairs");
    require(p.instructions[0].input_begin == 0 && p.instructions[0].input_count == 2 &&
            p.instructions[0].output.relative_begin == 5 && p.instructions[0].output.relative_count == 0 &&
            p.instructions[0].output.reg.offset == 92 && p.instructions[0].output.reg.table == 4 &&
            p.instructions[0].output.reg.encoded_component_offset == 0xffffffff &&
            p.instructions[1].input_begin == 2 && p.instructions[1].input_count == 1 &&
            p.instructions[1].output.relative_begin == 6 && p.instructions[1].output.relative_count == 0 &&
            p.instructions[1].output.reg.offset == 132 && p.instructions[1].output.reg.table == 7 &&
            p.instructions[1].output.reg.encoded_component_offset == 0xfffffffe,
            "destinations retain the current global relative arena cursor without consuming relative pairs");
    exact_words(chains, p.inputs[0].raw, 24, {3,7,9,5,13,2,0xffffffff,9,0xfffffffe});
    exact_words(chains, p.inputs[1].raw, 60, {2,1,0x80000000,6,17,8,13});
    exact_words(chains, p.inputs[2].raw, 108, {1,3,0x40000001,5,13});
    exact_words(chains, p.instructions[0].output.raw, 88, {0,4,0xffffffff});
    exact_words(chains, p.instructions[1].output.raw, 128, {0,7,0xfffffffe});
    exact_words(chains, p.instructions[0].raw, 16,
                {0x20400005,2,3,7,9,5,13,2,0xffffffff,9,0xfffffffe,2,1,0x80000000,6,17,8,13,0,4,0xffffffff});
    exact_words(chains, p.instructions[1].raw, 100, {0x10000001,1,1,3,0x40000001,5,13,0,7,0xfffffffe});
    require(!chains.streams[0].mapping_complete && chains.unknown_records.size() == 1 &&
            chains.unknown_records[0].offset == 80 && chains.unknown_records[0].stream == 0 &&
            chains.unknown_records[0].reason == "FXLC register table has no proven execution addressing",
            "source8 qualifies execution mapping without discarding source9 or multistep structure");
    exact_words(chains, chains.unknown_records[0].raw, 80, {8,13});

    for (std::uint32_t table = 1; table <= 9; ++table) {
        const auto bytes = shader_comment(fxlc, words({1,0x10000001,1,0,table,0xffffffff,0,7,13}));
        const auto shader = load_d3d9_shader(bytes); const auto& cpu = shader.programs.at(0);
        require(cpu.inputs.at(0).reg.offset == 28 && cpu.inputs[0].reg.table == table &&
                cpu.inputs[0].reg.encoded_component_offset == 0xffffffff && cpu.inputs[0].relative_count == 0 &&
                cpu.inputs[0].relative_begin == 0 && cpu.instructions.at(0).name == "mov" &&
                shader.streams[0].mapping_complete == (table != 8),
                "all nine source terminal tables are structural records; only unproven table8 is qualified");
        exact_words(shader, cpu.instructions[0].raw, 16, {0x10000001,1,0,table,0xffffffff,0,7,13});
        require(shader.unknown_records.size() == (table == 8 ? 1 : 0), "source9 proven addressing is not mislabeled as table8");
        if (table == 8) {
            require(shader.unknown_records[0].reason == "FXLC register table has no proven execution addressing" &&
                    shader.unknown_records[0].offset == 28 && shader.unknown_records[0].stream == 0,
                    "direct table8 exact qualified pair");
            exact_words(shader, shader.unknown_records[0].raw, 28, {8,0xffffffff});
        }
    }
    for (const auto table : {0u,8u,10u,0xffffffffu}) {
        const auto bytes = shader_comment(fxlc, words({1,0x10000001,1,1,table,0x80000001,2,13,0,5,13}));
        const auto shader = load_d3d9_shader(bytes); const auto& cpu = shader.programs.at(0);
        require(cpu.inputs.at(0).relative_begin == 0 && cpu.inputs[0].relative_count == 1 &&
                cpu.inputs[0].reg.offset == 36 && cpu.inputs[0].reg.table == 2 && cpu.inputs[0].reg.encoded_component_offset == 13 &&
                cpu.relative_registers.at(0).offset == 28 && cpu.relative_registers[0].table == table &&
                cpu.relative_registers[0].encoded_component_offset == 0x80000001 &&
                cpu.instructions[0].output.relative_begin == 1 && !shader.streams[0].mapping_complete,
                "arbitrary non9 relative tables and raw indices survive structural decoding");
        exact_words(shader, cpu.instructions[0].raw, 16, {0x10000001,1,1,table,0x80000001,2,13,0,5,13});
        require(shader.unknown_records.size() == 1 && shader.unknown_records[0].offset == 28 &&
                shader.unknown_records[0].stream == 0 &&
                shader.unknown_records[0].reason == "FXLC register table has no proven execution addressing",
                "unproven relative addressing qualifies only its own exact pair");
        exact_words(shader, shader.unknown_records[0].raw, 28, {table,0x80000001});
    }
    constexpr std::array<std::uint32_t,3> profile_tokens{0xf77fffff,0x10000000,0x70e00005};
    for (std::size_t i = 0; i < profile_tokens.size(); ++i) {
        const auto token = profile_tokens[i];
        const auto bytes = shader_comment(fxlc, words({1,token,0,0,7,0xffffffff}));
        const auto shader = load_d3d9_shader(bytes); const auto& cpu = shader.programs.at(0);
        const auto& ins = cpu.instructions.at(0);
        require(ins.token == token && ins.opcode == ((token >> 20) & 0x7ff) &&
                ins.component_count == (token & 0xfffff) && ins.name == (i == 1 ? "mov" : "unknown") &&
                ins.scalar_first_input == (i == 0) && ins.input_begin == 0 && ins.input_count == 0 &&
                cpu.inputs.empty() && cpu.relative_registers.empty() && ins.dotswiz_dimension == 0 &&
                ins.offset == 16 && ins.end_offset == 36 && cpu.end_offset == 36 &&
                ins.output.offset == 24 && ins.output.relative_begin == 0 && ins.output.relative_count == 0 &&
                ins.output.reg.offset == 28 && ins.output.reg.table == 7 && ins.output.reg.encoded_component_offset == 0xffffffff &&
                !shader.streams[0].mapping_complete,
                "unknown opcode/known arity mismatch are complete raw typed records, not parser rejection");
        exact_words(shader, ins.raw, 16, {token,0,0,7,0xffffffff});
        require(shader.unknown_records.size() == 1 && shader.unknown_records[0].offset == 16 &&
                shader.unknown_records[0].stream == 0 &&
                shader.unknown_records[0].reason == (i == 1 ?
                    "FXLC declared input count differs from known opcode profile" : "FXLC opcode has no known execution semantics"),
                "unknown execution/profile qualification owns the whole instruction span");
        exact_words(shader, shader.unknown_records[0].raw, 16, {token,0,0,7,0xffffffff});
    }
    static_assert(std::is_same_v<decltype(D3d9PresInstruction{}.component_count), std::uint32_t>);
    for (const std::uint32_t count : {8u,257u}) {
        const auto token = count == 8 ? 0x70e00005u : 0x10000000u;
        auto payload = words({1,token,count});
        for (std::uint32_t i = 0; i < count; ++i)
            for (const auto value : {0u,1u + i % 7,0x80000000u + i}) u32(payload, value);
        for (const auto value : {0u,7u,0xffffffffu}) u32(payload, value);
        const auto bytes = shader_comment(fxlc,payload);
        const auto shader = load_d3d9_shader(bytes); const auto& cpu = shader.programs.at(0);
        const auto& ins = cpu.instructions.at(0);
        require(ins.offset == 16 && ins.end_offset == 36 + 12 * count && ins.raw.offset == 16 &&
                ins.raw.size() == 5 + 3 * count && ins.raw[0] == token && ins.raw[1] == count &&
                ins.input_begin == 0 && ins.input_count == count && ins.name == (count == 8 ? "d3ds_dotswiz" : "mov") &&
                ins.dotswiz_dimension == (count == 8 ? 4 : 0) && cpu.relative_registers.empty() &&
                shader.streams[0].mapping_complete == (count == 8),
                "eight-source dotswiz profile and source arity beyond execution scratch capacity retain complete structure");
        borrowed(shader, ins.raw, "wide-source instruction raw borrowed");
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto& operand = cpu.inputs.at(i);
            require(operand.offset == 24 + 12 * i && operand.relative_begin == 0 && operand.relative_count == 0 &&
                    operand.reg.offset == 28 + 12 * i && operand.reg.table == 1 + i % 7 &&
                    operand.reg.encoded_component_offset == 0x80000000u + i,
                    "every wide-arity source is retained in order with its own raw encoded index");
            exact_words(shader, operand.raw, 24 + 12 * i, {0,1 + i % 7,0x80000000u + i});
        }
        exact_words(shader, ins.output.raw, 24 + 12 * count, {0,7,0xffffffff});
        require(shader.unknown_records.size() == (count == 8 ? 0 : 1), "wide-arity qualification is independent of structural acceptance");
        if (count == 257) {
            const auto& unknown = shader.unknown_records[0];
            require(unknown.offset == ins.offset && unknown.stream == 0 &&
                    unknown.reason == "FXLC declared input count differs from known opcode profile" &&
                    unknown.raw.offset == ins.raw.offset && unknown.raw.bytes.data() == ins.raw.bytes.data() &&
                    unknown.raw.bytes.size() == ins.raw.bytes.size(),
                    "wide known-op arity mismatch qualifies the exact complete retained raw instruction");
        }
    }
    for (const auto version : {0x46580200u,0x46580201u,0x54580100u}) {
        const auto bytes = shader_comment(fxlc, words({1,0x10000005,1,0,5,13,0,4,0xffffffff}), version);
        const auto shader = load_d3d9_shader(bytes);
        require(shader.streams.at(0).version_token == version && shader.streams[0].offset == 0 &&
                shader.streams[0].stage == (version == 0x54580100 ? D3d9Stage::preshader : D3d9Stage::expression) &&
                shader.programs.at(0).instructions.at(0).component_count == 5 &&
                shader.programs[0].inputs.at(0).reg.encoded_component_offset == 13,
                "three exact source-approved CPU root versions retain identical typed value grammar");
        exact_words(shader, shader.programs[0].instructions[0].raw, 16, {0x10000005,1,0,5,13,0,4,0xffffffff});
    }
}


void prsi_maps() {
    // Original42 100fa556: wire float/bool/int, application float/int/bool.
    const auto payload = words({0xffffffff,0x80000000,0xdeadbeef,0xabcdef01,0,0xffffffff,
                                3,9,2,2,0xffffffff,9,2,
                                3,7,2,0xffffffff,0xffffffff,7,2,
                                3,5,3,0xffffffff,0,5,3});
    const auto bytes = shader_comment(prsi, payload);
    const auto shader = load_d3d9_shader(bytes);
    const auto& mapping = shader.prsi_records.at(0);
    require(mapping.offset == 12 && mapping.stream == 0 && mapping.raw.bytes.size() == 108 &&
            mapping.end_offset == mapping.offset + 108 && mapping.structure_complete && mapping.mapping_complete &&
            mapping.unassigned_tail.offset == mapping.end_offset && mapping.unassigned_tail.size() == 0 &&
            shader.streams[0].mapping_complete && shader.unknown_records.empty(),
            "all three nonempty PRSI maps exhaust their source-owned body without unknown words");
    constexpr std::array<D3d9PrsiRegisterSet,3> wire{
        D3d9PrsiRegisterSet::float4, D3d9PrsiRegisterSet::boolean, D3d9PrsiRegisterSet::int4};
    require(static_cast<unsigned>(wire[0]) == 0 && static_cast<unsigned>(wire[1]) == 1 &&
            static_cast<unsigned>(wire[2]) == 2 &&
            d3d9_prsi_apply_order == std::array<D3d9PrsiRegisterSet,3>{
                D3d9PrsiRegisterSet::float4, D3d9PrsiRegisterSet::int4, D3d9PrsiRegisterSet::boolean},
            "register-family identity preserves wire order separately from original application order");
    constexpr std::array<std::uint32_t,6> header{0xffffffff,0x80000000,0xdeadbeef,0xabcdef01,0,0xffffffff};
    require(mapping.header.size() == header.size() && mapping.header.bytes.size() == 24 &&
            mapping.header.offset == mapping.offset &&
            mapping.header.offset + mapping.header.bytes.size() == mapping.output_maps[0].count_offset,
            "PRSI six-word source header ends before the separate first float count");
    for (std::size_t i = 0; i < header.size(); ++i)
        require(mapping.header[i] == header[i], "unrestricted header arithmetic terms retained without guessed names");
    constexpr std::array<std::size_t,3> count_offsets{24,52,80}, map_ends{52,80,108};
    constexpr std::array<D3d9PrsiRange,9> expected{{
        {28,9,2,36,8,1,36,8},
        {36,2,0xffffffff,8,17179869180ull,1,8,17179869180ull},
        {44,9,2,36,8,1,36,8},
        {56,7,2,28,2,4,7,2},
        {64,0xffffffff,0xffffffff,17179869180ull,4294967295ull,4,4294967295ull,4294967295ull},
        {72,7,2,28,2,4,7,2},
        {84,5,3,20,12,1,20,12},
        {92,0xffffffff,0,17179869180ull,0,1,17179869180ull,0},
        {100,5,3,20,12,1,20,12}
    }};
    for (std::size_t family = 0; family < wire.size(); ++family) {
        const auto& map = mapping.output_maps[family];
        require(map.register_set == wire[family] &&
                map.raw_window_tokens == std::array<std::uint32_t,2>{header[family],header[family + 3]} &&
                map.output_enabled == (family != 1) && map.count_offset == mapping.offset + count_offsets[family] &&
                map.end_offset == mapping.offset + map_ends[family] && map.range_count == 3 &&
                map.output_ranges.size() == 3, "PRSI count-first family boundaries and independent output gate");
        for (std::size_t pair = 0; pair < 3; ++pair) {
            const auto& actual = map.output_ranges[pair];
            const auto& want = expected[family * 3 + pair];
            require(actual.offset == mapping.offset + want.offset && actual.register_start == want.register_start &&
                    actual.register_count == want.register_count && actual.source_double_start == want.source_double_start &&
                    actual.source_double_count == want.source_double_count && actual.source_double_stride == want.source_double_stride &&
                    actual.destination_word_start == want.destination_word_start &&
                    actual.destination_word_count == want.destination_word_count,
                    "ordered duplicate/gapped PRSI pairs retain family-specific double/word units without uint32 wrap");
        }
    }
    borrowed(shader, mapping.raw, "three-map PRSI body borrowed"); borrowed(shader, mapping.header, "three-map PRSI header borrowed");

    const auto empty_payload = words({0xffffffff,7,0x80000000,0,1,0,0,0,0});
    const auto empty_bytes = shader_comment(prsi, empty_payload);
    const auto empty = load_d3d9_shader(empty_bytes);
    const auto& empty_mapping = empty.prsi_records.at(0);
    require(empty_payload.size() == 36 && empty_mapping.raw.bytes.size() == 36 &&
            empty_mapping.structure_complete && empty_mapping.mapping_complete && empty.streams[0].mapping_complete &&
            empty_mapping.end_offset == empty_mapping.offset + 36 && empty_mapping.header.size() == 6 &&
            empty_mapping.header.bytes.size() == 24 && empty_mapping.header.offset == empty_mapping.offset &&
            empty_mapping.header.offset + empty_mapping.header.bytes.size() == empty_mapping.output_maps[0].count_offset &&
            empty_mapping.unassigned_tail.size() == 0 && empty.unknown_records.empty(),
            "all-empty PRSI body is exactly six header words and three count words");
    constexpr std::array<std::array<std::uint32_t,2>,3> empty_windows{{{0xffffffff,0},{7,1},{0x80000000,0}}};
    for (std::size_t i = 0; i < wire.size(); ++i) {
        const auto& map = empty_mapping.output_maps[i];
        require(map.register_set == wire[i] && map.raw_window_tokens == empty_windows[i] &&
                map.output_enabled == (i == 1) && map.count_offset == empty_mapping.offset + 24 + 4 * i &&
                map.end_offset == map.count_offset + 4 && map.range_count == 0 && map.output_ranges.empty(),
                "empty map consumes its count word even with an enabled output gate");
    }
    borrowed(empty, empty_mapping.header, "empty PRSI six-word header borrowed");
    auto suffixed_payload = empty_payload;
    for (const auto value : {0u,end,0xdeadbeefu}) u32(suffixed_payload, value);
    const auto suffixed_bytes = shader_comment(prsi, suffixed_payload);
    const auto suffixed = load_d3d9_shader(suffixed_bytes);
    const auto& suffixed_mapping = suffixed.prsi_records.at(0);
    require(suffixed_mapping.structure_complete && !suffixed_mapping.mapping_complete &&
            !suffixed.streams[0].mapping_complete && suffixed_mapping.end_offset == suffixed_mapping.offset + 36 &&
            suffixed_mapping.raw.bytes.size() == 48 && suffixed_mapping.unassigned_tail.offset == suffixed_mapping.end_offset &&
            suffixed_mapping.unassigned_tail.size() == 3 && suffixed_mapping.unassigned_tail[0] == 0 &&
            suffixed_mapping.unassigned_tail[1] == end && suffixed_mapping.unassigned_tail[2] == 0xdeadbeef &&
            suffixed.unknown_records.size() == 1 &&
            suffixed.unknown_records[0].offset == suffixed_mapping.end_offset &&
            suffixed.unknown_records[0].raw.bytes.data() == suffixed_mapping.unassigned_tail.bytes.data() &&
            suffixed.unknown_records[0].raw.bytes.size() == 12,
            "even zero/END-looking words after the third map are a genuine retained unknown suffix");
    borrowed(suffixed, suffixed_mapping.unassigned_tail, "genuine PRSI suffix borrowed");

    auto expression = words({0x46580200});
    const auto literal_base = comment(expression, clit, words({1,0,0x3ff00000,0xabcdef01}));
    comment(expression, prsi, empty_payload);
    const auto clit_tail = load_d3d9_shader(expression);
    require(clit_tail.prsi_records.at(0).structure_complete && clit_tail.prsi_records[0].mapping_complete &&
            !clit_tail.streams[0].mapping_complete && clit_tail.literal_tables.at(0).bits(0) == 0x3ff0000000000000ull &&
            clit_tail.literal_tables[0].unassigned_tail.offset == literal_base + 12 &&
            clit_tail.literal_tables[0].unassigned_tail.size() == 1 &&
            clit_tail.literal_tables[0].unassigned_tail[0] == 0xabcdef01 &&
            clit_tail.unknown_records.size() == 1 && clit_tail.unknown_records[0].offset == literal_base + 12 &&
            clit_tail.unknown_records[0].raw.size() == 1 && clit_tail.unknown_records[0].raw[0] == 0xabcdef01,
            "CLIT suffix independently qualifies stream mapping without qualifying complete PRSI maps");
}

Bytes deep_table(unsigned depth) {
    auto b = words({28,0,0xfffe0200,1,28,0,0}); b.resize(48);
    patch16(b, 32, 2); patch16(b, 36, 1); patch32(b, 40, 48);
    for (unsigned i = 0; i < depth; ++i) {
        const auto at = b.size(); type(b, 5, 0, 1, 1, 1, 1, static_cast<unsigned>(at + 16));
        u32(b, 0); u32(b, static_cast<std::uint32_t>(at + 24));
    }
    type(b, 0, 3, 1, 1, 1); return b;
}
void rejection_boundaries() {
    for (const auto& bad : std::array<Bytes, 9>{Bytes{}, Bytes{1,2,3}, words({0x12340200,end}), words({0xfffe0400,end}),
             words({0xffff0400,end}), words({0xfffe0200}), words({0xfffe0200,0x7ffffffe}),
             words({0xfffe0101,0x1234,end}), words({0xfffe0200,0x00000032,end})})
        rejects(bad, "root size/version/END/comment/opcode boundary");
    rejects(words({0xfffe0200,0x01000001,dst(),end}), "encoded instruction too short");
    rejects(words({0xfffe0200,0x03000001,dst(),src(),src(),end}), "encoded instruction unassigned operand tail");
    rejects(words({0xfffe0200,0x02000001,dst(),0x20e40000,end}), "source parameter bit required");
    rejects(words({0xfffe0200,0x02000001,0x000f0000,src(),end}), "destination parameter bit required");
    rejects(words({0xfffe0200,0x02000001,dst(),src()|0x2000,end}), "relative token bounded by instruction extent");
    rejects(words({0xfffe0200,0x03000001,dst(),src()|0x2000,0x30000000,end}), "relative parameter bit required");
    rejects(words({0xfffe0200,0x03000001,dst(),src()|0x2000,src(1),end}), "relative register class must be address or loop");
    rejects(words({0xfffe0200,0x03000001,dst(),src()|0x2000,src(3)|0x2000,end}), "recursive relative token rejected");
    rejects(words({0xffff0200,0x02000001,dst(),src()|0x2000,end}), "PS2 relative source unsupported");
    rejects(words({0xfffe0101,1,dst()|0x2000,src(),end}), "VS1 relative destination unsupported");
    rejects(words({0xfffe0300,0x12000001,dst(),src(),end}), "missing predicate cannot consume ordinary source");
    rejects(words({0xfffe0300,0x13000001,dst(),src(0),src(),end}), "predicate register class required");
    rejects(words({0xfffe0300,0x13000001,dst(),reg(19,0,0)&0x7fffffff,src(),end}), "predicate parameter bit required");
    rejects(words({0xfffe0101,0x10000001,dst(),src(),end}), "SM1 predication unsupported");
    rejects(words({0xfffe0300,0x02000001,dst(),reg(1,0,15u<<24),end}), "unknown source modifier rejected");
    rejects(words({0xfffe0300,0x02000001,reg(0,0,8u<<20),src(),end}), "unknown destination modifier rejected");
    rejects(words({0xfffe0300,0x02000001,dst(),src(31),end}), "unknown register class rejected");
    rejects(words({0x46580200,1,dst(),src(),end}), "expression non-comment record cannot be guessed");
    rejects(words({0x54580100,0x01000001,dst(),end}), "preshader non-comment record cannot be guessed");
    for (const auto version : {0x46580000u,0x46580100u,0x46580202u,0x46580300u,0x4658ffffu})
        rejects(shader_comment(fxlc,words({0}),version), "expression root requires one of two exact source version tokens");
    const auto f = table();
    auto bad = f.bytes; patch32(bad, 0, 24); rejects(shader_comment(ctab,bad), "CTAB fixed header size");
    bad = f.bytes; patch32(bad, 12, 262145); rejects(shader_comment(ctab,bad), "CTAB record count budget");
    bad = f.bytes; patch32(bad, 16, static_cast<std::uint32_t>(bad.size()-4)); rejects(shader_comment(ctab,bad), "CTAB declaration extent");
    bad = f.bytes; patch32(bad, f.outer_members+4, static_cast<std::uint32_t>(f.outer));
    rejects(shader_comment(ctab,bad), "CTAB cycle rejected through active type path");
    rejects(shader_comment(ctab,deep_table(33)), "CTAB nested type depth budget");
    bad = f.bytes; patch16(bad, f.outer+10, 65535); rejects(shader_comment(ctab,bad), "CTAB member count extent");
    bad = f.bytes; patch32(bad, 44, static_cast<std::uint32_t>(bad.size()-4)); rejects(shader_comment(ctab,bad), "CTAB defaults full recursive extent");
    bad = f.bytes; patch16(bad, f.outer+8, 65535); rejects(shader_comment(ctab,bad), "CTAB array layout cannot bypass default bounds");
    bad = f.bytes; patch32(bad, 4, static_cast<std::uint32_t>(bad.size())); rejects(shader_comment(ctab,bad), "CTAB string pointer bounded");
    bad = f.bytes; patch32(bad, 4, static_cast<std::uint32_t>(bad.size()-4));
    for (std::size_t i = bad.size()-4; i < bad.size(); ++i) bad[i] = 'x';
    rejects(shader_comment(ctab,bad), "CTAB unterminated string rejected within section, not outer END");
    rejects(shader_comment(clit,words({1,0})), "CLIT double requires both words");
    rejects(shader_comment(clit,words({262145})), "CLIT count budget");
    rejects(shader_comment(fxlc,words({262145})), "FXLC instruction count budget");
    rejects(shader_comment(fxlc,words({1,0x10000001,1,0,1,0})), "FXLC output extent required");
    for (const auto table : {0u,10u,0xffffffffu})
        rejects(shader_comment(fxlc,words({1,0x10000001,1,0,table,13,0,4,13})), "FXLC terminal source table must be1..9");
    for (const auto table : {0u,1u,2u,3u,8u,9u,10u,0xffffffffu})
        rejects(shader_comment(fxlc,words({1,0x10000001,1,0,1,13,0,table,13})), "FXLC destination table must be4..7");
    for (const auto count : {1u,2u,0xffffffffu})
        rejects(shader_comment(fxlc,words({1,0x10000001,1,0,1,13,count,7,13,4,13})), "FXLC destination relative count must be zero");
    for (unsigned forbidden_pair = 0; forbidden_pair < 3; ++forbidden_pair) {
        auto chain = words({1,0x10000001,1,3,7,13,5,17,2,0xffffffff,1,13,0,4,13});
        patch32(chain, 16 + forbidden_pair * 8, 9);
        rejects(shader_comment(fxlc,chain), "FXLC every relative pair rejects table9, not just its first pair");
    }
    const auto full_chain = words({1,0x10000001,1,3,7,13,5,17,2,0xffffffff,1,13,0,4,13});
    for (std::size_t length = 12; length < full_chain.size(); length += 4) {
        auto truncated = full_chain; truncated.resize(length);
        rejects(shader_comment(fxlc,truncated), "FXLC relative count/pairs/terminal/destination are pre-read bounded by their own comment");
    }
    for (const auto count : {262145u,0x80000000u,0xffffffffu}) {
        rejects(shader_comment(fxlc,words({count})), "FXLC unsigned instruction count budget/extent before allocation");
        rejects(shader_comment(fxlc,words({1,0x10000001,count,0,1,13,0,4,13})), "FXLC unsigned source count budget/extent before allocation");
        rejects(shader_comment(fxlc,words({1,0x10000001,1,count,7,13,1,13,0,4,13})), "FXLC unsigned relative count budget/extent before allocation");
    }
    auto counted = program(); patch32(counted, 0, 4); rejects(shader_comment(fxlc,counted), "FXLC tail becomes invalid only when declared executable");
    rejects(shader_comment(prsi,words({0,0,0,0,0,0})), "PRSI first float count word required");
    rejects(shader_comment(prsi,words({0,0,0,0,0,0,0})), "PRSI bool count word required even for empty float map");
    rejects(shader_comment(prsi,words({0,0,0,0,0,0,0,0})), "PRSI int count word required even for two empty maps");
    for (unsigned family = 0; family < 3; ++family) {
        auto prefix = words({0,0,0,0,0,0});
        for (unsigned preceding = 0; preceding < family; ++preceding) u32(prefix, 0);
        auto pair_missing = prefix; u32(pair_missing, 1);
        rejects(shader_comment(prsi,pair_missing), "each PRSI family bounds its first complete pair");
        u32(pair_missing, 3);
        rejects(shader_comment(prsi,pair_missing), "each PRSI family rejects a pair missing its count word");
        auto second_pair_missing = prefix;
        for (const auto value : {2u,3u,4u,5u}) u32(second_pair_missing, value);
        rejects(shader_comment(prsi,second_pair_missing), "each PRSI family bounds every declared pair, not just the first");
        for (const auto count : {262145u,0x80000000u,0xffffffffu}) {
            auto overflowing = prefix; u32(overflowing, count);
            rejects(shader_comment(prsi,overflowing), "each PRSI family rejects budget/byte-extent count overflow before allocation");
        }
    }
    rejects(shader_comment(pres,words({0x54580100,0x7ffffffe})), "nested PRES cannot escape its declared section");
}
} // namespace

int main() {
    try {
        versions_and_grammar(); register_and_literal_bits(); ctab_layouts(); preshader_graph();
        preshader_structural_grammar(); prsi_maps(); rejection_boundaries();
        std::cout << "D3D9 shader synthetic consumer tests passed\n"; return 0;
    } catch (const std::exception& error) {
        std::cerr << "D3D9 shader test: " << error.what() << '\n'; return 1;
    }
}
