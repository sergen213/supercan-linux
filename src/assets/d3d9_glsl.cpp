#include "d3d9_glsl.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <map>
#include <stdexcept>
#include <utility>

namespace supercan {
namespace {
using Key = std::pair<unsigned, unsigned>;
[[noreturn]] void fail(std::size_t at, const std::string& reason) {
    throw std::runtime_error("D3D9 GLSL root stream at byte " + std::to_string(at) + ": " + reason);
}
std::string n(unsigned value) { return std::to_string(value); }
std::string reg_name(Key key) { return "r_" + n(key.first) + "_" + n(key.second); }
std::string lanes(unsigned mask) {
    std::string result;
    for (unsigned i = 0; i < 4; ++i) if (mask & (1u << i)) result += "xyzw"[i];
    return result;
}
unsigned set_of(const D3d9Register& r) { return r.is_constant ? 2u : r.type == 7 ? 1u : 0u; }
unsigned index_of(const D3d9Register& r) { return r.is_constant ? r.constant_index : r.index; }
bool bank(const D3d9Register& r) { return r.is_constant || r.type == 7 || r.type == 14; }
std::string literal(const std::array<std::uint32_t, 4>& words) {
    std::string result = "uintBitsToFloat(uvec4(";
    for (unsigned i = 0; i < 4; ++i) { if (i) result += ','; result += n(words[i]) + 'u'; }
    return result + "))";
}
class Lowerer {
    const D3d9Shader& shader_;
    const D3d9GlslContext& context_;
    const D3d9Stream& stream_;
    D3d9Glsl result_;
    std::vector<const D3d9Instruction*> instructions_;
    struct Declaration { D3d9GlslSemanticMapping mapping; std::size_t offset; };
    std::map<Key, std::vector<Declaration>> declarations_;
    std::map<unsigned, D3d9SamplerDimension> dimensions_;
    std::map<Key, std::array<std::uint32_t, 4>> definitions_;
    std::map<Key, unsigned> masks_;
    std::map<Key, unsigned> input_overwrites_;
    std::map<Key, std::size_t> locals_, reads_, writes_, constants_;
    std::map<Key, D3d9GlslBankDomain> domains_;
    std::string globals_, body_;
    unsigned serial_{};
    bool vertex() const { return stream_.stage == D3d9Stage::vertex; }
    std::string prefix() const { return vertex() ? "vs_" : "ps_"; }
    void dimension(unsigned index, D3d9SamplerDimension dimension, std::size_t at) {
        if (dimension != D3d9SamplerDimension::texture1d && dimension != D3d9SamplerDimension::texture2d &&
            dimension != D3d9SamplerDimension::cube && dimension != D3d9SamplerDimension::volume)
            fail(at, "invalid caller sampler dimension");
        const auto [it, inserted] = dimensions_.emplace(index, dimension);
        if (!inserted && it->second != dimension) fail(at, "conflicting sampler dimensions for s" + n(index));
    }
    void declaration(const D3d9GlslSemanticMapping& value, std::size_t at) {
        if (!value.mask || (value.mask & ~15u)) fail(at, "semantic declaration has invalid component mask");
        const Key key{value.register_type, value.register_index};
        for (const auto& [other_key, others] : declarations_) {
            if (other_key == key || input(other_key) != input(key)) continue;
            for (const auto& other : others)
                if (other.mapping.usage == value.usage && other.mapping.usage_index == value.usage_index)
                    fail(at, "semantic declaration crosses register boundaries");
        }
        auto& declarations = declarations_[key];
        for (auto& existing : declarations) {
            const auto& mapping = existing.mapping;
            const bool same = mapping.usage == value.usage && mapping.usage_index == value.usage_index;
            if (((mapping.mask & value.mask) && !same) || (same && mapping.centroid != value.centroid) ||
                (vertex() && input(key) && mapping.location != value.location))
                fail(at, "overlapping semantic declarations or caller mapping disagree");
            if (same) {
                existing.mapping.mask |= value.mask;
                return;
            }
        }
        declarations.push_back({value, at});
    }
    const D3d9GlslBankDomain& domain(const D3d9Operand& operand) {
        const auto& r = operand.reg;
        const unsigned set = set_of(r), index = index_of(r);
        const D3d9GlslBankDomain* found{};
        for (const auto& candidate : context_.relative_banks) {
            if (candidate.register_set != set || index < candidate.first || index - candidate.first >= candidate.count) continue;
            if (found) fail(r.offset, "overlapping relative bank domains");
            found = &candidate;
        }
        if (!found || !found->count || found->count > 8192 || found->first > 8192 - found->count)
            fail(r.offset, "relative bank requires an explicit bounded register domain");
        domains_.emplace(Key{set, found->first}, *found);
        return *found;
    }
    void inspect(const D3d9Operand& operand, bool write, unsigned needed = 15) {
        const auto& r = operand.reg;
        if (r.token & 0x0000c000u) fail(r.offset, "reserved register token bits");
        if (!write) {
            const auto modifier = r.source_modifier;
            const bool logical_not = modifier == 13 && (r.type == 19 || r.type == 14);
            if (modifier == 9 || modifier == 10 || (!logical_not &&
                (stream_.major == 1 ? (vertex() ? modifier > 1 : modifier > 6) :
                 modifier != 0 && modifier != 1 && !(stream_.major == 3 && (modifier == 11 || modifier == 12)))))
                fail(r.offset, "source modifier unavailable in this profile/register class");
        }
        if (bank(r)) {
            if (write) fail(r.offset, "constant write outside DEF");
            if (r.relative) {
                const auto& d = domain(operand);
                for (unsigned i = 0; i < d.count; ++i) constants_.try_emplace(Key{d.register_set, d.first + i}, r.offset);
                const auto& a = operand.relative_register;
                if (!operand.implicit_relative_register && (a.relative || (a.type != 3 && a.type != 15)))
                    fail(a.offset, "invalid relative address register");
                locals_.try_emplace(Key{operand.implicit_relative_register ? 3u : a.type,
                                        operand.implicit_relative_register ? 0u : a.index}, r.offset);
            } else constants_.try_emplace(Key{set_of(r), index_of(r)}, r.offset);
            return;
        }
        if (r.type == 10) return;
        if (r.relative) fail(r.offset, "relative interface/register indexing needs an explicit interface array domain");
        const Key key{r.type, r.index};
        if (write && !input(key)) masks_[key] |= r.write_mask;
        if (!write) for (unsigned lane = 0; lane < 4; ++lane) if (needed & (1u << lane))
            masks_[key] |= (1u << r.swizzle[lane]) & ~input_overwrites_[key];
        locals_.try_emplace(key, r.offset);
        (write ? writes_ : reads_).try_emplace(key, r.offset);
    }
    bool input(Key key) const {
        return key.first == 1 || (!vertex() && (key.first == 3 || key.first == 17));
    }
    bool output(Key key) const {
        return vertex() ? key.first >= 4 && key.first <= 6 : key.first == 8 || key.first == 9;
    }
    const std::vector<Declaration>& semantics(Key key, std::size_t at) {
        const auto found = declarations_.find(key);
        if (found != declarations_.end()) return found->second;
        D3d9GlslSemanticMapping value;
        value.register_type = static_cast<std::uint8_t>(key.first); value.register_index = key.second;
        value.location = key.second;
        if (!vertex() && stream_.major < 3 && key.first == 1) { value.usage = 10; value.usage_index = static_cast<std::uint8_t>(key.second); }
        else if (!vertex() && stream_.major < 3 && key.first == 3) { value.usage = 5; value.usage_index = static_cast<std::uint8_t>(key.second); }
        else if (vertex() && stream_.major < 3 && key.first == 4 && key.second <= 2) {
            value.usage = static_cast<std::uint8_t>(key.second == 0 ? 0 : key.second == 1 ? 11 : 4);
        } else if (vertex() && stream_.major < 3 && (key.first == 5 || key.first == 6)) {
            value.usage = static_cast<std::uint8_t>(key.first == 5 ? 10 : 5); value.usage_index = static_cast<std::uint8_t>(key.second);
        } else fail(at, "missing original semantic linkage for register " + reg_name(key));
        declaration(value, at);
        return declarations_.find(key)->second;
    }
    void interfaces() {
        for (const auto& [key, at] : locals_) {
            if (!input(key) && !output(key)) continue;
            if (!vertex() && key.first == 17) {
                if (key.second == 0) {
                    if (context_.fragment == D3d9GlslFragmentConvention::unspecified) fail(at, "fragment position requires explicit window-origin convention");
                    if (context_.fragment == D3d9GlslFragmentConvention::d3d_upper_left)
                        globals_ += "layout(origin_upper_left, pixel_center_integer) in vec4 gl_FragCoord;\n";
                    body_ += reg_name(key) + "=gl_FragCoord;\n";
                } else if (key.second == 1) body_ += reg_name(key) + "=vec4(gl_FrontFacing?1.0:-1.0);\n";
                else fail(at, "unknown miscellaneous pixel input");
                continue;
            }
            if (!vertex() && output(key)) {
                if (key.first == 8) globals_ += "layout(location=" + n(key.second) + ") out vec4 color_" + n(key.second) + ";\n";
                continue;
            }
            unsigned covered{};
            bool attribute_declared{};
            for (const auto& declared : semantics(key, at)) {
                const auto& s = declared.mapping;
                const unsigned mask = masks_[key] & s.mask;
                covered |= s.mask;
                const bool attribute = vertex() && input(key);
                if (!mask || (vertex() && output(key) && (s.usage == 0 || s.usage == 4))) continue;
                const bool centroid = s.centroid || (stream_.major >= 2 && s.usage == 10);
                const std::string name = attribute ? "attribute_" + n(key.second) : "semantic_" + n(s.usage) + "_" + n(s.usage_index);
                result_.interfaces.push_back({static_cast<std::uint8_t>(key.first), s.usage, s.usage_index, static_cast<std::uint8_t>(mask),
                                             key.second, s.location, declared.offset, name, input(key), attribute, centroid});
                if (!attribute || !attribute_declared) {
                    if (attribute) globals_ += "layout(location=" + n(s.location) + ") ";
                    if (centroid && !attribute) globals_ += "centroid ";
                    globals_ += std::string(input(key) ? "in" : "out") + " vec4 " + name + ";\n";
                    attribute_declared = attribute;
                }
                if (input(key)) {
                    const auto components = lanes(mask);
                    body_ += reg_name(key) + '.' + components + "=" + name + '.' + components + ";\n";
                }
            }
            if (masks_[key] & ~covered) fail(at, "used interface components have no declared semantic mapping");
        }
    }
    std::string constant(Key key) {
        const auto def = definitions_.find(key);
        if (def != definitions_.end()) return literal(def->second);
        for (const auto& requirement : result_.constants)
            if (key.first == requirement.register_set && key.second >= requirement.first && key.second - requirement.first < requirement.count) {
                const auto value = requirement.uniform + (requirement.count > 1 ? "[" + n(key.second - requirement.first) + "]" : "");
                return key.first == 2 ? value : key.first == 1 ? "vec4(" + value + ")" : "vec4(" + value + "?1.0:0.0)";
            }
        fail(0, "internal missing constant requirement");
    }
    void banks() {
        for (auto it = constants_.begin(); it != constants_.end();) {
            if (definitions_.contains(it->first)) { ++it; continue; }
            const auto first = it->first; const auto at = it->second;
            unsigned count = 1; ++it;
            while (it != constants_.end() && it->first.first == first.first && it->first.second == first.second + count && !definitions_.contains(it->first)) { ++count; ++it; }
            const std::string name = prefix() + "constant_" + n(first.first) + "_" + n(first.second);
            bool relative = false;
            for (const auto& [key, d] : domains_)
                if (key.first == first.first && first.second < d.first + d.count && first.second + count > d.first) relative = true;
            result_.constants.push_back({static_cast<std::uint16_t>(first.first), first.second, count, at, name, relative});
            globals_ += "uniform " + std::string(first.first == 2 ? "vec4" : first.first == 1 ? "ivec4" : "bool") + " " + name + (count > 1 ? "[" + n(count) + "]" : "") + ";\n";
        }
        for (const auto& [key, d] : domains_) {
            const std::string name = prefix() + "bank_" + n(key.first) + "_" + n(key.second);
            globals_ += "vec4 " + name + "(int index) {\n";
            for (unsigned i = 0; i < d.count; ++i) {
                const Key element{key.first, d.first + i};
                if (definitions_.contains(element)) globals_ += "if(index==" + n(element.second) + ") return " + constant(element) + ";\n";
            }
            for (const auto& req : result_.constants) {
                if (req.register_set != key.first) continue;
                const auto begin = std::max(req.first, d.first), end = std::min(req.first + req.count, d.first + d.count);
                if (begin >= end) continue;
                const std::string value = req.uniform + (req.count > 1 ? "[index-" + n(req.first) + "]" : "");
                globals_ += "if(index>=" + n(begin) + " && index<" + n(end) + ") return " +
                    (key.first == 2 ? value : key.first == 1 ? "vec4(" + value + ")" : "vec4(" + value + "?1.0:0.0)") + ";\n";
            }
            globals_ += "vec4 undefined_value; return undefined_value; }\n";
        }
    }
    std::string source(const D3d9Operand& operand) {
        const auto& r = operand.reg;
        std::string value;
        if (bank(r)) {
            if (r.relative) {
                const auto& d = domain(operand);
                const auto& a = operand.relative_register;
                const Key address{operand.implicit_relative_register ? 3u : a.type, operand.implicit_relative_register ? 0u : a.index};
                const unsigned lane = operand.implicit_relative_register ? 0u : a.swizzle[0];
                value = prefix() + "bank_" + n(d.register_set) + "_" + n(d.first) + "(" + n(index_of(r)) + "+int(" + reg_name(address) + "." + "xyzw"[lane] + "))";
            } else value = constant({set_of(r), index_of(r)});
        } else value = reg_name({r.type, r.index});
        value = '(' + value + ").";
        for (const auto lane : r.swizzle) value += "xyzw"[lane];
        switch (r.source_modifier) {
        case 0: break; case 1: value = "-(" + value + ')'; break;
        case 2: value = '(' + value + "-vec4(0.5))"; break;
        case 3: value = "-(" + value + "-vec4(0.5))"; break;
        case 4: value = "(2.0*" + value + "-vec4(1.0))"; break;
        case 5: value = "-(2.0*" + value + "-vec4(1.0))"; break;
        case 6: value = "(vec4(1.0)-" + value + ')'; break;
        case 7: value = "(2.0*" + value + ')'; break;
        case 8: value = "(-2.0*" + value + ')'; break;
        case 9: case 10: value = '(' + value + "/(" + value + ")." + (r.source_modifier == 9 ? "z)" : "w)"); break;
        case 11: value = "abs(" + value + ')'; break;
        case 12: value = "-abs(" + value + ')'; break;
        case 13: value = "vec4(equal(" + value + ",vec4(0.0)))"; break;
        default: fail(r.offset, "unsupported source modifier");
        }
        return value;
    }
    const D3d9GlslSamplerRequirement& sampler(unsigned index, std::size_t at) {
        for (const auto& existing : result_.samplers) if (existing.index == index) return existing;
        const auto found = dimensions_.find(index);
        if (found == dimensions_.end()) fail(at, "missing sampler dimension for s" + n(index));
        const auto dimension = found->second;
        const std::string type = dimension == D3d9SamplerDimension::texture1d ? "sampler1D" : dimension == D3d9SamplerDimension::texture2d ? "sampler2D" : dimension == D3d9SamplerDimension::cube ? "samplerCube" : "sampler3D";
        const std::string name = prefix() + "sampler_" + n(index);
        globals_ += "uniform " + type + ' ' + name + ";\n";
        result_.samplers.push_back({index, dimension, at, name});
        return result_.samplers.back();
    }
    std::string expression(const D3d9Instruction& instruction, const std::vector<std::string>& s) {
        switch (instruction.opcode) {
        case 1: return s[0]; case 2: return s[0] + '+' + s[1];
        case 4: return s[0] + '*' + s[1] + '+' + s[2]; case 5: return s[0] + '*' + s[1];
        case 6: return "vec4(1.0/" + s[0] + ".x)";
        case 7: return "vec4(d3d_rsq(" + s[0] + ".x))";
        case 8: return "vec4(dot(" + s[0] + ".xyz," + s[1] + ".xyz))";
        case 9: return "vec4(dot(" + s[0] + ',' + s[1] + "))";
        case 10: return "min(" + s[0] + ',' + s[1] + ')';
        case 11: return "max(" + s[0] + ',' + s[1] + ')';
        case 18: return s[0] + '*' + s[1] + "+(vec4(1.0)-" + s[0] + ")*" + s[2];
        case 19: return "fract(" + s[0] + ')';
        case 32: return "vec4(d3d_pow(" + s[0] + ".x," + s[1] + ".x))";
        case 35: return "abs(" + s[0] + ')';
        case 36: return "(" + s[0] + "*d3d_nrm_factor(dot(" + s[0] + ".xyz," + s[0] + ".xyz)))";
        case 37: return stream_.major < 3 ? "d3d_sincos(" + s[0] + ".x," + s[1] + ',' + s[2] + ')' : "vec4(cos(" + s[0] + ".x),sin(" + s[0] + ".x),0.0,0.0)";
        case 46: return "roundEven(" + s[0] + ')';
        case 94: {
            const auto control = instruction.control_bits;
            const std::string relation = control == 1 ? "greaterThan" : control == 2 ? "equal" :
                control == 3 ? "greaterThanEqual" : control == 4 ? "lessThan" :
                control == 5 ? "notEqual" : control == 6 ? "lessThanEqual" : "";
            if (relation.empty()) fail(instruction.offset, "SETP requires a defined comparison control");
            return "vec4(" + relation + '(' + s[0] + ',' + s[1] + "))";
        }
        case 66: {
            unsigned index{}; std::string coord, sample_swizzle;
            if (stream_.major == 1) {
                const auto& dst = instruction.operands[0].reg;
                index = dst.index; coord = reg_name({3, index});
            } else {
                const auto& operand = instruction.operands[instruction.operand_count - 1];
                if (operand.reg.type != 10 || operand.reg.relative || operand.reg.source_modifier)
                    fail(operand.offset, "TEX requires an unmodified sampler register");
                if (stream_.major < 3 && operand.reg.swizzle_bits != 0xe4)
                    fail(operand.offset, "sampler swizzle requires shader model 3");
                if (stream_.major >= 3) {
                    sample_swizzle = ".";
                    for (const auto lane : operand.reg.swizzle) sample_swizzle += "xyzw"[lane];
                }
                index = operand.reg.index; coord = s[0];
            }
            const auto& binding = sampler(index, instruction.offset);
            const std::string components = binding.dimension == D3d9SamplerDimension::texture1d ? ".x" : binding.dimension == D3d9SamplerDimension::texture2d ? ".xy" : ".xyz";
            std::string argument = '(' + coord + ')' + components;
            if (instruction.texture_project) argument = '(' + argument + "/(" + coord + ").w)";
            return "texture(" + binding.uniform + ',' + argument + (instruction.texture_bias ? ",(" + coord + ").w" : "") + ')' + sample_swizzle;
        }
        case 88: return "mix(" + s[2] + ',' + s[1] + ",greaterThanEqual(" + s[0] + ",vec4(0.0)))";
        case 90: return "vec4(dot(" + s[0] + ".xy," + s[1] + ".xy)+" + s[2] + ".x)";
        default: fail(instruction.offset, "unsupported executable opcode " + std::string(instruction.name));
        }
    }
    struct Pending { const D3d9Instruction* instruction; std::string value, predicate; };
    Pending evaluate(const D3d9Instruction& instruction) {
        std::vector<std::string> sources;
        std::string predicate;
        for (unsigned j = 0; j < instruction.operand_count; ++j) {
            const auto& operand = instruction.operands[j];
            if (operand.role == D3d9OperandRole::predicate) {
                predicate = "predicate_" + n(serial_++);
                body_ += "bvec4 " + predicate + "=notEqual(" + source(operand) + ",vec4(0.0));\n";
            } else if (operand.role == D3d9OperandRole::source && operand.reg.type != 10) {
                const auto name = "source_" + n(serial_++);
                body_ += "vec4 " + name + '=' + source(operand) + ";\n";
                sources.push_back(name);
            }
        }
        if (instruction.opcode == 37) {
            const D3d9Register* destination{};
            for (unsigned j = 0; j < instruction.operand_count; ++j)
                if (instruction.operands[j].role == D3d9OperandRole::destination) destination = &instruction.operands[j].reg;
            if (!destination) fail(instruction.offset, "SINCOS destination missing");
            const auto& dst = *destination;
            if (stream_.major < 3) {
                constexpr std::array<std::array<float, 4>, 2> required{{
                    {-1.5500992e-6f, -2.1701389e-5f, 0.0026041667f, 0.00026041668f},
                    {-0.020833334f, -0.125f, 1.0f, 0.5f}}};
                unsigned coefficient{};
                unsigned previous = 8192;
                for (unsigned j = 0; j < instruction.operand_count; ++j) {
                    const auto& operand = instruction.operands[j];
                    if (operand.role != D3d9OperandRole::source) continue;
                    if (!coefficient++) continue; // Angle.
                    const auto& r = operand.reg;
                    if (!r.is_constant || r.relative || r.source_modifier || r.swizzle_bits != 0xe4 ||
                        r.constant_index == previous) fail(r.offset, "SM2 SINCOS requires distinct direct unmodified coefficient constants");
                    previous = r.constant_index;
                    D3d9GlslLiteral requirement{2, r.constant_index, r.offset, {}};
                    for (unsigned lane = 0; lane < 4; ++lane)
                        requirement.bits[lane] = std::bit_cast<std::uint32_t>(required[coefficient - 2][lane]);
                    const auto def = definitions_.find({2, r.constant_index});
                    if (def != definitions_.end() && def->second != requirement.bits)
                        fail(r.offset, "SM2 SINCOS DEF coefficients disagree with D3DSINCOSCONST1/2");
                    if (def == definitions_.end()) result_.required_values.push_back(requirement);
                }
            }
            if (dst.write_mask != 1 && dst.write_mask != 2 && dst.write_mask != 3) fail(dst.offset, "SINCOS requires .x/.y/.xy mask");
        }
        const std::string value = "value_" + n(serial_++);
        body_ += "vec4 " + value + "=(" + expression(instruction, sources) + ");\n";
        return {&instruction, value, predicate};
    }
    void commit(const Pending& pending) {
        const auto& instruction = *pending.instruction;
        const D3d9Register* destination{};
        for (unsigned j = 0; j < instruction.operand_count; ++j)
            if (instruction.operands[j].role == D3d9OperandRole::destination) destination = &instruction.operands[j].reg;
        if (!destination) fail(instruction.offset, "missing instruction destination");
        const auto& r = *destination;
        if (input({r.type, r.index}) && !(stream_.major == 1 && !vertex() && r.type == 3 && instruction.opcode == 66))
            fail(r.offset, "instruction cannot write a stage input");
        if (r.destination_shift && (vertex() || stream_.major != 1 || r.destination_shift < -3 || r.destination_shift > 3))
            fail(r.offset, "destination shift is not valid in this profile");
        if (instruction.opcode == 46 && (!vertex() || r.type != 3 || stream_.major < 2))
            fail(r.offset, "MOVA requires vs2+ address destination");
        if (instruction.opcode == 94 && r.type != 19) fail(r.offset, "SETP requires predicate destination");
        if (r.destination_modifier & 4) fail(r.offset, "centroid modifier is only valid on input DCL");
        if (r.destination_modifier & 2) result_.partial_precision = true;
        std::string value = pending.value;
        if (vertex() && r.type == 3) {
            if ((instruction.opcode != 46 && !(instruction.opcode == 1 && stream_.major == 1)) || r.index != 0)
                fail(r.offset, "address register requires MOV(vs1.1) or MOVA(vs2+)");
            value = "roundEven(" + value + ')';
        }
        if (r.destination_shift) value = '(' + value + "*exp2(" + std::to_string(r.destination_shift) + ".0))";
        if (r.destination_modifier & 1) value = "clamp(" + value + ",0.0,1.0)";
        const std::string dst = reg_name({r.type, r.index});
        if (pending.predicate.empty()) {
            const auto mask = lanes(r.write_mask);
            if (!mask.empty()) body_ += dst + '.' + mask + "=(" + value + ")." + mask + ";\n";
        } else {
            for (unsigned lane = 0; lane < 4; ++lane) if (r.write_mask & (1u << lane)) {
                const std::string component(1, "xyzw"[lane]);
                body_ += "if(" + pending.predicate + '.' + component + ") " + dst + '.' + component + "=(" + value + ")." + component + ";\n";
            }
        }
    }
public:
    Lowerer(const D3d9Shader& shader, const D3d9GlslContext& context)
        : shader_(shader), context_(context), stream_(shader.streams.at(0)) { result_.stage = stream_.stage; }
    D3d9Glsl run() {
        const bool profile = vertex() ? ((stream_.major == 1 && stream_.minor == 1) || (stream_.major == 2 && stream_.minor == 0) || (stream_.major == 3 && stream_.minor == 0)) :
            stream_.stage == D3d9Stage::pixel && ((stream_.major == 1 && stream_.minor == 1) || (stream_.major == 2 && stream_.minor <= 1) || (stream_.major == 3 && stream_.minor == 0));
        if (!profile) fail(stream_.offset, "unsupported GPU profile");
        if (!stream_.ended || !stream_.trailing_words.bytes.empty()) fail(stream_.end_offset, "missing END or unassigned root tail");
        for (const auto& record : shader_.unknown_records) if (record.stream == 0) fail(record.offset, std::string(record.reason));
        for (const auto& mapping : context_.semantics) declaration(mapping, stream_.offset);
        for (const auto& mapping : context_.samplers) dimension(mapping.index, mapping.dimension, stream_.offset);
        for (const auto& table : shader_.constant_tables) if (table.stream == 0)
            for (const auto& c : table.constants) if (c.register_set == 3) {
                const auto type = table.types.at(c.type).type;
                if (type < 11 || type > 14) continue; // Generic sampler is unresolved, not 2D.
                for (unsigned i = 0; i < c.register_count; ++i)
                    dimension(c.register_index + i, static_cast<D3d9SamplerDimension>(type == 11 ? 1 : type == 12 ? 2 : type == 13 ? 4 : 3), c.offset);
            }
        for (const auto& instruction : shader_.instructions) if (instruction.stream == 0) {
            if (instruction.token & 0xa0000000u) fail(instruction.offset, "reserved instruction token bits");
            if ((instruction.opcode == 31 || instruction.opcode == 81 || instruction.opcode == 47 || instruction.opcode == 48) &&
                (instruction.predicated || instruction.coissue || instruction.control_bits))
                fail(instruction.offset, "DCL/DEF cannot be predicated, coissued or controlled");
            if (instruction.opcode == 31 && stream_.major == 1 && !vertex())
                fail(instruction.offset, "pixel DCL unavailable in shader model 1.1");
            if (instruction.opcode == 31) {
                const auto& d = instruction.operands[0]; const auto& r = instruction.operands[1].reg;
                if (r.type == 10) {
                    if (d.texture_type < 2 || d.texture_type > 4) fail(d.offset, "unknown DCL sampler dimension");
                    dimension(r.index, static_cast<D3d9SamplerDimension>(d.texture_type), d.offset);
                } else {
                    auto usage = d.usage, index = d.usage_index;
                    if (!vertex() && stream_.major == 2) {
                        if (r.type != 1 && r.type != 3) fail(r.offset, "SM2 pixel DCL requires COLOR or TEXCOORD input register");
                        if (r.index > 255) fail(r.offset, "SM2 pixel input semantic index outside supported grammar");
                        usage = static_cast<std::uint8_t>(r.type == 1 ? 10 : 5);
                        index = static_cast<std::uint8_t>(r.index);
                    }
                    if (r.destination_modifier & 2) result_.partial_precision = true;
                    declaration({r.type, usage, index, r.index, r.index, (r.destination_modifier & 4) != 0, r.write_mask}, r.offset);
                }
                continue;
            }
            if (instruction.opcode == 81 || instruction.opcode == 47 || instruction.opcode == 48) {
                const auto& r = instruction.operands[0].reg;
                const unsigned set = instruction.opcode == 81 ? 2 : instruction.opcode == 48 ? 1 : 0;
                if ((set == 2 ? !r.is_constant : r.type != (set == 1 ? 7 : 14)) || r.relative)
                    fail(r.offset, "literal definition has wrong register class");
                std::array<std::uint32_t, 4> bits{};
                for (unsigned j = 0; j < (set == 0 ? 1u : 4u); ++j) bits[j] = instruction.operands[j + 1].token;
                result_.literals.push_back({static_cast<std::uint16_t>(set), index_of(r), r.offset, bits});
                auto converted = bits;
                if (set == 0) converted.fill(std::bit_cast<std::uint32_t>(bits[0] ? 1.0f : 0.0f));
                if (set == 1) for (unsigned j = 0; j < 4; ++j)
                    converted[j] = std::bit_cast<std::uint32_t>(static_cast<float>(std::bit_cast<std::int32_t>(bits[j])));
                definitions_[{set, index_of(r)}] = converted;
                continue;
            }
            if (instruction.control_bits && !(instruction.opcode == 66 && instruction.control_bits <= 2) &&
                !(instruction.opcode == 94 && instruction.control_bits <= 6))
                fail(instruction.offset, "unsupported instruction control bits");
            if (instruction.texture_bias && vertex()) fail(instruction.offset, "bias TEX requires pixel shader derivatives");
            const auto opcode = instruction.opcode;
            if (stream_.major < 2 && (opcode == 32 || opcode == 35 || opcode == 36 || opcode == 37 ||
                opcode == 40 || opcode == 43 || opcode == 46 || opcode == 90 || opcode == 94 ||
                (!vertex() && (opcode == 6 || opcode == 7 || opcode == 10 || opcode == 11 || opcode == 19 || opcode == 88))))
                fail(instruction.offset, "opcode unavailable in shader model 1.1");
            if (vertex() && (opcode == 88 || opcode == 90 || opcode == 66))
                fail(instruction.offset, "pixel-only instruction in vertex profile");
            if (opcode == 66 && stream_.major == 1 && instruction.control_bits)
                fail(instruction.offset, "projected/bias TEX controls require shader model 2+");
            if (!vertex() && opcode == 40 && stream_.major == 2 && stream_.minor == 0)
                fail(instruction.offset, "IF requires ps2_x or ps3");
            if (instruction.predicated && stream_.major < 2) fail(instruction.offset, "predication unavailable in shader model 1.1");
            instructions_.push_back(&instruction);
            unsigned destination_mask = 15, source_index{};
            for (unsigned j = 0; j < instruction.operand_count; ++j)
                if (instruction.operands[j].role == D3d9OperandRole::destination)
                    destination_mask = instruction.operands[j].reg.write_mask;
            unsigned coordinate_mask{};
            if (opcode == 66) {
                const unsigned index = stream_.major == 1 ? instruction.operands[0].reg.index :
                    instruction.operands[instruction.operand_count - 1].reg.index;
                const auto& binding = sampler(index, instruction.offset);
                coordinate_mask = binding.dimension == D3d9SamplerDimension::texture1d ? 1 :
                    binding.dimension == D3d9SamplerDimension::texture2d ? 3 : 7;
                if (instruction.texture_project || instruction.texture_bias) coordinate_mask |= 8;
                if (stream_.major == 1) {
                    const Key key{3, index};
                    locals_.try_emplace(key, instruction.offset); reads_.try_emplace(key, instruction.offset);
                    masks_[key] |= coordinate_mask & ~input_overwrites_[key];
                }
            }
            for (unsigned j = 0; j < instruction.operand_count; ++j) {
                const auto& operand = instruction.operands[j];
                if (operand.role == D3d9OperandRole::destination) inspect(operand, true);
                else if (operand.role == D3d9OperandRole::predicate) inspect(operand, false, destination_mask);
                else if (operand.role == D3d9OperandRole::source) {
                    unsigned needed = destination_mask;
                    if (opcode == 8) needed = 7;
                    if (opcode == 9) needed = 15;
                    if (opcode == 6 || opcode == 7 || opcode == 32 || opcode == 40) needed = 1;
                    if (opcode == 36) needed |= 7;
                    if (opcode == 37) needed = source_index == 0 ? 1 : 15;
                    if (opcode == 90) needed = source_index == 2 ? 1 : 3;
                    if (opcode == 66) needed = coordinate_mask;
                    inspect(operand, false, needed);
                    ++source_index;
                }
            }
            if (!instruction.predicated) for (unsigned j = 0; j < instruction.operand_count; ++j) {
                const auto& operand = instruction.operands[j];
                if (operand.role == D3d9OperandRole::destination)
                    input_overwrites_[{operand.reg.type, operand.reg.index}] |= operand.reg.write_mask;
            }
        }
        std::string local_declarations;
        for (const auto& [key, at] : locals_) {
            if (key.first == 2 || key.first == 7 || key.first == 10 || key.first >= 20) fail(at, "invalid mutable register class");
            local_declarations += "vec4 " + reg_name(key) + ";\n";
        }
        interfaces(); banks();
        unsigned depth{};
        for (std::size_t i = 0; i < instructions_.size();) {
            const auto& instruction = *instructions_[i];
            if (instruction.opcode == 40) {
                if (instruction.coissue || instruction.predicated) fail(instruction.offset, "IF cannot be coissued or predicated");
                body_ += "if((" + source(instruction.operands[0]) + ").x!=0.0) {\n"; ++depth; ++i; continue;
            }
            if (instruction.opcode == 43) {
                if (!depth || instruction.coissue || instruction.predicated) fail(instruction.offset, "unmatched/modified ENDIF");
                body_ += "}\n"; --depth; ++i; continue;
            }
            if (instruction.coissue) fail(instruction.offset, "coissue without preceding issue-group instruction");
            std::vector<Pending> pending;
            pending.push_back(evaluate(instruction)); ++i;
            while (i < instructions_.size() && instructions_[i]->coissue) {
                const auto& next = *instructions_[i];
                if (vertex() || stream_.major != 1 || pending.size() != 1 || next.opcode == 66 || instruction.opcode == 66)
                    fail(next.offset, "invalid SM1 arithmetic coissue group");
                pending.push_back(evaluate(next)); ++i;
            }
            for (const auto& value : pending) commit(value);
        }
        if (depth) fail(stream_.end_offset, "unterminated IF");
        bool position{};
        for (const auto& [key, at] : writes_) if (output(key)) {
            if (!vertex()) {
                body_ += (key.first == 8 ? "color_" + n(key.second) : "gl_FragDepth") + '=' + reg_name(key) + (key.first == 9 ? ".x" : "") + ";\n";
            } else {
                for (const auto& declared : semantics(key, at)) {
                    const auto& s = declared.mapping;
                    const auto mask = masks_[key] & s.mask;
                    if (!mask) continue;
                    if (s.usage == 0) {
                        if (s.mask != 15) fail(declared.offset, "POSITION semantic requires all four components");
                        if (context_.clip == D3d9GlslClipConvention::unspecified) fail(at, "position output requires explicit clip-depth convention");
                        body_ += "gl_Position=" + reg_name(key) + ";\n";
                        if (context_.clip == D3d9GlslClipConvention::d3d_zero_to_one) body_ += "gl_Position.z=2.0*gl_Position.z-gl_Position.w;\n";
                        position = true;
                    } else if (s.usage == 4) body_ += "gl_PointSize=" + reg_name(key) + ".x;\n";
                    else {
                        const auto components = lanes(mask);
                        body_ += "semantic_" + n(s.usage) + '_' + n(s.usage_index) + '.' + components + '=' +
                            reg_name(key) + '.' + components + ";\n";
                    }
                }
            }
        }
        if (!vertex() && stream_.major == 1) {
            if (!locals_.contains({0, 0})) fail(stream_.end_offset, "SM1 pixel shader does not produce r0");
            globals_ += "layout(location=0) out vec4 color_0;\n"; body_ += "color_0=r_0_0;\n";
        }
        if (vertex() && !position) fail(stream_.end_offset, "vertex shader has no position output");
        result_.source = "#version 330 core\n// D3D source operations; GLSL compilation is not hardware arithmetic parity.\n" + globals_ + R"(
float d3d_rsq(float x) { float a=abs(x); return a==0.0?uintBitsToFloat(0x7f800000u):inversesqrt(a); }
float d3d_nrm_factor(float x) { return x==0.0?uintBitsToFloat(0x7f7fffffu):inversesqrt(x); }
float d3d_pow(float x,float y) { return y==0.0?1.0:pow(abs(x),y); }
// SM2 coefficients are required D3DSINCOSCONST1/2, not arbitrary polynomial inputs.
// MicrosoftDocs win32 c4c9c064c93fab40ba6c5269575348d89fb5b4a0 (sincos/rsq/pow/nrm).
vec4 d3d_sincos(float x,vec4 c1,vec4 c2) {
    if(all(equal(c1,vec4(-1.5500992e-6,-2.1701389e-5,0.0026041667,0.00026041668))) &&
       all(equal(c2,vec4(-0.020833334,-0.125,1.0,0.5)))) return vec4(cos(x),sin(x),0.0,0.0);
    vec4 undefined_value; return undefined_value;
}
)" + "void main() {\n" + local_declarations + body_ + "}\n";
        return std::move(result_);
    }
};
} // namespace
D3d9Glsl lower_d3d9_glsl(const D3d9Shader& shader, const D3d9GlslContext& context) {
    if (shader.streams.empty()) fail(0, "missing root stream");
    return Lowerer(shader, context).run();
}
} // namespace supercan
