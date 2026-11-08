#include "model.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
#include <unordered_map>
#include <utility>

// MDL4 records follow Conitec's prog_mdlhmp.html; MDL7 widths/extent rules
// match tools/assets/mesh.py and the decoded originals, not C++ struct packing.

namespace supercan {
namespace detail {
Image decode_skin(const std::uint8_t* bytes, std::size_t size, unsigned width,
                  unsigned height, unsigned format, const std::string& source);
}
namespace {
struct Reader {
    std::span<const std::uint8_t> bytes;
    std::string source{"model"};
    std::size_t pos{}, limit{};
    explicit Reader(std::span<const std::uint8_t> input) : bytes(input), limit(input.size()) {
        if (bytes.size() > 256 * 1024 * 1024) fail("model exceeds 256 MiB input limit");
    }
    [[noreturn]] void fail(const std::string& why) const {
        throw std::runtime_error(source + ": " + why + " at byte " + std::to_string(pos));
    }
    void require(bool condition, const std::string& why) const { if (!condition) fail(why); }
    void check(std::size_t count) const { require(pos <= limit && count <= limit - pos, "truncated model record"); }
    const std::uint8_t* pointer() const { return bytes.data() + pos; }
    void skip(std::size_t count) { check(count); pos += count; }
    std::uint8_t u8() { check(1); return bytes[pos++]; }
    std::uint16_t u16() { const auto lo = u8(); return static_cast<std::uint16_t>(lo | (u8() << 8)); }
    std::uint32_t u32() { const auto lo = u16(); return std::uint32_t(lo) | (std::uint32_t(u16()) << 16); }
    std::int32_t i32() { return std::bit_cast<std::int32_t>(u32()); }
    float f32() { const auto v = std::bit_cast<float>(u32()); require(std::isfinite(v), "nonfinite float"); return v; }
    std::string text(std::size_t count) {
        check(count); const auto start = pos; skip(count);
        const auto end = std::find(bytes.begin() + start, bytes.begin() + pos, std::uint8_t{});
        return std::string(bytes.begin() + start, end);
    }
    std::size_t count(std::size_t stride, const char* name) {
        const auto n = i32(); require(n >= 0 && static_cast<std::size_t>(n) <= (limit - pos) / stride,
                                    std::string("invalid ") + name + " count");
        return static_cast<std::size_t>(n);
    }
    std::array<float,3> vec3() { return {f32(), f32(), f32()}; }
};
struct Triangle {
    std::array<std::uint16_t,3> vertex{}, uv{};
    std::int32_t material{-1};
};
void normalise(std::array<float,3>& normal) {
    const auto length = std::hypot(double(normal[0]), double(normal[1]), double(normal[2]));
    if (length != 0) for (auto& v : normal) v = static_cast<float>(v / length);
}
void geometry_normals(std::vector<Vertex>& vertices, const std::vector<Triangle>& triangles) {
    std::vector<std::array<double,3>> sums(vertices.size());
    for (const auto& tri : triangles) {
        const auto& a = vertices[tri.vertex[0]].position;
        const auto& b = vertices[tri.vertex[1]].position;
        const auto& c = vertices[tri.vertex[2]].position;
        const std::array<double,3> u{double(b[0])-a[0], double(b[1])-a[1], double(b[2])-a[2]};
        const std::array<double,3> v{double(c[0])-a[0], double(c[1])-a[1], double(c[2])-a[2]};
        const std::array<double,3> n{u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0]};
        for (const auto index : tri.vertex) for (unsigned axis=0; axis<3; ++axis) sums[index][axis] += n[axis];
    }
    for (std::size_t i=0; i<vertices.size(); ++i) {
        const auto length = std::hypot(sums[i][0], sums[i][1], sums[i][2]);
        if (length != 0) for (unsigned axis=0; axis<3; ++axis)
            vertices[i].normal[axis] = static_cast<float>(sums[i][axis] / length);
    }
}
void emit(Model& model, const std::vector<Vertex>& vertices,
          const std::vector<std::array<float,2>>& uvs, const std::vector<Triangle>& triangles,
          std::size_t& default_material,
          std::uint32_t source_group = std::numeric_limits<std::uint32_t>::max()) {
    struct Builder { Mesh mesh; std::unordered_map<std::uint32_t,std::uint32_t> pairs; };
    std::map<std::size_t,Builder> builders;
    for (const auto& triangle : triangles) {
        std::size_t material;
        if (triangle.material < 0) {
            if (default_material == std::numeric_limits<std::size_t>::max()) {
                default_material = model.materials.size(); model.materials.emplace_back();
            }
            material = default_material;
        } else material = static_cast<std::size_t>(triangle.material);
        auto& builder = builders[material]; builder.mesh.material = material;
        for (unsigned corner=0; corner<3; ++corner) {
            const auto vi = triangle.vertex[corner];
            const auto ui = triangle.uv[corner];
            const auto key = (std::uint32_t(vi) << 16) | ui;
            auto [entry, inserted] = builder.pairs.try_emplace(key, static_cast<std::uint32_t>(builder.mesh.vertices.size()));
            if (inserted) {
                Vertex vertex = vertices[vi];
                if (ui != 65535) vertex.uv = uvs[ui];
                builder.mesh.vertices.push_back(vertex);
                if (source_group != std::numeric_limits<std::uint32_t>::max())
                    builder.mesh.source_vertices.push_back({source_group,vi});
            }
            builder.mesh.indices.push_back(entry->second);
        }
    }
    for (auto& [material, builder] : builders) model.meshes.push_back(std::move(builder.mesh));
}
Model mdl4(Reader& r) {
    r.require(r.limit >= 84, "truncated MDL4 header");
    r.pos = 4; r.u32(); const auto scale = r.vec3(); const auto offset = r.vec3();
    r.f32(); r.vec3();
    const auto skins = r.count(4, "skin"); const auto width = r.u32(); const auto height = r.u32();
    r.require(width && height && width <= 16384 && height <= 16384 && std::uint64_t(width)*height <= 16777216,
              "invalid MDL4 skin dimensions");
    const auto nv = r.count(8, "vertex"), nt = r.count(12, "triangle"), nf = r.count(20, "frame"), nu = r.count(4, "UV");
    r.u32(); r.f32();
    r.require(nv <= 65536 && nu <= 65535 && nf > 0, "MDL4 index/frame limit");
    Model model;
    for (std::size_t i=0; i<skins; ++i) {
        const auto type = r.u32();
        r.require(type == 2, "unsupported MDL4 embedded skin type " + std::to_string(type));
        const auto length = std::size_t(width)*height*2; r.check(length);
        Material material; material.embedded = detail::decode_skin(r.pointer(), length, width, height, type, r.source);
        model.materials.push_back(std::move(material)); r.skip(length);
    }
    r.check(nu*4); std::vector<std::array<float,2>> uvs(nu);
    for (auto& uv : uvs) uv = {float(std::bit_cast<std::int16_t>(r.u16()))/static_cast<float>(width),
                              float(std::bit_cast<std::int16_t>(r.u16()))/static_cast<float>(height)};
    r.check(nt*12); std::vector<Triangle> triangles(nt);
    for (auto& tri : triangles) {
        for (auto& index : tri.vertex) { index = r.u16(); r.require(index < nv, "MDL4 triangle vertex index"); }
        for (auto& index : tri.uv) { index = r.u16(); r.require(index < nu, "MDL4 triangle UV index"); }
        tri.material = skins ? 0 : -1;
    }
    std::vector<Vertex> vertices(nv);
    for (std::size_t frame=0; frame<nf; ++frame) {
        const auto type = r.u32(); r.require(type == 0 || type == 2, "unsupported MDL4 frame packing");
        const std::size_t stride = type == 2 ? 8 : 4;
        r.check((nv+2)*stride+16); r.skip(2*stride); model.frame_names.push_back(r.text(16));
        for (std::size_t i=0; i<nv; ++i) {
            std::array<float,3> position{};
            for (unsigned axis=0; axis<3; ++axis) {
                const auto raw = type == 2 ? r.u16() : r.u8();
                position[axis] = scale[axis]*static_cast<float>(raw)+offset[axis];
                r.require(std::isfinite(position[axis]), "MDL4 position overflow");
            }
            const auto normal = r.u8(); r.require(normal < 162, "MDL4 packed normal index");
            if (type == 2) r.u8();
            if (frame == 0) vertices[i].position = position;
        }
    }
    r.require(r.pos == r.limit, "unaccounted MDL4 trailing data");
    // ponytail: normals derived from first-frame geometry, not the legacy quantized normal table.
    geometry_normals(vertices, triangles);
    std::size_t default_material = std::numeric_limits<std::size_t>::max(); emit(model, vertices, uvs, triangles, default_material);
    return model;
}
Model mdl7(Reader& r, const std::array<std::uint8_t,768>* palette,
           bool retain_animation, bool retain_source) {
    r.require(r.limit >= 48, "truncated MDL7 header"); r.pos = 4;
    r.require(r.u32() == 0, "unsupported MDL7 version");
    const auto bones = r.u32(), groups = r.u32(), end = r.u32(), ent = r.u32(), med = r.u32();
    r.require(end >= 48 && std::uint64_t(end)+ent+med == r.limit, "MDL7 body/lump extents");
    std::array<std::uint16_t,10> stride{}; for (auto& s : stride) s = r.u16();
    r.require(stride[0] == 36 && stride[1] == 28 && stride[2] == 16 && stride[3] == 68 && stride[4] == 8 &&
              (stride[5] == 16 || stride[5] == 26) && stride[6] == 26 && stride[7] == 26 && stride[8] == 68 && stride[9] == 24,
              "unsupported MDL7 record widths");
    if (retain_animation) {
        r.require(groups > 0 && bones <= 32767, "unsupported empty/bone-count animation layout");
        r.require(bones == 0 || groups == 1, "unsupported multi-group skeletal animation");
    }
    r.limit = end;
    r.require(bones <= (end-r.pos)/36 && groups <= (end-r.pos)/44, "invalid MDL7 bone/group count");
    Model model;
    std::size_t retained_bytes{};
    auto retain = [&](std::size_t bytes) {
        constexpr std::size_t maximum = 256 * 1024 * 1024;
        r.require(bytes <= maximum-retained_bytes, "retained model data exceeds 256 MiB limit");
        retained_bytes += bytes;
    };
    auto retain_payload = [&](std::vector<std::uint8_t>& output, std::size_t start, std::size_t length) {
        retain(length);
        output.assign(r.bytes.begin()+start, r.bytes.begin()+start+length);
    };
    if (retain_source) {
        retain(std::size_t(groups)*sizeof(ModelSourceGroup));
        model.source_groups.resize(groups);
    }
    if (retain_animation) {
        retain(std::size_t(bones)*(sizeof(ModelBone)+20+sizeof(std::uint8_t))+
               std::size_t(groups)*sizeof(ModelAnimationGroup));
        model.bones.reserve(bones);
        model.animation_groups.resize(groups);
    }
    for (std::uint32_t i=0; i<bones; ++i) {
        const auto parent = r.u16(); r.require(parent == 65535 || parent < bones, "bone parent index");
        r.u16(); const auto position = r.vec3();
        if (retain_animation) {
            auto name = r.text(19); r.skip(1);
            model.bones.push_back({position,parent == 65535 ? -1 : std::int32_t(parent),std::move(name)});
        } else r.skip(20);
    }
    if (retain_animation) {
        // Each parent chain is visited once, without recursion or a quadratic ancestor walk.
        std::vector<std::uint8_t> visited(bones);
        for (std::uint32_t i=0; i<bones; ++i) {
            auto bone = std::int32_t(i);
            while (bone >= 0 && visited[bone] == 0) {
                visited[bone] = 1; bone = model.bones[bone].parent;
            }
            r.require(bone < 0 || visited[bone] != 1, "bone parent cycle");
            bone = std::int32_t(i);
            while (bone >= 0 && visited[bone] == 1) {
                visited[bone] = 2; bone = model.bones[bone].parent;
            }
        }
    }
    struct Group { std::vector<Vertex> vertices; std::vector<std::array<float,2>> uvs; std::vector<Triangle> triangles; };
    std::vector<Group> geometry; geometry.reserve(groups);
    struct WeightIndex { std::uint32_t group, vertex; };
    std::vector<WeightIndex> weights;
    for (std::uint32_t group=0; group<groups; ++group) {
        const auto start = r.pos; r.check(44);
        r.require(r.u8() == 1, "unsupported MDL7 group kind");
        const auto deformers = r.u8(), influences = r.u8(); r.u8();
        if (retain_animation)
            model.authored_influence_count = std::max(model.authored_influence_count,influences);
        const auto size = r.u32(); r.require(size >= 44 && size <= end-start, "invalid MDL7 group size");
        const auto group_end = start+size; r.limit = group_end; r.skip(16);
        const auto ns = r.count(28, "skin"), nu = r.count(8, "UV"), nt = r.count(stride[5], "triangle"),
                   nv = r.count(26, "vertex"), nf = r.count(24, "frame");
        r.require(nv <= 65536 && nu <= 65535, "MDL7 index limit");
        if (retain_animation) {
            r.require((bones != 0 || deformers == 0) && (nf != 0 || bones == 0) && nf <= 32767,
                      "unsupported deformer/skeletal-empty/frame-count animation layout");
            r.require(group == 0 || nf == model.frame_names.size(),
                      "unsupported inconsistent group animation frames");
            // Source mapping vectors grow during UV/material duplication; budget their spare capacity too.
            retain(nv*sizeof(ModelMorphVertex)+nt*6*sizeof(ModelVertexSource));
            if (group == 0) {
                retain(nf*(sizeof(std::string)+17));
                model.frame_names.reserve(nf);
            }
            if (bones != 0) {
                retain(nv*sizeof(std::int32_t)+nf*sizeof(ModelBoneFrame));
                model.animation_groups[group].rigid_bones.reserve(nv);
                model.bone_frames.reserve(nf);
            } else retain(nf*sizeof(ModelVertexFrame));
        }
        ModelSourceGroup* source = retain_source ? &model.source_groups[group] : nullptr;
        if (source) {
            retain(nv*sizeof(std::array<float,3>)+nu*sizeof(std::array<float,2>)+
                   nt*sizeof(ModelSourceTriangle)+ns*sizeof(ModelSourceSkin));
            source->first_skin = static_cast<std::uint32_t>(model.source_skins.size());
            source->skin_count = static_cast<std::uint32_t>(ns);
            source->skinset_count = stride[5] == 26 ? 2 : 1;
            source->base_positions.reserve(nv);
            source->triangles.resize(nt);
            model.source_skins.reserve(model.source_skins.size()+ns);
        }
        for (std::size_t skin=0; skin<ns; ++skin) {
            const auto type = r.u32(), width = r.u32(), height = r.u32();
            ModelSourceSkin* source_skin{};
            if (source) {
                model.source_skins.emplace_back();
                source_skin = &model.source_skins.back();
                source_skin->type = type; source_skin->width = width; source_skin->height = height;
                r.check(16); std::copy_n(r.pointer(),16,source_skin->name.begin());
            }
            r.skip(16);
            const auto payload_start = r.pos;
            r.require((type & ~63u) == 0, "unsupported MDL7 skin flags");
            const auto base = type & 15; Material material;
            if (base == 7) {
                r.require(width > 0, "empty external skin filename"); r.check(width);
                r.require(r.bytes[r.pos+width-1] == 0 && std::find(r.bytes.begin()+r.pos, r.bytes.begin()+r.pos+width-1, 0) == r.bytes.begin()+r.pos+width-1,
                          "external skin filename extent");
                material.texture = r.text(width);
            } else if (base == 6) {
                r.check(width); material.embedded = detail::decode_skin(r.pointer(), width, width, height, 6, r.source); r.skip(width);
            } else {
                r.require(base == 0 || base == 2 || base == 4 || base == 5 || base == 10 || base == 12 || base == 13,
                          "unsupported MDL7 embedded skin type " + std::to_string(base));
                r.require(width && height && width <= 16384 && height <= 16384 && std::uint64_t(width)*height <= 16777216,
                          "invalid embedded skin dimensions");
                const auto depth = base == 0 ? 1u : (base & 7) == 2 ? 2u : (base & 7) == 4 ? 3u : 4u;
                const auto pixels = std::size_t(width)*height;
                auto length = pixels*depth;
                if (base & 8) for (unsigned level=1; level<=3; ++level) length += std::size_t(width>>level)*(height>>level)*depth;
                r.check(length);
                if (base == 0) {
                    r.require(palette != nullptr, "indexed skin requires the original level RGB palette");
                    // Original renderpalette consumer 1006a780, not a guessed dark-color fallback.
                    std::array<std::array<std::uint8_t,4>,256> lookup{};
                    for (std::size_t index=0; index<lookup.size(); ++index) {
                        auto& color = lookup[index];
                        color = {(*palette)[index*3], (*palette)[index*3+1], (*palette)[index*3+2], 255};
                        if (index == 0) color = {0,0,0,255};
                        else if (index == 255) color = {255,255,255,255};
                        else if (color[0] < 8 && color[1] < 8 && color[2] < 8) color = {8,8,8,255};
                    }
                    material.embedded.width = width; material.embedded.height = height;
                    material.embedded.rgba.resize(pixels*4);
                    for (std::size_t i=0; i<pixels; ++i) {
                        const auto& color = lookup[r.bytes[r.pos+i]];
                        std::copy(color.begin(), color.end(), material.embedded.rgba.begin()+i*4);
                    }
                } else material.embedded = detail::decode_skin(r.pointer(), pixels*depth, width, height, base & 7, r.source);
                r.skip(length);
            }
            if (source_skin) retain_payload(source_skin->payload,payload_start,r.pos-payload_start);
            if (type & 16) {
                const auto material_start = r.pos;
                for (unsigned f=0; f<17; ++f) r.f32();
                if (source_skin) {
                    source_skin->material_record.emplace();
                    std::copy_n(r.bytes.data()+material_start,68,source_skin->material_record->begin());
                }
            }
            if (type & 32) {
                const auto effect = r.u32();
                const auto effect_start = r.pos;
                r.skip(effect);
                if (source_skin) retain_payload(source_skin->effect,effect_start,effect);
            }
            model.materials.push_back(std::move(material));
        }
        Group mesh; r.check(nu*8); mesh.uvs.resize(nu);
        for (auto& uv : mesh.uvs) uv = {r.f32(), r.f32()};
        r.check(nt*stride[5]); mesh.triangles.resize(nt);
        std::size_t triangle_id{};
        for (auto& tri : mesh.triangles) {
            for (auto& index : tri.vertex) { index = r.u16(); r.require(index < nv, "MDL7 triangle vertex index"); }
            ModelSourceTriangle* source_triangle = source ? &source->triangles[triangle_id++] : nullptr;
            if (source_triangle) source_triangle->vertex = tri.vertex;
            for (unsigned set=0; set<(stride[5] == 26 ? 2u : 1u); ++set) {
                std::array<std::uint16_t,3> uv{}; for (auto& index : uv) index = r.u16();
                const auto material = r.i32();
                r.require(material == -1 || (material >= 0 && static_cast<std::size_t>(material) < model.materials.size()),
                          "MDL7 global material index");
                const bool missing_uv = uv == std::array<std::uint16_t,3>{65535,65535,65535};
                if (material != -1 && !missing_uv) for (const auto index : uv) r.require(index < nu, "MDL7 active triangle UV index");
                if (source_triangle) source_triangle->skinsets[set] = {uv,material};
                if (set == 0) {
                    tri.material = missing_uv ? -1 : material;
                    tri.uv = material == -1 || missing_uv ? std::array<std::uint16_t,3>{65535,65535,65535} : uv;
                }
            }
        }
        r.check(nv*26); mesh.vertices.resize(nv);
        for (auto& vertex : mesh.vertices) {
            vertex.position = r.vec3(); const auto bone = r.u16();
            if (source) source->base_positions.push_back(vertex.position);
            r.require(bone == 65535 || bone < bones, "MDL7 vertex bone index");
            if (retain_animation && bones != 0)
                model.animation_groups[group].rigid_bones.push_back(bone == 65535 ? -1 : std::int32_t(bone));
            vertex.normal = r.vec3();
            if (retain_animation) for (auto& component : vertex.normal) component = -component;
            else normalise(vertex.normal);
        }
        ModelAnimationGroup* animation = retain_animation ? &model.animation_groups[group] : nullptr;
        std::vector<std::array<float,3>> normal_state;
        if (animation) {
            animation->base.reserve(nv);
            if (bones == 0 && nf != 0) normal_state.reserve(nv);
            for (const auto& vertex : mesh.vertices) {
                animation->base.push_back({vertex.position,vertex.normal});
                if (bones == 0 && nf != 0) normal_state.push_back(vertex.normal);
            }
            if (bones == 0) animation->frames.reserve(nf);
        }
        for (std::size_t frame=0; frame<nf; ++frame) {
            r.check(24); auto name = r.text(16);
            if (!animation || group == 0) model.frame_names.push_back(std::move(name));
            else r.require(name == model.frame_names[frame], "unsupported inconsistent group animation names");
            const auto replacements = r.u32(), matrices = r.u32();
            r.require(replacements <= (r.limit-r.pos)/26, "frame replacement extent");
            ModelVertexFrame* pose{};
            if (animation) {
                if (bones != 0) {
                    r.require(replacements == 0, "unsupported mixed skeletal/vertex replacement animation");
                    model.bone_frames.emplace_back();
                } else {
                    r.require(matrices == 0, "unsupported bone matrices for recovered vertex animation");
                    animation->frames.emplace_back(); pose = &animation->frames.back();
                    if (replacements != 0) {
                        retain(nv*sizeof(ModelMorphVertex));
                        pose->vertices = animation->base;
                    }
                }
            }
            for (std::uint32_t i=0; i<replacements; ++i) {
                const auto position = r.vec3(); const auto index = r.u16();
                r.require(index < nv && (!animation || index != 65535), "frame replacement vertex index");
                auto normal = r.vec3();
                if (pose) {
                    pose->vertices[index].position = position;
                    for (auto& component : normal) component = -component;
                    normal_state[index] = normal;
                }
            }
            if (pose && replacements != 0)
                for (std::size_t i=0; i<nv; ++i) pose->vertices[i].normal = normal_state[i];
            r.require(matrices <= (r.limit-r.pos)/68, "frame bone matrix extent");
            ModelBoneFrame* bone_frame = animation && bones != 0 ? &model.bone_frames.back() : nullptr;
            if (bone_frame) {
                retain(std::size_t(matrices)*sizeof(ModelBoneMatrix));
                bone_frame->matrices.reserve(matrices);
            }
            for (std::uint32_t i=0; i<matrices; ++i) {
                ModelBoneMatrix matrix;
                for (auto& component : matrix.matrix) component = r.f32();
                matrix.bone = r.u16();
                r.require(matrix.bone < bones, "frame matrix bone index"); r.skip(2);
                if (bone_frame) bone_frame->matrices.push_back(matrix);
            }
        }
        r.require(r.pos == group_end, "group payload size mismatch"); r.limit = end;
        for (unsigned deformer=0; deformer<deformers; ++deformer) {
            const auto begin = r.pos; r.check(16);
            const auto version = r.u8(), type = r.u8(); r.skip(2); const auto target = r.u32(), elements = r.u32(), extent = r.u32();
            r.require(version == 0 && type == 0 && target < groups && extent >= 16 && extent <= end-begin,
                      "unsupported/invalid MDL7 deformer");
            r.limit = begin+extent; r.require(elements <= (r.limit-r.pos)/28, "deformer element extent");
            for (std::uint32_t element=0; element<elements; ++element) {
                const auto bone = r.u32(); r.require(bone < bones, "deformer bone index"); r.skip(20); const auto count = r.u32();
                r.require(count <= (r.limit-r.pos)/8, "deformer weight extent");
                if (retain_animation) {
                    retain(std::size_t(count)*sizeof(ModelAuthoredWeight));
                    model.authored_weights.reserve(model.authored_weights.size()+count);
                }
                for (std::uint32_t i=0; i<count; ++i) {
                    const auto index = r.u32(); const auto weight = r.f32();
                    r.require(weight >= 0 && weight <= 1, "deformer weight outside [0,1]");
                    if (retain_animation) model.authored_weights.push_back({{target,index},bone,weight});
                    else weights.push_back({target,index});
                }
            }
            r.require(r.pos == r.limit, "deformer payload size mismatch"); r.limit = end;
        }
        geometry.push_back(std::move(mesh));
    }
    r.require(r.pos == end, "unaccounted MDL7 body data");
    for (const auto& weight : weights) r.require(weight.vertex < geometry[weight.group].vertices.size(), "deformer target vertex index");
    for (const auto& weight : model.authored_weights)
        r.require(weight.source.vertex < geometry[weight.source.group].vertices.size(), "deformer target vertex index");
    std::size_t default_material = std::numeric_limits<std::size_t>::max();
    for (std::size_t group=0; group<geometry.size(); ++group) {
        auto& mesh = geometry[group];
        emit(model, mesh.vertices, mesh.uvs, mesh.triangles, default_material,
             retain_animation ? static_cast<std::uint32_t>(group) : std::numeric_limits<std::uint32_t>::max());
        if (retain_source) model.source_groups[group].uvs = std::move(mesh.uvs);
    }
    return model;
}
} // namespace
Model load_model(std::span<const std::uint8_t> bytes, const std::array<std::uint8_t,768>* palette,
                 bool retain_animation, bool retain_source) {
    Reader reader(bytes); reader.check(4); const auto magic = reader.text(4);
    if (magic == "MDL7") return mdl7(reader, palette, retain_animation, retain_source);
    if (magic == "MDL4") {
        reader.require(!retain_animation, "unsupported MDL4 recovered animation");
        reader.require(!retain_source, "unsupported MDL4 source retention");
        return mdl4(reader);
    }
    reader.fail("unsupported model magic (expected MDL7 or MDL4)");
}
namespace {
void require_retained_animation(const Model& model) {
    if (model.animation_groups.empty() || model.frame_names.size() > 32767 ||
        (!model.bones.empty() && model.bone_frames.size() != model.frame_names.size()))
        throw std::runtime_error("model has no supported retained animation");
}
bool animation_prefix(std::string_view frame, std::string_view prefix) {
    if (frame.size() < prefix.size()) return false;
    auto ascii_lower = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c+('a'-'A') : c; };
    for (std::size_t i=0; i<prefix.size(); ++i)
        if (ascii_lower(static_cast<unsigned char>(frame[i])) !=
            ascii_lower(static_cast<unsigned char>(prefix[i]))) return false;
    return true;
}
std::int32_t checked_frame_raw(std::int64_t raw) {
    if (raw < std::numeric_limits<std::int32_t>::min() || raw > std::numeric_limits<std::int32_t>::max())
        throw std::runtime_error("recovered animation frame overflow");
    return static_cast<std::int32_t>(raw);
}
struct MorphSample {
    std::int32_t current{}, next{};
    float fraction{}, complement{};
};
MorphSample morph_sample(const Model& model, ModelAnimationState state) {
    const auto count = static_cast<std::int32_t>(model.frame_names.size());
    const auto integer_frame = state.frame_raw >> 10;
    const auto current = std::clamp(integer_frame-1,0,count-1);
    auto next = state.next_frame_raw == 0 ? integer_frame : (state.next_frame_raw >> 10)-1;
    if (next < 0 || next >= count) next = 0;
    const float stored_frame = static_cast<float>(double(state.frame_raw)/1024.0);
    const float fraction = static_cast<float>(double(stored_frame)-double(integer_frame));
    return {current,next,fraction,static_cast<float>(1.0-double(fraction))};
}
struct MorphVertices {
    const ModelMorphVertex& current;
    const ModelMorphVertex& next;
};
MorphVertices morph_vertices(const Model& model, const ModelAnimationGroup& group,
                             std::size_t vertex, MorphSample sample) {
    if (group.frames.size() != model.frame_names.size() || vertex >= group.base.size())
        throw std::runtime_error("invalid recovered animation source vertex/frame buffer");
    auto frame_vertex = [&](std::int32_t frame) -> const ModelMorphVertex& {
        const auto& vertices = group.frames[frame].vertices;
        if (vertices.empty()) return group.base[vertex];
        if (vertices.size() != group.base.size())
            throw std::runtime_error("invalid recovered animation vertex buffer");
        return vertices[vertex];
    };
    return {frame_vertex(sample.current),frame_vertex(sample.next)};
}
void sample_morph_vertex(MorphVertices vertices, MorphSample sample,
                         std::array<float,3>& output_position, std::array<float,3>& output_normal) {
    const auto& a = vertices.current;
    const auto& b = vertices.next;
    for (unsigned axis=0; axis<3; ++axis) {
        const float position = sample.current == sample.next ? a.position[axis] :
            static_cast<float>(double(sample.complement)*a.position[axis]+double(sample.fraction)*b.position[axis]);
        const float normal = sample.current == sample.next ? a.normal[axis] :
            static_cast<float>(double(sample.complement)*a.normal[axis]+double(sample.fraction)*b.normal[axis]);
        if (!std::isfinite(position) || !std::isfinite(normal))
            throw std::runtime_error("nonfinite recovered animation sample");
        output_position[axis] = position; output_normal[axis] = normal;
    }
}
}
std::int32_t select_model_animation(const Model& model, ModelAnimationState& state,
                                   std::string_view name, std::int32_t percent_raw,
                                   std::uint32_t flags) {
    if (model.frame_names.empty()) return 0;
    require_retained_animation(model);
    name = name.substr(0,std::min<std::size_t>(16,name.find('\0')));
    std::size_t start{};
    while (start < model.frame_names.size() && !animation_prefix(model.frame_names[start],name)) ++start;
    if (start == model.frame_names.size()) return 0;
    auto end = start;
    while (end+1 < model.frame_names.size() && animation_prefix(model.frame_names[end+1],name)) ++end;
    if (start == end) {
        state = {static_cast<std::int32_t>((start+1)*1024),0};
        return state.frame_raw;
    }
    if (flags & 1) {
        percent_raw %= 102400;
        if (percent_raw < 0) percent_raw += 102400;
    } else percent_raw = std::clamp(percent_raw,0,102400);
    const float percent = static_cast<float>(double(percent_raw)/1024.0);
    const float phase = static_cast<float>(double(percent)*0.01);
    const auto intervals = end-start+((flags & 1) ? 1 : 0);
    float coordinate = static_cast<float>(double(start)+double(phase)*double(intervals));
    const std::int32_t next = (flags & 1) && coordinate > float(end) ?
                             static_cast<std::int32_t>((start+1)*1024) : 0;
    if (flags & 4) coordinate = std::trunc(coordinate);
    const float one_based = static_cast<float>(double(coordinate)+1.0);
    state = {checked_frame_raw(static_cast<std::int64_t>(double(one_based)*1024.0)),next};
    return state.frame_raw;
}
std::int32_t blend_model_animation(const Model& model, ModelAnimationState& state,
                                  std::string_view name, std::int32_t percent_raw,
                                  std::int32_t blend_raw) {
    std::int64_t old = state.frame_raw;
    if ((state.frame_raw & 1023) > 512)
        old = state.next_frame_raw != 0 ? state.next_frame_raw : old+1024;
    auto selected = state;
    if (select_model_animation(model,selected,name,std::clamp(percent_raw,0,102389),1) <= 0) return 0;
    // Original integer10raw Q10 multiply: bit9 rounds signed ties toward +infinity.
    const auto fraction = std::min<std::int64_t>((std::int64_t(blend_raw)*10+512) >> 10,1022);
    const auto frame = checked_frame_raw((old & ~std::int64_t{1023})+fraction);
    state = {frame,selected.frame_raw & ~1023};
    return frame;
}
void sample_model_mesh(const Model& model, std::size_t mesh_index,
                       ModelAnimationState state, std::span<Vertex> output) {
    require_retained_animation(model);
    if (!model.bones.empty())
        throw std::runtime_error("skeletal animation requires the CPU bone pose sampler");
    if (model.frame_names.empty() || mesh_index >= model.meshes.size())
        throw std::runtime_error("invalid recovered animation mesh/frame count");
    const auto& mesh = model.meshes[mesh_index];
    if (output.size() != mesh.vertices.size() || mesh.source_vertices.size() != output.size())
        throw std::runtime_error("recovered animation output/source buffer size mismatch");
    const auto sample = morph_sample(model,state);
    for (std::size_t i=0; i<output.size(); ++i) {
        const auto source = mesh.source_vertices[i];
        if (source.group >= model.animation_groups.size())
            throw std::runtime_error("invalid recovered animation source group");
        const auto vertices = morph_vertices(model,model.animation_groups[source.group],source.vertex,sample);
        output[i].uv = mesh.vertices[i].uv;
        sample_morph_vertex(vertices,sample,output[i].position,output[i].normal);
    }
}
void sample_model_group(const Model& model, std::size_t group_index,
                        ModelAnimationState state, std::span<ModelMorphVertex> output) {
    require_retained_animation(model);
    if (!model.bones.empty())
        throw std::runtime_error("skeletal animation requires the CPU bone pose sampler");
    if (model.frame_names.empty() || group_index >= model.animation_groups.size())
        throw std::runtime_error("invalid recovered animation source group/frame count");
    const auto& group = model.animation_groups[group_index];
    if (output.size() != group.base.size())
        throw std::runtime_error("recovered animation group output buffer size mismatch");
    const auto sample = morph_sample(model,state);
    for (std::size_t vertex=0; vertex<output.size(); ++vertex)
        sample_morph_vertex(morph_vertices(model,group,vertex,sample),sample,
                            output[vertex].position,output[vertex].normal);
}
} // namespace supercan
