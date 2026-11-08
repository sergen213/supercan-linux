#include "d3d9_shader.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace supercan {
namespace {
[[noreturn]] void fail(std::size_t offset, std::string_view reason) {
    throw std::runtime_error("D3D9 bytecode at byte " + std::to_string(offset) + ": " + std::string(reason));
}
void require(bool condition, std::size_t offset, std::string_view reason) {
    if (!condition) fail(offset, reason);
}
struct Budget {
    std::size_t nodes, string_bytes;
    void node(std::size_t offset) {
        require(nodes != 0, offset, "aggregate record budget exceeded"); --nodes;
    }
    void strings(std::size_t bytes, std::size_t offset) {
        require(bytes <= string_bytes, offset, "aggregate string work budget exceeded"); string_bytes -= bytes;
    }
};
struct Reader {
    std::span<const std::uint8_t> bytes;
    std::size_t base;
    Budget& budget;
    void check(std::size_t offset, std::size_t size) const {
        require(offset <= bytes.size() && size <= bytes.size() - offset, base + offset, "extent outside section");
    }
    void count(std::size_t offset, std::uint64_t count, std::size_t stride) const {
        require(offset <= bytes.size() && count <= (bytes.size() - offset) / stride, base + offset, "count outside section");
    }
    std::uint16_t half(std::size_t offset) const {
        check(offset, 2);
        const std::uint32_t value = std::uint32_t(bytes[offset]) | (std::uint32_t(bytes[offset + 1]) << 8);
        return static_cast<std::uint16_t>(value); // Exactly two bytes: value is bounded to 0xffff.
    }
    std::uint32_t word(std::size_t offset) const {
        check(offset, 4);
        return std::uint32_t(bytes[offset]) | (std::uint32_t(bytes[offset + 1]) << 8) |
            (std::uint32_t(bytes[offset + 2]) << 16) | (std::uint32_t(bytes[offset + 3]) << 24);
    }
    D3d9Words view(std::size_t offset, std::size_t size) const {
        check(offset, size); require(size % 4 == 0, base + offset, "partial DWORD extent");
        return {base + offset, bytes.subspan(offset, size)};
    }
    Reader sub(std::size_t offset, std::size_t size) const {
        check(offset, size); return {bytes.subspan(offset, size), base + offset, budget};
    }
};
std::uint64_t add(std::uint64_t a, std::uint64_t b, std::size_t offset) {
    require(b <= std::numeric_limits<std::uint64_t>::max() - a, offset, "CTAB layout addition overflow"); return a + b;
}
std::uint64_t multiply(std::uint64_t a, std::uint64_t b, std::size_t offset) {
    require(a == 0 || b <= std::numeric_limits<std::uint64_t>::max() / a, offset, "CTAB layout multiplication overflow"); return a * b;
}
constexpr std::array<std::string_view, 49> names0 = {
    "nop", "mov", "add", "sub", "mad", "mul", "rcp", "rsq", "dp3", "dp4", "min", "max", "slt", "sge", "exp", "log", "lit", "dst", "lrp", "frc", "m4x4", "m4x3", "m3x4", "m3x3", "m3x2", "call", "callnz", "loop", "ret", "endloop", "label", "dcl", "pow", "crs", "sgn", "abs", "nrm", "sincos", "rep", "endrep", "if", "ifc", "else", "endif", "break", "breakc", "mova", "defb", "defi"};
constexpr std::array<std::string_view, 33> names64 = {
    "texcoord", "texkill", "tex", "texbem", "texbeml", "texreg2ar", "texreg2gb", "texm3x2pad", "texm3x2tex", "texm3x3pad", "texm3x3tex", "texm3x3diff", "texm3x3spec", "texm3x3vspec", "expp", "logp", "cnd", "def", "texreg2rgb", "texdp3tex", "texm3x2depth", "texdp3", "texm3x3", "texdepth", "cmp", "bem", "dp2add", "dsx", "dsy", "texldd", "setp", "texldl", "breakp"};
struct Roles {
    std::array<D3d9OperandRole, 6> values{};
    std::uint8_t count{};
};
Roles roles(std::uint16_t opcode, const D3d9Stream& stream, std::size_t offset) {
    using R = D3d9OperandRole;
    Roles result;
    auto source = [&](unsigned n, bool destination = true) {
        if (destination) result.values[result.count++] = R::destination;
        while (n--) result.values[result.count++] = R::source;
    };
    switch (opcode) {
    case 31: result.values[0] = R::declaration; result.values[1] = R::destination; result.count = 2; break;
    case 47: case 48: case 81:
        result.values[0] = R::destination; result.count = opcode == 47 ? 2 : 5;
        std::fill(result.values.begin() + 1, result.values.begin() + result.count,
            opcode == 47 ? R::boolean_literal : opcode == 48 ? R::integer_literal : R::float_literal); break;
    case 0: case 28: case 29: case 39: case 42: case 43: case 44: case 0xfffd: break;
    case 25: case 30: case 38: case 40: case 96: source(1, false); break;
    case 26: case 27: case 41: case 45: source(2, false); break;
    case 64: case 66:
        source(stream.major == 1 ? (stream.minor < 4 ? 0 : 1) : (opcode == 66 ? 2 : 1)); break;
    case 65: case 87: source(0); break;
    case 34: case 37: source(stream.major >= 3 ? 1 : 3); break;
    case 93: source(4); break;
    case 4: case 18: case 80: case 88: case 90: source(3); break;
    case 2: case 3: case 5: case 8: case 9: case 10: case 11: case 12: case 13: case 17:
    case 20: case 21: case 22: case 23: case 24: case 32: case 33: case 76: case 89: case 94: case 95: source(2); break;
    case 1: case 6: case 7: case 14: case 15: case 16: case 19: case 35: case 36: case 46:
    case 67: case 68: case 69: case 70: case 71: case 72: case 73: case 74: case 75: case 77:
    case 78: case 79: case 82: case 83: case 84: case 85: case 86: case 91: case 92: source(1); break;
    default: fail(offset, "unsupported GPU opcode");
    }
    return result;
}
std::string_view opcode_name(std::uint16_t opcode) {
    if (opcode < names0.size()) return names0[opcode];
    if (opcode >= 64 && std::size_t(opcode - 64) < names64.size()) return names64[std::size_t(opcode - 64)];
    return "phase";
}
D3d9Register reg(std::uint32_t token, std::size_t offset, bool destination) {
    D3d9Register r;
    r.offset = offset; r.token = token; r.type = ((token >> 28) & 7) | ((token >> 8) & 0x18);
    r.index = token & 0x7ff; r.relative = (token & 0x2000) != 0; r.parameter_bit = (token & 0x80000000) != 0;
    require(r.parameter_bit, offset, "register missing parameter bit");
    require(r.type < 20, offset, "unsupported register class");
    r.is_constant = r.type == 2 || (r.type >= 11 && r.type <= 13);
    if (r.is_constant) r.constant_index = r.index + (r.type == 2 ? 0 : (r.type - 10) * 2048);
    if (destination) {
        r.write_mask = (token >> 16) & 15; r.destination_modifier = (token >> 20) & 15;
        r.destination_shift_bits = (token >> 24) & 15;
        r.destination_shift = r.destination_shift_bits < 8 ? r.destination_shift_bits : r.destination_shift_bits - 16;
        require((r.destination_modifier & 8) == 0, offset, "unsupported destination modifier");
    } else {
        r.swizzle_bits = (token >> 16) & 255; r.source_modifier = (token >> 24) & 15;
        require(r.source_modifier < 14, offset, "unsupported source modifier");
        for (unsigned i = 0; i < 4; ++i) r.swizzle[i] = (r.swizzle_bits >> (i * 2)) & 3;
    }
    return r;
}
struct PresOpcode { std::string_view name; unsigned inputs; };
PresOpcode pres_opcode(unsigned opcode, unsigned inputs) {
    switch (opcode) {
    case 0: return {"nop", 0}; case 0x100: return {"mov", 1}; case 0x101: return {"neg", 1};
    case 0x103: return {"rcp", 1}; case 0x104: return {"frc", 1}; case 0x105: return {"exp", 1};
    case 0x106: return {"log", 1}; case 0x107: return {"rsq", 1}; case 0x108: return {"sin", 1};
    case 0x109: return {"cos", 1}; case 0x10a: return {"asin", 1}; case 0x10b: return {"acos", 1};
    case 0x10c: return {"atan", 1}; case 0x200: return {"min", 2}; case 0x201: return {"max", 2};
    case 0x202: return {"lt", 2}; case 0x203: return {"ge", 2}; case 0x204: return {"add", 2};
    case 0x205: return {"mul", 2}; case 0x206: return {"atan2", 2}; case 0x208: return {"div", 2};
    case 0x300: return {"cmp", 3}; case 0x500: return {"dot", 2};
    case 0x70e: if (inputs == 6 || inputs == 8) return {"d3ds_dotswiz", inputs}; break;
    default: break;
    }
    return {"unknown", 0};
}
class Parser {
public:
    explicit Parser(std::span<const std::uint8_t> bytes)
        : budget_{std::min<std::size_t>(262144, bytes.size() * 4 + 128), bytes.size() * 8 + 128} { result_.source = bytes; }
    D3d9Shader parse() {
        stream({result_.source, 0, budget_}, 0, false, 0);
        return std::move(result_);
    }
private:
    Budget budget_;
    D3d9Shader result_;
    void unknown(std::size_t stream_id, D3d9Words raw, std::string_view reason) {
        budget_.node(raw.offset); result_.unknown_records.push_back({raw.offset, stream_id, reason, raw});
        result_.streams[stream_id].mapping_complete = false;
    }
    D3d9ConstantTable ctab(const Reader& r, std::size_t stream_id) {
        D3d9ConstantTable table;
        table.offset = r.base; table.stream = stream_id; table.header_size = r.word(0);
        require(table.header_size == 28, r.base, "invalid CTAB header size");
        table.version = r.word(8); const auto count = r.word(12), info = r.word(16);
        table.constant_info_offset = r.base + info; table.flags = r.word(20);
        r.count(info, count, 20);
        std::unordered_map<std::uint32_t, D3d9String> strings;
        auto string = [&](std::uint32_t offset) {
            if (offset == 0) return D3d9String{};
            const auto found = strings.find(offset); if (found != strings.end()) return found->second;
            r.check(offset, 1);
            std::size_t end = offset;
            while (end < r.bytes.size() && r.bytes[end]) { r.budget.strings(1, r.base + end); ++end; }
            require(end < r.bytes.size(), r.base + offset, "unterminated CTAB string");
            D3d9String value{r.base + offset, std::string_view(reinterpret_cast<const char*>(r.bytes.data() + offset), end - offset), true};
            strings.emplace(offset, value); return value;
        };
        table.creator = string(r.word(4)); table.target = string(r.word(24));
        struct TypeIndex { std::size_t index; bool active; };
        std::unordered_map<std::uint32_t, TypeIndex> types;
        auto type = [&](auto&& self, std::uint32_t offset, unsigned depth) -> std::size_t {
            r.budget.node(r.base + offset); require(depth <= 32, r.base + offset, "CTAB nesting depth exceeded");
            const auto found = types.find(offset);
            if (found != types.end()) {
                require(!found->second.active, r.base + offset, "cyclic CTAB type"); return found->second.index;
            }
            r.check(offset, 16);
            D3d9CtabType t;
            t.offset = r.base + offset; t.raw = r.view(offset, 16); t.type_class = r.half(offset); t.type = r.half(offset + 2);
            t.rows = r.half(offset + 4); t.columns = r.half(offset + 6); t.elements = r.half(offset + 8);
            t.member_count = r.half(offset + 10); const auto member_info = r.word(offset + 12);
            t.member_info_offset = member_info ? r.base + member_info : 0;
            r.count(member_info, t.member_count, 8);
            const std::size_t index = table.types.size(); types.emplace(offset, TypeIndex{index, true});
            t.member_begin = table.members.size();
            require(t.member_count <= r.budget.nodes, t.offset, "CTAB member budget exceeded");
            table.members.resize(table.members.size() + t.member_count); table.types.push_back(t);
            if (t.type_class > 5 || t.type > 19) unknown(stream_id, t.raw, "unsupported CTAB class/type; raw retained");
            for (std::size_t i = 0; i < t.member_count; ++i) {
                r.budget.node(t.offset);
                const auto at = member_info + i * 8;
                D3d9CtabMember member;
                member.offset = r.base + at; member.name = string(r.word(at)); member.type = self(self, r.word(at + 4), depth + 1);
                table.members[t.member_begin + i] = member;
            }
            for (unsigned set = 0; set < 4; ++set) {
                D3d9CtabLayout layout;
                layout.supported = t.type_class <= 5 && t.type <= 19;
                std::uint64_t registers = 0, words = 0;
                if (t.type_class == 5) {
                    for (std::size_t i = 0; i < t.member_count; ++i) {
                        auto& member = table.members[t.member_begin + i];
                        const auto& child = table.types[member.type].layouts[set];
                        member.register_offset[set] = registers; member.default_word_offset[set] = words;
                        registers = add(registers, child.register_span, t.offset); words = add(words, child.default_word_span, t.offset);
                        layout.supported = layout.supported && child.supported;
                    }
                } else if (set == 0 && t.type_class <= 3) {
                    registers = words = std::uint64_t(t.rows) * t.columns;
                } else if ((set == 1 || set == 2) && t.type_class <= 3) {
                    registers = t.type_class < 2 ? (t.type_class == 1 ? 1 : std::uint64_t(t.rows) * t.columns) : (t.type_class == 2 ? t.rows : t.columns);
                    words = (t.type_class == 3 ? t.columns : t.rows) * 4u;
                } else if (set == 3 && t.type_class == 4) {
                    registers = 1; words = std::uint64_t(t.rows) * t.columns;
                } else layout.supported = false;
                layout.element_register_stride = registers; layout.element_default_word_stride = words;
                const auto elements = std::max<unsigned>(1, t.elements);
                layout.register_span = multiply(registers, elements, t.offset); layout.default_word_span = multiply(words, elements, t.offset);
                table.types[index].layouts[set] = layout;
            }
            types.at(offset).active = false; return index;
        };
        require(count <= r.budget.nodes, r.base + info, "CTAB constant budget exceeded");
        table.constants.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            const auto at = info + i * 20; r.budget.node(r.base + at);
            D3d9Constant c;
            c.offset = r.base + at; c.raw = r.view(at, 20); c.name = string(r.word(at));
            c.register_set = r.half(at + 4); c.register_index = r.half(at + 6); c.register_count = r.half(at + 8); c.reserved = r.half(at + 10);
            c.type = type(type, r.word(at + 12), 0);
            const auto default_offset = r.word(at + 16); c.has_defaults = default_offset != 0;
            const bool supported = c.register_set < 4 && table.types[c.type].layouts[c.register_set].supported;
            if (!supported) unknown(stream_id, c.raw, "unsupported CTAB register mapping; no layout inferred");
            if (c.has_defaults) {
                if (supported) {
                    const auto words = table.types[c.type].layouts[c.register_set].default_word_span;
                    r.count(default_offset, words, 4); c.defaults = r.view(default_offset, static_cast<std::size_t>(words) * 4);
                } else {
                    r.check(default_offset, 0); c.defaults = r.view(default_offset, 0);
                    unknown(stream_id, c.defaults, "CTAB default extent unknown for unsupported layout");
                }
            }
            table.constants.push_back(c);
        }
        return table;
    }
    D3d9PresRegister pres_register(const Reader& r, std::size_t at) {
        D3d9PresRegister reg;
        reg.offset = r.base + at; reg.table = r.word(at); reg.encoded_component_offset = r.word(at + 4);
        return reg;
    }
    D3d9PresProgram fxlc(const Reader& r, std::size_t stream_id) {
        D3d9PresProgram program;
        program.offset = r.base; program.stream = stream_id; program.declared_instruction_count = r.word(0);
        r.count(4, program.declared_instruction_count, 20);
        require(program.declared_instruction_count <= budget_.nodes, r.base, "FXLC instruction budget exceeded");
        program.instructions.reserve(program.declared_instruction_count);
        std::size_t at = 4;
        auto operand = [&](bool destination) {
            r.budget.node(r.base + at); const auto start = at;
            D3d9PresOperand op; op.offset = r.base + at;
            op.relative_count = r.word(at); at += 4;
            if (destination) require(op.relative_count == 0, op.offset, "FXLC destination relative count must be zero");
            r.count(at, std::uint64_t(op.relative_count) + 1, 8);
            require(op.relative_count <= budget_.nodes, op.offset, "FXLC relative-chain budget exceeded");
            op.relative_begin = program.relative_registers.size();
            for (std::uint32_t i = 0; i < op.relative_count; ++i) {
                r.budget.node(r.base + at);
                const auto relative = pres_register(r, at);
                require(relative.table != 9, relative.offset, "FXLC relative table9 is invalid");
                if (relative.table < 1 || relative.table > 7)
                    unknown(stream_id, r.view(at, 8), "FXLC register table has no proven execution addressing");
                program.relative_registers.push_back(relative); at += 8;
            }
            op.reg = pres_register(r, at);
            if (destination) require(op.reg.table >= 4 && op.reg.table <= 7, op.reg.offset, "FXLC destination table must be4..7");
            else require(op.reg.table >= 1 && op.reg.table <= 9, op.reg.offset, "FXLC source table must be1..9");
            if (op.reg.table == 8)
                unknown(stream_id, r.view(at, 8), "FXLC register table has no proven execution addressing");
            at += 8; op.raw = r.view(start, at - start); return op;
        };
        for (std::uint32_t i = 0; i < program.declared_instruction_count; ++i) {
            r.budget.node(r.base + at); const auto start = at;
            D3d9PresInstruction ins;
            ins.offset = r.base + at; ins.token = r.word(at); const auto inputs = r.word(at + 4); at += 8;
            ins.opcode = (ins.token >> 20) & 0x7ff; ins.component_count = ins.token & 0xfffff;
            const auto known = pres_opcode(ins.opcode, inputs);
            r.count(at, std::uint64_t(inputs) + 1, 12);
            ins.name = known.name; ins.input_begin = program.inputs.size(); ins.input_count = inputs;
            ins.scalar_first_input = (ins.token & 0x80000000) != 0; ins.all_components_reduction = ins.opcode == 0x500;
            if (ins.opcode == 0x70e && (inputs == 6 || inputs == 8)) ins.dotswiz_dimension = inputs == 6 ? 3 : 4;
            for (std::uint32_t j = 0; j < inputs; ++j) program.inputs.push_back(operand(false));
            ins.output = operand(true); ins.end_offset = r.base + at; ins.raw = r.view(start, at - start);
            if (known.name == "unknown") unknown(stream_id, ins.raw, "FXLC opcode has no known execution semantics");
            else if (inputs != known.inputs) unknown(stream_id, ins.raw, "FXLC declared input count differs from known opcode profile");
            program.instructions.push_back(ins);
        }
        program.end_offset = r.base + at; program.unexecuted_tail = r.view(at, r.bytes.size() - at); return program;
    }
    D3d9LiteralTable clit(const Reader& r, std::size_t stream_id) {
        D3d9LiteralTable table;
        table.offset = r.base; table.stream = stream_id; table.declared_count = r.word(0); r.count(4, table.declared_count, 8);
        const std::size_t size = std::size_t(table.declared_count) * 8;
        table.literal_words = r.view(4, size); table.unassigned_tail = r.view(4 + size, r.bytes.size() - 4 - size);
        if (table.unassigned_tail.size()) unknown(stream_id, table.unassigned_tail, "CLIT words outside declared literal count");
        return table;
    }
    D3d9Prsi prsi(const Reader& r, std::size_t stream_id) {
        D3d9Prsi record;
        record.offset = r.base; record.stream = stream_id;
        record.raw = r.view(0, r.bytes.size()); record.header = r.view(0, 24);
        std::size_t at = 24;
        for (std::size_t family = 0; family < record.output_maps.size(); ++family) {
            auto& map = record.output_maps[family];
            map.register_set = static_cast<D3d9PrsiRegisterSet>(family);
            map.raw_window_tokens = {record.header[family], record.header[family + 3]};
            map.output_enabled = map.raw_window_tokens[1] != 0;
            map.count_offset = r.base + at; map.range_count = r.word(at); at += 4;
            r.count(at, map.range_count, 8);
            require(map.range_count <= budget_.nodes, map.count_offset, "PRSI range budget exceeded");
            map.output_ranges.reserve(map.range_count);
            const bool boolean = map.register_set == D3d9PrsiRegisterSet::boolean;
            const std::uint64_t components = boolean ? 1 : 4;
            for (std::uint32_t i = 0; i < map.range_count; ++i) {
                budget_.node(r.base + at);
                D3d9PrsiRange range;
                range.offset = r.base + at; range.register_start = r.word(at); range.register_count = r.word(at + 4);
                range.source_double_start = std::uint64_t(range.register_start) * 4;
                range.source_double_count = std::uint64_t(range.register_count) * components;
                range.source_double_stride = boolean ? 4 : 1;
                range.destination_word_start = std::uint64_t(range.register_start) * components;
                range.destination_word_count = std::uint64_t(range.register_count) * components;
                map.output_ranges.push_back(range); at += 8;
            }
            map.end_offset = r.base + at;
        }
        record.end_offset = r.base + at; record.unassigned_tail = r.view(at, r.bytes.size() - at);
        record.structure_complete = true; record.mapping_complete = record.unassigned_tail.size() == 0;
        if (!record.mapping_complete) unknown(stream_id, record.unassigned_tail, "PRSI words after all three maps have unidentified semantics");
        return record;
    }
    D3d9Instruction instruction(const Reader& r, std::size_t& at, std::size_t stream_id) {
        const auto& s = result_.streams[stream_id]; const auto start = at;
        D3d9Instruction ins;
        ins.offset = r.base + at; ins.stream = stream_id; ins.token = r.word(at); at += 4;
        ins.opcode = ins.token & 0xffff; ins.name = opcode_name(ins.opcode);
        auto args = roles(ins.opcode, s, ins.offset);
        ins.control_bits = (ins.token >> 16) & 255; ins.predicated = (ins.token & 0x10000000) != 0;
        ins.coissue = (ins.token & 0x40000000) != 0;
        if (ins.opcode == 66) { ins.texture_project = (ins.control_bits & 1) != 0; ins.texture_bias = (ins.control_bits & 2) != 0; }
        if (ins.predicated) {
            require(s.major >= 2, ins.offset, "predication undefined for SM1");
            require(args.count < args.values.size(), ins.offset, "predicate operand capacity exceeded");
            const auto position = args.count && args.values[0] == D3d9OperandRole::destination ? 1 : 0;
            std::move_backward(args.values.begin() + position, args.values.begin() + args.count, args.values.begin() + args.count + 1);
            args.values[position] = D3d9OperandRole::predicate; ++args.count;
        }
        const auto words = s.major >= 2 ? (ins.token >> 24) & 15 : args.count;
        r.count(at, words, 4); const auto end = at + words * 4;
        for (unsigned i = 0; i < args.count; ++i) {
            require(at < end, r.base + at, "operand exceeds encoded instruction extent");
            D3d9Operand op;
            op.offset = r.base + at; op.token = r.word(at); op.role = args.values[i]; at += 4;
            if (op.role == D3d9OperandRole::declaration) {
                op.usage = op.token & 15; op.usage_index = (op.token >> 16) & 15; op.texture_type = (op.token >> 27) & 15;
                require(op.usage < 14 && op.texture_type <= 4, op.offset, "unsupported declaration semantic");
            } else if (op.role == D3d9OperandRole::destination || op.role == D3d9OperandRole::source || op.role == D3d9OperandRole::predicate) {
                op.reg = reg(op.token, op.offset, op.role == D3d9OperandRole::destination);
                if (op.role == D3d9OperandRole::predicate) require(op.reg.type == 19, op.offset, "predicate operand must use predicate register");
                if (op.reg.relative) {
                    if ((s.stage == D3d9Stage::vertex && s.major >= 2) || (s.stage == D3d9Stage::pixel && s.major >= 3)) {
                        require(at < end, r.base + at, "relative register exceeds instruction extent");
                        op.relative_register = reg(r.word(at), r.base + at, false); at += 4; op.has_relative_register = true;
                        require((op.relative_register.type == 3 || op.relative_register.type == 15) && !op.relative_register.relative,
                            op.relative_register.offset, "unsupported relative register");
                    } else if (s.stage == D3d9Stage::vertex && s.major == 1 && op.role == D3d9OperandRole::source) {
                        op.implicit_relative_register = true; op.relative_register.type = 3;
                    } else fail(op.offset, "relative addressing undefined for version/role");
                }
            }
            ins.operands[ins.operand_count++] = op;
        }
        require(at == end, r.base + at, "encoded operand extent exceeds known grammar");
        ins.end_offset = r.base + end; ins.raw = r.view(start, end - start); return ins;
    }
    std::size_t stream(const Reader& r, std::size_t parent, bool has_parent, unsigned depth) {
        budget_.node(r.base); require(depth <= 32, r.base, "PRES nesting depth exceeded");
        require(r.bytes.size() >= 4 && r.bytes.size() % 4 == 0, r.base, "stream requires whole DWORDs");
        D3d9Stream s;
        s.offset = r.base; s.raw = r.view(0, r.bytes.size()); s.version_token = r.word(0);
        s.major = (s.version_token >> 8) & 255; s.minor = s.version_token & 255;
        s.has_parent = has_parent; s.parent_comment = parent;
        const auto signature = s.version_token >> 16;
        if (signature == 0xfffe || signature == 0xffff) {
            s.stage = signature == 0xfffe ? D3d9Stage::vertex : D3d9Stage::pixel;
            const bool supported = (s.major == 1 && s.minor >= 1 && s.minor <= 4 && (s.stage == D3d9Stage::pixel || s.minor == 1)) ||
                (s.major == 2 && (s.minor == 0 || s.minor == 1)) || (s.major == 3 && s.minor == 0);
            require(supported, r.base, "unsupported shader version");
        } else if (signature == 0x4658) {
            require(s.version_token == 0x46580200 || s.version_token == 0x46580201, r.base, "unsupported expression version");
            s.stage = D3d9Stage::expression;
        }
        else if (s.version_token == 0x54580100) s.stage = D3d9Stage::preshader;
        else fail(r.base, "unsupported stream signature");
        const bool gpu = s.stage == D3d9Stage::vertex || s.stage == D3d9Stage::pixel;
        if (has_parent && !gpu) s.stage = D3d9Stage::preshader;
        const auto stream_id = result_.streams.size(); result_.streams.push_back(s);
        const auto table_begin = result_.constant_tables.size();
        std::size_t at = 4;
        while (at < r.bytes.size()) {
            budget_.node(r.base + at); const auto start = at; const auto token = r.word(at);
            if (token == 0xffff) {
                at += 4; result_.streams[stream_id].ended = true;
                result_.records.push_back({r.base + start, stream_id, 0, D3d9RecordKind::end}); break;
            }
            if ((token & 0xffff) == 0xfffe) {
                at += 4; const auto words = (token >> 16) & 0x7fff; r.count(at, words, 4);
                D3d9Comment comment;
                comment.offset = r.base + start; comment.end_offset = r.base + at + words * 4; comment.stream = stream_id;
                comment.token = token; comment.raw = r.view(at, words * 4); comment.fourcc = words ? r.word(at) : 0;
                const auto comment_id = result_.comments.size(); result_.comments.push_back(comment);
                result_.records.push_back({comment.offset, stream_id, comment_id, D3d9RecordKind::comment});
                const auto section = words ? r.sub(at + 4, (words - 1) * 4) : r.sub(at, 0);
                switch (comment.fourcc) {
                case 0x42415443:
                    comment.kind = D3d9CommentKind::ctab; comment.decoded_index = result_.constant_tables.size();
                    result_.constant_tables.push_back(ctab(section, stream_id)); break;
                case 0x53455250:
                    comment.kind = D3d9CommentKind::pres; comment.empty_pres = words == 1;
                    if (!comment.empty_pres) comment.decoded_index = stream(section, comment_id, true, depth + 1);
                    break;
                case 0x54494c43:
                    comment.kind = D3d9CommentKind::clit; comment.decoded_index = result_.literal_tables.size();
                    result_.literal_tables.push_back(clit(section, stream_id)); break;
                case 0x434c5846:
                    comment.kind = D3d9CommentKind::fxlc; comment.decoded_index = result_.programs.size();
                    result_.programs.push_back(fxlc(section, stream_id)); break;
                case 0x49535250:
                    comment.kind = D3d9CommentKind::prsi; comment.decoded_index = result_.prsi_records.size();
                    result_.prsi_records.push_back(prsi(section, stream_id)); break;
                default: unknown(stream_id, comment.raw, "unknown comment FourCC retained without interpretation"); break;
                }
                result_.comments[comment_id] = comment; at += words * 4;
            } else {
                require(gpu, r.base + at, "unsupported non-comment expression record");
                const auto index = result_.instructions.size(); result_.instructions.push_back(instruction(r, at, stream_id));
                result_.records.push_back({r.base + start, stream_id, index, D3d9RecordKind::instruction});
            }
        }
        auto& parsed = result_.streams[stream_id]; parsed.end_offset = r.base + at;
        require(!gpu || parsed.ended, parsed.end_offset, "shader END token absent");
        parsed.trailing_words = r.view(at, r.bytes.size() - at);
        if (parsed.trailing_words.size()) unknown(stream_id, parsed.trailing_words, "words after END are not executable");
        if (!gpu) {
            for (std::size_t table_id = table_begin; table_id < result_.constant_tables.size(); ++table_id) {
                const auto& table = result_.constant_tables[table_id]; if (table.stream != stream_id) continue;
                for (std::size_t constant_id = 0; constant_id < table.constants.size(); ++constant_id) {
                    budget_.node(table.constants[constant_id].offset);
                    const auto& constant = table.constants[constant_id];
                    const auto set = constant.register_set;
                    const bool supported = set < 3 && table.types[constant.type].layouts[set].supported;
                    result_.bindings.push_back({stream_id, table_id, constant_id, set == 0 ? 5u : set == 1 ? 6u : set == 2 ? 2u : 0u,
                        constant.register_index, constant.register_count, set == 0 ? 1u : 4u, supported});
                    if (!supported) parsed.mapping_complete = false;
                }
            }
        }
        return stream_id;
    }
};
} // namespace

std::uint32_t D3d9Words::operator[](std::size_t index) const {
    require(index < size(), offset, "raw word index outside view");
    const auto at = index * 4;
    return std::uint32_t(bytes[at]) | (std::uint32_t(bytes[at + 1]) << 8) |
        (std::uint32_t(bytes[at + 2]) << 16) | (std::uint32_t(bytes[at + 3]) << 24);
}
std::uint64_t D3d9LiteralTable::bits(std::size_t index) const {
    require(index < declared_count, offset, "CLIT literal index outside declared table");
    return std::uint64_t(literal_words[index * 2]) | (std::uint64_t(literal_words[index * 2 + 1]) << 32);
}
D3d9Shader load_d3d9_shader(std::span<const std::uint8_t> bytes) {
    require(bytes.size() <= 16u * 1024u * 1024u, 0, "bytecode exceeds 16 MiB bound");
    return Parser(bytes).parse();
}
} // namespace supercan
