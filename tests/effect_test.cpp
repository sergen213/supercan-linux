#include "assets/effect.hpp"

#include <array>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using Bytes = std::vector<std::uint8_t>;
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
void word(Bytes& b, std::uint32_t value) {
    for (unsigned i=0; i<4; ++i) b.push_back(static_cast<std::uint8_t>(value >> (i*8)));
}
void words(Bytes& b, std::initializer_list<std::uint32_t> values) { for (auto v : values) word(b,v); }
void patch(Bytes& b, std::size_t offset, std::uint32_t value) {
    for (unsigned i=0; i<4; ++i) b.at(offset+i)=static_cast<std::uint8_t>(value >> (i*8));
}
std::uint32_t append(Bytes& b, std::initializer_list<std::uint32_t> values) {
    const auto offset=static_cast<std::uint32_t>(b.size()-8); words(b,values); return offset;
}
std::uint32_t name(Bytes& b, std::string_view text) {
    const auto offset=static_cast<std::uint32_t>(b.size()-8);
    word(b,static_cast<std::uint32_t>(text.size()+1));
    b.insert(b.end(),text.begin(),text.end()); b.push_back(0);
    while (b.size()%4) b.push_back(0);
    return offset;
}
std::uint32_t numeric(Bytes& b, std::uint32_t n, std::uint32_t elements=0) {
    return append(b,{3,0,n,0,elements,1,1});
}
std::uint32_t object(Bytes& b, std::uint32_t type, std::uint32_t n, std::uint32_t elements=0) {
    return append(b,{type,4,n,0,elements});
}
void state(Bytes& b, std::uint32_t op, std::uint32_t index, std::uint32_t type, std::uint32_t value) {
    words(b,{op,index,type,value});
}
void payload(Bytes& b, const Bytes& bytes) {
    word(b,static_cast<std::uint32_t>(bytes.size())); b.insert(b.end(),bytes.begin(),bytes.end());
    while (b.size()%4) b.push_back(0xa5);
}
Bytes encoded(std::initializer_list<std::uint32_t> values) { Bytes b; words(b,values); return b; }
Bytes reference(std::string_view text) { Bytes b(text.begin(),text.end()); b.push_back(0); return b; }
struct Fixture {
    Bytes bytes;
    std::size_t metadata{}, first_parameter{}, first_state{}, sampler_value{}, shader_payload{}, reference_payload{};
    std::uint32_t scalar_type{};
};
Fixture fixture() {
    Fixture f; auto& b=f.bytes; words(b,{0xfeff0901,0,0}); // Empty name at relative offset zero.
    const auto numbers=name(b,"numbers"), group=name(b,"group"), x=name(b,"x"), axis=name(b,"axis");
    const auto labels=name(b,"labels"), samplers=name(b,"samplers"), shader=name(b,"shader");
    const auto note=name(b,"note"), technique=name(b,"quality"), pass=name(b,"draw"), fixed=name(b,"fixed");
    const auto arr_type=numeric(b,numbers,2); f.scalar_type=numeric(b,0);
    const auto struct_type=append(b,{0,5,group,0,0,2, 3,0,x,0,0,1,1, 3,1,axis,0,2,2,1});
    const auto str_type=object(b,4,labels,2), sampler_type=object(b,10,samplers,2);
    const auto shader_type=object(b,15,shader), annotation_type=object(b,4,note);
    const auto arr_value=append(b,{0x80000000,0x7fc01234});
    const auto struct_value=append(b,{0x3f800000,1,2,3,4});
    const auto str_value=append(b,{1,1}), shader_value=append(b,{2}), annotation_value=append(b,{1});
    const auto scalar_value=append(b,{0x12345678});
    f.sampler_value=b.size(); const auto sampler_value=static_cast<std::uint32_t>(b.size()-8);
    word(b,1); state(b,0,5,f.scalar_type,scalar_value);
    word(b,1); state(b,0,6,f.scalar_type,scalar_value);
    f.metadata=b.size(); patch(b,4,static_cast<std::uint32_t>(f.metadata-8));
    words(b,{5,1,17,3}); f.first_parameter=b.size();
    words(b,{arr_type,arr_value,0x91,1, annotation_type,annotation_value});
    words(b,{struct_type,struct_value,0,0, str_type,str_value,0,0, sampler_type,sampler_value,0,0, shader_type,shader_value,0,0});
    words(b,{technique,1,2, annotation_type,annotation_value});
    words(b,{pass,1,3, annotation_type,annotation_value}); f.first_state=b.size();
    state(b,0,9,f.scalar_type,scalar_value); state(b,0,10,f.scalar_type,scalar_value);
    state(b,146,0,shader_type,shader_value);
    words(b,{fixed,0,0}); // Authored no-shader pass must survive.
    words(b,{3,4});
    word(b,1); payload(b,reference("old")); word(b,1); payload(b,reference("new"));
    word(b,2); f.shader_payload=b.size()+4; payload(b,encoded({0xffff0200,0x0000ffff}));
    words(b,{0,0,0xffffffff,0,1}); f.reference_payload=b.size()+4; payload(b,reference("numbers[1]"));
    words(b,{0,0,0xffffffff,0,2});
    Bytes selector; word(selector,7); const auto ref=reference("labels"); selector.insert(selector.end(),ref.begin(),ref.end());
    const auto expression=encoded({0x46580200,0x0000ffff}); selector.insert(selector.end(),expression.begin(),expression.end()); payload(b,selector);
    words(b,{0,0,0xffffffff,2,0}); payload(b,encoded({0xffff0300,0x0000ffff}));
    words(b,{0xffffffff,3,1,0,1}); payload(b,reference("group.axis[1]"));
    b.insert(b.end(),{0xde,0xad,0xbe}); return f;
}
std::uint32_t raw_word(std::span<const std::uint8_t> b) {
    return std::uint32_t(b[0]) | (std::uint32_t(b[1])<<8) | (std::uint32_t(b[2])<<16) | (std::uint32_t(b[3])<<24);
}
void rejects(const Bytes& b) {
    try { (void)supercan::load_effect(b); } catch (const std::runtime_error&) { return; }
    throw std::runtime_error("malformed effect accepted");
}
void graph_test() {
    const auto f=fixture(); const auto e=supercan::load_effect(f.bytes);
    check(e.parameters.size()==5 && e.techniques.size()==1 && e.techniques[0].passes.size()==2,"declaration/pass order retained");
    const auto& p=e.parameter_records[e.parameters[0]]; const auto& a=e.values[p.value];
    check(p.flags==0x91 && p.annotations.size()==1 && a.children.size()==2,"array and annotation declaration");
    check(raw_word(e.values[a.children[0]].raw)==0x80000000 && raw_word(e.values[a.children[1]].raw)==0x7fc01234,"numeric bits including signed zero/NaN unchanged");
    const auto& s=e.values[e.parameter_records[e.parameters[1]].value];
    const auto& t=e.types[s.type];
    check(t.members.size()==2 && e.types[t.members[1]].rows==1 && e.types[t.members[1]].columns==2 && t.storage_bytes==20,"nested vector array type and source dimensions");
    const auto& nested=e.values[s.children[1]];
    check(nested.children.size()==2 && raw_word(e.values[nested.children[1]].raw)==3 && e.values[nested.children[1]].offset==e.values[s.children[0]].offset+12,"struct/array numeric storage cursor");
    const auto& draw=e.techniques[0].passes[0];
    check(draw.states.size()==3 && e.states[draw.states[0]].operation_name=="D3DRS_ZENABLE" && e.states[draw.states[0]].index==9 && e.states[draw.states[1]].index==10,"duplicate state operations preserve order/index");
    check(e.techniques[0].passes[1].name.text=="fixed" && e.techniques[0].passes[1].states.empty(),"fixed-function pass survives");
    check(e.states[draw.states[0]].resources==std::vector<std::uint32_t>{0,1},"ordered binding replacements");
    check(e.resources[0].parameter_name.text=="numbers[1]" && e.resources[0].matching_symbols.size()==1 && e.resources[1].selector_program!=supercan::effect_no_index,"parameter reference and selector program");
    const auto& symbol=e.symbols[e.resources[0].matching_symbols[0]];
    check(raw_word(e.values[symbol.value].raw)==0x7fc01234,"parameter reference resolves actual array element");
    const auto& samplers=e.values[e.parameter_records[e.parameters[3]].value];
    check(e.resources[3].state==e.values[samplers.children[1]].states[0] && e.states[e.resources[3].state].index==6,"resource targets selected sampler array element");
    check(e.objects.size()==7 && e.object_slots[1]==1 && e.object_slots[2]==5 && e.object_slots[0]==6,"all assignments and final object slots");
    check(e.objects[0].raw[0]=='o' && e.objects[1].raw[0]=='n' && e.programs.size()==3,"old object payloads and all shader/expression programs retained");
    check(e.objects[2].raw.data()==f.bytes.data()+f.shader_payload && e.raw.data()==f.bytes.data() && e.trailing_bytes.size()==3,"borrowed raw identity and trailing bytes");
    check(e.types[p.type].raw.data()==f.bytes.data()+e.types[p.type].offset && e.types[p.type].name.raw.back()==0,"borrowed type/name exact extents");
}
void boundary_test() {
    auto f=fixture(); auto bad=f.bytes;
    patch(bad,f.first_parameter,0xfffffff0); rejects(bad);
    bad=f.bytes; patch(bad,f.metadata,0xffffffff); rejects(bad);
    bad=f.bytes; patch(bad,f.first_state,0xffffffff);
    const auto unknown=supercan::load_effect(bad);
    const auto& unknown_state=unknown.states[unknown.techniques[0].passes[0].states[0]];
    check(unknown_state.operation==0xffffffff && unknown_state.operation_name.empty() && raw_word(unknown_state.raw)==0xffffffff,"bounded unknown operation remains explicit, not a substituted state");
    bad=f.bytes; patch(bad,f.reference_payload-4,0xffffffff); rejects(bad);
    bad=f.bytes; bad[f.reference_payload+10]=1; rejects(bad); // Remove the only NUL.
    bad=f.bytes; patch(bad,f.sampler_value+4+8,static_cast<std::uint32_t>(f.sampler_value-8)); rejects(bad); // Invalid type.
    // A sampler value containing a state referring back to itself is an actual source cycle.
    Bytes cycle; words(cycle,{0xfeff0901,0,0});
    const auto sampler=object(cycle,10,0); const auto value=static_cast<std::uint32_t>(cycle.size()-8);
    word(cycle,1); state(cycle,0,0,sampler,value);
    const auto metadata=cycle.size(); patch(cycle,4,static_cast<std::uint32_t>(metadata-8));
    words(cycle,{1,0,0,0,sampler,value,0,0,0,0}); rejects(cycle);
    // Repeated aliases are not cycles, and duplicated names remain resolvable declarations.
    Bytes alias; words(alias,{0xfeff0901,0,0}); const auto n=name(alias,"same"), type=numeric(alias,n), v=append(alias,{42});
    const auto m=alias.size(); patch(alias,4,static_cast<std::uint32_t>(m-8));
    words(alias,{2,0,0,0,type,v,0,0,type,v,0,0,0,0});
    const auto e=supercan::load_effect(alias);
    check(e.parameters.size()==2 && e.symbols.size()==2 && e.symbols[0].name==e.symbols[1].name && e.types.size()==1 && raw_word(e.values[e.symbols[1].value].raw)==42,"valid declaration aliases and repeated symbols");
    bad=alias; patch(bad,8+type+16,0xffffffff); rejects(bad);
    bad=f.bytes; bad.resize(f.shader_payload+7); rejects(bad);
    bad=f.bytes; patch(bad,8+f.scalar_type+20,5); rejects(bad);
    bad=f.bytes; patch(bad,f.metadata+12,1); rejects(bad);
    bad=f.bytes; bad[f.reference_payload]='x'; rejects(bad);
    Bytes deep; words(deep,{0xfeff0901,0,0}); const auto nested_type=static_cast<std::uint32_t>(deep.size()-8);
    for (unsigned i=0; i<65; ++i) words(deep,{0,5,0,0,0,1});
    words(deep,{3,0,0,0,0,1,1}); const auto initial=append(deep,{0});
    const auto meta=deep.size(); patch(deep,4,static_cast<std::uint32_t>(meta-8));
    words(deep,{1,0,0,0,nested_type,initial,0,0,0,0}); rejects(deep);
    auto shared_sampler=[](unsigned levels) {
        Bytes b; words(b,{0xfeff0901,0,0}); const auto t=object(b,10,0);
        auto previous=append(b,{0});
        for (unsigned i=0; i<levels; ++i) {
            const auto current=static_cast<std::uint32_t>(b.size()-8);
            word(b,2); state(b,0,0,t,previous); state(b,0,1,t,previous); previous=current;
        }
        const auto metadataOffset=b.size(); patch(b,4,static_cast<std::uint32_t>(metadataOffset-8));
        words(b,{1,0,0,0,t,previous,0,0,0,0}); return b;
    };
    const auto small=shared_sampler(2); const auto shared=supercan::load_effect(small);
    check(shared.values.size()==7 && shared.states.size()==6 &&
          shared.values[shared.parameter_records[shared.parameters[0]].value].states.size()==2,"sibling sampler aliases retain every ordered state occurrence without cycle confusion");
    rejects(shared_sampler(16)); // Bounded source DAG must not expand exponentially without an aggregate limit.
}
void mixed_object_and_reference_test() {
    Bytes b; words(b,{0xfeff0901,0,0}); const auto root=name(b,"mixed"), n=name(b,"same");
    const auto scalar=numeric(b,n), mixed=append(b,{0,5,root,0,0,2, 3,0,0,0,0,1,1, 4,4,0,0,0});
    const auto initial=append(b,{1,0x7fc01234}), scalar_value=append(b,{71});
    const auto shader_type=object(b,16,0), shader_value=append(b,{0});
    const auto meta=b.size(); patch(b,4,static_cast<std::uint32_t>(meta-8));
    words(b,{3,1,0,2,mixed,initial,0,0,scalar,scalar_value,0,0,scalar,scalar_value,0,0});
    words(b,{0,0,1,0,0,2}); state(b,0,0,scalar,scalar_value); state(b,146,0,shader_type,shader_value);
    words(b,{1,2}); word(b,1); payload(b,reference("stored"));
    words(b,{0,0,0xffffffff,0,1}); payload(b,reference("same"));
    words(b,{0,0,0xffffffff,1,0}); payload(b,{});
    const auto e=supercan::load_effect(b); const auto& v=e.values[e.parameter_records[e.parameters[0]].value];
    check(v.children.size()==2 && raw_word(e.values[v.children[0]].raw)==1 && e.values[v.children[1]].object_id==1 &&
          e.values[v.children[0]].offset==e.values[v.children[1]].offset,"mixed struct preserves original independent numeric/object cursors");
    check(e.resources[0].matching_symbols.size()==2 &&
          e.symbols[e.resources[0].matching_symbols[0]].value!=e.symbols[e.resources[0].matching_symbols[1]].value,"repeated declarations produce ordered distinct reference targets");
    check(e.objects[e.resources[1].object].raw.empty() && e.objects[e.resources[1].object].program==supercan::effect_no_index &&
          e.object_slots[0]==2,"authored empty shader binding consumes a real object replacement without fabricating code");
    // Bound selector header reads to the payload, not adjacent size words/padding.
    Bytes short_selector; words(short_selector,{0xfeff0901,0,0}); const auto st=numeric(short_selector,0), sv=append(short_selector,{0});
    const auto sm=short_selector.size(); patch(short_selector,4,static_cast<std::uint32_t>(sm-8));
    words(short_selector,{0,1,0,1,0,0,1,0,0,1}); state(short_selector,0,0,st,sv);
    words(short_selector,{0,1,0,0,0xffffffff,0,2}); payload(short_selector,{1,2,3}); rejects(short_selector);
}
}
int main() {
    try { graph_test(); boundary_test(); mixed_object_and_reference_test(); std::cout << "effect tests passed\n"; return 0; }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
