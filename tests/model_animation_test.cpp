#include "assets/model.hpp"

#include <bit>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using Bytes = std::vector<std::uint8_t>;
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
void u16(Bytes& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 255));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
}
void u32(Bytes& out, std::uint32_t value) {
    u16(out,static_cast<std::uint16_t>(value & 65535));
    u16(out,static_cast<std::uint16_t>(value >> 16));
}
void patch32(Bytes& out, std::size_t at, std::uint32_t value) {
    for (unsigned i=0; i<4; ++i) out.at(at+i) = (value >> (8*i)) & 255;
}
void f32(Bytes& out, float value) { u32(out, std::bit_cast<std::uint32_t>(value)); }
void text(Bytes& out, const char* value, std::size_t size) {
    std::size_t i=0; while (i<size && value[i]) out.push_back(value[i++]);
    out.resize(out.size()+size-i);
}
void vertex(Bytes& out, float x, std::uint16_t index, float normal) {
    f32(out,x); f32(out,x*.25f); f32(out,-x); u16(out,index);
    f32(out,normal); f32(out,normal*2); f32(out,-normal);
}
struct Fixture { Bytes bytes; std::size_t replacement{}, frame_header{}; };
Fixture fixture(bool unused_vertex=false) {
    Fixture result; auto& out=result.bytes;
    text(out,"MDL7",4); u32(out,0); u32(out,0); u32(out,2); u32(out,0); u32(out,0); u32(out,0);
    for (const auto width : std::array<std::uint16_t,10>{36,28,16,68,8,26,26,26,68,24}) u16(out,width);
    for (unsigned group=0; group<2; ++group) {
        const auto begin=out.size(); out.insert(out.end(),{1,0,0,0}); u32(out,0); text(out,"source",16);
        u32(out,2); u32(out,4); u32(out,3); u32(out,unused_vertex ? 4 : 3); u32(out,5);
        for (unsigned skin=0; skin<2; ++skin) {
            u32(out,7); u32(out,2); u32(out,0); text(out,"",16); text(out,"x",2);
        }
        for (unsigned uv=0; uv<4; ++uv) { f32(out,float(uv)/4); f32(out,0); }
        for (unsigned triangle=0; triangle<3; ++triangle) {
            u16(out,0); u16(out,1); u16(out,2);
            u16(out,triangle==1 ? 3 : 0); u16(out,1); u16(out,2); u32(out,group*2+(triangle==2 ? 1 : 0));
            u16(out,65535); u16(out,65535); u16(out,65535); u32(out,0xffffffff);
        }
        for (unsigned i=0; i<(unused_vertex ? 4u : 3u); ++i) vertex(out,float(group*100+i),65535,float(i+1));
        const char* names[]{"Run 0","run 1","Gap","RUN later","ABCDEFGHIJKLMNOP"};
        for (unsigned frame=0; frame<5; ++frame) {
            if (group==0 && frame==0) result.frame_header=out.size();
            text(out,names[frame],16); u32(out,frame==1 || frame==4 ? 0 : 1); u32(out,0);
            if (frame==0) { if (group==0) result.replacement=out.size(); vertex(out,float(group*100+10),0,2); }
            if (frame==2) vertex(out,float(group*100+20),1,3);
            if (frame==3) vertex(out,float(group*100+30),2,4);
        }
        patch32(out,begin+4,static_cast<std::uint32_t>(out.size()-begin));
    }
    patch32(out,16,static_cast<std::uint32_t>(out.size())); return result;
}
template<class Function> void rejects(Function function) {
    bool rejected=false; try { function(); } catch (const std::runtime_error&) { rejected=true; }
    check(rejected,"malformed or unsupported input was accepted");
}
void expect_state(const supercan::Model& model, const char* name, std::int32_t percent,
                  std::uint32_t flags, std::int32_t frame, std::int32_t next) {
    supercan::ModelAnimationState state{99,88};
    check(supercan::select_model_animation(model,state,name,percent,flags)==frame,"selector return");
    check(state.frame_raw==frame && state.next_frame_raw==next,"selector fields");
}
void source_group_sampling() {
    const auto data=fixture(true);
    auto model=supercan::load_model(data.bytes,nullptr,true,true);
    std::array<supercan::ModelMorphVertex,4> output{};
    supercan::sample_model_group(model,0,{1536,0},output);
    check(output[0].position==std::array<float,3>{5,1.25f,-5} &&
          output[0].normal==std::array<float,3>{-1.5f,-3,1.5f},"fractional source coordinates and raw normals");
    check(output[3].position==std::array<float,3>{3,.75f,-3} &&
          output[3].normal==std::array<float,3>{-4,-8,4},"unused source vertex sampled");
    for (std::size_t mesh=0; mesh<2; ++mesh) {
        auto& render=model.meshes[mesh];
        supercan::sample_model_mesh(model,mesh,{1536,0},render.vertices);
        for (std::size_t vertex=0; vertex<render.vertices.size(); ++vertex) {
            const auto source=render.source_vertices[vertex];
            check(source.group==0 && render.vertices[vertex].position==output[source.vertex].position &&
                  render.vertices[vertex].normal==output[source.vertex].normal,"material and UV duplicates share source sample");
        }
    }
    model.meshes.clear();
    supercan::sample_model_group(model,1,{1536,0},output);
    check(output[0].position[0]==105 && output[3].position[0]==103,"group sampling without render meshes");
    rejects([&] { supercan::sample_model_group(model,2,{1536,0},output); });
    rejects([&] { supercan::sample_model_group(model,0,{1536,0},std::span<supercan::ModelMorphVertex>(output).first(3)); });
    const auto static_model=supercan::load_model(data.bytes,nullptr,false,true);
    rejects([&] { supercan::sample_model_group(static_model,0,{1536,0},output); });
    auto bad=model; bad.animation_groups[0].frames[0].vertices.pop_back();
    rejects([&] { supercan::sample_model_group(bad,0,{1024,0},output); });
    bad=model; bad.animation_groups[0].frames[0].vertices[1].normal[1]=std::numeric_limits<float>::quiet_NaN();
    for (auto& vertex:output) vertex={{99,99,99},{99,99,99}};
    rejects([&] { supercan::sample_model_group(bad,0,{1024,0},output); });
    check(output[0].position[0]==10 && output[1].position[0]==1 && output[1].normal[0]==-2 &&
          output[1].position[1]==99 && output[2].position[0]==99,"morph failure preserves ordered axis and vertex writes");
}
}
int main() {
    source_group_sampling();
    const auto data=fixture(); auto model=supercan::load_model(data.bytes,nullptr,true);
    check(model.meshes.size()==4 && model.frame_names.size()==5,"retained multi-group frames");
    const auto static_model=supercan::load_model(data.bytes);
    check(static_model.animation_groups.empty() && static_model.meshes[0].source_vertices.empty(),"static opt-out allocation");
    const auto& static_normal=static_model.meshes[0].vertices[0].normal;
    check(std::abs(std::hypot(static_normal[0],static_normal[1],static_normal[2])-1)<.00001f,"static normals unchanged");
    expect_state(model,"rUn",0,0,1024,0);
    expect_state(model,"run",102400,0,2048,0); // Do not merge the later RUN duplicate.
    expect_state(model,"run",51200,0,1536,0);
    expect_state(model,"run",-1,0,1024,0);
    expect_state(model,"run",102401,0,2048,0);
    expect_state(model,"run",51200,1,2048,0); // Strict > end, not >= end.
    expect_state(model,"run",76800,1,2560,1024);
    expect_state(model,"run",102400,1,1024,0);
    expect_state(model,"run",-25600,1,2560,1024);
    expect_state(model,"run",76800,5,2048,1024);
    expect_state(model,"run",51200,4,1024,0);
    expect_state(model,"run",51200,2,1536,0); // Bone-only additive bit does not change morph selection.
    expect_state(model,"Gap",99999,7,3072,0);
    expect_state(model,"ABCDEFGHIJKLMNOP-extra",0,0,5120,0);
    expect_state(model,"",102400,0,5120,0);
    supercan::ModelAnimationState state{1765,4096};
    check(supercan::select_model_animation(model,state,"missing",0)==0 && state.frame_raw==1765 && state.next_frame_raw==4096,"missing preserves state");
    check(supercan::blend_model_animation(model,state,"missing",0,102400)==0 && state.frame_raw==1765 && state.next_frame_raw==4096,"missing blend preserves state");
    const supercan::Model empty;
    check(supercan::select_model_animation(empty,state,"",0)==0 && state.frame_raw==1765 && state.next_frame_raw==4096,
          "zero-frame selection preserves state");
    auto sample=[&](supercan::ModelAnimationState pose) {
        for (std::size_t mesh=0; mesh<model.meshes.size(); ++mesh) {
            auto& output=model.meshes[mesh].vertices;
            const auto old_uv=output[0].uv;
            supercan::sample_model_mesh(model,mesh,pose,output); // Deliberately aliases source mesh.
            check(output[0].uv==old_uv,"base UV preserved in-place");
            for (std::size_t i=0; i<output.size(); ++i) {
                const auto id=model.meshes[mesh].source_vertices[i]; const auto& value=output[i];
                const float base=float(id.group*100+id.vertex);
                float position=base, normal=-float(id.vertex+1);
                if (pose.frame_raw==1024 && id.vertex==0) { position=float(id.group*100+10); normal=-2; }
                if (pose.frame_raw==3072) { if (id.vertex==1) position=float(id.group*100+20); if (id.vertex==0) normal=-2; if (id.vertex==1) normal=-3; }
                if (pose.frame_raw==1024+512 || pose.frame_raw==1024+1) {
                    const float fraction=pose.frame_raw==1536 ? .5f : 1.f/1024;
                    if (id.vertex==0) { position=float(id.group*100+10)*(1-fraction)+base*fraction; normal=-2*(1-fraction)-fraction; }
                }
                check(std::abs(value.position[0]-position)<.0001f && value.normal[0]==normal,"absolute sparse/base/normal inheritance and duplicate sampling");
                check(std::abs(value.position[1]-position*.25f)<.0001f && std::abs(value.position[2]+position)<.0001f &&
                      value.normal[1]==normal*2 && value.normal[2]==-normal,"all six components, without normalizing");
            }
        }
    };
    sample({1024,0}); sample({2048,0}); sample({3072,0}); sample({1536,0}); sample({1025,0});
    std::vector<supercan::Vertex> output(model.meshes[0].vertices.size());
    supercan::sample_model_mesh(model,0,{0,0},output);
    check(output[0].position[0]==10,"negative/zero current clamps first");
    supercan::sample_model_mesh(model,0,{6*1024+512,0},output);
    check(output[0].position[0]==5,"current clamps last and automatic next wraps first");
    supercan::sample_model_mesh(model,0,{1536,-1024},output);
    check(output[0].position[0]==10,"invalid explicit next wraps first");
    state={1536,4096};
    check(supercan::blend_model_animation(model,state,"Gap",0,102400)>0 && state.frame_raw==2024 && state.next_frame_raw==3072,"blend half tie stays old and integer10raw");
    state={1537,4096}; supercan::blend_model_animation(model,state,"Gap",0,102400);
    check(state.frame_raw==5096 && state.next_frame_raw==3072,"blend above half chooses explicit next");
    state={1537,0}; supercan::blend_model_animation(model,state,"Gap",0,102400);
    check(state.frame_raw==3048,"blend above half chooses implicit next");
    state={1024,0}; supercan::blend_model_animation(model,state,"run",std::numeric_limits<std::int32_t>::max(),256);
    check(state.frame_raw==1027 && state.next_frame_raw==2048,"blend target102389 and positive multiply tie rounds up");
    state={1024,0}; supercan::blend_model_animation(model,state,"Gap",0,-256);
    check(state.frame_raw==1022,"negative multiply tie rounds toward positive infinity");
    state={1024,0}; supercan::blend_model_animation(model,state,"Gap",0,std::numeric_limits<std::int32_t>::max());
    check(state.frame_raw==2046,"blend fraction upper cap1022");
    rejects([&] { supercan::sample_model_mesh(model,0,{1024,0},std::span<supercan::Vertex>(output).first(output.size()-1)); });
    rejects([&] { supercan::sample_model_mesh(static_model,0,{1024,0},output); });
    auto malformed=model; malformed.meshes[0].source_vertices[0].vertex=999;
    rejects([&] { supercan::sample_model_mesh(malformed,0,{1024,0},output); });
    malformed=model; malformed.meshes[0].source_vertices[0].group=2;
    rejects([&] { supercan::sample_model_mesh(malformed,0,{1024,0},output); });
    malformed=model; malformed.animation_groups[0].frames[0].vertices.pop_back();
    rejects([&] { supercan::sample_model_mesh(malformed,0,{1024,0},output); });
    supercan::sample_model_mesh(model,0,{std::numeric_limits<std::int32_t>::max(),1024},output);
    check(output[0].position[0]==10,"direct fraction uses float32 frame store, not low raw bits");
    supercan::sample_model_mesh(model,0,{std::numeric_limits<std::int32_t>::min(),0},output);
    check(output[0].position[0]==10,"minimum direct frame clamps without overflow");
    auto bad=data.bytes; bad[data.replacement+12]=3;
    rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; patch32(bad,data.replacement,std::bit_cast<std::uint32_t>(std::numeric_limits<float>::infinity()));
    rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; patch32(bad,data.frame_header+16,0xffffffff);
    rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; bad.pop_back(); rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; patch32(bad,8,1); rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; bad[3]='4'; rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; patch32(bad,88,0); rejects([&] { supercan::load_model(bad,nullptr,true); });
    bad=data.bytes; bad[49]=1; rejects([&] { supercan::load_model(bad,nullptr,true); });
    auto overflow=model; state={std::numeric_limits<std::int32_t>::max(),0};
    rejects([&] { supercan::blend_model_animation(overflow,state,"Gap",0,102400); });
    std::cout << "native recovered morph regression passed\n";
}
