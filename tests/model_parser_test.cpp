#include "assets/model.hpp"

#include <bit>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using Bytes = std::vector<std::uint8_t>;
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
void u16(Bytes& out, std::uint16_t n) { out.push_back(static_cast<std::uint8_t>(n & 255)); out.push_back(static_cast<std::uint8_t>(n >> 8)); }
void u32(Bytes& out, std::uint32_t n) { u16(out, static_cast<std::uint16_t>(n & 65535)); u16(out, static_cast<std::uint16_t>(n >> 16)); }
void patch32(Bytes& out, std::size_t at, std::uint32_t n) { for (unsigned i=0; i<4; ++i) out.at(at+i) = (n>>(8*i)) & 255; }
void f32(Bytes& out, float n) { u32(out, std::bit_cast<std::uint32_t>(n)); }
void text(Bytes& out, const char* s, unsigned size) {
    unsigned i=0; while (s[i] && i<size) { out.push_back(s[i]); ++i; } out.resize(out.size()+size-i);
}
Bytes mdl7() {
    Bytes b; text(b, "MDL7", 4); u32(b,0); u32(b,0); u32(b,2); u32(b,0); u32(b,0); u32(b,0);
    for (auto s : {36,28,16,68,8,26,26,26,68,24}) u16(b,static_cast<std::uint16_t>(s));
    for (unsigned group=0; group<2; ++group) {
        const auto start=b.size(); b.insert(b.end(),{1,0,0,0}); u32(b,0); text(b,"group",16);
        u32(b,group == 0 ? 1 : 0); u32(b,4); u32(b,2); u32(b,4); u32(b,1);
        if (group == 0) { u32(b,7); u32(b,10); u32(b,0); text(b,"skin",16); text(b,"color.tga",10); }
        for (const auto uv : {0.f,0.f,1.f,0.f,1.f,1.f,0.f,1.f}) f32(b,uv);
        for (const auto corners : {std::array<std::uint16_t,3>{0,1,2}, {0,2,3}}) {
            for (auto index : corners) u16(b,index);
            for (auto index : corners) u16(b,index);
            u32(b,0); // Global material0 reused by group1 with no skins.
            for (unsigned i=0; i<3; ++i) u16(b,4); // Disabled UV indices may equal nuv.
            u32(b,0xffffffff);
        }
        for (const auto xy : {std::array<float,2>{0,0}, {1,0}, {1,1}, {0,1}}) {
            f32(b,xy[0]); f32(b,xy[1]); f32(b,0); u16(b,65535); f32(b,0); f32(b,0); f32(b,1);
        }
        text(b,"rest",16); u32(b,0); u32(b,0); patch32(b,start+4,static_cast<std::uint32_t>(b.size()-start));
    }
    patch32(b,16,static_cast<std::uint32_t>(b.size())); return b;
}
struct SourceFixture {
    Bytes bytes;
    std::size_t material_record{}, effect_size{};
    std::array<std::size_t,2> groups{}, triangles{};
};
SourceFixture source_mdl7(bool secondary=true, bool frames=true) {
    SourceFixture fixture; auto& b=fixture.bytes;
    text(b,"MDL7",4); u32(b,0); u32(b,0); u32(b,2); u32(b,0); u32(b,0); u32(b,0);
    for (auto s : {36,28,16,68,8,secondary ? 26 : 16,26,26,68,24}) u16(b,static_cast<std::uint16_t>(s));
    for (unsigned group=0; group<2; ++group) {
        const auto start=b.size(); fixture.groups[group]=start;
        b.insert(b.end(),{1,0,0,0}); u32(b,0); text(b,"source",16);
        u32(b,group == 0 ? 2 : 0); u32(b,4); u32(b,2); u32(b,4); u32(b,frames ? 1 : 0);
        if (group == 0) {
            u32(b,55); u32(b,10); u32(b,0);
            b.insert(b.end(),{0x53,0,0x80,0xff,1,2,3,4,5,6,7,8,9,10,11,12});
            text(b,"color.tga",10); fixture.material_record=b.size();
            for (unsigned f=0; f<17; ++f) f32(b,f == 0 ? -0.f : float(f)+0.25f);
            fixture.effect_size=b.size(); u32(b,5); b.insert(b.end(),{0,0xff,'f','x',0});
            u32(b,10); u32(b,2); u32(b,2); text(b,"mip",16);
            // Four RGB565 base pixels followed by the authored 1x1 mip.
            for (auto pixel : {0xf800,0x07e0,0x001f,0xffff,0x1234})
                u16(b,static_cast<std::uint16_t>(pixel));
        }
        for (const auto uv : {0.f,0.f,1.f,0.f,1.f,1.f,0.f,1.f}) f32(b,uv);
        fixture.triangles[group]=b.size();
        for (unsigned face=0; face<2; ++face) {
            const std::array<std::uint16_t,3> corners=face == 0 ?
                std::array<std::uint16_t,3>{0,1,2} : std::array<std::uint16_t,3>{0,2,3};
            for (auto index : corners) u16(b,index);
            for (auto index : corners) u16(b,index);
            u32(b,face == 0 ? 1 : 0); // Authored face order differs from render material order.
            if (secondary) {
                for (auto index : face == 0 ? std::array<std::uint16_t,3>{3,2,1} :
                                             std::array<std::uint16_t,3>{65535,4,60000}) u16(b,index);
                u32(b,face == 0 ? 0 : 0xffffffff);
            }
        }
        for (const auto xyz : {std::array<float,3>{-0.f,2,3}, {4,5,6}, {7,8,9}, {10,11,12}}) {
            for (auto value : xyz) f32(b,value);
            u16(b,65535); f32(b,0); f32(b,0); f32(b,1);
        }
        if (frames) { text(b,"rest",16); u32(b,0); u32(b,0); }
        patch32(b,start+4,static_cast<std::uint32_t>(b.size()-start));
    }
    patch32(b,16,static_cast<std::uint32_t>(b.size())); return fixture;
}
Bytes mdl4() {
    Bytes b; text(b,"MDL4",4); u32(b,0);
    for (unsigned i=0; i<3; ++i) f32(b,2);
    for (unsigned i=0; i<3; ++i) f32(b,1);
    for (unsigned i=0; i<4; ++i) f32(b,0);
    for (auto n : {1,2,1,3,1,1,3,0,0}) u32(b,n);
    u32(b,2); u16(b,0xf800); u16(b,0x07e0);
    for (auto n : {0,0,1,0,0,1}) u16(b,static_cast<std::uint16_t>(n));
    for (auto n : {0,1,2,0,1,2}) u16(b,static_cast<std::uint16_t>(n));
    u32(b,2); b.resize(b.size()+16); text(b,"first",16);
    for (const auto xyz : {std::array<unsigned,3>{0,0,0}, {1,0,0}, {0,1,0}}) {
        for (auto n : xyz) u16(b,static_cast<std::uint16_t>(n));
        b.push_back(0); b.push_back(0);
    }
    return b;
}
void rejects(const Bytes& bytes, bool retain_source=false, bool retain_animation=false) {
    try { supercan::load_model(bytes,nullptr,retain_animation,retain_source); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("invalid synthetic model accepted");
}
void source_retention_tests() {
    auto fixture=source_mdl7();
    const auto plain=supercan::load_model(fixture.bytes);
    const auto retained=supercan::load_model(fixture.bytes,nullptr,false,true);
    const auto animated=supercan::load_model(fixture.bytes,nullptr,true,true);
    check(plain.source_groups.empty() && plain.source_skins.empty(),"static source retention is opt-in");
    check(retained.animation_groups.empty(),"source-only retention does not request animation");
    check(animated.animation_groups.size()==2 && animated.source_groups.size()==2 &&
          !animated.meshes[0].source_vertices.empty() &&
          animated.source_groups[0].triangles[0].skinsets[0].material==1 &&
          std::bit_cast<std::uint32_t>(animated.source_groups[0].base_positions[0][0])==0x80000000u,
          "combined source and animation retention preserves authored bases and face order");
    check(plain.meshes.size()==4 && retained.meshes.size()==4 &&
          plain.materials.size()==2 && retained.materials.size()==2,"retention preserves render counts");
    for (std::size_t i=0; i<plain.meshes.size(); ++i) {
        const auto& a=plain.meshes[i]; const auto& b=retained.meshes[i];
        check(a.material==b.material && a.indices==b.indices && a.vertices.size()==b.vertices.size(),
              "source retention leaves render topology unchanged");
        check(a.source_vertices.empty() && b.source_vertices.empty(),"source-only retention leaves animation mappings empty");
        for (std::size_t v=0; v<a.vertices.size(); ++v)
            check(a.vertices[v].position==b.vertices[v].position && a.vertices[v].normal==b.vertices[v].normal &&
                  a.vertices[v].uv==b.vertices[v].uv,"source retention leaves render vertices unchanged");
    }
    for (std::size_t i=0; i<plain.materials.size(); ++i) {
        const auto& a=plain.materials[i]; const auto& b=retained.materials[i];
        check(a.texture==b.texture && a.embedded.width==b.embedded.width &&
              a.embedded.height==b.embedded.height && a.embedded.rgba==b.embedded.rgba &&
              a.opacity==b.opacity,"source retention leaves render materials unchanged");
    }
    check(plain.frame_names==retained.frame_names,"source retention leaves render frame names unchanged");
    check(retained.meshes[0].material==0 && retained.meshes[0].vertices[1].position==std::array<float,3>{7,8,9} &&
          retained.meshes[1].material==1 && retained.meshes[1].vertices[1].position==std::array<float,3>{4,5,6},
          "render batches reorder authored faces by primary material");

    // Consume the owned source after both overwriting and destroying its input.
    auto owned=[] {
        auto input=source_mdl7().bytes;
        auto result=supercan::load_model(input,nullptr,false,true);
        for (auto& byte : input) byte=0xff;
        return result;
    }();
    check(owned.source_groups.size()==2 && owned.source_skins.size()==2,"owned source group and global skin ordinals");
    for (std::size_t group=0; group<2; ++group) {
        const auto& source=owned.source_groups[group];
        check(source.first_skin==(group == 0 ? 0u : 2u) && source.skin_count==(group == 0 ? 2u : 0u) &&
              source.skinset_count==2,"source group skin bounds and skinset count");
        check(source.base_positions==std::vector<std::array<float,3>>{{-0.f,2,3},{4,5,6},{7,8,9},{10,11,12}} &&
              std::bit_cast<std::uint32_t>(source.base_positions[0][0])==0x80000000u,
              "owned source positions preserve authored order and negative-zero bits");
        check(source.uvs==std::vector<std::array<float,2>>{{0,0},{1,0},{1,1},{0,1}} &&
              source.triangles.size()==2,"owned source UV and triangle ordinals");
        check(source.triangles[0].vertex==std::array<std::uint16_t,3>{0,1,2} &&
              source.triangles[1].vertex==std::array<std::uint16_t,3>{0,2,3} &&
              source.triangles[0].skinsets[0].uv==std::array<std::uint16_t,3>{0,1,2} &&
              source.triangles[0].skinsets[0].material==1 &&
              source.triangles[1].skinsets[0].material==0,"owned source original face IDs and primary selections");
        const auto& face=source.triangles[0]; const auto& detail=face.skinsets[1];
        const auto& skin=owned.source_skins.at(static_cast<std::size_t>(detail.material));
        check(detail.material==0 && detail.uv==std::array<std::uint16_t,3>{3,2,1} &&
              source.base_positions.at(face.vertex[1])==std::array<float,3>{4,5,6} &&
              source.uvs.at(detail.uv[1])==std::array<float,2>{1,1} &&
              skin.payload==Bytes{'c','o','l','o','r','.','t','g','a',0},
              "source consumer selects original face secondary material and UV rather than render batch");
        check(source.triangles[1].skinsets[1].material==-1 &&
              source.triangles[1].skinsets[1].uv==std::array<std::uint16_t,3>{65535,4,60000},
              "inactive secondary skinset retains uninterpreted original UV indices");
    }
    const auto& external=owned.source_skins[0]; const auto& embedded=owned.source_skins[1];
    check(external.type==55 && external.width==10 && external.height==0 &&
          external.name==std::array<std::uint8_t,16>{0x53,0,0x80,0xff,1,2,3,4,5,6,7,8,9,10,11,12} &&
          external.effect==Bytes{0,0xff,'f','x',0} && external.material_record.has_value(),
          "owned raw skin header material record and effect payload");
    for (unsigned f=0; f<17; ++f) {
        std::uint32_t bits{};
        for (unsigned byte=0; byte<4; ++byte)
            bits |= std::uint32_t((*external.material_record)[f*4+byte]) << (byte*8);
        check(bits==std::bit_cast<std::uint32_t>(f == 0 ? -0.f : float(f)+0.25f),
              "owned material record retains all authored float bits");
    }
    check(embedded.type==10 && embedded.width==2 && embedded.height==2 &&
          embedded.name==std::array<std::uint8_t,16>{'m','i','p'} &&
          embedded.payload==Bytes{0,0xf8,0xe0,7,0x1f,0,0xff,0xff,0x34,0x12} &&
          !embedded.material_record && embedded.effect.empty(),"owned embedded full mip chain without invented optional records");
    check(retained.materials[1].embedded.rgba==Bytes{255,0,0,255,0,255,0,255,0,0,255,255,255,255,255,255},
          "embedded render skin uses base pixels, not source mip bytes");
    const auto single=supercan::load_model(source_mdl7(false).bytes,nullptr,false,true);
    check(single.source_groups.size()==2 && single.source_groups[0].triangles.size()==2 &&
          single.source_groups[1].triangles.size()==2,"16-byte triangle source group and face counts");
    for (const auto& group : single.source_groups)
        check(group.skinset_count==1 && group.triangles[0].skinsets[0].material==1 &&
              group.triangles[0].skinsets[0].uv==std::array<std::uint16_t,3>{0,1,2} &&
              group.triangles[0].skinsets[1].material==-1,
              "16-byte triangles retain one skinset without inventing an active secondary selection");

    auto bad=fixture.bytes; patch32(bad,fixture.effect_size,0xffffffffu); rejects(bad,true);
    bad=fixture.bytes; patch32(bad,fixture.material_record+64,0x7f800000u); rejects(bad,true);
    bad=fixture.bytes; bad[fixture.triangles[0]+16]=4; rejects(bad,true);
    bad=fixture.bytes; patch32(bad,fixture.triangles[0]+22,2); rejects(bad,true);
    bad=fixture.bytes; bad[fixture.triangles[1]]=4; rejects(bad,true);
    bad=fixture.bytes; patch32(bad,fixture.groups[0]+4,
                             static_cast<std::uint32_t>(fixture.groups[1]-fixture.groups[0]-1)); rejects(bad,true);
    rejects(mdl4(),true);
    auto no_frames=fixture.bytes; no_frames.resize(no_frames.size()-24);
    patch32(no_frames,fixture.groups[1]+40,0);
    patch32(no_frames,fixture.groups[1]+4,static_cast<std::uint32_t>(no_frames.size()-fixture.groups[1]));
    patch32(no_frames,16,static_cast<std::uint32_t>(no_frames.size()));
    check(supercan::load_model(no_frames,nullptr,false,true).source_groups[1].triangles.size()==2,
          "source-only retention does not impose recovered animation frame restrictions");
    rejects(no_frames,true,true); // Retaining bases still requires matching group frame counts.

    for (const bool secondary : {false,true}) {
        auto static_fixture=source_mdl7(secondary,false);
        auto owned_static=[&] {
            auto input=static_fixture.bytes;
            const auto normal=static_fixture.triangles[0]+2*(secondary ? 26 : 16)+14;
            patch32(input,normal,std::bit_cast<std::uint32_t>(2.f));
            patch32(input,normal+4,std::bit_cast<std::uint32_t>(-3.f));
            patch32(input,normal+8,std::bit_cast<std::uint32_t>(.125f));
            auto result=supercan::load_model(input,nullptr,true,true);
            for (auto& byte : input) byte=0xff;
            return result;
        }();
        check(owned_static.frame_names.empty() && owned_static.bone_frames.empty() &&
              owned_static.bones.empty() && owned_static.animation_groups.size()==2,
              "zero-frame MDL7 retains static groups without inventing animation or bones");
        for (std::size_t group=0; group<2; ++group) {
            const auto& base=owned_static.animation_groups[group];
            const auto& source=owned_static.source_groups[group];
            check(base.frames.empty() && base.rigid_bones.empty() && base.base.size()==4 &&
                  source.base_positions.size()==4 && source.uvs.size()==4 && source.triangles.size()==2,
                  "static retained arrays survive input destruction in source order");
            for (std::size_t vertex=0; vertex<base.base.size(); ++vertex)
                check(base.base[vertex].position==source.base_positions[vertex],
                      "static base positions use source XYZ and vertex ordinals");
            check(source.triangles[0].vertex==std::array<std::uint16_t,3>{0,1,2} &&
                  source.triangles[1].vertex==std::array<std::uint16_t,3>{0,2,3} &&
                  source.triangles[0].skinsets[0].material==1 &&
                  source.skinset_count==(secondary ? 2 : 1),
                  "static source face and skinset topology is retained");
        }
        check(std::bit_cast<std::uint32_t>(owned_static.animation_groups[0].base[0].position[0])==0x80000000u &&
              owned_static.animation_groups[0].base[0].normal==std::array<float,3>{-2,3,-.125f},
              "static retained base preserves signed-zero position and raw negated unnormalized normal");
        std::vector<supercan::ModelMorphVertex> group_output(4,{{99,99,99},{99,99,99}});
        bool rejected=false;
        try { supercan::sample_model_group(owned_static,0,{},group_output); }
        catch (const std::runtime_error&) { rejected=true; }
        check(rejected && group_output[0].position[0]==99,"static group cannot be sampled as an animation frame");
        auto mesh_output=owned_static.meshes[0].vertices;
        rejected=false;
        try { supercan::sample_model_mesh(owned_static,0,{},mesh_output); }
        catch (const std::runtime_error&) { rejected=true; }
        check(rejected,"static render mesh cannot be sampled as an animation frame");
        bad=static_fixture.bytes; bad[static_fixture.groups[0]+1]=1; rejects(bad,true,true);
        bad=static_fixture.bytes; patch32(bad,static_fixture.groups[1]+40,1);
        text(bad,"rest",16); u32(bad,0); u32(bad,0);
        patch32(bad,static_fixture.groups[1]+4,static_cast<std::uint32_t>(bad.size()-static_fixture.groups[1]));
        patch32(bad,16,static_cast<std::uint32_t>(bad.size()));
        rejects(bad,true,true); // A static first group cannot hide an animated second group.
    }
}
}
int main() {
    source_retention_tests();
    auto bytes=mdl7(); const auto model=supercan::load_model(bytes);
    check(model.meshes.size()==2 && model.materials.size()==1,"global MDL7 material behavior");
    check(model.materials[0].texture=="color.tga","external skin filename");
    for (const auto& mesh : model.meshes) {
        check(mesh.material==0 && mesh.vertices.size()==4 && mesh.indices.size()==6,"position/UV deduplication");
        check(mesh.vertices[2].uv==std::array<float,2>{1,1},"UV preservation");
    }
    check(model.frame_names==std::vector<std::string>{"rest","rest"},"frame names");
    auto indexed=bytes; patch32(indexed,92,0); patch32(indexed,96,2); patch32(indexed,100,1);
    indexed.erase(indexed.begin()+120,indexed.begin()+130); indexed.insert(indexed.begin()+120,{3,7});
    patch32(indexed,52,286); patch32(indexed,16,static_cast<std::uint32_t>(indexed.size()));
    rejects(indexed);
    std::array<std::uint8_t,768> palette{}; palette[3*3]=255; palette[7*3+2]=255;
    const auto colored=supercan::load_model(indexed,&palette);
    check(colored.materials[0].embedded.rgba==Bytes{255,0,0,255,0,0,255,255},"explicit original palette mapping");
    auto normalized=indexed; normalized.erase(normalized.begin()+120,normalized.begin()+122);
    normalized.insert(normalized.begin()+120,{0,255,4,5}); patch32(normalized,96,4);
    patch32(normalized,52,288); patch32(normalized,16,static_cast<std::uint32_t>(normalized.size()));
    palette[0]=45; palette[255*3]=23;
    palette[4*3]=7; palette[4*3+1]=7; palette[4*3+2]=7;
    palette[5*3]=7; palette[5*3+1]=8; palette[5*3+2]=7;
    const auto render_colors=supercan::load_model(normalized,&palette);
    check(render_colors.materials[0].embedded.rgba==Bytes{0,0,0,255,255,255,255,255,8,8,8,255,7,8,7,255},
          "original engine palette endpoints and all-channel dark threshold");
    auto untextured=bytes; for (unsigned i=168; i<174; ++i) untextured[i]=255;
    const auto no_uv=supercan::load_model(untextured);
    check(no_uv.meshes.size()==3 && no_uv.materials.size()==2,"inactive skinset retains geometry without invented UV sampling");
    check(no_uv.materials[1].texture.empty() && no_uv.materials[1].embedded.rgba.empty(),"inactive skinset is untextured");
    const auto raw_no_uv=supercan::load_model(untextured,nullptr,false,true);
    check(raw_no_uv.source_skins.size()==1 && raw_no_uv.materials.size()==2 &&
          raw_no_uv.source_groups[0].triangles[0].skinsets[0].material==0 &&
          raw_no_uv.source_groups[0].triangles[0].skinsets[0].uv==std::array<std::uint16_t,3>{65535,65535,65535} &&
          raw_no_uv.source_groups[0].triangles[0].skinsets[1].material==-1 &&
          raw_no_uv.source_groups[0].triangles[0].skinsets[1].uv==std::array<std::uint16_t,3>{4,4,4},
          "inactive raw skinsets survive without inventing source skins for generated render materials");
    auto bad=bytes; bad.pop_back(); rejects(bad);
    bad=bytes; bad[38]=12; rejects(bad);
    // Header48 + group44 + skin28 + filename10 + UV32 = triangle162.
    bad=bytes; bad[162]=4; rejects(bad);
    bad=bytes; patch32(bad,174,1); rejects(bad);
    bad=bytes; patch32(bad,130,std::bit_cast<std::uint32_t>(std::numeric_limits<float>::infinity()));
    rejects(bad);
    bad=bytes; patch32(bad,334,1); rejects(bad);
    Bytes deformer{0,0,0,0}; u32(deformer,0); u32(deformer,0); u32(deformer,16);
    auto deforming=bytes; deforming[49]=1; deforming.insert(deforming.begin()+342,deformer.begin(),deformer.end());
    patch32(deforming,16,static_cast<std::uint32_t>(deforming.size()));
    check(supercan::load_model(deforming).meshes.size()==2,"deformer extent excludes group payload");
    bad=deforming; patch32(bad,354,15); rejects(bad);
    bad=deforming; patch32(bad,354,17); rejects(bad);
    auto legacy=mdl4(); const auto old=supercan::load_model(legacy);
    check(old.meshes.size()==1 && old.meshes[0].vertices[1].position[0]==3,"MDL4 word-packed scale/offset");
    check(old.materials[0].embedded.rgba==Bytes{255,0,0,255,0,255,0,255},"MDL4 RGB565 skin");
    check(old.frame_names==std::vector<std::string>{"first"},"MDL4 frame name");
    legacy.back()=0; legacy.pop_back(); rejects(legacy);
    std::cout << "native model boundary tests passed\n";
}
