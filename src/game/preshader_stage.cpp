#include "preshader_stage.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace supercan {
namespace {
std::uint32_t smear(std::uint32_t x) noexcept {
    x |= x >> 1; x |= x >> 2; x |= x >> 4; x |= x >> 8; return x | (x >> 16);
}
std::size_t checked(std::uint64_t x) {
    if (x > UINT32_MAX) throw std::runtime_error("PRES stage source DWORD extent overflow");
    return static_cast<std::size_t>(x);
}
std::size_t append(std::size_t& size, std::uint64_t count) {
    const auto base = size; size = checked(size + count); return base;
}
bool fits(std::size_t p, std::size_t n, std::size_t size) noexcept { return p <= size && n <= size - p; }
template<class T> T load(const std::uint8_t* p) noexcept { T x; std::memcpy(&x, p, sizeof x); return x; }
template<class T> void store(std::uint8_t* p, T x) noexcept { std::memcpy(p, &x, sizeof x); }
std::size_t family(std::uint16_t set) {
    if (set == 2) return 0;
    if (set == 0) return 1;
    if (set == 1) return 2;
    throw std::runtime_error("PRES nonnumeric register family");
}
std::size_t family(D3d9PrsiRegisterSet set) noexcept { return static_cast<std::size_t>(set); }
std::size_t first_material(const std::vector<PresMaterial>& material, std::string_view name) noexcept {
    for (std::size_t i = 0; i != material.size(); ++i) if (material[i].name == name) return i;
    return pres_stage_no_index;
}
struct Converter {
    const PresMaterial& material;
    std::span<std::uint8_t> destination;
    bool scalar;
    const D3d9ConstantTable* ctab;
    NumericEnvironment& env;
    PresInputResult result;
    bool fail(PresStageError e) noexcept { result.error = e; return false; }
    const PresMaterialType* metadata() noexcept {
        for (const auto& m : material.metadata) if (m.metadata_offset == result.metadata_offset) return &m;
        fail(PresStageError::metadata_range); return nullptr;
    }
    bool advance_source(std::size_t words) noexcept {
        if (!fits(result.source_word, words, material.words.size())) return fail(PresStageError::input_range);
        result.source_word += words; return true;
    }
    bool write(EffectParameterType type, std::size_t source, std::size_t dest) noexcept {
        if (source >= material.words.size()) return fail(PresStageError::input_range);
        if (!fits(dest, 8, destination.size())) return fail(PresStageError::input_range);
        const auto raw = material.words[source];
        const auto value = type == EffectParameterType::floating ? pres_float_word_to_double(raw, env)
                                                                 : pres_signed_word_to_double(raw, env);
        store(destination.data() + dest, value); return true;
    }
    bool convert(std::size_t type_index, bool packed, unsigned depth) noexcept {
        if (depth > 128) return fail(PresStageError::invalid_metadata);
        const auto* m = metadata(); if (!m) return false;
        auto cls = m->type_class;
        const D3d9CtabType* wire = nullptr;
        if (ctab) {
            if (type_index >= ctab->types.size()) return fail(PresStageError::metadata_range);
            wire = &ctab->types[type_index]; cls = static_cast<EffectParameterClass>(wire->type_class);
        }
        const auto arrays = m->elements ? m->elements : 1;
        if (cls == EffectParameterClass::structure) {
            const auto child = result.metadata_offset + 24;
            if (child < result.metadata_offset) return fail(PresStageError::metadata_range);
            if (packed) result.metadata_offset = child;
            if (wire && (!fits(wire->member_begin, m->dim_a, ctab->members.size()) || m->dim_a > wire->member_count))
                return fail(PresStageError::metadata_range);
            for (std::uint32_t a = 0; a != arrays && result.remaining_budget; ++a) {
                result.metadata_offset = child;
                for (std::uint32_t member = 0; member != m->dim_a && result.remaining_budget; ++member) {
                    const auto next = wire ? ctab->members[wire->member_begin + member].type : pres_stage_no_index;
                    if (!convert(next, true, depth + 1)) return false;
                }
            }
            return true; // no outer leaf step; final recursive cursor survives
        }
        if ((cls != EffectParameterClass::scalar && cls != EffectParameterClass::vector &&
             cls != EffectParameterClass::matrix_rows && cls != EffectParameterClass::matrix_columns) ||
            (m->type != EffectParameterType::boolean && m->type != EffectParameterType::integer &&
             m->type != EffectParameterType::floating)) {
            result.unsupported_leaf = true; return true; // original no-write/no cursor step
        }
        const auto original_source = result.source_word;
        if (cls == EffectParameterClass::matrix_rows) {
            for (std::uint32_t a = 0; a != arrays && result.remaining_budget; ++a) {
                const auto base = m->type == EffectParameterType::floating ? result.source_word : original_source;
                for (std::uint32_t v = 0; v != m->dim_a && result.remaining_budget; ++v) {
                    const auto components = scalar ? 1u : m->dim_b;
                    for (std::uint32_t c = 0; c != components; ++c) {
                        const std::uint64_t s = std::uint64_t(base) + v + (scalar ? 0 : 4ull * c);
                        const std::uint64_t d = std::uint64_t(result.destination_byte) + 8ull * c;
                        if (s > SIZE_MAX || d > SIZE_MAX || !write(m->type, static_cast<std::size_t>(s), static_cast<std::size_t>(d))) return false;
                    }
                    const auto step = scalar ? 8u : 32u;
                    if (!fits(result.destination_byte, step, destination.size())) return fail(PresStageError::input_range);
                    result.destination_byte += step; --result.remaining_budget;
                }
                // Packed INT/BOOL rereads the original matrix but commits64 bytes.
                if ((packed || m->type == EffectParameterType::floating) && !advance_source(16)) return false;
            }
        } else {
            if (cls == EffectParameterClass::matrix_columns && m->dim_b > 4) return fail(PresStageError::invalid_metadata);
            for (std::uint32_t a = 0; a != arrays && result.remaining_budget; ++a) {
                for (std::uint32_t v = 0; v != m->dim_b && result.remaining_budget; ++v) {
                    const auto components = m->type == EffectParameterType::floating ? 4u : (scalar ? 1u : m->dim_a);
                    for (std::uint32_t c = 0; c != components; ++c) {
                        const std::uint64_t s = std::uint64_t(result.source_word) + c;
                        const std::uint64_t d = std::uint64_t(result.destination_byte) + 8ull * c;
                        if (s > SIZE_MAX || d > SIZE_MAX || !write(m->type, static_cast<std::size_t>(s), static_cast<std::size_t>(d))) return false;
                    }
                    const auto step = scalar ? 8u : 32u;
                    if (!fits(result.destination_byte, step, destination.size())) return fail(PresStageError::input_range);
                    result.destination_byte += step; --result.remaining_budget;
                    if (!advance_source(4)) return false;
                }
                if (cls == EffectParameterClass::matrix_columns && !advance_source(4 * (4 - m->dim_b))) return false;
            }
        }
        if (packed) {
            if (result.metadata_offset > SIZE_MAX - 28) return fail(PresStageError::metadata_range);
            result.metadata_offset += 28;
        }
        return true;
    }
};
std::size_t api_comment(const D3d9Shader& shader, std::size_t stream, D3d9CommentKind kind) {
    for (const auto& record : shader.records) {
        if (record.stream != stream || record.kind != D3d9RecordKind::comment) continue;
        if (record.index >= shader.comments.size()) throw std::runtime_error("PRES comment index extent");
        const auto& comment = shader.comments[record.index];
        // D3DXFindShaderComment skips every FourCC-only payload, not just PRES.
        if (comment.kind == kind && comment.raw.bytes.size() > 4) return record.index;
    }
    return pres_stage_no_index;
}
const D3d9Comment* decoded_comment(const D3d9Shader& s, std::size_t stream, D3d9CommentKind kind) {
    const auto i = api_comment(s, stream, kind); return i == pres_stage_no_index ? nullptr : &s.comments[i];
}
std::array<std::uint32_t, 4> max_ends(const D3d9ConstantTable* ctab) {
    std::array<std::uint32_t, 4> result{};
    if (ctab) for (const auto& c : ctab->constants) {
        if (c.register_set > 3) throw std::runtime_error("PRES CTAB register set");
        const auto end = std::uint32_t(c.register_index) + c.register_count;
        if (end > UINT16_MAX) throw std::runtime_error("PRES CTAB ushort register extent overflow");
        result[c.register_set] = std::max(result[c.register_set], end);
    }
    return result;
}
} // namespace

PresInputResult convert_pres_material(const PresMaterial& material, std::span<std::uint8_t> destination,
                                     bool scalar, std::uint32_t budget, const D3d9ConstantTable* ctab,
                                     std::size_t type, NumericEnvironment& env) noexcept {
    Converter converter{material, destination, scalar, ctab, env, {}};
    converter.result.metadata_offset = material.root_metadata_offset;
    converter.result.remaining_budget = budget;
    converter.convert(type, false, 0);
    converter.result.produced_registers = static_cast<std::uint32_t>(converter.result.destination_byte >> (scalar ? 3 : 5));
    return converter.result;
}

PreshaderStage::PreshaderStage(const D3d9Shader& shader, std::vector<PresMaterial> material,
                             const ResourceData* source_owner, const Effect* effect, std::size_t stage_index,
                             std::uint32_t selected_object_id)
    : shader_(&shader), source_owner_(source_owner), effect_(effect),
      identity_{stage_index, selected_object_id}, materials_(std::move(material)) {
    if (shader.streams.empty()) throw std::runtime_error("PRES stage missing GPU root");
    gpu_stage_ = shader.streams[0].stage;
    if (gpu_stage_ != D3d9Stage::vertex && gpu_stage_ != D3d9Stage::pixel)
        throw std::runtime_error("Standalone expression is not a GPU PRES stage");
    const auto* root_comment = decoded_comment(shader, 0, D3d9CommentKind::ctab);
    const D3d9ConstantTable* root = nullptr;
    std::array<std::uint32_t, 4> ends{};
    if (root_comment) {
        if (root_comment->decoded_index >= shader.constant_tables.size()) throw std::runtime_error("PRES root CTAB extent");
        root = &shader.constant_tables[root_comment->decoded_index];
        // Source100ee8b6 resolves the first material match and omits flag8
        // descriptors BEFORE register maxima and raw-default validation.
        for (const auto& c : root->constants) {
            const auto m = first_material(materials_, c.name.text);
            if (m != pres_stage_no_index && (materials_[m].flags & 8)) continue;
            if (c.register_set > 3) throw std::runtime_error("PRES CTAB register set");
            const auto end_register = std::uint32_t(c.register_index) + c.register_count;
            if (end_register > UINT16_MAX) throw std::runtime_error("PRES CTAB ushort register extent overflow");
            ends[c.register_set] = std::max(ends[c.register_set], end_register);
            if (c.has_defaults && c.register_set < 3) {
                if (c.raw.bytes.size() < 20) throw std::runtime_error("GPU default descriptor missing raw offset");
                const auto offset = checked(root->offset + std::uint64_t(c.raw[4]));
                const auto extent = std::size_t(c.register_count) * (c.register_set == 0 ? 4 : 16);
                const auto end = root_comment->end_offset;
                if (!c.raw[4] || !fits(offset, extent, end) || offset + extent >= end || end > shader.source.size())
                    throw std::runtime_error("GPU raw CTAB default source extent");
            }
        }
    }
    // Both typed constructors gate ALL child/flat construction on the
    // API-found root CTAB, even when a valid nonempty PRES exists in the wire.
    if (!root) {
        descriptor_.child_count = 1;
        return;
    }
    const auto pres_comment = api_comment(shader, 0, D3d9CommentKind::pres);
    if (pres_comment != pres_stage_no_index) {
        PresStageChild child; child.parent_comment = pres_comment;
        child.stream = shader.comments[pres_comment].decoded_index;
        if (child.stream >= shader.streams.size() || shader.streams[child.stream].stage != D3d9Stage::preshader)
            throw std::runtime_error("PRES child stream extent");
        child.cpu.source_stream = shader.streams[child.stream].raw.bytes;
        child.cpu.storage_byte_size = checked(0x68ull + child.cpu.source_stream.size());
        for (auto kind : {D3d9CommentKind::ctab, D3d9CommentKind::fxlc, D3d9CommentKind::clit, D3d9CommentKind::prsi}) {
            const auto* c = decoded_comment(shader, child.stream, kind); if (!c) continue;
            if (kind == D3d9CommentKind::ctab) child.constant_table = c->decoded_index;
            if (kind == D3d9CommentKind::fxlc) child.program = c->decoded_index;
            if (kind == D3d9CommentKind::clit) child.literals = c->decoded_index;
            if (kind == D3d9CommentKind::prsi) child.prsi = c->decoded_index;
        }
        if (child.program >= shader.programs.size() || child.prsi >= shader.prsi_records.size() ||
            child.literals >= shader.literal_tables.size() ||
            (child.constant_table != pres_stage_no_index && child.constant_table >= shader.constant_tables.size()))
            throw std::runtime_error("PRES required child metadata extent");
        child.runtime_literals = shader.literal_tables[child.literals];
        if (!child.runtime_literals.declared_count) {
            child.runtime_literals.declared_count = 1;
            // Original validator changes the count in its owned stream copy,
            // but supplies NO literal bytes. Retain actual physical tail only.
            child.runtime_literals.literal_words = child.runtime_literals.unassigned_tail;
        }
        const auto& prsi = shader.prsi_records[child.prsi];
        if (!prsi.structure_complete || prsi.header.bytes.size() < 24) throw std::runtime_error("PRES incomplete PRSI header");
        for (std::size_t j = 0; j != 6; ++j) child.cpu.header[j] = prsi.header[j];
        for (std::size_t j = 0; j != 3; ++j) {
            const auto n = checked(4ull * (std::uint64_t(child.cpu.header[j]) + child.cpu.header[j + 3]));
            child.cpu.spans[j] = smear(static_cast<std::uint32_t>(n));
            child.cpu.masks[j] = smear(n ? static_cast<std::uint32_t>(n - 1) : 0);
            const auto map_source = prsi.output_maps[j].count_offset;
            const auto stream_source = shader.streams[child.stream].offset;
            if (map_source < stream_source) throw std::runtime_error("PRES map owner-relative offset");
            child.cpu.map_offsets[j] = checked(0x68ull + map_source - stream_source);
            const auto narrowed = static_cast<std::uint16_t>(static_cast<std::uint16_t>(child.cpu.header[j]) + static_cast<std::uint16_t>(child.cpu.header[j + 3]));
            const auto set = j == 0 ? 2u : (j == 1 ? 0u : 1u);
            ends[set] = std::max(ends[set], std::uint32_t(narrowed));
        }
        children_.push_back(std::move(child));
    }
    std::size_t size = 0;
    for (std::size_t j = 0; j != 3; ++j) {
        const auto set = j == 0 ? 2u : (j == 1 ? 0u : 1u);
        raw_sizes_[j] = checked(std::uint64_t(ends[set]) * (j == 1 ? 4 : 16));
        raw_offsets_[j] = append(size, raw_sizes_[j]);
    }
    const auto sampler_base = append(size, 4ull * ends[3]);
    for (auto& child : children_) {
        child.cpu.raw_offsets = raw_offsets_;
        std::uint64_t spans = 0;
        for (std::size_t j = 0; j != 3; ++j) {
            child.cpu.intermediate_offsets[j] = append(size, 8ull * child.cpu.spans[j]); spans += child.cpu.spans[j];
        }
        if (!spans) append(size, 8);
        if (child.constant_table != pres_stage_no_index) {
            const auto& ctab = shader.constant_tables[child.constant_table];
            const auto input_ends = max_ends(&ctab);
            const auto n = checked(4ull * (std::uint64_t(input_ends[2]) + input_ends[1]) + input_ends[0]);
            child.cpu.input_mask = smear(n ? static_cast<std::uint32_t>(n - 1) : 0);
            const auto base = size;
            for (std::size_t j = 0; j != 3; ++j) {
                const auto set = j == 0 ? 2u : (j == 1 ? 0u : 1u);
                child.cpu.input_offsets[j] = append(size, std::uint64_t(input_ends[set]) * (j == 1 ? 8 : 32));
            }
            size = std::max(size, checked(base + 8ull * (std::uint64_t(child.cpu.input_mask) + 1)));
            for (std::size_t i = 0; i != ctab.constants.size(); ++i) {
                const auto m = first_material(materials_, ctab.constants[i].name.text);
                if (m == pres_stage_no_index) continue;
                if (materials_[m].flags & 8) throw std::runtime_error("PRES first material match excluded by flag8");
                child.bindings.push_back({m, child.constant_table, i, stage_index, 1});
            }
            if (child.bindings.size() > UINT16_MAX) throw std::runtime_error("PRES ushort binding count overflow");
        }
    }
    descriptor_.suffix_offset = size;
    append(size, 2ull * ends[3]); // actual flat allocator suffix capacity
    descriptor_.byte_size = descriptor_.capacity = size;
    const auto count = 1ull + children_.size() + (root ? root->constants.size() : 0);
    if (count > UINT16_MAX) throw std::runtime_error("PRES ushort child count overflow");
    descriptor_.child_count = static_cast<std::uint16_t>(count);
    if (root) {
        std::size_t sampler_descriptors = 0;
        for (const auto& c : root->constants) if (c.register_set == 3) {
            const auto m = first_material(materials_, c.name.text);
            if (m != pres_stage_no_index && (materials_[m].flags & 8)) continue;
            ++sampler_descriptors;
        }
        if (sampler_descriptors > ends[3]) throw std::runtime_error("GPU sampler suffix source extent");
    }
    arena_.resize(size); // whole flat span cleared ONCE, before raw defaults
    if (root) {
        raw_children_.reserve(root->constants.size());
        for (std::size_t i = 0; i != root->constants.size(); ++i) {
            const auto& c = root->constants[i];
            if (c.register_set > 3) throw std::runtime_error("Unsupported raw GPU CTAB descriptor register set");
            const auto m = first_material(materials_, c.name.text);
            const auto raw_offset = c.register_set == 3 ? sampler_base + 4ull * c.register_index :
                raw_offsets_[family(c.register_set)] + std::size_t(c.register_index) * (c.register_set == 0 ? 4 : 16);
            raw_children_.push_back({0, root_comment->decoded_index, i, m, raw_offset,
                                     c.register_set, c.register_index, c.register_count, false});
        }
        const unsigned rank[] = {2, 1, 0, 3};
        std::sort(raw_children_.begin(), raw_children_.end(), [&](const auto& x, const auto& y) {
            if (rank[x.register_set] != rank[y.register_set]) return rank[x.register_set] < rank[y.register_set];
            return x.register_index < y.register_index;
        });
        for (std::size_t k = 0; k != raw_children_.size(); ++k) {
            auto& raw_child = raw_children_[k];
            const auto& c = root->constants[raw_child.constant];
            const auto m = raw_child.material;
            const auto raw_offset = raw_child.raw_offset;
            const auto child_index = 1 + children_.size() + k;
            raw_child.child_index = child_index;
            if (m != pres_stage_no_index && (materials_[m].flags & 8)) {
                if (!(c.reserved & 2)) throw std::runtime_error("GPU first material match excluded by flag8");
                raw_child.excluded = true;
                raw_child.raw_offset = 0; // source excluded descriptor has no raw-bank address
                continue;
            }
            if (c.register_set == 3) {
                const auto p = raw_offset;
                if (!fits(p, 4, arena_.size())) throw std::runtime_error("GPU sampler extent");
                std::uint16_t source_index = 0;
                if (m != pres_stage_no_index) {
                    if (!materials_[m].sampler) throw std::runtime_error("GPU sampler requires explicit source sampler descriptor");
                    source_index = static_cast<std::uint16_t>(materials_[m].sampler->source_material_index + 1u);
                    raw_child.register_count = std::min(c.register_count, materials_[m].sampler->source_register_count);
                }
                store(arena_.data() + p, source_index);
                store(arena_.data() + p + 2, std::uint16_t(0));
                if (!fits(descriptor_.suffix_offset + 2 * descriptor_.suffix_count, 2, arena_.size()))
                    throw std::runtime_error("GPU sampler suffix extent");
                store(arena_.data() + descriptor_.suffix_offset + 2 * descriptor_.suffix_count, static_cast<std::uint16_t>(child_index));
                ++descriptor_.suffix_count; continue;
            }
            const auto j = family(c.register_set);
            const auto stride = j == 1 ? 4u : 16u;
            const auto p = raw_offsets_[j] + std::size_t(c.register_index) * stride;
            const auto extent = std::size_t(c.register_count) * stride;
            if (!extent) continue;
            if (!fits(p, extent, arena_.size())) throw std::runtime_error("GPU raw default destination extent");
            std::memset(arena_.data() + p, 0, extent);
            if (c.register_set == 1) for (std::size_t v = 0; v != c.register_count; ++v)
                store(arena_.data() + p + 16 * v + 8, std::uint32_t(1));
            if (c.has_defaults) {
                const auto offset = checked(root->offset + std::uint64_t(c.raw[4]));
                std::memcpy(arena_.data() + p, shader.source.data() + offset, extent);
            }
        }
    }
}

std::span<const std::uint8_t> PreshaderStage::raw_registers(D3d9PrsiRegisterSet set) const noexcept {
    const auto j = family(set); return std::span<const std::uint8_t>(arena_).subspan(raw_offsets_[j], raw_sizes_[j]);
}
PresStageResult PreshaderStage::evaluate(std::uint32_t threshold, PresWorkspace& workspace,
                                      const PresNumericProvider& provider, NumericEnvironment& env,
                                      PresMappedTable table3, PresMappedTable table9,
                                      PresMappedTable absent_ctab_table2) noexcept {
    for (std::size_t ci = 0; ci != children_.size(); ++ci) {
        const auto& child = children_[ci]; const auto& cpu = child.cpu;
        for (std::size_t bi = 0; bi != child.bindings.size(); ++bi) {
            const auto& binding = child.bindings[bi]; const auto& material = materials_[binding.material];
            if (material.generation <= threshold) continue;
            const auto& ctab = shader_->constant_tables[binding.constant_table]; const auto& c = ctab.constants[binding.constant];
            if (c.register_set == 3) continue; // source100fa556 has no sampler input conversion
            const auto j = c.register_set == 2 ? 0u : (c.register_set == 0 ? 1u : 2u);
            const auto p = cpu.input_offsets[j] + std::size_t(c.register_index) * (j == 1 ? 8 : 32);
            if (p > arena_.size()) return {PresStageError::input_range, ci, bi, c.offset, {}, "input binding physical extent"};
            const auto converted = convert_pres_material(material, std::span<std::uint8_t>(arena_).subspan(p), j == 1,
                                                         c.register_count, &ctab, c.type, env);
            if (!converted) return {converted.error, ci, bi, c.offset, {}, "material source/destination/metadata extent"};
        }
        PresMappedTables tables{};
        tables[2] = child.constant_table == pres_stage_no_index ? absent_ctab_table2 :
            PresMappedTable{std::span<std::uint8_t>(arena_).subspan(cpu.input_offsets[0]), cpu.input_mask, true};
        tables[3] = table3; tables[9] = table9;
        for (std::size_t j = 0; j != 3; ++j)
            tables[4 + j] = {std::span<std::uint8_t>(arena_).subspan(cpu.intermediate_offsets[j]), cpu.masks[j], true};
        const auto executed = evaluate_preshader(shader_->programs[child.program], child.runtime_literals, tables, workspace, provider, env);
        if (!executed) return {PresStageError::execution, ci, 0, executed.instruction_offset, executed, executed.detail};
        const auto& prsi = shader_->prsi_records[child.prsi];
        for (const auto set : d3d9_prsi_apply_order) {
            const auto j = family(set); const auto& map = prsi.output_maps[j];
            if (!cpu.header[j + 3]) continue; // actual second header triple is the source gate
            for (const auto& range : map.output_ranges) {
                const auto words = std::uint64_t(range.register_count) * (j == 1 ? 1 : 4);
                for (std::uint64_t w = 0; w != words; ++w) {
                    const auto s = std::uint64_t(cpu.intermediate_offsets[j]) + 32ull * range.register_start + w * (j == 1 ? 32 : 8);
                    const auto d = std::uint64_t(cpu.raw_offsets[j]) + std::uint64_t(range.register_start) * (j == 1 ? 4 : 16) + 4 * w;
                    if (s > arena_.size() || d > arena_.size() || !fits(static_cast<std::size_t>(s), 8, arena_.size()) ||
                        !fits(static_cast<std::size_t>(d), 4, arena_.size()))
                        return {PresStageError::scatter_range, ci, 0, range.offset, {}, "PRSI physical source/destination extent"};
                    const auto value = load<std::uint64_t>(arena_.data() + s);
                    const auto raw = j == 0 ? pres_double_to_float_word(value, env) : pres_double_to_integer_word(value, env);
                    store(arena_.data() + d, raw);
                }
            }
        }
    }
    return {};
}
} // namespace supercan
