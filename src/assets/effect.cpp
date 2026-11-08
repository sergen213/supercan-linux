#include "effect.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <stdexcept>
#include <utility>

namespace supercan {
namespace {
constexpr std::size_t file_limit = 64u * 1024u * 1024u;
constexpr std::size_t node_limit = 1'000'000;
[[noreturn]] void fail(const char* reason) { throw std::runtime_error(reason); }
void require(bool condition, const char* reason) { if (!condition) fail(reason); }

// Original effect operation table indices, not D3DRS/D3DTSS enum values.
constexpr std::string_view operation_names[] = {
    "D3DRS_ZENABLE", "D3DRS_FILLMODE", "D3DRS_SHADEMODE", "D3DRS_ZWRITEENABLE", "D3DRS_ALPHATESTENABLE", "D3DRS_LASTPIXEL", "D3DRS_SRCBLEND", "D3DRS_DESTBLEND", "D3DRS_CULLMODE", "D3DRS_ZFUNC", "D3DRS_ALPHAREF", "D3DRS_ALPHAFUNC", "D3DRS_DITHERENABLE", "D3DRS_ALPHABLENDENABLE", "D3DRS_FOGENABLE", "D3DRS_SPECULARENABLE", "D3DRS_FOGCOLOR", "D3DRS_FOGTABLEMODE", "D3DRS_FOGSTART", "D3DRS_FOGEND", "D3DRS_FOGDENSITY", "D3DRS_RANGEFOGENABLE", "D3DRS_STENCILENABLE", "D3DRS_STENCILFAIL", "D3DRS_STENCILZFAIL", "D3DRS_STENCILPASS", "D3DRS_STENCILFUNC", "D3DRS_STENCILREF", "D3DRS_STENCILMASK", "D3DRS_STENCILWRITEMASK", "D3DRS_TEXTUREFACTOR", "D3DRS_WRAP0", "D3DRS_WRAP1", "D3DRS_WRAP2", "D3DRS_WRAP3", "D3DRS_WRAP4", "D3DRS_WRAP5", "D3DRS_WRAP6", "D3DRS_WRAP7", "D3DRS_WRAP8", "D3DRS_WRAP9", "D3DRS_WRAP10", "D3DRS_WRAP11", "D3DRS_WRAP12", "D3DRS_WRAP13", "D3DRS_WRAP14", "D3DRS_WRAP15", "D3DRS_CLIPPING", "D3DRS_LIGHTING", "D3DRS_AMBIENT", "D3DRS_FOGVERTEXMODE", "D3DRS_COLORVERTEX", "D3DRS_LOCALVIEWER", "D3DRS_NORMALIZENORMALS", "D3DRS_DIFFUSEMATERIALSOURCE", "D3DRS_SPECULARMATERIALSOURCE", "D3DRS_AMBIENTMATERIALSOURCE", "D3DRS_EMISSIVEMATERIALSOURCE", "D3DRS_VERTEXBLEND", "D3DRS_CLIPPLANEENABLE", "D3DRS_POINTSIZE", "D3DRS_POINTSIZE_MIN", "D3DRS_POINTSIZE_MAX", "D3DRS_POINTSPRITEENABLE", "D3DRS_POINTSCALEENABLE", "D3DRS_POINTSCALE_A", "D3DRS_POINTSCALE_B", "D3DRS_POINTSCALE_C", "D3DRS_MULTISAMPLEANTIALIAS", "D3DRS_MULTISAMPLEMASK", "D3DRS_PATCHEDGESTYLE", "D3DRS_DEBUGMONITORTOKEN", "D3DRS_INDEXEDVERTEXBLENDENABLE", "D3DRS_COLORWRITEENABLE", "D3DRS_TWEENFACTOR", "D3DRS_BLENDOP", "D3DRS_POSITIONDEGREE", "D3DRS_NORMALDEGREE", "D3DRS_SCISSORTESTENABLE", "D3DRS_SLOPESCALEDEPTHBIAS", "D3DRS_ANTIALIASEDLINEENABLE", "D3DRS_MINTESSELLATIONLEVEL", "D3DRS_MAXTESSELLATIONLEVEL", "D3DRS_ADAPTIVETESS_X", "D3DRS_ADAPTIVETESS_Y", "D3DRS_ADAPTIVETESS_Z", "D3DRS_ADAPTIVETESS_W", "D3DRS_ENABLEADAPTIVETESSELLATION", "D3DRS_TWOSIDEDSTENCILMODE", "D3DRS_CCW_STENCILFAIL", "D3DRS_CCW_STENCILZFAIL", "D3DRS_CCW_STENCILPASS", "D3DRS_CCW_STENCILFUNC", "D3DRS_COLORWRITEENABLE1", "D3DRS_COLORWRITEENABLE2", "D3DRS_COLORWRITEENABLE3", "D3DRS_BLENDFACTOR", "D3DRS_SRGBWRITEENABLE", "D3DRS_DEPTHBIAS", "D3DRS_SEPARATEALPHABLENDENABLE", "D3DRS_SRCBLENDALPHA", "D3DRS_DESTBLENDALPHA", "D3DRS_BLENDOPALPHA",
    "D3DTSS_COLOROP", "D3DTSS_COLORARG0", "D3DTSS_COLORARG1", "D3DTSS_COLORARG2", "D3DTSS_ALPHAOP", "D3DTSS_ALPHAARG0", "D3DTSS_ALPHAARG1", "D3DTSS_ALPHAARG2", "D3DTSS_RESULTARG", "D3DTSS_BUMPENVMAT00", "D3DTSS_BUMPENVMAT01", "D3DTSS_BUMPENVMAT10", "D3DTSS_BUMPENVMAT11", "D3DTSS_TEXCOORDINDEX", "D3DTSS_BUMPENVLSCALE", "D3DTSS_BUMPENVLOFFSET", "D3DTSS_TEXTURETRANSFORMFLAGS", "D3DTSS_CONSTANT",
    "NPatchMode", "FVF", "D3DTS_PROJECTION", "D3DTS_VIEW", "D3DTS_WORLD", "D3DTS_TEXTURE0", "MaterialDiffuse", "MaterialAmbient", "MaterialSpecular", "MaterialEmissive", "MaterialPower", "LightType", "LightDiffuse", "LightSpecular", "LightAmbient", "LightPosition", "LightDirection", "LightRange", "LightFallOff", "LightAttenuation0", "LightAttenuation1", "LightAttenuation2", "LightTheta", "LightPhi", "LightEnable", "Vertexshader", "Pixelshader", "VertexShaderConstantF", "VertexShaderConstantB", "VertexShaderConstantI", "VertexShaderConstant", "VertexShaderConstant1", "VertexShaderConstant2", "VertexShaderConstant3", "VertexShaderConstant4", "PixelShaderConstantF", "PixelShaderConstantB", "PixelShaderConstantI", "PixelShaderConstant", "PixelShaderConstant1", "PixelShaderConstant2", "PixelShaderConstant3", "PixelShaderConstant4", "Texture", "AddressU", "AddressV", "AddressW", "BorderColor", "MagFilter", "MinFilter", "MipFilter", "MipMapLodBias", "MaxMipLevel", "MaxAnisotropy", "SRGBTexture", "ElementIndex", "DMapOffset", "Sampler"
};

class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {
        require(bytes.size() >= 8 && bytes.size() <= file_limit, "FX9 input size outside bounds");
        budget_ = std::min(node_limit, bytes.size() * 16 + 64);
        effect_.raw = bytes;
    }
    Effect parse();
private:
    struct Cursor { std::size_t offset; };
    std::span<const std::uint8_t> bytes_;
    Effect effect_;
    std::size_t budget_{};
    std::size_t string_budget_{};
    std::map<std::uint32_t,EffectName> names_;
    std::map<std::size_t,std::uint32_t> type_indices_;
    std::vector<std::size_t> active_states_;
    std::map<std::string_view,std::vector<std::uint32_t>,std::less<>> symbol_indices_;

    void extent(std::size_t offset, std::size_t size) const {
        require(offset <= bytes_.size() && size <= bytes_.size()-offset, "FX9 extent outside input");
    }
    std::span<const std::uint8_t> span(std::size_t offset, std::size_t size) const {
        extent(offset,size); return bytes_.subspan(offset,size);
    }
    std::uint32_t word(Cursor& cur) const {
        const auto b=span(cur.offset,4); cur.offset+=4;
        return std::uint32_t(b[0]) | (std::uint32_t(b[1])<<8) | (std::uint32_t(b[2])<<16) | (std::uint32_t(b[3])<<24);
    }
    std::size_t relative(std::uint32_t offset) const {
        require(offset <= bytes_.size()-8, "FX9 relative offset outside input"); return 8u+offset;
    }
    void count(std::uint32_t n, std::size_t minimum, std::size_t offset=0) const {
        extent(offset,0);
        require(n <= node_limit && n <= (bytes_.size()-offset)/minimum, "FX9 count exceeds bounded record extent");
    }
    void work(std::size_t n=1) {
        require(n <= budget_, "FX9 aggregate graph/work boundary exceeded"); budget_-=n;
    }
    void depth(unsigned n) const { require(n<=64,"FX9 nesting exceeds 64"); }
    EffectName name(std::uint32_t offset);
    EffectName reference_name(std::span<const std::uint8_t> raw, std::size_t offset) const;
    std::uint32_t type(Cursor& cur, unsigned nesting=0);
    std::uint32_t value(std::uint32_t type_id, Cursor& cur, unsigned nesting=0,
                        std::size_t numeric_base=static_cast<std::size_t>(-1), bool element=false);
    std::uint32_t parameter(Cursor& cur, bool annotation=false);
    std::uint32_t state(Cursor& cur, unsigned nesting);
    EffectPass pass(Cursor& cur);
    EffectTechnique technique(Cursor& cur);
    std::uint32_t payload(Cursor& cur, std::uint32_t object_id, EffectObjectSource source, std::uint32_t index);
    std::uint32_t program(std::span<const std::uint8_t> raw);
    void symbols(std::uint32_t type_id, std::uint32_t value_id, std::string path, unsigned nesting=0);
    void resource(Cursor& cur, std::uint32_t index);
};

EffectName Reader::reference_name(std::span<const std::uint8_t> raw, std::size_t offset) const {
    const auto end=std::find(raw.begin(),raw.end(),0);
    require(end!=raw.end(),"FX9 reference/name has no bounded NUL");
    return {offset,raw,{reinterpret_cast<const char*>(raw.data()),static_cast<std::size_t>(end-raw.begin())}};
}
EffectName Reader::name(std::uint32_t offset) {
    if (const auto found=names_.find(offset); found!=names_.end()) return found->second;
    Cursor cur{relative(offset)}; const auto size=word(cur); const auto raw=span(cur.offset,size);
    work(std::size_t(size)/4+1);
    const auto result=size ? reference_name(raw,cur.offset) : EffectName{cur.offset,raw,{}};
    names_.emplace(offset,result); return result;
}
std::uint32_t Reader::type(Cursor& cur, unsigned nesting) {
    depth(nesting); work(); const auto start=cur.offset;
    if (const auto found=type_indices_.find(start); found!=type_indices_.end()) {
        cur.offset=effect_.types[found->second].end_offset; return found->second;
    }
    EffectType t; t.offset=start;
    const auto typ=word(cur), cls=word(cur);
    require(typ<=19 && cls<=5,"FX9 unknown parameter type/class");
    t.type=static_cast<EffectParameterType>(typ); t.class_id=static_cast<EffectParameterClass>(cls);
    t.name=name(word(cur)); t.semantic=name(word(cur)); t.elements=word(cur); count(t.elements,4);
    if (cls<=3) {
        const auto a=word(cur), b=word(cur);
        t.rows=cls==1 ? b : a; t.columns=cls==1 ? a : b;
        require(t.rows && t.rows<=4 && t.columns && t.columns<=4,"FX9 invalid numeric dimensions");
        t.element_storage_bytes=4u*t.rows*t.columns;
    } else if (cls==5) {
        const auto n=word(cur); count(n,20,cur.offset); work(n);
        t.members.reserve(n);
        for (std::uint32_t i=0; i<n; ++i) {
            const auto id=type(cur,nesting+1); const auto size=effect_.types[id].storage_bytes;
            require(size<=file_limit-t.element_storage_bytes,"FX9 struct storage overflow");
            t.element_storage_bytes+=size; t.members.push_back(id);
        }
    } else {
        require(typ>=4 && typ<=16,"FX9 unsupported object type");
        t.element_storage_bytes=typ>=10 && typ<=14 ? 0 : 4;
    }
    const auto elements=t.elements ? t.elements : 1;
    require(!t.element_storage_bytes || elements<=file_limit/t.element_storage_bytes,"FX9 array storage overflow");
    t.storage_bytes=t.element_storage_bytes*elements; t.end_offset=cur.offset; t.raw=span(start,cur.offset-start);
    const auto id=static_cast<std::uint32_t>(effect_.types.size()); effect_.types.push_back(std::move(t));
    type_indices_.emplace(start,id); return id;
}
std::uint32_t Reader::value(std::uint32_t type_id, Cursor& cur, unsigned nesting, std::size_t numeric_base, bool element) {
    depth(nesting); work();
    const auto& t=effect_.types[type_id]; const auto start=cur.offset;
    if (numeric_base==static_cast<std::size_t>(-1)) numeric_base=start;
    const auto cls=static_cast<std::uint32_t>(t.class_id), typ=static_cast<std::uint32_t>(t.type);
    const auto elements=t.elements; const auto element_storage=t.element_storage_bytes;
    const auto storage=element ? element_storage : t.storage_bytes;
    if (cls<=3 || cls==5) extent(numeric_base,storage);
    else if (elements && !element) extent(start,std::size_t(elements)*4);
    EffectValue v; v.type=type_id; v.offset=start;
    if (elements && !element) {
        v.kind=EffectValueKind::array; work(elements); v.children.reserve(elements);
        for (std::uint32_t i=0; i<elements; ++i)
            v.children.push_back(value(type_id,cur,nesting+1,numeric_base+std::size_t(i)*element_storage,true));
        v.raw=span(start,cur.offset-start);
    } else if (cls<=3) {
        v.kind=EffectValueKind::numeric; v.offset=numeric_base; v.raw=span(numeric_base,storage);
        // Numeric defaults are a contiguous storage block; only object/sampler fields advance cur.
    } else if (cls==5) {
        v.kind=EffectValueKind::structure;
        const auto members=effect_.types[type_id].members.size(); v.children.reserve(members); auto position=numeric_base;
        for (std::size_t i=0; i<members; ++i) {
            const auto member=effect_.types[type_id].members[i];
            v.children.push_back(value(member,cur,nesting+1,position)); position+=effect_.types[member].storage_bytes;
        }
        v.raw=span(start,cur.offset-start);
    } else if (typ>=10 && typ<=14) {
        v.kind=EffectValueKind::sampler;
        const auto n=word(cur); count(n,16,cur.offset); work(n); v.states.reserve(n);
        for (std::uint32_t i=0; i<n; ++i) v.states.push_back(state(cur,nesting+1));
        v.raw=span(start,cur.offset-start);
    } else {
        v.kind=EffectValueKind::object; v.object_id=word(cur);
        require(v.object_id<effect_.object_count,"FX9 initializer object ID outside declared slots");
        v.raw=span(start,4);
    }
    const auto id=static_cast<std::uint32_t>(effect_.values.size());
    if (v.kind==EffectValueKind::object) effect_.object_references.push_back({v.object_id,type_id,id});
    effect_.values.push_back(std::move(v)); return id;
}
std::uint32_t Reader::parameter(Cursor& cur, bool annotation) {
    work(); EffectParameter p; p.offset=cur.offset;
    const auto type_offset=word(cur), value_offset=word(cur);
    std::uint32_t n=0;
    if (!annotation) { p.flags=word(cur); n=word(cur); count(n,8,cur.offset); work(n); }
    Cursor tc{relative(type_offset)}, vc{relative(value_offset)};
    p.type=type(tc); p.value=value(p.type,vc);
    const auto id=static_cast<std::uint32_t>(effect_.parameter_records.size());
    effect_.parameter_records.push_back(std::move(p));
    std::vector<std::uint32_t> annotations; annotations.reserve(n);
    for (std::uint32_t i=0; i<n; ++i) annotations.push_back(parameter(cur,true));
    effect_.parameter_records[id].annotations=std::move(annotations); return id;
}
std::uint32_t Reader::state(Cursor& cur, unsigned nesting) {
    depth(nesting); work(); EffectState s; s.offset=cur.offset;
    require(active_states_.size()<64 && std::find(active_states_.begin(),active_states_.end(),s.offset)==active_states_.end(),"FX9 cyclic sampler/state graph");
    s.operation=word(cur); s.index=word(cur); const auto type_offset=word(cur), value_offset=word(cur);
    if (s.operation<std::size(operation_names)) s.operation_name=operation_names[s.operation];
    s.raw=span(s.offset,16);
    active_states_.push_back(s.offset);
    Cursor tc{relative(type_offset)}, vc{relative(value_offset)};
    s.type=type(tc); s.value=value(s.type,vc,nesting+1);
    active_states_.pop_back();
    const auto id=static_cast<std::uint32_t>(effect_.states.size()); effect_.states.push_back(std::move(s)); return id;
}
EffectPass Reader::pass(Cursor& cur) {
    work(); EffectPass p; p.offset=cur.offset; p.name=name(word(cur));
    const auto annotations=word(cur), states=word(cur); count(annotations,8,cur.offset); count(states,16,cur.offset); work(std::size_t(annotations)+states);
    p.annotations.reserve(annotations); p.states.reserve(states);
    for (std::uint32_t i=0; i<annotations; ++i) p.annotations.push_back(parameter(cur,true));
    for (std::uint32_t i=0; i<states; ++i) p.states.push_back(state(cur,0));
    return p;
}
EffectTechnique Reader::technique(Cursor& cur) {
    work(); EffectTechnique t; t.offset=cur.offset; t.name=name(word(cur));
    const auto annotations=word(cur), passes=word(cur); count(annotations,8,cur.offset); count(passes,12,cur.offset); work(std::size_t(annotations)+passes);
    t.annotations.reserve(annotations); t.passes.reserve(passes);
    for (std::uint32_t i=0; i<annotations; ++i) t.annotations.push_back(parameter(cur,true));
    for (std::uint32_t i=0; i<passes; ++i) t.passes.push_back(pass(cur));
    return t;
}
std::uint32_t Reader::payload(Cursor& cur, std::uint32_t object_id, EffectObjectSource source, std::uint32_t index) {
    work(); require(object_id<effect_.object_count,"FX9 payload object ID outside declared slots");
    EffectObject p; p.record_offset=cur.offset; const auto size=word(cur); p.offset=cur.offset;
    const std::size_t padded=(std::size_t(size)+3)&~std::size_t(3); extent(cur.offset,padded);
    p.object_id=object_id; p.source=source; p.source_index=index; p.raw=span(cur.offset,size); p.padding=span(cur.offset+size,padded-size); cur.offset+=padded;
    const auto id=static_cast<std::uint32_t>(effect_.objects.size()); effect_.objects.push_back(std::move(p)); effect_.object_slots[object_id]=id;
    return id;
}
std::uint32_t Reader::program(std::span<const std::uint8_t> raw) {
    work(raw.size()/4+1);
    const auto id=static_cast<std::uint32_t>(effect_.programs.size());
    effect_.programs.push_back(load_d3d9_shader(raw)); return id;
}
void Reader::symbols(std::uint32_t type_id, std::uint32_t value_id, std::string path, unsigned nesting) {
    depth(nesting); work();
    require(path.size()<=string_budget_,"FX9 aggregate symbol storage boundary exceeded"); string_budget_-=path.size();
    effect_.symbols.push_back({std::move(path),type_id,value_id});
    const auto symbol=effect_.symbols.size()-1; const auto& t=effect_.types[type_id]; const auto& v=effect_.values[value_id];
    if (v.kind==EffectValueKind::array) {
        for (std::size_t i=0; i<v.children.size(); ++i)
            symbols(type_id,v.children[i],effect_.symbols[symbol].name+"["+std::to_string(i)+"]",nesting+1);
    } else if (v.kind==EffectValueKind::structure) {
        for (std::size_t i=0; i<t.members.size(); ++i)
            symbols(t.members[i],v.children[i],effect_.symbols[symbol].name+"."+std::string(effect_.types[t.members[i]].name.text),nesting+1);
    }
}
void Reader::resource(Cursor& cur, std::uint32_t index) {
    work(); EffectResource r; r.offset=cur.offset;
    r.technique_index=word(cur); r.index=word(cur); r.element_index=word(cur); r.state_index=word(cur);
    const auto usage=word(cur); require(usage<=2,"FX9 unknown resource usage"); r.usage=static_cast<EffectResourceUsage>(usage); r.raw=span(r.offset,20);
    if (r.technique_index==effect_no_index) {
        require(r.index<effect_.parameters.size(),"FX9 resource parameter index outside declarations");
        auto value_id=effect_.parameter_records[effect_.parameters[r.index]].value;
        if (effect_.values[value_id].kind==EffectValueKind::array && r.element_index!=effect_no_index) {
            const auto& children=effect_.values[value_id].children;
            require(r.element_index<children.size(),"FX9 resource element index outside array"); value_id=children[r.element_index];
        }
        const auto& states=effect_.values[value_id].states;
        require(r.state_index<states.size(),"FX9 resource target is not a sampler state"); r.state=states[r.state_index];
    } else {
        require(r.technique_index<effect_.techniques.size(),"FX9 resource technique index outside declarations");
        const auto& passes=effect_.techniques[r.technique_index].passes;
        require(r.index<passes.size(),"FX9 resource pass index outside declarations");
        const auto& states=passes[r.index].states; require(r.state_index<states.size(),"FX9 resource state index outside pass"); r.state=states[r.state_index];
    }
    const auto& v=effect_.values[effect_.states[r.state].value];
    // Scalar expression/reference state has the original zero-initialized object slot zero.
    const auto object_id=v.kind==EffectValueKind::object ? v.object_id : 0;
    r.object=payload(cur,object_id,EffectObjectSource::resource,index);
    const auto raw=effect_.objects[r.object].raw; const auto base=effect_.objects[r.object].offset;
    if (usage==1 || usage==2) {
        if (usage==2) {
            require(raw.size()>=4,"FX9 truncated array-selector name size");
            Cursor nc{base}; const auto n=word(nc); require(n<=raw.size()-4,"FX9 selector name exceeds payload");
            r.parameter_name=reference_name(raw.subspan(4,n),base+4);
            r.selector_program_offset=base+4+n;
            r.selector_program=program(raw.subspan(4+n));
        } else r.parameter_name=reference_name(raw,base);
        const auto matches=symbol_indices_.find(r.parameter_name.text);
        require(matches!=symbol_indices_.end(),"FX9 unresolved parameter reference");
        work(matches->second.size()); r.matching_symbols=matches->second;
    } else if (!raw.empty()) effect_.objects[r.object].program=program(raw);
    effect_.states[r.state].resources.push_back(index); effect_.resources.push_back(std::move(r));
}
Effect Reader::parse() {
    Cursor header{0}; require(word(header)==0xfeff0901,"not FX9 FEFF0901"); Cursor cur{relative(word(header))};
    effect_.metadata_offset=cur.offset;
    string_budget_=std::min(file_limit,bytes_.size()*64);
    const auto params=word(cur), techniques=word(cur); effect_.shader_bookkeeping_count=word(cur); effect_.object_count=word(cur);
    count(params,16,cur.offset); count(techniques,12,cur.offset); count(effect_.object_count,4); work(std::size_t(params)+techniques+effect_.object_count);
    effect_.parameters.reserve(params); effect_.techniques.reserve(techniques); effect_.object_slots.assign(effect_.object_count,effect_no_index);
    for (std::uint32_t i=0; i<params; ++i) effect_.parameters.push_back(parameter(cur));
    for (std::uint32_t i=0; i<techniques; ++i) effect_.techniques.push_back(technique(cur));
    for (const auto id : effect_.parameters) {
        const auto& p=effect_.parameter_records[id]; const auto root=std::string(effect_.types[p.type].name.text);
        symbols(p.type,p.value,root);
        for (const auto annotation : p.annotations) {
            const auto& a=effect_.parameter_records[annotation]; symbols(a.type,a.value,root+"@"+std::string(effect_.types[a.type].name.text));
        }
    }
    // Build borrowed lookup keys only after the symbol arena stops growing.
    for (std::uint32_t i=0; i<effect_.symbols.size(); ++i) symbol_indices_[effect_.symbols[i].name].push_back(i);
    const auto objects=word(cur), resources=word(cur); count(objects,8,cur.offset); count(resources,24,cur.offset); work(std::size_t(objects)+resources);
    effect_.objects.reserve(std::size_t(objects)+resources); effect_.resources.reserve(resources);
    for (std::uint32_t i=0; i<objects; ++i) { const auto id=word(cur); payload(cur,id,EffectObjectSource::object_record,i); }
    for (std::uint32_t i=0; i<resources; ++i) resource(cur,i);
    std::vector<std::uint32_t> last_types(effect_.object_count,effect_no_index);
    for (const auto& ref : effect_.object_references) last_types[ref.object_id]=ref.type;
    for (auto& p : effect_.objects) {
        const auto type_id=last_types[p.object_id];
        if (p.source==EffectObjectSource::object_record && type_id!=effect_no_index && !p.raw.empty()) {
            const auto typ=effect_.types[type_id].type;
            if (typ==EffectParameterType::pixel_shader || typ==EffectParameterType::vertex_shader) p.program=program(p.raw);
        }
    }
    effect_.metadata_end_offset=cur.offset; effect_.trailing_bytes=span(cur.offset,bytes_.size()-cur.offset);
    return std::move(effect_);
}
} // namespace
Effect load_effect(std::span<const std::uint8_t> bytes) { return Reader(bytes).parse(); }
} // namespace supercan
