#include "game/preshader_stage.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <algorithm>
#include <bit>
#include <charconv>
#include <stdexcept>
#include <cstring>
#include <iomanip>
#include <iostream>

namespace {
using namespace supercan;
using Bytes = std::vector<std::uint8_t>;
void word(Bytes& b, std::uint32_t x) { for (unsigned n = 0; n != 4; ++n) b.push_back(static_cast<std::uint8_t>(x >> (8 * n))); }
template<class T> T get(std::span<const std::uint8_t> b, std::size_t p = 0) { assert(p + sizeof(T) <= b.size()); T x; std::memcpy(&x, b.data() + p, sizeof x); return x; }
void put64(std::span<std::uint8_t> b, std::size_t p, double x) { const auto raw = std::bit_cast<std::uint64_t>(x); assert(p + 8 <= b.size()); std::memcpy(b.data() + p, &raw, 8); }
std::uint32_t f(float x) { return std::bit_cast<std::uint32_t>(x); }
std::uint64_t d(double x) { return std::bit_cast<std::uint64_t>(x); }
PresMaterial numeric(std::string name, EffectParameterType type, EffectParameterClass cls,
                     std::uint32_t elements, std::uint32_t a, std::uint32_t b,
                     std::vector<std::uint32_t> words, std::uint32_t generation = 1) {
    PresMaterial m; m.name = std::move(name); m.words = std::move(words); m.generation = generation;
    m.metadata.push_back({0, type, cls, elements, a, b});
    m.word_provenance = "authored independent raw words"; m.generation_provenance = "authored source stamp"; return m;
}
D3d9PresOperand operand(unsigned table, unsigned offset) { D3d9PresOperand o; o.reg.table = table; o.reg.encoded_component_offset = offset; return o; }
void move(D3d9PresProgram& p, unsigned table, unsigned dest, unsigned src_table, unsigned src, unsigned n = 1) {
    D3d9PresInstruction i; i.opcode = 0x100; i.token = (0x100u << 20) | n; i.component_count = n;
    i.input_begin = p.inputs.size(); i.input_count = 1; i.output = operand(table, dest);
    p.inputs.push_back(operand(src_table, src)); p.instructions.push_back(i); ++p.declared_instruction_count;
}
struct Fixture {
    Bytes marker{1, 0, 0, 0, 2, 0, 0, 0}, header, source;
    D3d9Shader shader;
    Fixture(std::array<std::uint32_t, 6> h = {3, 1, 1, 4, 1, 1}, bool inputs = true) {
        shader.streams.resize(2); shader.streams[0].stage = D3d9Stage::vertex;
        shader.streams[1].stage = D3d9Stage::preshader;
        shader.constant_tables.resize(inputs ? 2 : 1);
        comment(0, D3d9CommentKind::ctab, 0); comment(0, D3d9CommentKind::pres, 1);
        if (inputs) comment(1, D3d9CommentKind::ctab, 1);
        comment(1, D3d9CommentKind::fxlc, 0); comment(1, D3d9CommentKind::prsi, 0);
        comment(1, D3d9CommentKind::clit, 0); shader.literal_tables.emplace_back();
        shader.programs.emplace_back(); shader.programs[0].stream = 1;
        shader.prsi_records.emplace_back(); auto& prsi = shader.prsi_records[0]; prsi.structure_complete = prsi.mapping_complete = true;
        for (auto x : h) word(header, x);
        prsi.header.bytes = header;
        for (unsigned j = 0; j != 3; ++j) { prsi.output_maps[j].register_set = static_cast<D3d9PrsiRegisterSet>(j); prsi.output_maps[j].output_enabled = h[j + 3] != 0; }
    }
    void comment(std::size_t stream, D3d9CommentKind kind, std::size_t index) {
        D3d9Comment c; c.stream = stream; c.kind = kind; c.decoded_index = index; c.raw.bytes = marker;
        shader.records.push_back({0, stream, shader.comments.size(), D3d9RecordKind::comment}); shader.comments.push_back(c);
    }
    void constant(std::size_t table, const char* name, std::uint16_t set, std::uint16_t index,
                  std::uint16_t count, EffectParameterClass cls = EffectParameterClass::vector) {
        auto& t = shader.constant_tables[table]; D3d9Constant c; c.name.text = name; c.register_set = set;
        c.register_index = index; c.register_count = count; c.type = t.types.size();
        D3d9CtabType type; type.type_class = static_cast<std::uint16_t>(cls); t.types.push_back(type); t.constants.push_back(c);
    }
    void range(unsigned set, unsigned start, unsigned count) {
        auto& map = shader.prsi_records[0].output_maps[set]; D3d9PrsiRange r; r.register_start = start; r.register_count = count;
        map.output_ranges.push_back(r); ++map.range_count;
    }
};
void converter_assertions() {
    auto env = capture_pres_numeric_environment(0); std::array<std::uint8_t, 160> bank{};
    auto m = numeric("bool", EffectParameterType::boolean, EffectParameterClass::vector, 1, 2, 1, {0xffffffffu, 7, 0, 0});
    std::fill(bank.begin(), bank.end(), 0xa5);
    auto r = convert_pres_material(m, bank, false, 1, nullptr, 0, env); assert(r && r.produced_registers == 1);
    assert(get<std::uint64_t>(bank, 0) == d(-1)); assert(get<std::uint64_t>(bank, 8) == d(7));
    assert(get<std::uint64_t>(bank, 16) == 0xa5a5a5a5a5a5a5a5ull); // no untouched-lane fill
    m = numeric("overlap", EffectParameterType::floating, EffectParameterClass::vector, 1, 1, 2,
                {f(1), f(2), f(3), f(4), f(5), f(6), f(7), f(8)});
    bank.fill(0); r = convert_pres_material(m, bank, true, 2, nullptr, 0, env);
    assert(r && r.produced_registers == 2 && r.destination_byte == 16 && r.source_word == 8);
    for (unsigned i = 0; i != 5; ++i) assert(get<std::uint64_t>(bank, 8 * i) == d(i ? 4 + i : 1));
    bank.fill(0); r = convert_pres_material(m, bank, true, 1, nullptr, 0, env);
    assert(r && r.remaining_budget == 0 && r.source_word == 4 && r.destination_byte == 8);
    for (unsigned i = 0; i != 4; ++i) assert(get<std::uint64_t>(bank, 8 * i) == d(1 + i));
    bank.fill(0); r = convert_pres_material(m, std::span<std::uint8_t>(bank).first(16), true, 1, nullptr, 0, env);
    assert(!r && r.error == PresStageError::input_range); assert(get<std::uint64_t>(bank) == d(1)); assert(get<std::uint64_t>(bank, 8) == d(2));
    // Recursive struct: two matrix arrays repeat first INT matrix, then commit
    // 128 raw bytes so next member reads independently authored word33.
    PresMaterial packed; packed.words.resize(36); packed.words[0] = 11; packed.words[4] = 22;
    packed.words[16] = 91; packed.words[20] = 92; packed.words[32] = 33;
    packed.metadata = {{0, EffectParameterType::void_type, EffectParameterClass::structure, 1, 2, 0},
        {24, EffectParameterType::integer, EffectParameterClass::matrix_rows, 2, 1, 2},
        {52, EffectParameterType::integer, EffectParameterClass::vector, 1, 1, 1}};
    bank.fill(0); r = convert_pres_material(packed, bank, false, 3, nullptr, 0, env);
    assert(r && r.metadata_offset == 80 && r.source_word == 36 && r.produced_registers == 3);
    assert(get<std::uint64_t>(bank, 0) == d(11)); assert(get<std::uint64_t>(bank, 8) == d(22));
    assert(get<std::uint64_t>(bank, 32) == d(11)); assert(get<std::uint64_t>(bank, 40) == d(22));
    assert(get<std::uint64_t>(bank, 64) == d(33));
    bank.fill(0); r = convert_pres_material(packed, bank, false, 1, nullptr, 0, env);
    assert(r && r.metadata_offset == 52 && r.source_word == 16 && r.produced_registers == 1);
    // Struct arrays reset only metadata, leaving raw/destination advanced.
    packed.words = {1, 0, 0, 0, 2, 0, 0, 0};
    packed.metadata = {{0, EffectParameterType::void_type, EffectParameterClass::structure, 2, 1, 0},
                       {24, EffectParameterType::integer, EffectParameterClass::vector, 1, 1, 1}};
    bank.fill(0); r = convert_pres_material(packed, bank, false, 2, nullptr, 0, env);
    assert(r && r.metadata_offset == 52 && r.source_word == 8); assert(get<std::uint64_t>(bank, 32) == d(2));
    // Unsupported member keeps its cursor, so source visits it again rather
    // than inferring a leaf extent or skipping to the following numeric record.
    packed.metadata[1].type = EffectParameterType::texture;
    r = convert_pres_material(packed, bank, false, 2, nullptr, 0, env);
    assert(r && r.unsupported_leaf && r.metadata_offset == 24 && r.source_word == 0 && r.produced_registers == 0);
    // FLOAT transpose and class3 padding have separate actual source cursors.
    m = numeric("matrix", EffectParameterType::floating, EffectParameterClass::matrix_rows, 2, 2, 2, std::vector<std::uint32_t>(32));
    m.words[0] = f(1); m.words[1] = f(2); m.words[4] = f(3); m.words[5] = f(4);
    m.words[16] = f(5); m.words[17] = f(6); m.words[20] = f(7); m.words[21] = f(8);
    bank.fill(0); r = convert_pres_material(m, bank, false, 4, nullptr, 0, env);
    assert(r && r.source_word == 32); assert(get<std::uint64_t>(bank, 8) == d(3)); assert(get<std::uint64_t>(bank, 64) == d(5));
    m.metadata[0].type_class = EffectParameterClass::matrix_columns; m.metadata[0].dim_a = 1; m.metadata[0].dim_b = 1;
    bank.fill(0); r = convert_pres_material(m, bank, false, 2, nullptr, 0, env);
    assert(r && r.source_word == 32); assert(get<std::uint64_t>(bank, 32) == d(5));
    m = numeric("integer matrix", EffectParameterType::integer, EffectParameterClass::matrix_rows, 2, 2, 4,
                std::vector<std::uint32_t>(32));
    m.words[0] = 0xffffffffu; m.words[1] = 23; m.words[16] = 91;
    bank.fill(0); r = convert_pres_material(m, bank, true, 4, nullptr, 0, env);
    assert(r && r.source_word == 0 && r.produced_registers == 4);
    assert(get<std::uint64_t>(bank, 0) == d(-1) && get<std::uint64_t>(bank, 16) == d(-1));
    // CTAB supplies class ONLY, runtime dimensions/elements/type remain actual.
    D3d9ConstantTable wire; D3d9CtabType type; type.type_class = 2; type.rows = type.columns = 99;
    wire.types.push_back(type); m.metadata[0].type_class = EffectParameterClass::vector;
    bank.fill(0); r = convert_pres_material(m, bank, true, 4, &wire, 0, env);
    assert(r && r.source_word == 0 && r.produced_registers == 4);
    assert(get<std::uint64_t>(bank, 24) == d(23));
}
void stage_assertions() {
    Fixture fixture;
    fixture.constant(0, "rawFloat", 2, 0, 7); fixture.constant(0, "rawBool", 0, 0, 2);
    fixture.constant(0, "rawInt", 1, 0, 2);
    fixture.constant(1, "INPUT", 2, 0, 1); fixture.constant(1, "flag", 0, 0, 2);
    fixture.constant(1, "ival", 1, 0, 1);
    auto first = numeric("INPUT", EffectParameterType::floating, EffectParameterClass::vector, 1, 1, 1, {f(1.25f), f(-2.5f), f(3), f(-0.0f)}, 5);
    auto duplicate = first; duplicate.words[0] = f(99);
    auto lower = first; lower.name = "input"; lower.words[0] = f(88);
    auto boolean = numeric("flag", EffectParameterType::boolean, EffectParameterClass::vector, 1, 1, 2, {0xffffffffu, 0, 0, 0, 9, 0, 0, 0}, 5);
    auto integer = numeric("ival", EffectParameterType::integer, EffectParameterClass::vector, 1, 4, 1, {7, 0xfffffffeu, 3, 4}, 5);
    auto& p = fixture.shader.programs[0];
    move(p, 4, 0, 2, 0, 4); move(p, 5, 0, 2, 4); move(p, 5, 4, 2, 5);
    move(p, 6, 0, 2, 6, 4);
    // n28 allocates31 but mask31 resolves index31 into following BOOL bank.
    move(p, 4, 31, 2, 1);
    fixture.range(0, 0, 1); fixture.range(2, 0, 1); fixture.range(1, 0, 2);
    fixture.range(0, 0, 1); // ordered overlapping pair retained, not deduplicated
    PreshaderStage stage(fixture.shader, {first, duplicate, lower, boolean, integer});
    assert(stage.gpu_stage() == D3d9Stage::vertex && stage.children().size() == 1);
    const auto& child = stage.children()[0]; assert(child.bindings.size() == 3 && child.bindings[0].material == 0);
    assert(child.cpu.spans[0] == 31 && child.cpu.masks[0] == 31);
    assert(child.cpu.intermediate_offsets[1] == child.cpu.intermediate_offsets[0] + 31 * 8);
    assert(stage.descriptor().child_count == 5); assert(stage.raw_children().size() == 3);
    const auto ints = stage.raw_registers(D3d9PrsiRegisterSet::int4);
    assert(get<std::uint32_t>(ints, 8) == 1 && get<std::uint32_t>(ints, 24) == 1);
    PresWorkspace workspace; auto env = capture_pres_numeric_environment(0);
    assert(stage.evaluate(4, workspace, {}, env));
    const auto floats = stage.raw_registers(D3d9PrsiRegisterSet::float4);
    assert(get<std::uint32_t>(floats) == f(1.25f)); assert(get<std::uint32_t>(floats, 4) == f(-2.5f));
    assert(get<std::uint32_t>(floats, 12) == f(-0.0f)); assert(get<std::uint32_t>(floats, 16) == 0); // gap unchanged
    // Crossbank write changed first BOOL intermediate to-2.5; integer raw BOOL
    // scatter truncates to-2, and second BOOL selects index4, not index1.
    auto bools = stage.raw_registers(D3d9PrsiRegisterSet::boolean);
    assert(get<std::uint32_t>(bools) == 0xfffffffeu && get<std::uint32_t>(bools, 4) == 9);
    assert(get<std::uint32_t>(ints) == 7 && get<std::uint32_t>(ints, 4) == 0xfffffffeu);
    stage.materials()[0].words[0] = f(55); stage.materials()[0].generation = 4;
    assert(stage.evaluate(4, workspace, {}, env)); assert(get<std::uint32_t>(floats) == f(1.25f)); // equality no refresh
    stage.materials()[0].generation = 3; assert(stage.evaluate(4, workspace, {}, env)); assert(get<std::uint32_t>(floats) == f(1.25f));
    stage.materials()[0].generation = UINT32_MAX; assert(stage.evaluate(4, workspace, {}, env)); assert(get<std::uint32_t>(floats) == f(55));
    auto disabled_shader = fixture.shader; disabled_shader.prsi_records[0].output_maps[0].output_enabled = false;
    Bytes disabled_header = fixture.header;
    assert(disabled_header.size() >= 16);
    for (std::size_t byte = 12; byte != 16; ++byte) disabled_header.at(byte) = 0;
    disabled_shader.prsi_records[0].header.bytes = disabled_header;
    first.words[0] = f(66); PreshaderStage disabled(disabled_shader, {first, boolean, integer});
    const auto prior_float_word = f(55);
    std::memcpy(disabled.arena().data(), &prior_float_word, 4);
    assert(disabled.evaluate(4, workspace, {}, env));
    assert(get<std::uint32_t>(disabled.raw_registers(D3d9PrsiRegisterSet::float4)) == f(55));
    first.flags = 8; bool rejected = false;
    try { PreshaderStage invalid(fixture.shader, {first, duplicate}); } catch (const std::runtime_error&) { rejected = true; }
    assert(rejected); // first matching excluded, never try duplicate
    Fixture zero({0, 0, 0, 0, 0, 0}); zero.constant(1, "x", 2, 0, 1);
    PreshaderStage shared(zero.shader, {}); const auto& z = shared.children()[0].cpu;
    assert(z.spans[0] == 0 && z.spans[1] == 0 && z.spans[2] == 0);
    assert(z.intermediate_offsets[0] == z.intermediate_offsets[1] && z.intermediate_offsets[1] == z.intermediate_offsets[2]);
    assert(z.input_offsets[0] == z.intermediate_offsets[0] + 8);
    // Execution errors happen after input cache updates; no rollback/reset.
    auto error_shader = zero.shader; move(error_shader.programs[0], 4, 0, 3, 0);
    auto input = numeric("x", EffectParameterType::floating, EffectParameterClass::vector, 1, 1, 1, {f(2), f(3), f(4), f(5)});
    PreshaderStage error(error_shader, {input}); auto result = error.evaluate(0, workspace, {}, env);
    assert(!result && result.error == PresStageError::execution && result.execution.error == PresError::unmapped_table);
    assert(get<std::uint64_t>(error.arena(), error.children()[0].cpu.input_offsets[0]) == d(2));
    Bytes overflow_header; for (auto x : {UINT32_MAX, 0u, 0u, 1u, 0u, 0u}) word(overflow_header, x);
    auto overflow_shader = fixture.shader; overflow_shader.prsi_records[0].header.bytes = overflow_header; rejected = false;
    try { PreshaderStage invalid(overflow_shader, {}); } catch (const std::runtime_error&) { rejected = true; } assert(rejected);
    Fixture literal({0, 0, 0, 0, 0, 0}, false); Bytes actual_tail;
    word(actual_tail, 0); word(actual_tail, 0x40290000); // independent binary64 12.5
    literal.shader.literal_tables[0].unassigned_tail.bytes = actual_tail;
    move(literal.shader.programs[0], 4, 0, 1, 0);
    PreshaderStage projected(literal.shader, {});
    assert(projected.evaluate(0, workspace, {}, env));
    assert(literal.shader.literal_tables[0].declared_count == 0);
    assert(projected.children()[0].runtime_literals.declared_count == 1);
    assert(get<std::uint64_t>(projected.arena()) == 0x4029000000000000ull);
}
void scatter_order_assertions() {
    Fixture fixture({0, 0, 0, 1, 1, 1});
    fixture.constant(1, "reserve", 2, 0, 2);
    fixture.range(0, 1, 1); fixture.range(2, 0, 1); fixture.range(1, 0, 1);
    PreshaderStage stage(fixture.shader, {});
    const auto& c = stage.children()[0].cpu;
    put64(stage.arena(), c.intermediate_offsets[1], 13);
    put64(stage.arena(), c.intermediate_offsets[0] + 32, 21);
    put64(stage.arena(), c.intermediate_offsets[0] + 40, 22);
    for (unsigned n = 0; n != 4; ++n) put64(stage.arena(), c.intermediate_offsets[2] + 8 * n, 7 + n);
    PresWorkspace workspace; auto env = capture_pres_numeric_environment(0);
    assert(stage.evaluate(0, workspace, {}, env));
    // FLOAT crosses raw BOOL/INT; INT then BOOL overwrite those aliases.
    assert(get<std::uint32_t>(stage.raw_registers(D3d9PrsiRegisterSet::boolean)) == 13);
    for (unsigned n = 0; n != 4; ++n)
        assert(get<std::uint32_t>(stage.raw_registers(D3d9PrsiRegisterSet::int4), 4 * n) == 7 + n);
    put64(stage.arena(), c.intermediate_offsets[1], std::bit_cast<double>(0x7ff8000000000001ull));
    assert(stage.evaluate(0, workspace, {}, env));
    assert(get<std::uint32_t>(stage.raw_registers(D3d9PrsiRegisterSet::boolean)) == 0);
    env.conversion_capability_selector = 1;
    assert(stage.evaluate(0, workspace, {}, env));
    assert(get<std::uint32_t>(stage.raw_registers(D3d9PrsiRegisterSet::boolean)) == 0x80000000u);
    auto bad_shader = fixture.shader;
    D3d9PrsiRange bad; bad.register_start = UINT32_MAX; bad.register_count = 1;
    bad_shader.prsi_records[0].output_maps[0].output_ranges.push_back(bad);
    PreshaderStage error(bad_shader, {});
    const auto& e = error.children()[0].cpu;
    for (unsigned n = 0; n != 4; ++n) put64(error.arena(), e.intermediate_offsets[0] + 32 + 8 * n, 2 + n);
    const auto result = error.evaluate(0, workspace, {}, env);
    assert(!result && result.error == PresStageError::scatter_range);
    assert(get<std::uint32_t>(error.raw_registers(D3d9PrsiRegisterSet::boolean)) == f(2));
}
void default_assertions() {
    Fixture fixture({}, false); fixture.shader.records.erase(fixture.shader.records.begin() + 1, fixture.shader.records.end());
    fixture.constant(0, "f", 2, 0, 1); fixture.constant(0, "i", 1, 0, 1); fixture.constant(0, "b", 0, 0, 1);
    fixture.constant(0, "sampler", 3, 2, 1, EffectParameterClass::object);
    fixture.source.resize(128); fixture.shader.source = fixture.source;
    auto& root = fixture.shader.constant_tables[0]; root.offset = 0;
    auto& c = root.constants[0]; Bytes descriptor(16); word(descriptor, 64); c.raw.bytes = descriptor;
    c.has_defaults = true; c.defaults.bytes = std::span<const std::uint8_t>(fixture.source).subspan(64, 4); // reflection extent ONLY1
    const std::array<std::uint32_t, 4> expected{0x80000000u, 0x7fc12345u, 0x3f800000u, 0x12345678u};
    std::memcpy(fixture.source.data() + 64, expected.data(), 16);
    fixture.shader.comments[0].end_offset = 128;
    PreshaderStage stage(fixture.shader, {}); assert(stage.children().empty());
    const auto raw = stage.raw_registers(D3d9PrsiRegisterSet::float4); assert(std::memcmp(raw.data(), expected.data(), 16) == 0);
    assert(get<std::uint32_t>(stage.raw_registers(D3d9PrsiRegisterSet::boolean)) == 0);
    assert(get<std::uint32_t>(stage.raw_registers(D3d9PrsiRegisterSet::int4), 8) == 1);
    assert(stage.descriptor().suffix_count == 1 && stage.descriptor().capacity == stage.descriptor().suffix_offset + 6);
    assert(get<std::uint16_t>(stage.arena(), stage.descriptor().suffix_offset) == 4);
    auto sampler = numeric("sampler", EffectParameterType::texture, EffectParameterClass::object, 1, 0, 0, {});
    sampler.sampler = PresSamplerState{0x1234, 1};
    PreshaderStage bound_sampler(fixture.shader, {sampler}, nullptr, nullptr, 7, 42);
    assert(bound_sampler.identity().binding_index == 7 && bound_sampler.identity().selected_object_id == 42);
    const auto& sampler_child = bound_sampler.raw_children().back();
    assert(get<std::uint16_t>(bound_sampler.arena(), sampler_child.raw_offset) == 0x1235);
    assert(get<std::uint16_t>(bound_sampler.arena(), sampler_child.raw_offset + 2) == 0);
    // FourCC-only PRES is a real wire marker, but original API lookup ignores it.
    auto empty_shader = fixture.shader; empty_shader.comments.push_back({}); auto& empty = empty_shader.comments.back(); empty.kind = D3d9CommentKind::pres;
    Bytes fourcc; word(fourcc, 0x53455250); empty.raw.bytes = fourcc; empty.empty_pres = true;
    empty_shader.records.push_back({0, 0, empty_shader.comments.size() - 1, D3d9RecordKind::comment});
    PreshaderStage no_pres(empty_shader, {}); assert(no_pres.children().empty());
    auto pixel_shader = fixture.shader; pixel_shader.streams[0].stage = D3d9Stage::pixel;
    PreshaderStage pixel(pixel_shader, {}); assert(pixel.gpu_stage() == D3d9Stage::pixel);
    auto expression_shader = fixture.shader; expression_shader.streams[0].stage = D3d9Stage::expression; bool rejected = false;
    try { PreshaderStage standalone(expression_shader, {}); } catch (const std::runtime_error&) { rejected = true; } assert(rejected);
}
void root_excluded_extent_regression() {
    Fixture fixture({0, 0, 0, 0, 0, 0}, false);
    fixture.constant(0, "excluded", 2, 10, 1);
    fixture.shader.constant_tables[0].constants[0].reserved = 2;
    fixture.constant(0, "retainedBool", 0, 0, 1);
    fixture.constant(0, "retainedInt", 1, 0, 1);
    auto excluded = numeric("excluded", EffectParameterType::floating, EffectParameterClass::vector,
                            1, 4, 1, {f(1), f(2), f(3), f(4)});
    excluded.flags = 8;
    auto duplicate = excluded; duplicate.flags = 0;
    PreshaderStage stage(fixture.shader, {excluded, duplicate});
    assert(stage.raw_registers(D3d9PrsiRegisterSet::float4).empty());
    assert(stage.raw_registers(D3d9PrsiRegisterSet::boolean).size() == 4);
    assert(stage.raw_registers(D3d9PrsiRegisterSet::int4).size() == 16);
    assert(stage.children()[0].cpu.raw_offsets[1] == 0);
    assert(stage.children()[0].cpu.raw_offsets[2] == 4);
    assert(stage.children()[0].cpu.intermediate_offsets[0] == 20);
    assert(stage.descriptor().byte_size == 28);
    assert(stage.raw_children()[0].excluded && stage.raw_children()[0].material == 0);
    assert(get<std::uint32_t>(stage.raw_registers(D3d9PrsiRegisterSet::int4), 8) == 1);
    PresWorkspace workspace; auto env = capture_pres_numeric_environment(0);
    assert(stage.evaluate(0, workspace, {}, env));
    // The source reader skips excluded defaults BEFORE validating their
    // register-count extent. This reflected four-byte view is bounded, while
    // the excluded descriptor's full16-byte source ends exactly at the strict
    // CTAB boundary and would be rejected if it were retained.
    auto bad_default_shader = fixture.shader; Bytes source(128), descriptor(16);
    word(descriptor, 112);
    bad_default_shader.source = source;
    bad_default_shader.comments[0].end_offset = source.size();
    auto& constant = bad_default_shader.constant_tables[0].constants[0];
    constant.has_defaults = true; constant.raw.bytes = descriptor;
    constant.defaults.bytes = std::span<const std::uint8_t>(source).subspan(112, 4);
    bool constructed = false;
    try {
        PreshaderStage omitted(bad_default_shader, {excluded, duplicate});
        constructed = true;
        assert(omitted.descriptor().byte_size == 28);
        assert(omitted.raw_registers(D3d9PrsiRegisterSet::float4).empty());
    } catch (const std::runtime_error&) {}
    assert(constructed);
}
void root_absent_ctab_regression() {
    // Real authored wire: VS3 root with a nonempty, valid PRES containing MOV
    // from caller table3 and a FLOAT output map. No root CTAB exists. The
    // original typed constructor must never construct/execute this child.
    Bytes pres;
    word(pres, 0x54580100);
    const auto comment_words = [&](std::uint32_t fourcc, std::initializer_list<std::uint32_t> body) {
        word(pres, (static_cast<std::uint32_t>(body.size() + 1) << 16) | 0xfffe);
        word(pres, fourcc);
        for (auto x : body) word(pres, x);
    };
    comment_words(0x49535250, {0, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0});
    comment_words(0x434c5846, {1, 0x10000001, 1, 0, 3, 0, 0, 4, 0});
    comment_words(0x54494c43, {1, 0, 0x3ff00000});
    word(pres, 0xffff);
    Bytes shader_bytes;
    word(shader_bytes, 0xfffe0300);
    word(shader_bytes, (static_cast<std::uint32_t>(pres.size() / 4 + 1) << 16) | 0xfffe);
    word(shader_bytes, 0x53455250);
    shader_bytes.insert(shader_bytes.end(), pres.begin(), pres.end());
    word(shader_bytes, 0xffff);
    const auto shader = load_d3d9_shader(shader_bytes);
    PreshaderStage stage(shader, {});
    PresWorkspace workspace; auto env = capture_pres_numeric_environment(0);
    assert(stage.evaluate(0, workspace, {}, env));
    assert(stage.children().empty());
    assert(stage.raw_children().empty());
    assert(stage.descriptor().child_count == 1);
    assert(stage.descriptor().byte_size == 0 && stage.arena().empty());
    for (const auto set : d3d9_prsi_apply_order) assert(stage.raw_registers(set).empty());
}
std::uint32_t number(std::string_view text) {
    std::uint32_t value{}; const bool hex = text.starts_with("0x"); if (hex) text.remove_prefix(2);
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value, hex ? 16 : 10);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
        throw std::runtime_error("invalid authored DWORD");
    return value;
}
// Local public consumer accepts original FXO/program identity plus EXPLICIT
// source-authored words/metadata/stamps. It does not infer runtime DIM_A/B from
// reflection, install an FP environment or claim these are live frame inputs.
int consumer(int argc, char** argv) {
    if (argc < 4 || std::string_view(argv[1]) != "--effect") throw std::runtime_error("usage: --effect FXO PROGRAM_INDEX [--stamp DWORD] [--selector DWORD] [--material NAME TYPE CLASS ELEMENTS DIM_A DIM_B GENERATION WORDCSV]...");
    ResourceData owner; owner.origin = argv[2]; owner.bytes = read_asset_file(argv[2]); const auto effect = load_effect(owner.bytes);
    const auto program = number(argv[3]); if (program >= effect.programs.size()) throw std::runtime_error("effect program index extent");
    std::vector<PresMaterial> material; std::uint32_t stamp = 0, selector = 0;
    std::size_t binding_index = pres_stage_no_index; std::uint32_t object_id = effect_no_index;
    for (int a = 4; a < argc;) {
        const std::string_view option = argv[a++];
        if (option == "--stamp" || option == "--selector") { if (a == argc) throw std::runtime_error("missing DWORD"); (option == "--stamp" ? stamp : selector) = number(argv[a++]); }
        else if (option == "--binding" || option == "--object") {
            if (a == argc) throw std::runtime_error("missing source identity DWORD");
            const auto value = number(argv[a++]);
            if (option == "--binding") binding_index = value; else object_id = value;
        }
        else if (option == "--material") {
            if (argc - a < 8) throw std::runtime_error("missing explicit material arguments");
            const std::string name = argv[a++]; const auto type = static_cast<EffectParameterType>(number(argv[a++]));
            const auto cls = static_cast<EffectParameterClass>(number(argv[a++])); const auto elements = number(argv[a++]);
            const auto dim_a = number(argv[a++]), dim_b = number(argv[a++]), generation = number(argv[a++]);
            std::string_view words = argv[a++]; std::vector<std::uint32_t> raw;
            while (!words.empty()) { const auto comma = words.find(','); raw.push_back(number(words.substr(0, comma))); if (comma == std::string_view::npos) break; words.remove_prefix(comma + 1); }
            material.push_back(numeric(name, type, cls, elements, dim_a, dim_b, std::move(raw), generation));
        } else throw std::runtime_error("unknown consumer option");
    }
    PreshaderStage stage(effect.programs[program], std::move(material), &owner, &effect, binding_index, object_id);
    PresWorkspace workspace; auto env = capture_pres_numeric_environment(selector);
    const auto result = stage.evaluate(stamp, workspace, {}, env); // imports require an actual supplied provider
    std::cout << "source=" << owner.origin << " program=" << program << " input_provenance=authored-not-live provider=none selector=" << selector << " status=" << static_cast<unsigned>(result.error) << '\n';
    for (auto set : d3d9_prsi_apply_order) {
        const auto bank = stage.raw_registers(set); std::cout << "bank=" << static_cast<unsigned>(set) << " words=" << bank.size() / 4;
        for (std::size_t i = 0; i != bank.size(); i += 4) std::cout << " " << std::hex << std::setw(8) << std::setfill('0') << get<std::uint32_t>(bank, i);
        std::cout << std::dec << '\n';
    }
    if (!result) std::cerr << result.detail << " instruction=" << result.execution.instruction_offset << " table=" << result.execution.table << '\n';
    return result ? 0 : 2;
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc > 1) return consumer(argc, argv);
        root_absent_ctab_regression(); root_excluded_extent_regression();
        converter_assertions(); stage_assertions(); scatter_order_assertions(); default_assertions();
        std::cout << "PRES stage authored byte-exact assertions passed\n"; return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
