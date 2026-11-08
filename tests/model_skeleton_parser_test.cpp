#include "assets/model.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Bytes = std::vector<std::uint8_t>;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void u16(Bytes& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value)); out.push_back(static_cast<std::uint8_t>(value >> 8));
}
void u32(Bytes& out, std::uint32_t value) { u16(out,static_cast<std::uint16_t>(value)); u16(out,static_cast<std::uint16_t>(value >> 16)); }
void patch32(Bytes& out, std::size_t at, std::uint32_t value) {
    for (unsigned i=0; i<4; ++i) out.at(at+i)=static_cast<std::uint8_t>(value >> (i*8));
}
void f32(Bytes& out, float value) { u32(out,std::bit_cast<std::uint32_t>(value)); }
void text(Bytes& out, const std::string& value, std::size_t width) {
    for (std::size_t i=0; i<width; ++i) out.push_back(i<value.size() ? static_cast<std::uint8_t>(value[i]) : 0);
}
void vertex(Bytes& out, float x, std::uint16_t bone) {
    f32(out,x); f32(out,x+.25f); f32(out,-x); u16(out,bone);
    f32(out,2); f32(out,-3); f32(out,.125f);
}
struct Fixture {
    Bytes bytes;
    std::size_t group{}, vertex_bone{}, frame{}, matrix{}, deformer{}, weight{}, weight_vertex{}, weight_bone{};
};
Fixture fixture(unsigned groups=1, bool replacements=false) {
    Fixture result; auto& out=result.bytes;
    text(out,"MDL7",4); u32(out,0); u32(out,3); u32(out,groups); u32(out,0); u32(out,0); u32(out,0);
    for (const auto width : std::array<std::uint16_t,10>{36,28,16,68,8,26,26,26,68,24}) u16(out,width);
    for (unsigned bone=0; bone<3; ++bone) {
        u16(out,bone==0 ? 2 : bone==1 ? 65535 : 1); u16(out,0xabcd);
        f32(out,float(bone)+.125f); f32(out,-float(bone)-.25f); f32(out,float(bone)+.5f);
        text(out,bone==0 ? "ABCDEFGHIJKLMNOPQRST" : bone==1 ? "Root" : "Child",20);
    }
    for (unsigned group=0; group<groups; ++group) {
        result.group=out.size(); out.insert(out.end(),{1,1,9,0}); u32(out,0); text(out,"source",16);
        u32(out,1); u32(out,4); u32(out,2); u32(out,3); u32(out,2);
        u32(out,7); u32(out,2); u32(out,0); text(out,"",16); text(out,"x",2);
        for (unsigned uv=0; uv<4; ++uv) { f32(out,float(uv)/4); f32(out,.25f); }
        for (unsigned triangle=0; triangle<2; ++triangle) {
            u16(out,0); u16(out,1); u16(out,2); u16(out,triangle ? 3 : 0); u16(out,1); u16(out,2); u32(out,group);
            u16(out,65535); u16(out,65535); u16(out,65535); u32(out,0xffffffff);
        }
        result.vertex_bone=out.size()+12;
        vertex(out,1.25f,2); vertex(out,2.5f,65535); vertex(out,3.75f,0);
        for (unsigned frame=0; frame<2; ++frame) {
            result.frame=out.size(); text(out,frame==0 ? "Run 0" : "rUN 1",16);
            u32(out,replacements && frame==0 ? 1 : 0); u32(out,frame==0 ? 2 : 0);
            if (replacements && frame==0) vertex(out,99,0);
            if (frame==0) for (unsigned record=0; record<2; ++record) {
                result.matrix=out.size();
                for (unsigned component=0; component<16; ++component)
                    f32(out,component==15 ? -0.f : float(record*32+component)+.125f);
                u16(out,record==0 ? 2 : 0); u16(out,0xabcd);
            }
        }
        patch32(out,result.group+4,static_cast<std::uint32_t>(out.size()-result.group));
        result.deformer=out.size(); out.insert(out.end(),{0,0,0,0}); u32(out,0); u32(out,2); u32(out,0);
        for (unsigned element=0; element<2; ++element) {
            result.weight_bone=out.size(); u32(out,element==0 ? 2 : 0); text(out,"authored",20); u32(out,2);
            result.weight_vertex=out.size(); u32(out,0); result.weight=out.size(); f32(out,element==0 ? .125f : .5f);
            u32(out,2); f32(out,element==0 ? 0.f : .25f);
        }
        patch32(out,result.deformer+12,static_cast<std::uint32_t>(out.size()-result.deformer));
    }
    patch32(out,16,static_cast<std::uint32_t>(out.size())); return result;
}
template<class Function> void rejects(Function function) {
    bool rejected=false; try { function(); } catch (const std::runtime_error&) { rejected=true; }
    check(rejected,"malformed or unsupported skeletal input accepted");
}
}
int main() {
    const auto data=fixture(); const auto model=supercan::load_model(data.bytes,nullptr,true);
    check(model.bones.size()==3 && model.bone_frames.size()==2,"retained skeletal counts");
    check(model.bones[0].parent==2 && model.bones[1].parent==-1 && model.bones[2].parent==1,"forward parent and root conversion");
    check(model.bones[0].name=="ABCDEFGHIJKLMNOPQRS" && model.bones[1].name=="Root","19-byte exact bone names");
    for (unsigned bone=0; bone<3; ++bone)
        check(model.bones[bone].position==std::array<float,3>{float(bone)+.125f,-float(bone)-.25f,float(bone)+.5f},"raw relative positions");
    check(model.frame_names==std::vector<std::string>{"Run 0","rUN 1"},"authored frame names/order");
    check(model.bone_frames[0].matrices.size()==2 && model.bone_frames[1].matrices.empty(),"sparse matrices and empty frame retained");
    for (unsigned record=0; record<2; ++record) {
        const auto& matrix=model.bone_frames[0].matrices[record];
        check(matrix.bone==(record==0 ? 2u : 0u),"matrix authored bone/order");
        for (unsigned component=0; component<16; ++component) {
            const float expected=component==15 ? -0.f : float(record*32+component)+.125f;
            check(std::bit_cast<std::uint32_t>(matrix.matrix[component])==std::bit_cast<std::uint32_t>(expected),
                  "matrix raw16 bit/order preservation without transpose or decomposition");
        }
    }
    check(model.authored_influence_count==9,"header influence count is not capped or inferred from records");
    check(model.animation_groups.size()==1 && model.animation_groups[0].frames.empty(),"skeletal path does not invent morph frames");
    check(model.animation_groups[0].rigid_bones==std::vector<std::int32_t>{2,-1,0},"source rigid bones");
    const auto& base=model.animation_groups[0].base;
    check(base[0].position==std::array<float,3>{1.25f,1.5f,-1.25f} &&
          base[0].normal==std::array<float,3>{-2,3,-.125f},"unmodified source XYZ and raw negated normals");
    check(model.authored_weights.size()==4,"all authored weights retained including zero");
    for (unsigned i=0; i<4; ++i) {
        const auto& weight=model.authored_weights[i];
        check(weight.source.group==0 && weight.source.vertex==(i%2==0 ? 0u : 2u) && weight.bone==(i<2 ? 2u : 0u),"authored source identity and disk order");
        check(weight.weight==std::array<float,4>{.125f,0,.5f,.25f}[i],"loader does not normalize weights");
    }
    check(model.meshes.size()==1 && model.meshes[0].source_vertices.size()==4,"UV duplicate source mappings");
    check(model.meshes[0].source_vertices[0].vertex==0 && model.meshes[0].source_vertices[3].vertex==0 &&
          model.meshes[0].vertices[0].uv!=model.meshes[0].vertices[3].uv,"every UV duplicate preserves source ID");
    supercan::ModelAnimationState state;
    check(supercan::select_model_animation(model,state,"run",51200)==1536 && state.frame_raw==1536,"shared selector supports bones without evaluating them");
    auto output=model.meshes[0].vertices;
    rejects([&] { supercan::sample_model_mesh(model,0,state,output); });
    const auto static_model=supercan::load_model(data.bytes);
    check(static_model.bones.empty() && static_model.bone_frames.empty() && static_model.authored_weights.empty() &&
          static_model.animation_groups.empty() && static_model.authored_influence_count==0 &&
          static_model.meshes[0].source_vertices.empty(),"static opt-out retains no animation allocations");
    const auto& static_normal=static_model.meshes[0].vertices[0].normal;
    check(std::abs(std::hypot(static_normal[0],static_normal[1],static_normal[2])-1.f)<.00001f,"static normal normalization unchanged");
    auto bad=data.bytes;
    bad[data.group+2]=0;
    check(supercan::load_model(bad,nullptr,true).authored_influence_count==0,"raw zero header preserved for reader query fallback1");
    bad=data.bytes; bad[48]=0; bad[49]=0; rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; bad[48+36]=0; bad[48+37]=0; rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; bad[48]=3; rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; patch32(bad,52,std::bit_cast<std::uint32_t>(std::numeric_limits<float>::infinity()));
    rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; bad[data.vertex_bone]=3; rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; bad[data.matrix+64]=3; rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; patch32(bad,data.matrix,std::bit_cast<std::uint32_t>(std::numeric_limits<float>::infinity()));
    rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; patch32(bad,data.weight_vertex,3); rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; patch32(bad,data.weight_bone,3); rejects([&] { supercan::load_model(bad,nullptr,true); });
    for (const float invalid : {-1.f,1.25f,std::numeric_limits<float>::quiet_NaN()}) {
        bad=data.bytes; patch32(bad,data.weight,std::bit_cast<std::uint32_t>(invalid));
        rejects([&] { supercan::load_model(bad,nullptr,true); });
    }
    bad=data.bytes; patch32(bad,data.deformer+4,1); rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; patch32(bad,data.deformer+8,0xffffffff); rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; patch32(bad,data.group+4,0xffffffff); rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; patch32(bad,data.frame+20,0xffffffff); rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; bad.pop_back(); rejects([&] { supercan::load_model(bad,nullptr,true); });
    rejects([&] { supercan::load_model(fixture(1,true).bytes,nullptr,true); });
    rejects([&] { supercan::load_model(fixture(2).bytes,nullptr,true); });
    std::cout << "native skeletal parser regression passed\n";
}
