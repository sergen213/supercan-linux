#include "render/entity_render.hpp"

#include "assets/model.hpp"
#include "game/actor_canonical.hpp"
#include "game/actor_transform.hpp"

#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace supercan::render {
namespace {
using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using i32 = std::int32_t;
using Matrix = std::array<float, 16>;

[[noreturn]] void unported(const char* address, const char* feature) {
    throw std::runtime_error(std::string(address) + " " + feature + " is not ported");
}
u32 word(const void* p, u32 offset = 0) { u32 v; std::memcpy(&v, static_cast<const std::byte*>(p) + offset, 4); return v; }
i32 sint(const void* p, u32 offset = 0) { return std::bit_cast<i32>(word(p, offset)); }
i32 half(const void* p, u32 offset = 0) { i32 v; std::memcpy(&v, static_cast<const std::byte*>(p) + offset, 2); return static_cast<std::int16_t>(v); }
u8 byte(const void* p, u32 offset = 0) { return static_cast<const u8*>(p)[offset]; }
float real(const void* p, u32 offset = 0) { return std::bit_cast<float>(word(p, offset)); }
void put(void* p, u32 offset, u32 value) { std::memcpy(static_cast<std::byte*>(p) + offset, &value, 4); }
void put_half(void* p, u32 offset, i32 value) { const auto v = static_cast<std::int16_t>(value); std::memcpy(static_cast<std::byte*>(p) + offset, &v, 2); }
void put_real(void* p, u32 offset, float value) { const auto v = std::bit_cast<u32>(value); put(p, offset, v); }
std::byte* pointer(u32 value) { return actor_word_pointer(value); }
u32 word(u32 address, u32 offset) { return word(pointer(address), offset); }
float fixed(i32 value) { float result; constexpr double scale = 1.0 / 1024.0; asm volatile("fildl %1; fmull %2; fstps %0" : "=m"(result) : "m"(value), "m"(scale) : "st"); return result; }
std::array<float, 3> fixed3(const void* p) { return {fixed(sint(p)), fixed(sint(p, 4)), fixed(sint(p, 8))}; }
Matrix identity() { return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; }
void sincos(float angle, float& sine, float& cosine) {
    asm volatile("flds %2; fsincos; fstps %1; fstps %0" : "=m"(sine), "=m"(cosine) : "m"(angle) : "st", "st(1)");
}
Matrix multiply(const Matrix& a, const Matrix& b) {
    Matrix out{};
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) {
        const float p0 = a[r * 4] * b[c], p1 = a[r * 4 + 1] * b[4 + c];
        const float p2 = a[r * 4 + 2] * b[8 + c], p3 = a[r * 4 + 3] * b[12 + c];
        out[r * 4 + c] = r == 0 ? (p0 + p1) + (p2 + p3) : ((p0 + p1) + p2) + p3;
    }
    return out;
}
Matrix translation(float x, float y, float z) { auto m = identity(); m[12] = x; m[13] = y; m[14] = z; return m; }
Matrix scaling(float x, float y, float z) { auto m = identity(); m[0] = x; m[5] = y; m[10] = z; return m; }
Matrix rotation_x(float angle) {
    float s, c; sincos(angle, s, c);
    return {1, 0, 0, 0, 0, c, s, 0, 0, -s, c, 0, 0, 0, 0, 1};
}
Matrix rotation_y(float angle) {
    float s, c; sincos(angle, s, c);
    return {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1};
}
Matrix rotation_z(float angle) {
    float s, c; sincos(angle, s, c);
    return {c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
}
std::array<float, 3> apply_basis(const std::array<float, 3>& v, const FloatBasis& b) {
    return {(b[3] * v[1] + v[0] * b[0]) + b[6] * v[2],
            (b[1] * v[0] + b[4] * v[1]) + b[7] * v[2],
            (b[2] * v[0] + b[5] * v[1]) + b[8] * v[2]};
}
Matrix perspective(float fovy, float aspect, float near_z, float far_z) {
    const float h = static_cast<float>(static_cast<double>(fovy) * 0.5);
    float s, c; sincos(h, s, c);
    const float y = c / s;
    const float q = static_cast<float>(static_cast<long double>(far_z) /
                                       (static_cast<long double>(far_z) - static_cast<long double>(near_z)));
    return {y / aspect, 0, 0, 0, 0, y, 0, 0, 0, 0, q, 1, 0, 0, -q * near_z, 0};
}
Matrix orthographic(float left, float right, float bottom, float top, float near_z, float far_z) {
    const float a = static_cast<float>(1.0L / (static_cast<long double>(right) - left));
    const float b = static_cast<float>(1.0L / (static_cast<long double>(top) - bottom));
    const float c = static_cast<float>(1.0L / (static_cast<long double>(far_z) - near_z));
    return {2 * a, 0, 0, 0, 0, 2 * b, 0, 0, 0, 0, c, 0,
            -(left + right) * a, -(bottom + top) * b, -c * near_z, 1};
}
Matrix entity_matrix(const float* position, const float* angles, const float* scale) {
    Matrix m = scale ? scaling(scale[0], scale[2], scale[1]) : identity();
    constexpr double degree = 0.01745329238474369;
    if (angles && angles[2] != 0) m = multiply(m, rotation_x(static_cast<float>(angles[2] * -degree)));
    if (angles && angles[1] != 0) m = multiply(m, rotation_z(static_cast<float>(angles[1] * degree)));
    if (angles && angles[0] != 0) m = multiply(m, rotation_y(static_cast<float>(angles[0] * -degree)));
    if (position) m = multiply(m, translation(position[0], position[2], position[1]));
    return m;
}
void normalized(std::array<float, 3>& v) {
    const float length = std::sqrt((v[0] * v[0] + v[1] * v[1]) + v[2] * v[2]);
    if (length == 0) return;
    const float inverse = 1.f / length;
    for (float& x : v) x *= inverse;
}
std::vector<D3dVertexElement> declaration() {
    return {{0, 0, d3d::DECLTYPE_FLOAT3, 0, d3d::DECLUSAGE_POSITION, 0},
            {0, 12, d3d::DECLTYPE_FLOAT3, 0, d3d::DECLUSAGE_NORMAL, 0},
            {0, 24, d3d::DECLTYPE_FLOAT2, 0, d3d::DECLUSAGE_TEXCOORD, 0},
            {0, 32, d3d::DECLTYPE_FLOAT2, 0, d3d::DECLUSAGE_TEXCOORD, 1},
            {0, 40, d3d::DECLTYPE_FLOAT4, 0, d3d::DECLUSAGE_TEXCOORD, 2},
            {0, 56, 8, 0, d3d::DECLUSAGE_BLENDWEIGHT, 0},
            {0, 60, d3d::DECLTYPE_UBYTE4, 0, d3d::DECLUSAGE_BLENDINDICES, 0},
            {0xff, 0, d3d::DECLTYPE_UNUSED, 0, 0, 0}};
}
u32 little32(const std::uint8_t* p, std::size_t offset) {
    return u32(p[offset]) | u32(p[offset + 1]) << 8 | u32(p[offset + 2]) << 16 | u32(p[offset + 3]) << 24;
}
void little32(std::vector<u8>& bytes, std::size_t offset, u32 value) {
    for (unsigned k = 0; k < 4; ++k) bytes[offset + k] = static_cast<u8>(value >> (k * 8));
}
std::vector<Image> dds_levels(std::span<const u8> bytes) {
    if (bytes.size() < 128 || little32(bytes.data(), 0) != 0x20534444u) unported("10034940", "invalid DDS source");
    const u32 width = little32(bytes.data(), 16), height = little32(bytes.data(), 12);
    const u32 count = std::max(1u, little32(bytes.data(), 28));
    const u32 fourcc = little32(bytes.data(), 84), depth = little32(bytes.data(), 88), flags = little32(bytes.data(), 8);
    const bool compressed = (little32(bytes.data(), 80) & 4u) != 0;
    if (compressed && fourcc != 0x31545844u && fourcc != 0x33545844u && fourcc != 0x35545844u)
        unported("10034940", "DDS compression without the existing decoder");
    if (!compressed && depth != 24 && depth != 32) unported("10034940", "DDS pixel depth without the existing decoder");
    std::vector<Image> result;
    std::size_t offset = 128;
    for (u32 level = 0; level < count; ++level) {
        const u32 w = std::max(1u, width >> level), h = std::max(1u, height >> level);
        const std::size_t row = compressed ? ((w + 3) / 4) * (fourcc == 0x31545844u ? 8u : 16u) : w * (depth / 8u);
        const std::size_t size = compressed ? row * ((h + 3) / 4) : row * h;
        const std::size_t pitch = level == 0 && !compressed && (flags & 8u) ? little32(bytes.data(), 20) : row;
        const std::size_t stored = compressed ? size : pitch * h;
        if (offset > bytes.size() || stored > bytes.size() - offset) unported("10034940", "truncated DDS mip chain");
        std::vector<u8> one(bytes.begin(), bytes.begin() + 128);
        one.resize(128 + size);
        little32(one, 16, w); little32(one, 12, h); little32(one, 20, static_cast<u32>(row));
        if (!compressed && level == 0 && pitch != row) {
            one.resize(128 + stored);
            for (u32 y = 0; y < h; ++y)
                std::memcpy(one.data() + 128 + std::size_t(y) * row, bytes.data() + offset + std::size_t(y) * pitch, row);
        } else std::memcpy(one.data() + 128, bytes.data() + offset, size);
        result.push_back(load_image(one, "10034940.dds"));
        offset += stored;
    }
    return result;
}
Image raw_skin_level(const u8* bytes, u32 width, u32 height, u32 format) {
    const u32 kind = format & 7u, bytes_per_pixel = kind == 2 ? 2u : kind == 4 ? 3u : 4u;
    if (kind != 2 && kind != 4 && kind != 5) unported("1006f850", "embedded skin pixel format");
    Image image{width, height, std::vector<u8>(std::size_t(width) * height * 4u)};
    for (std::size_t i = 0; i < std::size_t(width) * height; ++i) {
        const auto* p = bytes + i * bytes_per_pixel;
        if (kind == 2) {
            const u32 value = u32(p[0]) | u32(p[1]) << 8;
            const u32 r = value >> 11, g = (value >> 5) & 63, b = value & 31;
            image.rgba[i * 4] = static_cast<u8>((r << 3) | (r >> 2));
            image.rgba[i * 4 + 1] = static_cast<u8>((g << 2) | (g >> 4));
            image.rgba[i * 4 + 2] = static_cast<u8>((b << 3) | (b >> 2));
            image.rgba[i * 4 + 3] = 255;
        } else {
            image.rgba[i * 4] = p[2]; image.rgba[i * 4 + 1] = p[1]; image.rgba[i * 4 + 2] = p[0];
            image.rgba[i * 4 + 3] = kind == 5 ? p[3] : 255;
        }
    }
    return image;
}
u32 next_pow2(i32 value) {
    if (!value) return 1;
    u32 result = 1;
    while (result < static_cast<u32>(value) && result < 0x80000000u) result <<= 1;
    return result;
}
} // namespace

struct EntityRenderer::BmapSource {
    explicit BmapSource(ActorMemory& allocator) : memory(&allocator) {
        words = static_cast<u32*>(allocator.allocate(100, 0));
        if (!words) throw std::bad_alloc();
    }
    ~BmapSource() { if (words) memory->release(words); }
    ActorMemory* memory;
    u32* words{};
    std::vector<u8> encoded;
    std::vector<Image> levels;
};
struct EntityRenderer::ModelSkins {};
struct EntityRenderer::Mesh {
    Mesh(ActorMemory& allocator, std::size_t bytes) : memory(allocator) {
        auto* storage = static_cast<std::byte*>(allocator.heap_allocate(static_cast<u32>(bytes)));
        if (!storage) throw std::runtime_error("1005bce0 vertex allocation failed");
        vertex_bytes = {storage, bytes};
    }
    ~Mesh() { if (vertex_bytes.data()) memory.release(vertex_bytes.data()); }
    ActorMemory& memory;
    std::span<std::byte> vertex_bytes;
    std::unique_ptr<D3dBuffer> vertices;
    std::array<std::unique_ptr<D3dBuffer>, 4> indices;
    std::array<u32, 4> triangles{};
};

EntityRenderer::EntityRenderer(D3d9Device& device, ActorLevel& level, ActorResources& resources, ActorMemory& memory,
                               RenderEngine inputs)
    : engine(inputs), device_(device), level_(level), resources_(resources), memory_(memory), scratch_entity_(0x55c) {
    world = texture_matrix = identity();
    std::array<u16, 36> indices{0,1,2,0,2,3,4,5,6,4,6,7,8,9,10,8,10,11,
                                0,1,2,0,2,3,12,13,14,12,14,15,16,17,18,16,18,19};
    quad_indices_ = std::make_unique<D3dBuffer>(GL_ELEMENT_ARRAY_BUFFER,
        std::span<const std::byte>(reinterpret_cast<const std::byte*>(indices.data()), sizeof indices));
    struct QuadVertex { float p[3], n[3], uv0[2], uv1[2], tangent[4]; u8 weights[4], bones[4]; };
    static_assert(sizeof(QuadVertex) == 64);
    std::array<QuadVertex, 20> vertices{};
    constexpr float positions[20][3] = {
        {0,.5f,-.5f},{0,.5f,.5f},{0,-.5f,.5f},{0,-.5f,-.5f},
        {-.35f,.5f,-.35f},{.35f,.5f,.35f},{.35f,-.5f,.35f},{-.35f,-.5f,-.35f},
        {.35f,.5f,-.35f},{-.35f,.5f,.35f},{-.35f,-.5f,.35f},{.35f,-.5f,-.35f},
        {-.5f,.5f,-.43f},{.5f,.5f,.43f},{.5f,-.5f,.43f},{-.5f,-.5f,-.43f},
        {.5f,.5f,-.43f},{-.5f,.5f,.43f},{-.5f,-.5f,.43f},{.5f,-.5f,-.43f}};
    constexpr float uv[4][2] = {{.001f,.001f},{.999f,.001f},{.999f,.999f},{.001f,.999f}};
    for (int i = 0; i < 20; ++i) {
        std::copy_n(positions[i], 3, vertices[i].p);
        vertices[i].n[0] = 1;
        std::copy_n(uv[i % 4], 2, vertices[i].uv0);
    }
    quad_vertices_ = std::make_unique<D3dBuffer>(GL_ARRAY_BUFFER,
        std::span<const std::byte>(reinterpret_cast<const std::byte*>(vertices.data()), sizeof vertices));
}
EntityRenderer::~EntityRenderer() = default;

void EntityRenderer::set_viewport(i32 left, i32 top, i32 right, i32 bottom) {
    viewport9_ = {static_cast<u32>(left), static_cast<u32>(top), static_cast<u32>(right - left),
                  static_cast<u32>(bottom - top), 0.f, viewport_max_z_};
    device_.set_viewport(viewport9_);
}
void EntityRenderer::clear_view(u32 flags) {
    if (engine.g105bc958 & 0x1000) flags |= d3d::CLEAR_STENCIL;
    const D3dRect rect{screen.viewport.left, screen.viewport.top, screen.viewport.right, screen.viewport.bottom};
    const float z = fixed(sint(view_, 0x7c));
    const auto& color = engine.sky_color;
    u32 argb = 0;
    if (sint(view_, 0x54)) argb = static_cast<u32>(sint(view_, 0x54));
    else argb = ((static_cast<u32>(color[2]) & 0x3fc00u) << 6) |
                static_cast<u32>((((color[1] & 0x3fc00) | ((color[0] >> 8) & 0x3fc)) >> 2));
    if ((engine.g1022af98 & 3u) && !sint(view_, 0x54) && color[0] == 0 && color[1] == 0 && color[2] == 0)
        flags &= ~d3d::CLEAR_TARGET;
    device_.clear(std::span<const D3dRect>(&rect, 1), flags, argb, z, 0);
}

bool EntityRenderer::render_view(std::byte* view) {
    if (!view) throw std::invalid_argument("10064110 null VIEW");
    view_ = view;
    draws.clear(); solid.clear(); transparent.clear();
    const u32 vf = word(view, 0x1c);
    if (sint(view, 0x88) || sint(view, 0x98)) unported("10061d20", "VIEW render target/stage binding");
    set_viewport(0, 0, static_cast<i32>(device_.width()), static_cast<i32>(device_.height()));
    ScreenView fields{};
    std::memcpy(&fields.pos_x, view + 0x14, 4); std::memcpy(&fields.pos_y, view + 0x18, 4);
    std::memcpy(&fields.flags, view + 0x1c, 4); std::memcpy(&fields.size_x, view + 0x20, 8);
    std::memcpy(&fields.position, view + 0x28, 12); std::memcpy(&fields.angles, view + 0x34, 12);
    std::memcpy(&fields.offset_x, view + 0x40, 32); std::memcpy(&fields.clip_near, view + 0x8c, 8);
    std::memcpy(&fields.ortho_bounds, view + 0xac, 16);
    screen_prepare_view(screen, fields, reinterpret_cast<std::uintptr_t>(view));
    screen_prepare_viewport(screen, fields, engine.screen);
    genius_ = word(view, 0x80);
    view_ambient_ = sint(view, 0x50) >> 10;
    if (!(engine.g105bc958 & 0x10)) view_ambient_ = std::clamp(view_ambient_, 0, 127);
    if (vf & 0x410) {
        view_alpha_byte_ = static_cast<u32>(static_cast<i32>(fixed(sint(view, 0x58)) * 2.55));
        view_alpha_ = static_cast<float>(sint(view, 0x58) * 9.765624781721272e-06);
    } else { view_alpha_byte_ = 0xff; view_alpha_ = 1.f; }
    if (!(vf & 0x810410) || sint(view, 0x54)) clear_view(d3d::CLEAR_TARGET | d3d::CLEAR_ZBUFFER);
    else if (!views_drawn_) clear_view(d3d::CLEAR_ZBUFFER);
    pick_ = 0;
    if ((engine.g101e130c & 0x1000) && !engine.g105bb534 && sint(view, 0xcc) < sint(view, 0xd4) &&
        sint(view, 0xd0) < sint(view, 0xd8)) unported("10064110", "portal render pass");
    put(view, 0x1c, vf & ~0x2000000u);
    mirror_ = 0;
    put(view, 0xdc, 0); put(view, 0xcc, 0xffffd8f1); put(view, 0xd0, 0xffffd8f1);
    put(view, 0xd4, 9999); put(view, 0xd8, 9999);
    if (engine.mouse_mode && (vf & 0x4000) && !(vf & 0x801) &&
        screen.viewport.left <= engine.g1022de68 && engine.g1022de68 < screen.viewport.right &&
        screen.viewport.top <= engine.g1022de5c && engine.g1022de5c < screen.viewport.bottom)
        unported("1004c110", "mouse picking");
    shadow_mode_ = 0;
    if (!(vf & 0x400000)) {
        if (engine.shadow_stencil >= 0x2000) {
            if (engine.g1020c5a4 && engine.d3d_shaderversion >= 0x2f5800) shadow_mode_ = 4;
        } else if (engine.shadow_stencil >= 0x400) { if (engine.g105bc958 & 0x1000) shadow_mode_ = 2; }
        else if (engine.shadow_stencil == 0) shadow_mode_ = 3;
    }
    ++frame_stamp_;
    prepare_frame_view(view);
    if (sint(view, 0x94)) unported("10054090", "VIEW override material");
    device_.set_transform(d3d::TS_WORLD, world.data());
    device_.set_transform(d3d::TS_VIEW, view_matrix.data());
    device_.set_transform(d3d::TS_PROJECTION, projection.data());
    bool skipped = (vf & 0x20000) != 0;
    if (!skipped) {
        float box[6];
        for (int k = 0; k < 3; ++k) { box[k] = fixed(sint(level_.root, 0x68 + 4 * k)); box[k + 3] = fixed(sint(level_.root, 0x74 + 4 * k)); }
        skipped = !box_visible(box, 0);
    }
    if (!skipped && !(vf & 0x800)) {
        build_lists();
        if (word(level_.descriptor, 0x4c)) unported("1005fcc0", "camera BSP leaf/PVS marking");
    }
    if (!skipped) {
        frame_state();
        if (engine.g10200a80) unported("100608e0", "render event 10200a80");
        if (!(vf & 0x20000000)) {
            level_root();
            if (engine.g10200d0c) unported("100608e0", "render event 10200d0c");
        }
        if (shadow_mode_ == 2 || shadow_mode_ == 4) unported("10054900", "stencil shadow passes");
        else draw_list(0);
    }
    if (engine.g10200f6c) unported("100608e0", "render event 10200f6c");
    if ((level_.world.g1022be18 == 0 || level_.world.g1022be0c != 0 || sky_flag_) && !(vf & 0x810000)) {
        if (level_.world.g1022be00) unported("100636f0", "sky VIEW rendering");
        if (engine.g1021e794) unported("10014940", "layer child views");
    }
    if (!skipped) {
        draw_list(4);
        if (engine.g1020c5a4 && !(vf & 0x400000)) unported("10058ff0", "render_stencil composite");
        if (!(vf & 0x1010000)) particles();
        if (engine.g10200a88) unported("100608e0", "render event 10200a88");
    }
    ++views_drawn_;
    return true;
}

void EntityRenderer::prepare_frame_view(std::byte* view) {
    screen_prepare_basis(screen, level_.input.numeric);
    ScreenView fields{};
    std::memcpy(&fields.pos_x, view + 0x14, 4); std::memcpy(&fields.pos_y, view + 0x18, 4);
    std::memcpy(&fields.flags, view + 0x1c, 4); std::memcpy(&fields.size_x, view + 0x20, 8);
    std::memcpy(&fields.position, view + 0x28, 12); std::memcpy(&fields.angles, view + 0x34, 12);
    std::memcpy(&fields.offset_x, view + 0x40, 32); std::memcpy(&fields.clip_near, view + 0x8c, 8);
    std::memcpy(&fields.ortho_bounds, view + 0xac, 16);
    screen_prepare_projection(screen, fields, engine.screen, level_.input.numeric);
    world = texture_matrix = identity();
    constexpr double degree = 0.01745329238474369;
    view_matrix = translation(-screen.view.position[0], -screen.view.position[2], -screen.view.position[1]);
    view_matrix = multiply(view_matrix, rotation_y(static_cast<float>(screen.view.angles[0] * degree - 1.5707963705062866)));
    view_matrix = multiply(view_matrix, rotation_x(static_cast<float>(screen.view.angles[1] * degree)));
    view_matrix = multiply(view_matrix, rotation_z(static_cast<float>(screen.view.angles[2] * degree)));
    const bool ortho = (fields.flags & 0x80) && engine.screen.ortho_bypass != 1 && (engine.screen.projection_flags & 4);
    projection = ortho ? orthographic(screen.projection.ortho_extents[0], screen.projection.ortho_extents[1],
                                      screen.projection.ortho_extents[2], screen.projection.ortho_extents[3],
                                      screen.view.clip_near, screen.view.clip_far)
                       : perspective(screen.projection.signed_vertical_arc, screen.projection.signed_aspect,
                                     screen.view.clip_near, screen.view.clip_far);
    device_.set_transform(d3d::TS_PROJECTION, projection.data());
    eye_ = screen.view.position;
    std::array<std::array<float, 3>, 4> directions{{
        {-1.f / (screen.projection.horizontal_span * screen.projection.center_x), 0, 1},
        {1.f / (screen.projection.horizontal_span * (1.f - screen.projection.center_x)), 0, 1},
        {0, -1.f / (screen.projection.vertical_span * screen.projection.center_y), 1},
        {0, 1.f / (screen.projection.vertical_span * (1.f - screen.projection.center_y)), 1}}};
    for (int i = 0; i < 4; ++i) {
        if (ortho) directions[i] = i == 0 ? std::array<float, 3>{-1,0,0} : i == 1 ? std::array<float, 3>{1,0,0} :
                                  i == 2 ? std::array<float, 3>{0,-1,0} : std::array<float, 3>{0,1,0};
        else normalized(directions[i]);
        const std::array<float, 3> local{directions[i][2], -directions[i][0], directions[i][1]};
        const auto n = apply_basis(local, screen.basis);
        float* plane = planes_.data() + i * 5;
        plane[0] = n[0]; plane[1] = n[1]; plane[2] = n[2];
        if (ortho) {
            const auto offset = i == 0 ? apply_basis({0, -screen.projection.ortho_extents[1], 0}, screen.basis) :
                i == 1 ? apply_basis({0, -screen.projection.ortho_extents[0], 0}, screen.basis) :
                i == 2 ? apply_basis({0, 0, screen.projection.ortho_extents[3]}, screen.basis) :
                         apply_basis({0, 0, screen.projection.ortho_extents[2]}, screen.basis);
            plane[3] = (n[1] * (eye_[1] + offset[1]) + n[0] * (eye_[0] + offset[0])) + n[2] * (eye_[2] + offset[2]);
        } else plane[3] = (n[0] * eye_[0] + n[1] * eye_[1]) + n[2] * eye_[2];
    }
    const auto far_normal = apply_basis({-1.f, -0.f, 0.f}, screen.basis);
    const auto far_offset = apply_basis({screen.view.clip_far, 0.f, 0.f}, screen.basis);
    float* far_plane = planes_.data() + 20;
    far_plane[0] = far_normal[0]; far_plane[1] = far_normal[1]; far_plane[2] = far_normal[2];
    far_plane[3] = ((eye_[1] + far_offset[1]) * far_normal[1] + (eye_[0] + far_offset[0]) * far_normal[0]) +
                   (eye_[2] + far_offset[2]) * far_normal[2];
    if (fields.flags & 0x100) unported("10052110", "VIEW clip plane");
    for (int i = 0; i < 6; ++i) {
        const float* n = planes_.data() + i * 5;
        plane_corner_[i] = {n[0] < 0 ? 0 : 3, n[1] < 0 ? 1 : 4, n[2] < 0 ? 2 : 5,
                            n[0] < 0 ? 3 : 0, n[1] < 0 ? 4 : 1, n[2] < 0 ? 5 : 2};
    }
    const float shadow_distance = (fixed(engine.fog_density) * 0.009999999776482582f) * screen.view.clip_far;
    shadow_distance2_ = shadow_distance * shadow_distance;
    cull_flag_ = screen.projection.denominator_y * screen.projection.denominator_x > 0 && !(fields.flags & 0x8000000);
    sky_flag_ = !(word(level_.descriptor, 0x58) && !word(level_.descriptor, 0x90));
    fog_index_ = std::clamp(engine.fog_color >> 10, 0, 4);
}

bool EntityRenderer::box_visible(const float* box, i32 classify) {
    float local[6];
    if (!box) {
        for (int k = 0; k < 3; ++k) {
            local[k] = real(entity_, 0x490 + 4 * k) + real(entity_, 0x3dc + 4 * k);
            local[k + 3] = real(entity_, 0x49c + 4 * k) + real(entity_, 0x3dc + 4 * k);
        }
        box = local;
    }
    i32 count = box == local ? 4 : 5;
    if (word(view_, 0x1c) & 0x100) count = 6;
    u32 all = 0, inside = 0;
    for (i32 i = 0; i < count; ++i) {
        const auto& corner = plane_corner_[i];
        const float* n = planes_.data() + i * 5;
        const float score = (box[corner[1]] * n[1] + box[corner[0]] * n[0]) + box[corner[2]] * n[2] - n[3];
        if (score <= 0) return 0;
        if (classify) {
            all |= 1u << i;
            if ((box[corner[4]] * n[1] + box[corner[3]] * n[0]) + box[corner[5]] * n[2] - n[3] >= 0) inside |= 1u << i;
        }
    }
    if (classify) return (inside == all) + 1;
    if (word(level_.descriptor, 0x20)) unported("1005fec0", "level occluder records");
    return 1;
}

void EntityRenderer::build_lists() {
    transparent.clear(); solid.clear();
    if (engine.d3d_noents > 0) return;
    if (word(level_.descriptor, 0x4c) && word(level_.descriptor, 0x148)) unported("10060950", "PVS decompression");
    const float far = screen.view.clip_far;
    const float far2 = (far * far) * 1.25f;
    float factors[3];
    for (int k = 0; k < 3; ++k) { factors[k] = fixed(engine.d3d_lodfactor[k]); factors[k] *= factors[k]; factors[k] *= 9.999999747378752e-05f; }
    lod_[4] = factors[2] * far2; lod_[5] = lod_[4] * 1.15f;
    lod_[2] = factors[1] * far2; lod_[3] = lod_[2] * 1.15f;
    lod_[0] = factors[0] * far2; lod_[1] = lod_[0] * 1.15f; lod_[6] = far2 * 1.25f;
    const float depth = screen.view.clip_far - screen.view.clip_near;
    const float x = screen.projection.horizontal_span * (0.5f * depth), y = (0.5f * depth) * screen.projection.vertical_span;
    const std::array<std::array<float, 3>, 5> local{{{{0,0,0}},{{depth,-x,-y}},{{depth,-x,y}},{{depth,x,-y}},{{depth,x,y}}}};
    float minb[3]{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), 0};
    float maxb[3]{-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), 0};
    for (int i = 0; i < 5; ++i) {
        const auto p = i ? apply_basis(local[i], screen.basis) : local[i];
        for (int k = 0; k < 3; ++k) {
            const float w = screen.view.position[k] + p[k];
            if (w > maxb[k]) maxb[k] = w;
            if (minb[k] > w) minb[k] = w;
        }
    }
    std::vector<std::byte*> stack;
    if (level_.spatial.grid) stack.push_back(level_.spatial.grid);
    while (!stack.empty()) {
        auto* node = stack.back(); stack.pop_back();
        if (sint(node, 0x1c) != 1) {
            auto* link = pointer(word(node, 0x14));
            while (link && link != node + 0x10) {
                const u32 kind = word(link, 8);
                std::byte* candidate = nullptr; std::byte* type = nullptr;
                if (kind == 0x04000000) { candidate = link - 0x284; type = pointer(word(candidate, 0x260)); }
                else if (kind == 0x19000000) { type = link - 4; candidate = pointer(word(type, 0x58)); }
                if (candidate) {
                    entity_ = candidate; type_ = type;
                    if (entity_visible(candidate)) {
                        const u32 candidate_flags = word(candidate, 0x34), m = word(candidate, 0x228);
                        bool translucent = (candidate_flags & 0x400) || ((word(candidate, 0x64) & 0x80) && !(candidate_flags & 0x1000));
                        if (!translucent && m && (word(m, 0xf0) & 0x400)) translucent = true;
                        if (m && (word(m, 0xf0) & 0x800)) translucent = false;
                        if (translucent) transparent.push_back(candidate);
                        if (!translucent || !(word(candidate, 0x64) & 0x100)) solid.push_back(candidate);
                    }
                }
                link = pointer(word(link, 4));
            }
        }
        const i32 axis = sint(node);
        if (axis >= 0) {
            const float split = real(node, 4);
            if (split < maxb[axis] && word(node, 8)) stack.push_back(pointer(word(node, 8)));
            if (split > minb[axis] && word(node, 0xc)) stack.push_back(pointer(word(node, 0xc)));
        }
    }
    auto farther = [](const void* a, const void* b) {
        const float av = real(*static_cast<std::byte* const*>(a), 0x418), bv = real(*static_cast<std::byte* const*>(b), 0x418);
        return bv > av ? 1 : -1;
    };
    auto nearer = [](const void* a, const void* b) {
        const float av = real(*static_cast<std::byte* const*>(a), 0x418), bv = real(*static_cast<std::byte* const*>(b), 0x418);
        return bv > av ? -1 : 1;
    };
    if (engine.d3d_entsort && transparent.size() > 1) std::qsort(transparent.data(), transparent.size(), sizeof(std::byte*), farther);
    if ((engine.d3d_entsort & 0x1000) && solid.size() > 1) std::qsort(solid.data(), solid.size(), sizeof(std::byte*), nearer);
}

bool EntityRenderer::entity_visible(std::byte* entity) {
    if (word(entity, 0x41c) == frame_stamp_) return false;
    const u32 flags = word(entity, 0x34), vf = word(view_, 0x1c);
    if ((flags & 0x40100) == 0x100) return false;
    if (((vf & 0x200000) && (flags & 1)) || ((vf & 0x40) && (flags & 0x800000)) ||
        ((vf & 0x40000) && !(flags & 0x40000))) return false;
    auto* type = pointer(word(entity, 0x260));
    if (!type) return false;
    if (((vf & 0x20000000) && (word(type) & 0x80)) ||
        ((vf & 0x10000000) && genius_ != reinterpret_cast<std::uintptr_t>(entity) &&
         !(word(entity, 0x268) && genius_ == word(entity, 0x268)) && !(word(type) & 0x80))) return false;
    if (word(entity, 0x238) & 0x20000) return false;
    entity_ = entity; type_ = type;
    if (!box_visible(nullptr, 0)) return false;
    if (!engine.d3d_nobsp && !(vf & 0x80000) && byte(entity, 0x481) != 0xff)
        unported("10060a60", "BSP leaf visibility without a PVS");
    put(entity, 0x41c, frame_stamp_);
    float delta[3];
    for (int k = 0; k < 3; ++k) delta[k] = screen.view.position[k] - real(entity, 0x3dc + 4 * k);
    put(entity, 0x64, word(entity, 0x64) & ~0x100000u);
    if (genius_ && (genius_ == reinterpret_cast<std::uintptr_t>(entity) || genius_ == word(entity, 0x268)) && !(vf & 0x10000000)) {
        auto* g = reinterpret_cast<std::byte*>(genius_);
        bool overlap = true;
        for (int k = 0; k < 3; ++k) overlap &= real(g, 0x49c + 4 * k) > delta[k] && real(g, 0x490 + 4 * k) < delta[k];
        if (overlap) put(entity, 0x64, (word(entity, 0x64) & ~0x200000u) | 0x100000u);
    }
    float distance = (delta[1] * delta[1] + delta[0] * delta[0]) + delta[2] * delta[2];
    if (engine.d3d_entsort & 0x800) distance = (engine.d3d_entsort & 0x400) ? delta[1] * delta[1] : delta[0] * delta[0] + delta[1] * delta[1];
    float lod_distance = distance;
    if (real(entity, 0x258) > 50.0) {
        const float root = static_cast<float>(actor_producer_sqrt(distance, resources_.math_runtime_mode()));
        const float adjusted = root - real(entity, 0x258);
        lod_distance = adjusted >= 0 || std::isnan(adjusted) ? adjusted * adjusted : 0.f;
    }
    bool visible = true;
    if (vf & 0x2000) visible = !(lod_[6] < lod_distance);
    else {
        const i32 current = word(entity, 0x64) & 0x30000;
        i32 lod = 0;
        if (lod_[6] < lod_distance) lod = 0x40000;
        else if (lod_[4] < lod_distance) lod = lod_[5] < lod_distance ? 0x30000 : current == 0x20000 ? 0x20000 : 0x30000;
        else if (lod_[2] < lod_distance) lod = lod_[3] < lod_distance ? 0x20000 : current == 0x10000 ? 0x10000 : 0x20000;
        else if (lod_[0] < lod_distance) lod = lod_[1] < lod_distance ? 0x10000 : current == 0 ? 0 : 0x10000;
        const i32 limit = 0x30000 - ((sint(entity, 0x64) >> 2) & 0x30000);
        if (lod > limit) visible = false;
        else {
            i32 offset = sint(view_, 0xa8);
            if (offset) {
                if (offset > 0xc00) { offset = 0xc00; put(view_, 0xa8, 0xc00); }
                lod += (offset & 0xc00) << 6;
                if (lod > 0x30000) lod = 0x30000;
            }
            put(entity, 0x64, (word(entity, 0x64) & 0xfffcffffu) | static_cast<u32>(lod));
        }
    }
    if (!visible && !((vf & 0x80) && engine.screen.ortho_bypass != 1 && (engine.g101e130c & 4))) return false;
    put_real(entity, 0x418, distance);
    if ((word(type) & 0x60) && mirror_ && (vf & 0x100)) unported("10053e90", "mirror entity rejection");
    const u32 material = word(entity, 0x228), view_material = word(view_, 0x94);
    if ((material && (word(material, 0xf0) & 0x80000) && word(material, 0x10c)) ||
        (view_material && (word(view_material, 0xf0) & 0x80000) && word(view_material, 0x10c)))
        unported("10018a50", "entity material visibility event");
    return true;
}

void EntityRenderer::frame_state() {
    device_.set_render_state(d3d::RS_ZENABLE, 1); device_.set_render_state(d3d::RS_ZWRITEENABLE, 0);
    device_.set_render_state(d3d::RS_CULLMODE, 1); device_.set_render_state(d3d::RS_SPECULARENABLE, 1);
    device_.set_render_state(d3d::RS_FOGENABLE, 0); device_.set_render_state(d3d::RS_LOCALVIEWER, 0);
    device_.set_render_state(d3d::RS_LASTPIXEL, 1); device_.set_render_state(d3d::RS_AMBIENT, 0);
    device_.set_render_state(d3d::RS_TEXTUREFACTOR, 0xffffffffu); device_.set_render_state(d3d::RS_NORMALIZENORMALS, 1);
    device_.set_render_state(d3d::RS_LIGHTING, 1); device_.set_render_state(d3d::RS_COLORVERTEX, 0);
    for (auto state : {d3d::RS_AMBIENTMATERIALSOURCE, d3d::RS_DIFFUSEMATERIALSOURCE,
                       d3d::RS_SPECULARMATERIALSOURCE, d3d::RS_EMISSIVEMATERIALSOURCE}) device_.set_render_state(state, 0);
    device_.set_render_state(d3d::RS_ALPHAREF, 7); device_.set_render_state(d3d::RS_ALPHAFUNC, 7);
    device_.set_render_state(d3d::RS_ZFUNC, 4);
    for (u32 s = 0; s < 4; ++s) {
        device_.set_sampler_state(s, d3d::SAMP_MINFILTER, 2); device_.set_sampler_state(s, d3d::SAMP_MAGFILTER, 2);
        device_.set_sampler_state(s, d3d::SAMP_ADDRESSU, 1); device_.set_sampler_state(s, d3d::SAMP_ADDRESSV, 1);
        for (u32 type = 7; type <= 10; ++type) device_.set_texture_stage_state(s, type, type == 7 || type == 10 ? 0x3f800000u : 0);
        device_.set_texture_stage_state(s, d3d::TSS_COLORARG1, 2); device_.set_texture_stage_state(s, d3d::TSS_ALPHAARG1, 2);
        device_.set_texture_stage_state(s, d3d::TSS_COLORARG2, s ? 1 : 0); device_.set_texture_stage_state(s, d3d::TSS_ALPHAARG2, s ? 1 : 0);
        device_.set_texture_stage_state(s, d3d::TSS_TEXCOORDINDEX, s == 3 ? 0 : s);
        set_texture(s, 0); c_tci_[s] = -1; c_colorop_[s] = c_alphaop_[s] = -2;
    }
    c_blend_ = c_z_ = c_alphatest_ = c_filter_ = c_fog_ = c_mip_ = c_bias_ = c_cull_ = -1;
    c_carg_ = c_aarg_ = -2; c_material_ = 0; c_material_alpha_ = -1.f; c_ambient_ = 0;
    c_address_[0] = c_address_[1] = -1; state_key_ = 0;
    stage_args(2, 2); sampler_address(0, 1); mip_state(-1, 0x400);
    device_.set_render_state(d3d::RS_DITHERENABLE, (engine.d3d_flags & 0x400) != 0);
    device_.set_render_state(d3d::RS_ALPHAREF, static_cast<u32>(engine.d3d_alpharef >> 10));
    const float fog_end = fixed(sint(view_, 0x78)) + screen.view.clip_near;
    const float fog_start = screen.view.clip_near + fixed(sint(view_, 0x74));
    if (engine.d3d_flags & 0x800) {
        device_.set_render_state(d3d::RS_FOGTABLEMODE, 3); device_.set_render_state(d3d::RS_FOGVERTEXMODE, 0);
    } else {
        device_.set_render_state(d3d::RS_FOGTABLEMODE, 0); device_.set_render_state(d3d::RS_FOGVERTEXMODE, 3);
    }
    device_.set_render_state(d3d::RS_RANGEFOGENABLE, 1);
    device_.set_render_state(d3d::RS_FOGSTART, std::bit_cast<u32>(fog_start));
    device_.set_render_state(d3d::RS_FOGEND, std::bit_cast<u32>(fog_end));
    entity_ = level_.root;
}

void EntityRenderer::level_root() {
    if ((word(level_.root, 0x34) & 1) && (word(view_, 0x1c) & 0x200000)) return;
    entity_ = level_.root; type_ = const_cast<std::byte*>(level_.resource->identity());
    if (!type_ || (word(type_) & 0x30000000)) unported("100472e0", "level root vertex rebuild");
    put(level_.root, 0x34, word(level_.root, 0x34) | 0x20000000u);
    put(level_.root, 0x64, word(level_.root, 0x64) & ~0x10000000u);
    put_half(level_.root, 0x48c, view_ambient_);
    if (word(level_.descriptor, 0x4c)) unported("1005f1f0", "BSP level geometry");
    if (word(level_.descriptor, 0x90)) unported("1005dad0", "WMB mesh records");
    if (word(level_.descriptor, 0x58)) unported("1005e600", "WMB meshless records");
    stage_args(2, 2); stage_ops(0, 4, 2); stage_ops(1, 1, 1); texcoord_index(0, 0); texcoord_index(1, 1);
    stage_disable(2); sampler_address(0, 1); sampler_address(1, 1); fog(-1); blend_z(0, 1);
    mip_state(engine.d3d_mipmapping, engine.mip_flat); multisample(1); color_vertex(0); cull(0); alpha_test(0); fvf(0);
}

void EntityRenderer::draw_list(i32 mode) {
    if ((word(view_, 0x1c) & 0x10000) || !engine.draw_entities) return;
    pass_mode_ = mode;
    auto& list = mode == 4 ? transparent : solid;
    bool cast = false;
    if (mode == 3 && !cast) return;
    for (auto* entity : list) {
        entity_ = entity; type_ = pointer(word(entity, 0x260));
        const u32 flags = word(entity, 0x34), eflags = word(entity, 0x64);
        if (mode == 1 && (flags & 0x800000)) { cast = true; continue; }
        if (mode == 2 && !(eflags & 0x40)) continue;
        if (mode == 3 && !(flags & 0x800000)) continue;
        if (!type_) continue;
        const u32 kind = word(type_);
        if (kind & 0x40) draw_sprite();
        else if (kind & 8) unported("1005dad0", "baked model node chain");
        else if (kind & 0x2a0) {
            if (mode == 4) {
                if ((flags & 0x100) || (eflags & 0x100000)) continue;
                draw_model(type_, 0);
            } else if (mode == 2) {
                if (eflags & 0x100000) continue;
                draw_model(type_, shadow_mode_);
            } else if (!(flags & 0x100) && !(eflags & 0x100000)) draw_model(type_, 0);
        } else if (kind & 0x10) unported("10062b00", "WMB map entity rendering");
    }
}

void EntityRenderer::draw_sprite() {
    i32 lod = byte(entity_, 0x66) & 3;
    if (mode_33c_ == 2 && !word(entity_, 0x264)) lod += engine.shadow_lod >> 10;
    if (lod > 0 && !word(entity_, 0x554)) type_ = lod < 4 ? pointer(word(type_, 0x2c + 4 * lod)) : nullptr;
    if (!type_) return;
    auto* bmap = reinterpret_cast<u32*>(word(type_, 0x78));
    render_map_[0] = bmap;
    if (!bmap) return;
    const u32 key = (word(entity_, 0x64) & 0x30000) + word(entity_, 0x228) + word(entity_, 0x4c) + word(entity_, 0x34) + word(bmap);
    const bool hit = state_key_ && key == state_key_ && (engine.g101e130c & 0x200);
    state_key_ = key;
    if (!hit) select_material(0);
    entity_light();
    const u32 flags = word(entity_, 0x34);
    const bool oriented = (flags & 0x400000) || sint(entity_, 0x1c) || sint(entity_, 0x20) || (word(entity_, 0x238) & 0x100000);
    const bool roll_only = sint(entity_, 0x24) && !sint(entity_, 0x1c) && !sint(entity_, 0x20);
    if (!oriented || roll_only) {
        if ((flags & 0x8000000) && !(word(entity_, 0x238) & 0x20000)) put_real(entity_, 0x3e8, real(entity_, 0x3e8) + 180.f);
        else {
            put_real(entity_, 0x3e8, screen.view.angles[0] + 180.f);
            if (roll_only) {
                const i32 truncated = static_cast<i32>(screen.view.angles[1] * 182.04444444444445);
                const float wrapped = static_cast<std::int16_t>(truncated) * 0.0054931640625f;
                put_real(entity_, 0x3ec, -wrapped);
            } else put_real(entity_, 0x3ec, 0.f);
        }
    }
    auto scale = fixed3(entity_ + 0x28);
    const i32 frames = sint(type_, 0x4c);
    const i32 frame_width = sint(bmap, 0xc) / frames;
    scale[0] = static_cast<float>(frame_width) * scale[0]; scale[2] = static_cast<float>(sint(bmap, 0x10)) * scale[1]; scale[1] = scale[0];
    world = entity_matrix(reinterpret_cast<const float*>(entity_ + 0x3dc), reinterpret_cast<const float*>(entity_ + 0x3e8), scale.data());
    device_.set_transform(d3d::TS_WORLD, world.data());
    put(entity_, 0x64, word(entity_, 0x64) & ~0x200000u);
    dynamic_lights(word(entity_, 0x540), entity_ + 0x544);
    entity_ambient(flags);
    if (!hit) {
        model_stage_defaults(true); cull((flags & 0x400000) != 0); sampler_address(0, 0);
        if (word(entity_, 0x238) & 0x20000) { entity_state(flags); blend_z(c_blend_, 2); }
        else entity_state((bmap[8] & 0x100) ? flags : flags | 0x1000);
        sprite_kind_ = 1;
        if (word(type_) & 0x2000) sprite_kind_ = 2; else if (word(type_) & 0x4000) sprite_kind_ = 3;
    }
    const auto decl = declaration(); device_.set_vertex_declaration(decl);
    device_.set_indices(quad_indices_.get(), false); device_.set_stream_source(0, quad_vertices_.get(), 0, 0x40);
    if (frames > 1) {
        const i32 total = static_cast<i32>(static_cast<u32>(bmap[0x44 / 4]) * static_cast<u32>(frames));
        texture_matrix[0] = static_cast<float>(sint(bmap, 0xc)) / static_cast<float>(total);
        texture_matrix[5] = static_cast<float>(sint(bmap, 0x10)) / static_cast<float>(sint(bmap, 0x48));
        i32 index = (sint(entity_, 0x38) >> 10) - 1;
        index = index < 0 ? 0 : std::min(index, frames - 1);
        texture_transform(bmap, static_cast<float>(index * sint(bmap, 0xc) / frames), 0.f);
    } else if (bmap[8] & 0x800000) {
        texture_matrix[0] = static_cast<float>(sint(bmap, 0xc)) / static_cast<float>(sint(bmap, 0x44));
        texture_matrix[5] = static_cast<float>(sint(bmap, 0x10)) / static_cast<float>(sint(bmap, 0x48));
        texture_transform(bmap, 0, 0);
    } else texture_transform(nullptr, 0, 0);
    if (effect_) unported("10054f00", "sprite effect binding");
    auto issue = [&](u32 first, u32 count) {
        device_.draw_indexed_primitive(d3d::PT_TRIANGLELIST, 0, 0, 20, first, count);
        draws.push_back({entity_, reinterpret_cast<const std::byte*>(bmap), -1});
    };
    if (sprite_kind_ == 2) issue(6, 4);
    if (sprite_kind_ == 2 || sprite_kind_ == 3) issue(18, 6);
    else if (sprite_kind_ == 1) issue(0, 2);
    if (!hit) restore_state();
}

EntityRenderer::ModelSkins& EntityRenderer::skins_of(std::byte* type) {
    auto* g = pointer(word(type, 0x78));
    if (auto found = skins_.find(g); found != skins_.end()) return *found->second;
    auto* model = resources_.find_model(reinterpret_cast<const char*>(type + 0x10));
    if (!model) unported("1006f850", "model skin owner lookup");
    if (model->source().bytes.empty()) unported("1006f850", "released MDL source before skin realization");
    Model parsed;
    try { parsed = load_model(model->source().bytes, nullptr, false, true); }
    catch (const std::exception&) { unported("1006f850", "MDL skin source decode"); }
    const u32 count = static_cast<u32>(parsed.source_skins.size());
    auto* skin_table = static_cast<u32*>(memory_.allocate(count * 4u, 0));
    auto* material_table = static_cast<u32*>(memory_.allocate(count * 4u, 0));
    if (count && (!skin_table || !material_table)) throw std::bad_alloc();
    put(g, 0x14, static_cast<u32>(reinterpret_cast<std::uintptr_t>(skin_table)));
    put(g, 0x18, static_cast<u32>(reinterpret_cast<std::uintptr_t>(material_table)));
    for (u32 i = 0; i < count; ++i) {
        const auto& skin = parsed.source_skins[i];
        if (skin.material_record || !skin.effect.empty()) unported("1006f850", "embedded material/effect records");
        const u32 kind = skin.type & 7u;
        if (kind == 1) continue;
        if (kind == 7) {
            const std::string name(reinterpret_cast<const char*>(skin.payload.data()), skin.payload.size());
            const std::string terminated = name.substr(0, name.find('\0'));
            auto& resource = resources_.import_sprite(terminated, level_.input.sprite);
            skin_table[i] = static_cast<u32>(reinterpret_cast<std::uintptr_t>(resource.descriptor()->words));
            continue;
        }
        auto source = std::make_unique<BmapSource>(memory_);
        source->words[3] = skin.width; source->words[4] = skin.height;
        source->words[8] = kind == 3 || kind == 5 ? 0x100u : 0;
        auto* bmap = source->words;
        if (kind == 6) {
            source->encoded = skin.payload;
            source->words[5] = static_cast<u32>(source->encoded.size());
            source->words[7] = static_cast<u32>(reinterpret_cast<std::uintptr_t>(source->encoded.data()));
            source->words[8] |= 0x80000000u;
            const auto metadata = resources_.dds_metadata(source->encoded);
            source->words[3] = metadata.width; source->words[4] = metadata.height;
            if (metadata.format == 0x31545844u || metadata.format == 0x32545844u || metadata.format == 0x33545844u ||
                metadata.format == 0x34545844u || metadata.format == 0x35545844u || metadata.format == 21 || metadata.format == 26 || metadata.format == 113)
                source->words[8] |= 0x100u;
            source->levels = dds_levels(source->encoded);
        } else {
            const u32 bpp = kind == 0 ? 1u : kind == 2 ? 2u : kind == 4 ? 3u : 4u;
            source->words[5] = bpp; source->words[7] = static_cast<u32>(reinterpret_cast<std::uintptr_t>(skin.payload.data()));
            const std::size_t levels = (skin.type & 8) ? 4 : 1;
            std::size_t offset = 0;
            for (std::size_t level = 0; level < levels; ++level) {
                const u32 w = skin.width >> level, h = skin.height >> level;
                if (!w || !h) unported("1006f850", "invalid embedded mip extent");
                source->levels.push_back(raw_skin_level(skin.payload.data() + offset, w, h, skin.type));
                offset += std::size_t(w) * h * bpp;
            }
        }
        skin_table[i] = static_cast<u32>(reinterpret_cast<std::uintptr_t>(bmap));
        bmap_sources_.emplace(bmap, std::move(source));
    }
    i32 maximum = -1, second = 0;
    const u32 triangles = word(g, 0x64);
    for (u32 i = 0; i < triangles; ++i) maximum = std::max(maximum, sint(pointer(word(g, 0x74)), i * 4));
    for (const auto& group : parsed.source_groups) for (const auto& triangle : group.triangles)
        if (triangle.skinsets[1].material > 0) second = triangle.skinsets[1].material;
    put_half(g, 0x7c, std::max(0, maximum)); put_half(g, 0x7e, second);
    for (const auto& group : parsed.source_groups) for (const auto& triangle : group.triangles) {
        for (int set = 0; set < 2; ++set) {
            const i32 material = triangle.skinsets[set].material;
            if (material >= 0 && static_cast<u32>(material) < count && skin_table[material]) {
                auto* bmap = reinterpret_cast<u32*>(skin_table[material]); bmap[8] |= 0x2000000u;
            }
        }
    }
    u8 additional = 0;
    if (count && skin_table[0] && (reinterpret_cast<u32*>(skin_table[0])[8] & 0x2000000)) {
        const auto unused = [&](u32 i) { return i < count && skin_table[i] && !(reinterpret_cast<u32*>(skin_table[i])[8] & 0x2000000); };
        if (maximum > 1 && unused(1) && count > 2 && skin_table[2] && (reinterpret_cast<u32*>(skin_table[2])[8] & 0x2000000)) additional = 2;
        else if (maximum > 2 && unused(1) && unused(2) && count > 3 && skin_table[3] && (reinterpret_cast<u32*>(skin_table[3])[8] & 0x2000000)) additional = 3;
        else if (maximum > 3 && unused(1) && unused(2) && unused(3) && count > 4 && skin_table[4] && (reinterpret_cast<u32*>(skin_table[4])[8] & 0x2000000)) additional = 4;
    }
    g[0x80] = std::byte{additional};
    auto [it, inserted] = skins_.emplace(g, std::make_unique<ModelSkins>());
    static_cast<void>(inserted);
    return *it->second;
}

i32 EntityRenderer::select_subset(i32 subset) {
    skins_of(type_);
    i32 selected = subset;
    if (!selected) selected = (sint(entity_, 0x40) >> 10) - 1;
    selected = std::min(selected, static_cast<i32>(half(geometry_, 0xa)) - 1);
    u32* bmap = nullptr;
    if (selected >= 0) {
        if (!subset && word(entity_, 0x3d8) && (byte(pointer(word(entity_, 0x3d8))) & 0x40)) bmap = reinterpret_cast<u32*>(word(pointer(word(entity_, 0x3d8)), 0x78));
        else {
            bmap = reinterpret_cast<u32*>(word(pointer(word(geometry_, 0x14)), selected * 4));
            if (subset > 0 && (!bmap || !(bmap[8] & 0x2000000))) return 0;
        }
    }
    select_material(selected < 0 ? 0 : word(pointer(word(geometry_, 0x18)), selected * 4));
    render_map_[1] = render_map_[2] = render_map_[3] = nullptr;
    render_map_extra_ = word(entity_, 0x26c) ? reinterpret_cast<u32*>(word(entity_, 0x26c)) :
        half(geometry_, 0x7e) ? reinterpret_cast<u32*>(word(pointer(word(geometry_, 0x14)), half(geometry_, 0x7e) * 4)) : nullptr;
    u32 slot = 1;
    if (half(geometry_, 0x7e) && engine.screen.video_threshold > 0x2fff) { slot = 2; render_map_[1] = render_map_extra_; }
    render_map_[0] = bmap;
    const i32 last = half(geometry_, 0x7c), skins = half(geometry_, 0xa);
    if (last + 1 < skins) {
        for (; slot < 4 && last + static_cast<i32>(slot) < skins; ++slot) {
            const i32 index = slot < byte(geometry_, 0x80) ? slot + subset : last + static_cast<i32>(slot);
            render_map_[slot] = reinterpret_cast<u32*>(word(pointer(word(geometry_, 0x14)), index * 4));
        }
    } else if (skins > 2) {
        for (i32 i = 0; i < skins && slot < 4; ++i) {
            auto* extra = reinterpret_cast<u32*>(word(pointer(word(geometry_, 0x14)), i * 4));
            if (extra && !(extra[8] & 0x2000000)) render_map_[slot++] = extra;
        }
    }
    return 1;
}

void EntityRenderer::upload_model(i32 mode) {
    if (mode != 0) unported("1005d340", "LOD vertex receiver");
    auto* g = geometry_;
    Mesh* mesh = nullptr;
    if (auto found = meshes_.find(g); found != meshes_.end()) mesh = found->second.get();
    if (!mesh) {
        auto created = std::make_unique<Mesh>(memory_, static_cast<std::size_t>(word(g, 0x44)) * 64u);
        created->vertices = std::make_unique<D3dBuffer>(GL_ARRAY_BUFFER, created->vertex_bytes);
        const auto* ids = pointer(word(g, 0x5c));
        const auto* materials = pointer(word(g, 0x74));
        for (u32 subset = 0; subset < 4; ++subset) {
            std::vector<u16> indices;
            for (u32 t = 0; t < word(g, 0x64); ++t) if (sint(materials, t * 4) == static_cast<i32>(subset)) {
                for (u32 k = 0; k < 3; ++k) { u16 id; std::memcpy(&id, ids + (t * 3 + k) * 2, 2); indices.push_back(id); }
            }
            created->triangles[subset] = static_cast<u32>(indices.size() / 3);
            created->indices[subset] = std::make_unique<D3dBuffer>(GL_ELEMENT_ARRAY_BUFFER,
                std::span<const std::byte>(reinterpret_cast<const std::byte*>(indices.data()), indices.size() * 2));
        }
        mesh = created.get();
        meshes_.emplace(g, std::move(created));
        put(g, 0x30, 0xffffffffu);
        put(type_, 0, word(type_) | 0xf0000u);
    }
    mesh_ = mesh;
    const u32 key = word(entity_, 0x4bc) + word(entity_, 0x3c) + word(entity_, 0x38);
    if (!(word(type_) & 0x4000) && !(word(entity_, 0x64) & 0x20004000) && word(g, 0x30) == key) return;
    void* result = write_actor_canonical_vertices(memory_, type_, entity_, false, [&]() -> void* { return mesh->vertex_bytes.data(); });
    if (!result && word(g, 0x40)) unported("1005d340", "vertex receiver publication");
    mesh->vertices->update(mesh->vertex_bytes);
}

void EntityRenderer::draw_model(std::byte* type, i32 mode) {
    mode_33c_ = mode;
    type_ = type;
    if (word(type_) & 0x200) unported("1005dad0", "WMB/baked mesh chain");
    i32 lod = byte(entity_, 0x66) & 3;
    if (mode == 2 && !word(entity_, 0x264)) lod += engine.shadow_lod >> 10;
    if (lod > 0 && !word(entity_, 0x554)) type_ = lod < 4 ? pointer(word(type_, 0x2c + 4 * lod)) : nullptr;
    if (!type_) { mode_33c_ = 0; return; }
    geometry_ = pointer(word(type_, 0x78));
    if (!word(geometry_, 0x64) || !word(geometry_, 0x44)) { mode_33c_ = 0; return; }
    select_subset(0);
    upload_model(mode);
    const auto scale = fixed3(entity_ + 0x28);
    const float* angles = (word(pointer(word(entity_, 0x260))) & 0x80) ? nullptr : reinterpret_cast<const float*>(entity_ + 0x3e8);
    world = entity_matrix(reinterpret_cast<const float*>(entity_ + 0x3dc), angles, scale.data());
    device_.set_transform(d3d::TS_WORLD, world.data());
    if (mode == 2) unported("10053cf0", "stencil shadow mesh");
    entity_light();
    for (i32 subset = 0; subset <= half(geometry_, 0x7c); ++subset) {
        if (subset && !select_subset(subset)) continue;
        if (word(entity_, 0x24c) & (1u << subset)) continue;
        if (word(entity_, 0x64) & 0x100) {
            const u32 material = word(entity_, 0x228);
            if (!material || !(word(material, 0xf0) & 0x400) || (word(material, 0xf0) & 0x800)) continue;
        }
        if (effect_) unported("10054f00", "model effect binding");
        draw_subset(subset, 0);
    }
    if (!mode && word(entity_, 0x554)) unported("1004cbe0", "attached entity meshes");
    mode_33c_ = 0;
}

void EntityRenderer::draw_subset(i32 subset, i32 first) {
    put(entity_, 0x64, word(entity_, 0x64) & ~0x200000u);
    state_key_ = 0;
    if (subset == first) {
        dynamic_lights((word(type_) & 0x800) ? word(geometry_, 0x84) : word(entity_, 0x540),
                       (word(type_) & 0x800) ? geometry_ + 0x88 : entity_ + 0x544);
        entity_ambient(word(entity_, 0x34));
        if (pick_) unported("1004bd40", "mesh mouse picking");
    }
    if (subset == -1) { sampler_address(0, 0); entity_state(word(entity_, 0x34)); depth_range(0.9995f); }
    else if (subset == -2) return;
    else { model_stage_defaults(false); entity_state(word(entity_, 0x34)); }
    cull(1);
    if (word(entity_, 0x238) & 0x80000) blend_z(c_blend_, 2);
    if (!render_map_[0]) { stages_default(); stage_ops(0, 3, 0x7fffffff); }
    else if ((render_map_[1] || word(entity_, 0x26c)) && subset != -1) {
        if (word(type_) & 0x80) {
            if (word(entity_, 0x26c)) {
                set_texture(0, realize(reinterpret_cast<u32*>(word(entity_, 0x26c)), 0)); texcoord_index(0, 0); stage_ops(0, 8, 0x7fffffff);
                if (engine.debug_mode & 0x800) stage_disable(1);
                else { set_texture(1, realize(render_map_[0], 0)); texcoord_index(1, 0); stage_ops(1, 5, 1); }
                if (render_map_[1] && engine.detail_size) {
                    set_texture(2, realize(render_map_[1], 0)); texcoord_index(2, 1); stage_ops(2, 8, 1);
                }
            } else if (render_map_[1] && engine.detail_size) {
                texcoord_index(0, 0); set_texture(1, realize(render_map_[1], 0)); texcoord_index(1, 1); stage_ops(1, 8, 1);
            } else stages_default();
        } else if (word(type_) & 0x1000) {
            auto* lightmap = word(entity_, 0x26c) ? reinterpret_cast<u32*>(word(entity_, 0x26c)) : render_map_[1];
            set_texture(0, realize(lightmap, 0)); texcoord_index(0, 1); stage_ops(0, 8, 0x7fffffff);
            if (engine.debug_mode & 0x800) stage_disable(1);
            else { set_texture(1, realize(render_map_[0], 0)); texcoord_index(1, 0); stage_ops(1, 5, 1); }
        } else stages_default();
    } else stages_default();
    if (effect_) unported("10054f00", "subset effect binding");
    if (!mesh_ || subset < 0 || subset >= 4) unported("10057590", "mesh subset selection");
    const auto decl = declaration(); device_.set_vertex_declaration(decl);
    device_.set_stream_source(0, mesh_->vertices.get(), 0, 0x40);
    device_.set_indices(mesh_->indices[subset].get(), false);
    device_.draw_indexed_primitive(d3d::PT_TRIANGLELIST, 0, 0, word(geometry_, 0x44), 0, mesh_->triangles[subset]);
    draws.push_back({entity_, reinterpret_cast<const std::byte*>(render_map_[0]), subset});
    if (engine.debug_mode & 0x400) unported("10057360", "debug mesh overlay");
    restore_state();
}

void EntityRenderer::particles() {
    if (!engine.g1022afb8) return;
    stage_args(2, 2); stage_ops(0, 4, 2); stage_ops(1, 1, 1); filter(1); texcoord_index(0, 0);
    sampler_address(0, 0); alpha_test(0); blend_z(0, 1); fog(-1); multisample(1); cull(0); fvf(0);
    world = entity_matrix(nullptr, nullptr, nullptr); device_.set_transform(d3d::TS_WORLD, world.data());
    light_zero(0, 0);
    std::memset(scratch_entity_.data(), 0, scratch_entity_.size());
    entity_ = scratch_entity_.data(); entity_state(0x8000400);
    const bool ortho = (word(view_, 0x1c) & 0x80) && engine.screen.ortho_bypass != 1 && (engine.g101e130c & 4);
    const bool simple = (engine.particle_mode & 0x400) && !ortho;
    if (!simple) {
        select_material(0);
        device_.set_render_state(156, 1); device_.set_render_state(155, std::bit_cast<u32>(0.1f));
        device_.set_render_state(166, std::bit_cast<u32>(8000.f));
        device_.set_render_state(157, ortho ? 0 : 1);
        device_.set_render_state(158, 0); device_.set_render_state(159, 0); device_.set_render_state(160, 0x3f800000u);
    }
    if (engine.g1022e0d4) unported("10058250", "particle drawing");
    color_vertex(0); fvf(0);
    if (!simple) { device_.set_render_state(156, 0); device_.set_render_state(157, 0); }
}

std::int32_t EntityRenderer::trace_floor(const i32* start, const i32* end, u32 mode) {
    if (engine.physics <= 0) unported("1000d520", "compiled overlay trace");
    light_hit_ = nullptr;
    FloatVector from{fixed(start[0]), fixed(start[1]), fixed(start[2])};
    FloatVector delta{fixed(end[0] - start[0]), fixed(end[1] - start[1]), fixed(end[2] - start[2])};
    const float length = static_cast<float>(actor_producer_sqrt(
        static_cast<long double>(delta[0]) * delta[0] + static_cast<long double>(delta[1]) * delta[1] +
        static_cast<long double>(delta[2]) * delta[2], resources_.math_runtime_mode()));
    if (length == 0) return 0;
    std::array<float, 64> transform{};
    ActorBody ray;
    ray.runtime = &level_.collection.runtime;
    ray.transform = transform.data();
    ray.collision.type = 5;
    ray.collision.flags = mode;
    ray.collision.owner = entity_;
    ray.collision.parameters[0] = length;
    ray.translate(from[0], from[1], from[2]);
    const std::array<float, 12> rotation{1,0,delta[0] / length,0, 0,1,delta[1] / length,0, 0,0,delta[2] / length,0};
    ray.rotate(rotation.data());
    std::array<CollisionContact, 4> contacts{};
    float nearest = length;
    ActorBody* hit = nullptr;
    auto test = [&](ActorBody* body, std::byte* owner) {
        if (!body || owner == entity_) return;
        ray.publish_collision_transform();
        int count = 0;
        if (body->collision.type == 7) {
            body->publish_collision_transform();
            count = collision_mesh_detail::kernel_100c8100(body->collision, ray.collision, 4, contacts.data());
        } else count = level_.collection.runtime.collide(ray, *body, 4, contacts);
        for (int i = 0; i < count; ++i) if (contacts[i].depth >= 0 && contacts[i].depth <= nearest) {
            nearest = contacts[i].depth;
            hit = body;
            light_hit_ = owner;
        }
    };
    for (const auto& item : level_.entities) if (item.container)
        test(item.container->selected().body, static_cast<std::byte*>(item.container->source_slot));
    test(level_.collection.primary_target, nullptr);
    test(level_.collection.secondary_target, nullptr);
    if (!hit) return 0;
    return static_cast<i32>(nearest * 1024.f);
}

void EntityRenderer::entity_light() {
    if ((word(entity_, 0x64) & 0x10000000) && !(word(entity_, 0x34) & 0x8000000) &&
        (word(entity_, 0x34) & 0x60000) != 0x20000) {
        i32 start[3]{sint(entity_, 0x10), sint(entity_, 0x14), sint(entity_, 0x18) - engine.floor_offset};
        i32 end[3]{start[0], start[1], start[2]};
        end[2] += static_cast<i32>(real(entity_, 0x4a4) * 1024.0);
        // 100666c0 publishes the previous lighting before the ray, even on a miss.
        engine.tex_light = half(entity_, 0x484) << 10;
        engine.tex_fog = static_cast<i32>(byte(entity_, 0x480)) << 10;
        for (int k = 0; k < 3; ++k) engine.tex_color[k] = half(entity_, 0x486 + 2 * k) << 10;
        u32 mode = engine.trace_mode | 0x44010400u;
        i32 result = trace_floor(start, end, mode);
        const u32 flags = word(entity_, 0x34);
        const bool decal = (flags & 0x40000) &&
            (shadow_mode_ == 3 || (word(entity_, 0x264) && word(pointer(word(entity_, 0x264)), 0x260) &&
             (word(pointer(word(pointer(word(entity_, 0x264)), 0x260)), 0) & 0x40)));
        if (decal) {
            if (result > 0) {
                put(entity_, 0x88, sint(entity_, 0x18) - engine.trace_camera[2]);
                unported("10047b10", "shadow decal creation");
            } else put(entity_, 0x88, 0xfffffc00u);
            if (light_hit_ && word(light_hit_, 0x260) && level_.world.g1022be1c &&
                !(word(pointer(word(light_hit_, 0x260))) & 0x1080) && !word(light_hit_, 0x26c))
                result = trace_floor(start, end, mode | 0x24000);
        } else if (level_.world.g1022be1c) {
            result = trace_floor(start, end, mode | 0x24000);
            put(entity_, 0x88, result > 0 ? static_cast<u32>(sint(entity_, 0x18) - engine.trace_camera[2]) : 0xfffffc00u);
        }
        if (result > 0) {
            const u32 hit_type = light_hit_ ? word(light_hit_, 0x260) : 0;
            if (light_hit_ && hit_type && !(word(pointer(hit_type)) & 0x1000)) {
                put_half(entity_, 0x484, half(light_hit_, 0x484));
                entity_[0x480] = light_hit_[0x480];
                for (u32 offset : {0x486u, 0x488u, 0x48au}) put_half(entity_, offset, half(light_hit_, offset));
            } else {
                put_half(entity_, 0x484, engine.tex_light >> 10);
                entity_[0x480] = static_cast<std::byte>(engine.tex_fog >> 10);
                const i32 average = static_cast<i32>((static_cast<std::int64_t>(engine.tex_color[0]) + engine.tex_color[1] + engine.tex_color[2]) / 3);
                for (int k = 0; k < 3; ++k) put_half(entity_, 0x486 + 2 * k, (engine.tex_color[k] - average) >> 10);
            }
        }
    }
    put_half(entity_, 0x48c, std::clamp((sint(entity_, 0x44) >> 10) + view_ambient_, -127, 127));

    if ((word(entity_, 0x34) & 0x40000) && half(entity_, 0x484) > (engine.shadow_threshold >> 10) &&
        real(entity_, 0x418) > shadow_distance2_ && (shadow_mode_ == 2 || sint(entity_, 0x88) != -1024)) {
        put(entity_, 0x64, word(entity_, 0x64) | 0x40u);
        unported("10047c60", "shadow decal attachment");
    } else put(entity_, 0x64, word(entity_, 0x64) & ~0x40u);
    if (word(entity_, 0x558)) {
        auto* attached = pointer(word(entity_, 0x558));
        if (word(entity_, 0x34) & 0x40000) put(attached, 0x34, word(attached, 0x34) | 0x800000u);
        else { put(attached, 0xc, 0); put(entity_, 0x558, 0); }
    }
    put(entity_, 0x64, word(entity_, 0x64) & ~0x10000000u);
}

void EntityRenderer::entity_state(u32 flags) {
    i32 fog_color = -1;
    if (!(flags & 0x8100000) && !(word(view_, 0x1c) & 0x100000)) {
        const i32 index = byte(entity_, 0x480), selected = fog_index_;
        fog_color = index >= 1 && index <= 5 ? engine.g105bca68[selected ? selected : index] : engine.g105bca68[selected ? selected : 0];
        if (!selected && (index < 1 || index > 5)) fog_color = -1;
    }
    fog(fog_color);
    texture_bound_ = render_map_[0] ? realize(render_map_[0], (flags & 0x1000) != 0) : 0;
    float alpha = view_alpha_;
    if (flags & 0x400) {
        stage_ops(0, 5, 4); blend_z((flags & 0x200000) && view_alpha_byte_ == 0xff ? 3 : 2, (flags & 0x20001000) ? 1 : 2);
        alpha = std::min(static_cast<float>(sint(entity_, 0x4c) * 9.765624781721272e-06), view_alpha_);
    } else if (render_map_[0] && ((render_map_[0][8] & 0x100) || (d3dmaterial_ && real(pointer(d3dmaterial_), 0x1c) < 0.999))) {
        stage_ops(0, 5, 4); blend_z((flags & 0x200000) && view_alpha_byte_ == 0xff ? 3 : 2, (flags & 0x20001000) ? 1 : 2);
    } else if (view_alpha_ < 0.999) { stage_ops(0, 5, 4); blend_z(2, 1); }
    else { stage_ops(0, 5, 2); blend_z(0, 1); alpha = 1.f; }
    u32 material = word(entity_, 0x228);
    mtl_ = material;
    if (!material) material = engine.g1020c53c;
    mtl_ = material;
    if (!material) unported("10056610", "missing mtl_unlit MATERIAL");
    if (!render_material_) render_material_ = material;
    if (!effect_) effect_ = word(material, 0x110);
    if (!d3dmaterial_) d3dmaterial_ = material + 0x130;
    if (d3dmaterial_ == material + 0x130) put_real(pointer(material), 0x13c, alpha);
    else put_real(pointer(d3dmaterial_), 0xc, std::min(real(pointer(d3dmaterial_), 0x1c), alpha));
    prepare_material(pointer(render_material_));
    set_material(pointer(d3dmaterial_));
    if (render_map_[1] && !(render_map_[1][8] & 0x401000) && (word(mtl_, 0xf0) & 0xc000))
        unported("10036750", "normal-map generation");
    if (!(flags & 0x8000000) && !(word(entity_, 0x238) & 0x20000)) light_zero(sint(pointer(mtl_), 0x50), half(entity_, 0x484));
    else light_zero(0, 0);
    filter((~(flags >> 16)) & 1); alpha_test(flags & 0x1000);
    if (flags & 0x4000) {
        if (word(type_) & 0x40) depth_range(fixed(engine.d3d_near_sprites));
        else if (word(type_) & 0x20) depth_range(fixed(engine.d3d_near_models));
    }
    if ((word(entity_, 0x22c) || word(entity_, 0x230)) && render_map_[0] && !effect_)
        texture_transform(render_map_[0], fixed(sint(entity_, 0x22c)), fixed(sint(entity_, 0x230)));
    else texture_transform(nullptr, 0, 0);
    set_texture(0, texture_bound_);
}

void EntityRenderer::restore_state() { if (viewport_max_z_ < 1.f) depth_range(1.f); }
void EntityRenderer::stage_ops(u32 stage, u32 colorop, u32 alphaop) {
    if (colorop != 0x7fffffff && static_cast<i32>(colorop) != c_colorop_[stage]) {
        c_colorop_[stage] = static_cast<i32>(colorop);
        device_.set_texture_stage_state(stage, d3d::TSS_COLOROP, !(engine.g105bc958 & 0x20) && colorop == 5 ? 4 : colorop);
    }
    if (alphaop != 0x7fffffff && static_cast<i32>(alphaop) != c_alphaop_[stage]) {
        c_alphaop_[stage] = static_cast<i32>(alphaop); device_.set_texture_stage_state(stage, d3d::TSS_ALPHAOP, alphaop);
    }
}
void EntityRenderer::stage_args(u32 color, u32 alpha) {
    if (static_cast<i32>(color) != c_carg_) { c_carg_ = color; device_.set_texture_stage_state(0, d3d::TSS_COLORARG1, color); }
    if (static_cast<i32>(alpha) != c_aarg_) { c_aarg_ = alpha; device_.set_texture_stage_state(0, d3d::TSS_ALPHAARG1, alpha); }
}
void EntityRenderer::texcoord_index(u32 stage, u32 index) {
    if (static_cast<i32>(index) != c_tci_[stage]) { c_tci_[stage] = index; device_.set_texture_stage_state(stage, d3d::TSS_TEXCOORDINDEX, index); }
}
void EntityRenderer::stage_disable(u32 stage) { stage_ops(stage, 1, 1); texcoord_index(stage, stage); set_texture(stage, 0); }
void EntityRenderer::stages_default() { texcoord_index(0, 0); stage_disable(1); stage_disable(2); }
void EntityRenderer::sampler_address(u32 sampler, u32 mode) {
    if (static_cast<i32>(mode) == c_address_[sampler]) return;
    c_address_[sampler] = mode; const u32 value = mode == 1 ? 1 : mode == 2 ? 4 : 3;
    device_.set_sampler_state(sampler, d3d::SAMP_ADDRESSU, value); device_.set_sampler_state(sampler, d3d::SAMP_ADDRESSV, value);
}
void EntityRenderer::mip_state(i32 mip, i32 bias) {
    if (mip != c_mip_) {
        c_mip_ = mip;
        u32 filter = mip >= 0x1000 && (engine.g105bc958 & 0x200) && engine.d3d_anisotropy ? 3 :
                     mip >= 0xc00 && (engine.g105bc958 & 0x100) ? 2 : mip >= 0x400 ? 1 : 0;
        for (u32 s = 0; s < 4; ++s) device_.set_sampler_state(s, d3d::SAMP_MIPFILTER, filter);
    }
    if (bias != c_bias_) {
        c_bias_ = bias; float x = fixed(bias), value;
        if (x >= 1) value = 1 - x;
        else { if (x > 0.1) x = 0.1f; value = 1 / x; }
        for (u32 s = 0; s < 4; ++s) device_.set_sampler_state(s, d3d::SAMP_MIPMAPLODBIAS, std::bit_cast<u32>(value));
    }
}
void EntityRenderer::blend_z(i32 blend, i32 z) {
    if (blend != c_blend_) {
        c_blend_ = blend;
        switch (blend) {
        case 0: device_.set_render_state(d3d::RS_ALPHABLENDENABLE, 0); break;
        case 2: device_.set_render_state(d3d::RS_ALPHABLENDENABLE, 1); device_.set_render_state(d3d::RS_SRCBLEND, 5); device_.set_render_state(d3d::RS_DESTBLEND, 6); break;
        case 3: device_.set_render_state(d3d::RS_ALPHABLENDENABLE, 1); device_.set_render_state(d3d::RS_SRCBLEND, 5); device_.set_render_state(d3d::RS_DESTBLEND, 2); break;
        case 4: device_.set_render_state(d3d::RS_ALPHABLENDENABLE, 1); device_.set_render_state(d3d::RS_SRCBLEND, (engine.g105bc958 & 8) ? 9 : 10); device_.set_render_state(d3d::RS_DESTBLEND, 1); break;
        case 9: device_.set_render_state(d3d::RS_ALPHABLENDENABLE, 1); device_.set_render_state(d3d::RS_SRCBLEND, 1); device_.set_render_state(d3d::RS_DESTBLEND, 2); break;
        default: break;
        }
    }
    if (z != c_z_) {
        c_z_ = z;
        if (z == 0) { device_.set_render_state(d3d::RS_ZENABLE, 0); device_.set_render_state(d3d::RS_ZWRITEENABLE, 0); }
        else if (z == 1) { device_.set_render_state(d3d::RS_ZENABLE, 1); device_.set_render_state(d3d::RS_ZWRITEENABLE, 1); }
        else if (z == 2) { device_.set_render_state(d3d::RS_ZENABLE, 1); device_.set_render_state(d3d::RS_ZWRITEENABLE, 0); }
    }
}
void EntityRenderer::cull(i32 value) {
    const i32 mode = value == 0 ? 1 : 2 + (cull_flag_ != 0);
    if (mode != c_cull_) { c_cull_ = mode; device_.set_render_state(d3d::RS_CULLMODE, mode); }
}
void EntityRenderer::alpha_test(u32 value) { if (static_cast<i32>(!!value) != c_alphatest_) { c_alphatest_ = !!value; device_.set_render_state(d3d::RS_ALPHATESTENABLE, !!value); } }
void EntityRenderer::fog(i32 color) {
    if (color == c_fog_) return;
    c_fog_ = color;
    device_.set_render_state(d3d::RS_FOGENABLE, color >= 0);
    if (color >= 0) device_.set_render_state(d3d::RS_FOGCOLOR, static_cast<u32>(color));
}
void EntityRenderer::filter(u32 on) {
    if (static_cast<i32>(on) == c_filter_) return;
    c_filter_ = on;
    if (!on) { device_.set_sampler_state(0, d3d::SAMP_MINFILTER, 1); device_.set_sampler_state(0, d3d::SAMP_MAGFILTER, 1); }
    else if ((engine.g105bc958 & 0x200) && engine.d3d_anisotropy) unported("100518a0", "anisotropic filtering");
    else for (u32 s = 0; s < 4; ++s) { device_.set_sampler_state(s, d3d::SAMP_MINFILTER, 2); device_.set_sampler_state(s, d3d::SAMP_MAGFILTER, 2); }
}
void EntityRenderer::ambient(u32 color) { if (color != c_ambient_) { c_ambient_ = color; device_.set_render_state(d3d::RS_AMBIENT, color); } }
void EntityRenderer::set_texture(u32 stage, u32 texture) {
    if (stage >= c_texture_.size() || c_texture_[stage] == texture) return;
    c_texture_[stage] = texture;
    device_.set_texture(stage, texture ? textures_.at(texture - 1).get() : nullptr);
}
void EntityRenderer::color_vertex(u32 on) {
    if (on == c_color_vertex_) return;
    c_color_vertex_ = on;
    device_.set_render_state(d3d::RS_DIFFUSEMATERIALSOURCE, on ? 1 : 0);
    device_.set_render_state(d3d::RS_EMISSIVEMATERIALSOURCE, on ? 1 : 0);
    device_.set_render_state(d3d::RS_COLORVERTEX, on ? 1 : 0);
}
void EntityRenderer::fvf(u32 value) { c_fvf_ = static_cast<i32>(value); }
void EntityRenderer::multisample(i32 value) { if (value != c_msaa_) { c_msaa_ = value; device_.set_render_state(d3d::RS_MULTISAMPLEANTIALIAS, value > 0); } }
void EntityRenderer::texture_transform(const u32* bmap, float u, float v) {
    if (bmap) {
        put_real(texture_matrix.data(), 8, u / static_cast<float>(sint(bmap, 0x44))); put_real(texture_matrix.data(), 9, v / static_cast<float>(sint(bmap, 0x48)));
        device_.set_transform(d3d::TS_TEXTURE0, texture_matrix.data());
        device_.set_texture_stage_state(0, d3d::TSS_TEXTURETRANSFORMFLAGS, 2); transform_active_ = 1;
    } else if (transform_active_) {
        texture_matrix = identity(); device_.set_texture_stage_state(0, d3d::TSS_TEXTURETRANSFORMFLAGS, 0); transform_active_ = 0;
    }
}
void EntityRenderer::depth_range(float max_z) { viewport_max_z_ = max_z; viewport9_.max_z = max_z; device_.set_viewport(viewport9_); }
void EntityRenderer::set_material(std::byte* d3dmaterial) {
    const float alpha = real(d3dmaterial, 0xc);
    if (d3dmaterial == pointer(c_material_) && alpha == c_material_alpha_) return;
    D3dMaterial m;
    auto color = [&](u32 offset) { return D3dColorValue{real(d3dmaterial, offset), real(d3dmaterial, offset + 4), real(d3dmaterial, offset + 8), real(d3dmaterial, offset + 12)}; };
    m.diffuse = color(0); m.ambient = color(0x10); m.specular = color(0x20); m.emissive = color(0x30); m.power = real(d3dmaterial, 0x40);
    device_.set_material(m); c_material_ = static_cast<u32>(reinterpret_cast<std::uintptr_t>(d3dmaterial)); c_material_alpha_ = alpha;
}
void EntityRenderer::prepare_material(std::byte* material) {
    if (word(material, 0xf0) & 0x40000000) return;
    put(material, 0xf0, word(material, 0xf0) | 0x40000000u);
    auto color = [&](u32 destination, u32 source, bool alpha) {
        for (u32 k = 0; k < 3; ++k) put_real(material, destination + k * 4, fixed(sint(material, source + (2 - k) * 4)) * (1.f / 255.f));
        put_real(material, destination + 12, alpha ? fixed(sint(material, 0x48)) * 0.01f : 1.f);
    };
    color(0x130, 0x18, true); color(0x140, 0xc, false); color(0x150, 0x24, false); color(0x160, 0x30, false);
    put_real(material, 0x170, fixed(sint(material, 0x4c)));
    if (word(material, 0xf4) || word(material, 0x110)) unported("1001e5d0", "material effect creation");
}
void EntityRenderer::light_zero(i32, i32) {
    if (engine.g1022db48 || engine.max_lights <= 0 || !engine.g1022dbb8) return;
    unported("100491e0", "dynamic sun light 0");
}
void EntityRenderer::entity_ambient(u32 flags) {
    i32 base = half(entity_, 0x48c) + half(entity_, 0x484);
    if (word(entity_, 0x34) & 0x20000) base = half(entity_, 0x48c) + ((word(entity_, 0x34) & 0x200000) ? 127 : 0);
    i32 rgb[3]{half(entity_, 0x48a), half(entity_, 0x488), half(entity_, 0x486)};
    if (flags & 0x80000) for (int k = 0; k < 3; ++k) rgb[k] += sint(entity_, 0x5c - 4 * k) >> 10;
    for (int& x : rgb) x = std::max(x + base, 0);
    const i32 peak = std::max({rgb[0], rgb[1], rgb[2]});
    if (peak > 255) for (int& x : rgb) x = static_cast<i32>(static_cast<float>(x) * (255.f / static_cast<float>(peak)));
    u32 color;
    if (!(engine.g105bc958 & 0x20)) color = u32(engine.g105bc968[rgb[0]]) << 16 | u32(engine.g105bc968[rgb[1]]) << 8 | engine.g105bc968[rgb[2]];
    else color = static_cast<u32>(rgb[0]) << 16 | static_cast<u32>(rgb[1]) << 8 | static_cast<u32>(rgb[2]);
    ambient_word_ = color; ambient(color);
}
void EntityRenderer::dynamic_lights(u32, const std::byte*) { if (engine.g1022dba8) unported("10049040", "dynamic light slot assignment"); }
void EntityRenderer::model_stage_defaults(bool sprite) {
    stage_args(2, 2); stage_ops(1, 1, 1); texcoord_index(0, 0); if (!sprite) sampler_address(0, 1);
    mip_state(sprite ? engine.sprite_mipmapping : engine.d3d_mipmapping, sprite ? engine.mip_sprites : engine.mip_flat);
    multisample(1); color_vertex(0); fvf(0);
}
void EntityRenderer::select_material(u32 material) {
    render_material_ = effect_ = d3dmaterial_ = 0;
    if (material) {
        if (word(material, 0xf0) & 0x4000000) d3dmaterial_ = material + 0x130;
        if (word(material, 0x110)) { effect_ = word(material, 0x110); render_material_ = material; }
    }
}

u32 EntityRenderer::realize(u32* bmap, u32 flag) {
    if (!engine.g10228fbc || !engine.g1022afb8 || !bmap || (bmap[8] & 0x4000000)) return 0;
    if (flag == 1 && !(bmap[8] & 0x100)) { bmap[8] |= 0x80000u; flag = 0; }
    if (bmap[8] & 0x100) flag = 0;
    if (!bmap[9]) {
        create_texture(bmap);
        if (bmap[9]) {
            put_real(bmap, 0x28, 0.5f / static_cast<float>(sint(bmap, 0x44))); put_real(bmap, 0x2c, 0.5f / static_cast<float>(sint(bmap, 0x48)));
            put_real(bmap, 0x30, (static_cast<float>(sint(bmap, 0xc)) - 0.5f) / static_cast<float>(sint(bmap, 0x44)));
            put_real(bmap, 0x34, (static_cast<float>(sint(bmap, 0x10)) - 0.5f) / static_cast<float>(sint(bmap, 0x48)));
        }
    }
    if (flag && !(bmap[8] & 0x20000)) unported("100359e0", "alpha conversion after texture realization");
    return bmap[9];
}

bool EntityRenderer::create_texture(u32* bmap) {
    auto found = bmap_sources_.find(bmap);
    if (found == bmap_sources_.end()) {
        auto* sprite = resources_.find_sprite(bmap);
        if (!sprite) unported("10034940", "sprite descriptor owner lookup");
        auto source = std::make_unique<BmapSource>(memory_);
        if (bmap[8] & 0x80000000) {
            // The descriptor's separate pixel pointer owns the encoded copy;
            // its words[7] is not that pointer. words[5] is the encoded extent.
            source->levels = dds_levels({static_cast<const u8*>(sprite->descriptor()->pixels), bmap[5]});
        } else {
            source->levels.push_back(sprite->image());
        }
        found = bmap_sources_.emplace(bmap, std::move(source)).first;
    }
    auto& levels = found->second->levels;
    if (levels.empty()) return false;
    const u32 texture_width = next_pow2(sint(bmap, 0xc)), texture_height = next_pow2(sint(bmap, 0x10));
    if (texture_width != static_cast<u32>(sint(bmap, 0xc)) || texture_height != static_cast<u32>(sint(bmap, 0x10)))
        unported("10034940", "D3DXFilterTexture non-power-of-two resize");
    if (static_cast<i32>(engine.d3d_texlimit >> 10) > 0 && (texture_width > static_cast<u32>(engine.d3d_texlimit >> 10) ||
        texture_height > static_cast<u32>(engine.d3d_texlimit >> 10))) unported("10034940", "D3D_TEXLIMIT resize");
    bmap[0x44 / 4] = texture_width; bmap[0x48 / 4] = texture_height;
    if (texture_width != static_cast<u32>(sint(bmap, 0xc)) || texture_height != static_cast<u32>(sint(bmap, 0x10))) bmap[8] |= 0x800000u;
    std::vector<D3dTexture::Level> upload;
    const u32 available = static_cast<u32>(levels.size());
    u32 count = available;
    if (engine.mip_levels > 0) count = std::min(count, static_cast<u32>(engine.mip_levels >> 10));
    count = std::max(1u, count);
    for (u32 i = 0; i < count; ++i) {
        if (levels[i].width != texture_width >> i || levels[i].height != texture_height >> i) {
            if (i) break;
            unported("10034940", "texture level dimensions");
        }
        upload.push_back({levels[i].width, levels[i].height, levels[i].rgba});
    }
    textures_.push_back(std::make_unique<D3dTexture>(upload));
    bmap[9] = static_cast<u32>(textures_.size());
    bmap[8] |= 0x8000000u;
    return true;
}

} // namespace supercan::render
