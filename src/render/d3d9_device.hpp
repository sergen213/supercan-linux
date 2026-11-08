#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

// OpenGL 3.3 core emulation of the IDirect3DDevice9 subset the original acknex.dll
// render path issues (fixed-function pipeline, render/sampler/texture-stage states,
// transforms, lights, viewport, clear, indexed drawing). State values are the raw
// D3D9 enum words the source passes; initial values are the documented D3D9
// device-creation defaults. A state/value with no implemented GL mapping throws
// std::runtime_error naming the D3D9 enum and value at the draw that would use it.
//
// D3D9 -> GL semantic mapping (all in the generated vertex/fragment programs):
// - Matrices keep D3D row-major memory order and row-vector algebra
//   (v*World*View*Proj); uploaded untransposed, GLSL computes P*V*W*v.
// - Clip z: D3D [0,w] -> GL [-w,w] via z' = 2z - w; viewport MinZ/MaxZ -> glDepthRange.
// - D3D9 pixel centres are at integer window coordinates; geometry is shifted by
//   (+1/W, -1/H) in NDC so GL's half-integer centres sample the same points.
// - D3D window y grows downwards: GL viewport/scissor y = height - (y + h) and the
//   backbuffer is returned top row first. Winding is mirrored: D3DCULL_CW culls GL
//   front (CCW) faces, D3DCULL_CCW culls GL back faces.

namespace supercan::render {

struct D3dColorValue { float r{}, g{}, b{}, a{}; };
struct D3dMaterial { D3dColorValue diffuse, ambient, specular, emissive; float power{}; };
struct D3dLight {
    std::uint32_t type{};  // D3DLIGHT_POINT 1, SPOT 2, DIRECTIONAL 3
    D3dColorValue diffuse, specular, ambient;
    std::array<float, 3> position{}, direction{};
    float range{}, falloff{}, attenuation0{}, attenuation1{}, attenuation2{}, theta{}, phi{};
};
struct D3dViewport { std::uint32_t x{}, y{}, width{}, height{}; float min_z{}, max_z{1.f}; };
struct D3dRect { std::int32_t x1{}, y1{}, x2{}, y2{}; };
// D3DVERTEXELEMENT9 (method must be D3DDECLMETHOD_DEFAULT).
struct D3dVertexElement { std::uint16_t stream{}, offset{}; std::uint8_t type{}, method{}, usage{}, usage_index{}; };

// D3D9 texture (D3DPOOL_MANAGED equivalent): mip level 0 first, each RGBA8 rows top-down.
class D3dTexture {
public:
    struct Level { std::uint32_t width, height; std::span<const std::uint8_t> rgba; };
    explicit D3dTexture(std::span<const Level> levels);
    ~D3dTexture();
    D3dTexture(const D3dTexture&) = delete;
    D3dTexture& operator=(const D3dTexture&) = delete;
    std::uint32_t id() const noexcept { return id_; }
    std::uint32_t levels() const noexcept { return levels_; }
private:
    std::uint32_t id_{}, levels_{};
};

// D3DPOOL vertex/index buffer: raw bytes, interpreted by the bound declaration/format.
class D3dBuffer {
public:
    D3dBuffer(std::uint32_t target, std::span<const std::byte> bytes);
    ~D3dBuffer();
    D3dBuffer(const D3dBuffer&) = delete;
    D3dBuffer& operator=(const D3dBuffer&) = delete;
    void update(std::span<const std::byte> bytes);  // Lock(0,0,...)/Unlock full rewrite
    std::uint32_t id() const noexcept { return id_; }
    std::uint32_t target() const noexcept { return target_; }
    std::size_t size() const noexcept { return size_; }
private:
    std::uint32_t id_{}, target_{};
    std::size_t size_{};
};

class D3d9Device {
public:
    // Requires a current GL >= 3.3 core context. Creates the back buffer (RGBA8) and
    // auto depth-stencil (D24S8) as an FBO of the presentation size.
    D3d9Device(std::uint32_t width, std::uint32_t height);
    ~D3d9Device();
    D3d9Device(const D3d9Device&) = delete;
    D3d9Device& operator=(const D3d9Device&) = delete;

    void set_render_state(std::uint32_t state, std::uint32_t value);              // vtable +0xe4
    std::uint32_t render_state(std::uint32_t state) const;
    void set_texture_stage_state(std::uint32_t stage, std::uint32_t type, std::uint32_t value); // +0x10c
    std::uint32_t texture_stage_state(std::uint32_t stage, std::uint32_t type) const;
    void set_sampler_state(std::uint32_t sampler, std::uint32_t type, std::uint32_t value);     // +0x114
    std::uint32_t sampler_state(std::uint32_t sampler, std::uint32_t type) const;
    void set_transform(std::uint32_t state, const float* matrix);                // +0xb0 (16 floats)
    const std::array<float, 16>& transform(std::uint32_t state) const;
    void set_viewport(const D3dViewport& viewport);                              // +0xbc
    const D3dViewport& viewport() const noexcept { return viewport_; }
    void set_material(const D3dMaterial& material);                              // +0xc4
    void set_light(std::uint32_t index, const D3dLight& light);                  // +0xcc
    void light_enable(std::uint32_t index, bool enable);                         // +0xd4
    void set_texture(std::uint32_t stage, const D3dTexture* texture);            // +0x104
    void set_vertex_declaration(std::span<const D3dVertexElement> elements);     // +0x15c
    void set_stream_source(std::uint32_t stream, const D3dBuffer* buffer, std::uint32_t offset,
                           std::uint32_t stride);                                // +0x190
    void set_indices(const D3dBuffer* buffer, bool index32);                     // +0x1a0
    // +0xac. Rects (count>0) are intersected with the viewport, as D3D9 does.
    void clear(std::span<const D3dRect> rects, std::uint32_t flags, std::uint32_t color, float z,
               std::uint32_t stencil);
    // +0x148 (D3DPT_TRIANGLELIST only; other primitive types throw).
    void draw_indexed_primitive(std::uint32_t type, std::int32_t base_vertex, std::uint32_t min_index,
                                std::uint32_t num_vertices, std::uint32_t start_index,
                                std::uint32_t primitive_count);
    // Back buffer as D3D A8R8G8B8 words, top row first.
    std::vector<std::uint32_t> back_buffer() const;
    std::uint32_t width() const noexcept { return width_; }
    std::uint32_t height() const noexcept { return height_; }
    std::uint32_t draw_calls() const noexcept { return draw_calls_; }

    static constexpr std::uint32_t stages = 8;
private:
    void apply_fixed_state();
    void bind_program();
    std::uint32_t width_, height_;
    std::uint32_t framebuffer_{}, color_{}, depth_{}, vao_{}, program_{};
    std::array<std::uint32_t, 256> render_states_{};
    std::array<std::array<std::uint32_t, 33>, stages> stage_states_{};
    std::array<std::array<std::uint32_t, 14>, 16> sampler_states_{};
    std::array<std::array<float, 16>, 512> transforms_{};
    std::array<const D3dTexture*, stages> textures_{};
    D3dViewport viewport_{};
    D3dMaterial material_{};
    std::vector<D3dLight> lights_;
    std::vector<bool> light_enabled_;
    std::vector<D3dVertexElement> declaration_;
    struct Stream { const D3dBuffer* buffer{}; std::uint32_t offset{}, stride{}; };
    std::array<Stream, 16> streams_{};
    const D3dBuffer* indices_{};
    bool index32_{};
    std::uint32_t draw_calls_{};
};

// D3D9 enum words used by the ported source (documented d3d9types.h values).
namespace d3d {
inline constexpr std::uint32_t RS_ZENABLE = 7, RS_FILLMODE = 8, RS_SHADEMODE = 9, RS_ZWRITEENABLE = 14,
    RS_ALPHATESTENABLE = 15, RS_LASTPIXEL = 16, RS_SRCBLEND = 19, RS_DESTBLEND = 20, RS_CULLMODE = 22,
    RS_ZFUNC = 23, RS_ALPHAREF = 24, RS_ALPHAFUNC = 25, RS_DITHERENABLE = 26, RS_ALPHABLENDENABLE = 27,
    RS_FOGENABLE = 28, RS_SPECULARENABLE = 29, RS_FOGCOLOR = 34, RS_FOGTABLEMODE = 35, RS_FOGSTART = 36,
    RS_FOGEND = 37, RS_FOGDENSITY = 38, RS_RANGEFOGENABLE = 48, RS_STENCILENABLE = 52, RS_TEXTUREFACTOR = 60,
    RS_CLIPPING = 136, RS_LIGHTING = 137, RS_AMBIENT = 139, RS_FOGVERTEXMODE = 140, RS_COLORVERTEX = 141,
    RS_LOCALVIEWER = 142, RS_NORMALIZENORMALS = 143, RS_DIFFUSEMATERIALSOURCE = 145,
    RS_SPECULARMATERIALSOURCE = 146, RS_AMBIENTMATERIALSOURCE = 147, RS_EMISSIVEMATERIALSOURCE = 148,
    RS_VERTEXBLEND = 151, RS_CLIPPLANEENABLE = 152, RS_COLORWRITEENABLE = 168, RS_BLENDOP = 171,
    RS_SCISSORTESTENABLE = 174, RS_SLOPESCALEDEPTHBIAS = 175, RS_TWOSIDEDSTENCILMODE = 185,
    RS_SRGBWRITEENABLE = 194, RS_DEPTHBIAS = 195, RS_SEPARATEALPHABLENDENABLE = 206;
inline constexpr std::uint32_t TSS_COLOROP = 1, TSS_COLORARG1 = 2, TSS_COLORARG2 = 3, TSS_ALPHAOP = 4,
    TSS_ALPHAARG1 = 5, TSS_ALPHAARG2 = 6, TSS_TEXCOORDINDEX = 11, TSS_TEXTURETRANSFORMFLAGS = 24,
    TSS_COLORARG0 = 26, TSS_ALPHAARG0 = 27, TSS_RESULTARG = 28, TSS_CONSTANT = 32;
inline constexpr std::uint32_t SAMP_ADDRESSU = 1, SAMP_ADDRESSV = 2, SAMP_ADDRESSW = 3, SAMP_BORDERCOLOR = 4,
    SAMP_MAGFILTER = 5, SAMP_MINFILTER = 6, SAMP_MIPFILTER = 7, SAMP_MIPMAPLODBIAS = 8, SAMP_MAXMIPLEVEL = 9,
    SAMP_MAXANISOTROPY = 10, SAMP_SRGBTEXTURE = 11;
inline constexpr std::uint32_t TS_VIEW = 2, TS_PROJECTION = 3, TS_TEXTURE0 = 16, TS_WORLD = 256;
inline constexpr std::uint32_t RS_MULTISAMPLEANTIALIAS = 161;
inline constexpr std::uint32_t CLEAR_TARGET = 1, CLEAR_ZBUFFER = 2, CLEAR_STENCIL = 4;
inline constexpr std::uint32_t PT_TRIANGLELIST = 4;
inline constexpr std::uint8_t DECLTYPE_FLOAT1 = 0, DECLTYPE_FLOAT2 = 1, DECLTYPE_FLOAT3 = 2, DECLTYPE_FLOAT4 = 3,
    DECLTYPE_D3DCOLOR = 4, DECLTYPE_UBYTE4 = 5, DECLTYPE_UNUSED = 17;
inline constexpr std::uint8_t DECLUSAGE_POSITION = 0, DECLUSAGE_BLENDWEIGHT = 1, DECLUSAGE_BLENDINDICES = 2,
    DECLUSAGE_NORMAL = 3, DECLUSAGE_TEXCOORD = 5, DECLUSAGE_TANGENT = 6, DECLUSAGE_BINORMAL = 7,
    DECLUSAGE_COLOR = 10;
} // namespace d3d

} // namespace supercan::render
