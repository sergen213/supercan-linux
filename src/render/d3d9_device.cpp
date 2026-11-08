#define GL_GLEXT_PROTOTYPES
#include "render/d3d9_device.hpp"

#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <string>

namespace supercan::render {
namespace {
[[noreturn]] void unmapped(const char* kind, std::uint32_t index, std::uint32_t value) {
    throw std::runtime_error(std::string("D3D9 ") + kind + ' ' + std::to_string(index) + " value " +
                             std::to_string(value) + " has no implemented GL mapping");
}
void gl_check(const char* operation) {
    if (const auto error = glGetError(); error != GL_NO_ERROR)
        throw std::runtime_error(std::string(operation) + ": OpenGL error " + std::to_string(error));
}
std::array<float, 4> color_of(std::uint32_t argb) {
    return {static_cast<float>((argb >> 16) & 0xffu) / 255.f, static_cast<float>((argb >> 8) & 0xffu) / 255.f,
            static_cast<float>(argb & 0xffu) / 255.f, static_cast<float>(argb >> 24) / 255.f};
}

constexpr const char* vertex_source = R"glsl(#version 330 core
layout(location = 0) in vec4 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec4 a_color0;
layout(location = 3) in vec4 a_color1;
layout(location = 4) in vec4 a_tex[8];
uniform mat4 u_world, u_view, u_proj;
uniform mat4 u_texture[8];
uniform int u_tt_flags[8], u_tc_index[8], u_tc_dims[8];
uniform bool u_has_color0, u_has_color1, u_lighting, u_color_vertex, u_normalize, u_specular, u_local_viewer;
uniform int u_diffuse_src, u_specular_src, u_ambient_src, u_emissive_src;
uniform vec4 u_global_ambient, u_mat_diffuse, u_mat_ambient, u_mat_specular, u_mat_emissive;
uniform float u_mat_power;
uniform int u_light_count;
uniform int u_light_type[8];
uniform vec4 u_light_diffuse[8], u_light_specular[8], u_light_ambient[8];
uniform vec3 u_light_position[8], u_light_direction[8];
uniform float u_light_range[8], u_light_falloff[8], u_light_a0[8], u_light_a1[8], u_light_a2[8];
uniform float u_light_theta[8], u_light_phi[8];
uniform vec2 u_pixel;
out float v_fog_depth;
out vec4 v_diffuse, v_specular;
out vec4 v_tex[8];
vec4 source_color(int source, vec4 material) {
    if (!u_color_vertex) return material;
    if (source == 1 && u_has_color0) return a_color0;
    if (source == 2 && u_has_color1) return a_color1;
    return material;
}
void main() {
    vec4 world = u_world * a_position;
    vec4 eye = u_view * world;
    vec4 clip = u_proj * eye;
    // D3D [0,w] depth to GL [-w,w]; D3D9 integer pixel centres.
    clip.z = 2.0 * clip.z - clip.w;
    clip.x += clip.w * u_pixel.x;
    clip.y -= clip.w * u_pixel.y;
    gl_Position = clip;
    v_fog_depth = eye.z;
    if (u_lighting) {
        mat3 world_view = mat3(u_view) * mat3(u_world);
        vec3 n = transpose(inverse(world_view)) * a_normal;
        if (u_normalize && dot(n, n) > 0.0) n = normalize(n);
        vec3 p = eye.xyz / eye.w;
        vec4 cd = source_color(u_diffuse_src, u_mat_diffuse);
        vec4 ca = source_color(u_ambient_src, u_mat_ambient);
        vec4 cs = source_color(u_specular_src, u_mat_specular);
        vec4 ce = source_color(u_emissive_src, u_mat_emissive);
        vec3 ambient = u_global_ambient.rgb, diffuse = vec3(0.0), specular = vec3(0.0);
        for (int i = 0; i < u_light_count; ++i) {
            vec3 l;
            float attenuation = 1.0, spot = 1.0;
            vec3 direction = mat3(u_view) * u_light_direction[i];
            if (u_light_type[i] == 3) {
                l = normalize(-direction);
            } else {
                vec3 to_light = (u_view * vec4(u_light_position[i], 1.0)).xyz - p;
                float d = length(to_light);
                if (d > u_light_range[i]) continue;
                l = to_light / d;
                attenuation = 1.0 / (u_light_a0[i] + u_light_a1[i] * d + u_light_a2[i] * d * d);
                if (u_light_type[i] == 2) {
                    float rho = dot(normalize(-direction), l);
                    float inner = cos(u_light_theta[i] * 0.5), outer = cos(u_light_phi[i] * 0.5);
                    spot = rho > inner ? 1.0 : rho <= outer ? 0.0 :
                           pow((rho - outer) / (inner - outer), u_light_falloff[i]);
                }
            }
            float scale = attenuation * spot;
            ambient += scale * u_light_ambient[i].rgb;
            float ndotl = dot(n, l);
            diffuse += scale * u_light_diffuse[i].rgb * max(ndotl, 0.0);
            if (u_specular && ndotl > 0.0) {
                vec3 v = u_local_viewer ? normalize(-p) : vec3(0.0, 0.0, -1.0);
                float ndoth = max(dot(n, normalize(l + v)), 0.0);
                specular += scale * u_light_specular[i].rgb * pow(ndoth, u_mat_power);
            }
        }
        v_diffuse = vec4(clamp(ce.rgb + ca.rgb * ambient + cd.rgb * diffuse, 0.0, 1.0), clamp(cd.a, 0.0, 1.0));
        v_specular = vec4(clamp(cs.rgb * specular, 0.0, 1.0), clamp(cs.a, 0.0, 1.0));
    } else {
        v_diffuse = u_has_color0 ? a_color0 : vec4(1.0);
        v_specular = u_has_color1 ? a_color1 : vec4(0.0);
    }
    for (int s = 0; s < 8; ++s) {
        int set = u_tc_index[s];
        vec4 t = a_tex[set];
        int dims = u_tc_dims[set];
        // D3D pads the default 1.0 directly after the declared components.
        if (dims == 1) t = vec4(t.x, 1.0, 0.0, 0.0);
        else if (dims == 2) t = vec4(t.xy, 1.0, 0.0);
        int flags = u_tt_flags[s];
        if ((flags & 255) != 0) {
            t = u_texture[s] * t;
            // D3DTTFF_PROJECTED needs per-pixel division; rejected on the CPU side.
        }
        v_tex[s] = t;
    }
}
)glsl";

constexpr const char* fragment_source = R"glsl(#version 330 core
layout(location = 0) out vec4 o_color;
in vec4 v_diffuse, v_specular;
in vec4 v_tex[8];
uniform sampler2D u_sampler[8];
uniform int u_stage_count;
uniform int u_colorop[8], u_alphaop[8], u_carg[24], u_aarg[24], u_result[8];
uniform vec4 u_tfactor, u_constant[8];
uniform bool u_specular_add;
uniform int u_alpha_func, u_alpha_ref, u_fog_enable;
uniform vec4 u_fog_color;
uniform float u_fog_start, u_fog_end;
in float v_fog_depth;
vec4 texel[8];
vec4 argument(int stage, int code, vec4 current, vec4 temp) {
    vec4 value;
    int select = code & 15;
    if (select == 0) value = v_diffuse;
    else if (select == 1) value = current;
    else if (select == 2) value = texel[stage];
    else if (select == 3) value = u_tfactor;
    else if (select == 4) value = v_specular;
    else if (select == 5) value = temp;
    else value = u_constant[stage];
    if ((code & 16) != 0) value = 1.0 - value;
    if ((code & 32) != 0) value = vec4(value.a);
    return value;
}
vec4 combine(int op, vec4 a0, vec4 a1, vec4 a2, int stage, vec4 current) {
    if (op == 2) return a1;
    if (op == 3) return a2;
    if (op == 4) return a1 * a2;
    if (op == 5) return 2.0 * a1 * a2;
    if (op == 6) return 4.0 * a1 * a2;
    if (op == 7) return a1 + a2;
    if (op == 8) return a1 + a2 - 0.5;
    if (op == 9) return 2.0 * (a1 + a2 - 0.5);
    if (op == 10) return a1 - a2;
    if (op == 11) return a1 + a2 - a1 * a2;
    if (op == 12) return mix(a2, a1, v_diffuse.a);
    if (op == 13) return mix(a2, a1, texel[stage].a);
    if (op == 14) return mix(a2, a1, u_tfactor.a);
    if (op == 15) return a1 + a2 * (1.0 - texel[stage].a);
    if (op == 16) return mix(a2, a1, current.a);
    if (op == 18) return vec4(a1.rgb + a1.a * a2.rgb, a1.a);
    if (op == 19) return vec4(a1.rgb * a2.rgb, a1.a);
    if (op == 20) return vec4((1.0 - a1.a) * a2.rgb + a1.rgb, a1.a);
    if (op == 21) return vec4((1.0 - a1.rgb) * a2.rgb + a1.a, a1.a);
    if (op == 24) return vec4(clamp(4.0 * dot(a1.rgb - 0.5, a2.rgb - 0.5), 0.0, 1.0));
    if (op == 25) return a0 + a1 * a2;
    return a0 * a1 + (1.0 - a0) * a2; // 26 LERP
}
void main() {
    for (int i = 0; i < 8; ++i) texel[i] = vec4(0.0);
    // GLSL 3.30 sampler arrays need constant indices.
    texel[0] = texture(u_sampler[0], vec2(v_tex[0].x, 1.0 - v_tex[0].y)); texel[1] = texture(u_sampler[1], vec2(v_tex[1].x, 1.0 - v_tex[1].y));
    texel[2] = texture(u_sampler[2], vec2(v_tex[2].x, 1.0 - v_tex[2].y)); texel[3] = texture(u_sampler[3], vec2(v_tex[3].x, 1.0 - v_tex[3].y));
    texel[4] = texture(u_sampler[4], vec2(v_tex[4].x, 1.0 - v_tex[4].y)); texel[5] = texture(u_sampler[5], vec2(v_tex[5].x, 1.0 - v_tex[5].y));
    texel[6] = texture(u_sampler[6], vec2(v_tex[6].x, 1.0 - v_tex[6].y)); texel[7] = texture(u_sampler[7], vec2(v_tex[7].x, 1.0 - v_tex[7].y));
    vec4 current = v_diffuse, temp = vec4(0.0);
    for (int s = 0; s < u_stage_count; ++s) {
        vec4 c = combine(u_colorop[s], argument(s, u_carg[s * 3], current, temp),
                         argument(s, u_carg[s * 3 + 1], current, temp),
                         argument(s, u_carg[s * 3 + 2], current, temp), s, current);
        vec4 a = combine(u_alphaop[s], argument(s, u_aarg[s * 3], current, temp),
                         argument(s, u_aarg[s * 3 + 1], current, temp),
                         argument(s, u_aarg[s * 3 + 2], current, temp), s, current);
        vec4 result = clamp(vec4(c.rgb, a.a), 0.0, 1.0);
        if (u_result[s] == 5) temp = result; else current = result;
    }
    if (u_specular_add) current.rgb = clamp(current.rgb + v_specular.rgb, 0.0, 1.0);
    int alpha = int(floor(current.a * 255.0 + 0.5));
    bool pass = u_alpha_func == 8 || (u_alpha_func == 2 && alpha < u_alpha_ref) ||
                (u_alpha_func == 3 && alpha == u_alpha_ref) || (u_alpha_func == 4 && alpha <= u_alpha_ref) ||
                (u_alpha_func == 5 && alpha > u_alpha_ref) || (u_alpha_func == 6 && alpha != u_alpha_ref) ||
                (u_alpha_func == 7 && alpha >= u_alpha_ref);
    if (!pass) discard;
    if (u_fog_enable != 0) {
        float factor = clamp((u_fog_end - v_fog_depth) / (u_fog_end - u_fog_start), 0.0, 1.0);
        current.rgb = mix(u_fog_color.rgb, current.rgb, factor);
    }
    o_color = current;
}
)glsl";

GLuint compile(GLenum type, const char* source) {
    const GLuint id = glCreateShader(type);
    glShaderSource(id, 1, &source, nullptr);
    glCompileShader(id);
    GLint okay{};
    glGetShaderiv(id, GL_COMPILE_STATUS, &okay);
    if (!okay) {
        std::array<char, 4096> log{};
        glGetShaderInfoLog(id, static_cast<GLsizei>(log.size()), nullptr, log.data());
        glDeleteShader(id);
        throw std::runtime_error(std::string("fixed-function program compilation: ") + log.data());
    }
    return id;
}
GLenum compare(std::uint32_t function) {
    static constexpr std::array<GLenum, 8> map{GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL,
                                               GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
    if (function < 1 || function > 8) unmapped("compare function", 0, function);
    return map[function - 1];
}
GLenum blend_factor(std::uint32_t state, std::uint32_t value) {
    switch (value) {
    case 1: return GL_ZERO;
    case 2: return GL_ONE;
    case 3: return GL_SRC_COLOR;
    case 4: return GL_ONE_MINUS_SRC_COLOR;
    case 5: return GL_SRC_ALPHA;
    case 6: return GL_ONE_MINUS_SRC_ALPHA;
    case 7: return GL_DST_ALPHA;
    case 8: return GL_ONE_MINUS_DST_ALPHA;
    case 9: return GL_DST_COLOR;
    case 10: return GL_ONE_MINUS_DST_COLOR;
    case 11: return GL_SRC_ALPHA_SATURATE;
    default: unmapped("render state", state, value);
    }
}
GLint address(std::uint32_t sampler, std::uint32_t type, std::uint32_t mode) {
    switch (mode) {
    case 1: return GL_REPEAT;
    case 2: return GL_MIRRORED_REPEAT;
    case 3: return GL_CLAMP_TO_EDGE;
    case 4: return GL_CLAMP_TO_BORDER;
    default: unmapped("sampler state", sampler * 16u + type, mode);
    }
}
} // namespace

D3dTexture::D3dTexture(std::span<const Level> levels) {
    if (levels.empty()) throw std::invalid_argument("D3D texture without levels");
    glGenTextures(1, &id_);
    glBindTexture(GL_TEXTURE_2D, id_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    for (std::size_t i = 0; i < levels.size(); ++i) {
        const auto& level = levels[i];
        if (level.rgba.size() != std::size_t(level.width) * level.height * 4u)
            throw std::invalid_argument("D3D texture level size mismatch");
        glTexImage2D(GL_TEXTURE_2D, static_cast<GLint>(i), GL_RGBA8, static_cast<GLsizei>(level.width),
                     static_cast<GLsizei>(level.height), 0, GL_RGBA, GL_UNSIGNED_BYTE, level.rgba.data());
    }
    levels_ = static_cast<std::uint32_t>(levels.size());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(levels_ - 1u));
    gl_check("texture upload");
}
D3dTexture::~D3dTexture() { glDeleteTextures(1, &id_); }

D3dBuffer::D3dBuffer(std::uint32_t target, std::span<const std::byte> bytes) : target_(target) {
    glGenBuffers(1, &id_);
    update(bytes);
}
D3dBuffer::~D3dBuffer() { glDeleteBuffers(1, &id_); }
void D3dBuffer::update(std::span<const std::byte> bytes) {
    glBindBuffer(target_, id_);
    glBufferData(target_, static_cast<GLsizeiptr>(bytes.size()), bytes.data(), GL_DYNAMIC_DRAW);
    size_ = bytes.size();
    gl_check("buffer upload");
}

D3d9Device::D3d9Device(std::uint32_t width, std::uint32_t height)
    : width_(width), height_(height), lights_(8), light_enabled_(8) {
    if (!width || !height) throw std::invalid_argument("D3D device needs a nonempty back buffer");
    // Documented IDirect3DDevice9 creation defaults (auto depth-stencil present).
    auto& rs = render_states_;
    rs[d3d::RS_ZENABLE] = 1; rs[d3d::RS_FILLMODE] = 3; rs[d3d::RS_SHADEMODE] = 2; rs[d3d::RS_ZWRITEENABLE] = 1;
    rs[d3d::RS_LASTPIXEL] = 1; rs[d3d::RS_SRCBLEND] = 2; rs[d3d::RS_DESTBLEND] = 1; rs[d3d::RS_CULLMODE] = 3;
    rs[d3d::RS_ZFUNC] = 4; rs[d3d::RS_ALPHAFUNC] = 8; rs[d3d::RS_FOGEND] = std::bit_cast<std::uint32_t>(1.f);
    rs[d3d::RS_FOGDENSITY] = std::bit_cast<std::uint32_t>(1.f); rs[d3d::RS_TEXTUREFACTOR] = 0xffffffffu;
    rs[d3d::RS_CLIPPING] = 1; rs[d3d::RS_LIGHTING] = 1; rs[d3d::RS_COLORVERTEX] = 1; rs[d3d::RS_LOCALVIEWER] = 1;
    rs[d3d::RS_DIFFUSEMATERIALSOURCE] = 1; rs[d3d::RS_SPECULARMATERIALSOURCE] = 2;
    rs[d3d::RS_COLORWRITEENABLE] = 0xf; rs[d3d::RS_BLENDOP] = 1;
    for (std::uint32_t s = 0; s < stages; ++s) {
        auto& t = stage_states_[s];
        t[d3d::TSS_COLOROP] = s == 0 ? 4u : 1u;
        t[d3d::TSS_COLORARG1] = 2; t[d3d::TSS_COLORARG2] = 1;
        t[d3d::TSS_ALPHAOP] = s == 0 ? 2u : 1u;
        t[d3d::TSS_ALPHAARG1] = 2; t[d3d::TSS_ALPHAARG2] = 1;
        t[d3d::TSS_TEXCOORDINDEX] = s; t[d3d::TSS_COLORARG0] = 1; t[d3d::TSS_ALPHAARG0] = 1;
        t[d3d::TSS_RESULTARG] = 1;
    }
    for (auto& s : sampler_states_) {
        s[d3d::SAMP_ADDRESSU] = s[d3d::SAMP_ADDRESSV] = s[d3d::SAMP_ADDRESSW] = 1;
        s[d3d::SAMP_MAGFILTER] = s[d3d::SAMP_MINFILTER] = 1;
        s[d3d::SAMP_MAXANISOTROPY] = 1;
    }
    for (auto& m : transforms_) m = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    viewport_ = {0, 0, width, height, 0.f, 1.f};

    glGenFramebuffers(1, &framebuffer_);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    glGenRenderbuffers(1, &color_);
    glBindRenderbuffer(GL_RENDERBUFFER, color_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color_);
    glGenRenderbuffers(1, &depth_);
    glBindRenderbuffer(GL_RENDERBUFFER, depth_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, static_cast<GLsizei>(width),
                          static_cast<GLsizei>(height));
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth_);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("D3D back buffer framebuffer incomplete");
    glGenVertexArrays(1, &vao_);
    const GLuint vs = compile(GL_VERTEX_SHADER, vertex_source);
    const GLuint fs = compile(GL_FRAGMENT_SHADER, fragment_source);
    program_ = glCreateProgram();
    glAttachShader(program_, vs);
    glAttachShader(program_, fs);
    glLinkProgram(program_);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint okay{};
    glGetProgramiv(program_, GL_LINK_STATUS, &okay);
    if (!okay) throw std::runtime_error("fixed-function program link failed");
    gl_check("D3D device creation");
}

D3d9Device::~D3d9Device() {
    glDeleteProgram(program_);
    glDeleteVertexArrays(1, &vao_);
    glDeleteRenderbuffers(1, &depth_);
    glDeleteRenderbuffers(1, &color_);
    glDeleteFramebuffers(1, &framebuffer_);
}

void D3d9Device::set_render_state(std::uint32_t state, std::uint32_t value) {
    if (state >= render_states_.size()) unmapped("render state", state, value);
    render_states_[state] = value;
}
std::uint32_t D3d9Device::render_state(std::uint32_t state) const { return render_states_.at(state); }
void D3d9Device::set_texture_stage_state(std::uint32_t stage, std::uint32_t type, std::uint32_t value) {
    if (stage >= stages || type >= stage_states_[0].size()) unmapped("texture stage state", type, value);
    stage_states_[stage][type] = value;
}
std::uint32_t D3d9Device::texture_stage_state(std::uint32_t stage, std::uint32_t type) const {
    return stage_states_.at(stage).at(type);
}
void D3d9Device::set_sampler_state(std::uint32_t sampler, std::uint32_t type, std::uint32_t value) {
    if (sampler >= sampler_states_.size() || type >= sampler_states_[0].size()) unmapped("sampler state", type, value);
    sampler_states_[sampler][type] = value;
}
std::uint32_t D3d9Device::sampler_state(std::uint32_t sampler, std::uint32_t type) const {
    return sampler_states_.at(sampler).at(type);
}
void D3d9Device::set_transform(std::uint32_t state, const float* matrix) {
    if (state >= transforms_.size()) unmapped("transform", state, 0);
    std::memcpy(transforms_[state].data(), matrix, sizeof(float) * 16);
}
const std::array<float, 16>& D3d9Device::transform(std::uint32_t state) const { return transforms_.at(state); }
void D3d9Device::set_viewport(const D3dViewport& viewport) {
    if (viewport.width == 0 || viewport.height == 0 || viewport.x + viewport.width > width_ ||
        viewport.y + viewport.height > height_)
        throw std::runtime_error("SetViewport outside the render target (D3DERR_INVALIDCALL)");
    viewport_ = viewport;
}
void D3d9Device::set_material(const D3dMaterial& material) { material_ = material; }
void D3d9Device::set_light(std::uint32_t index, const D3dLight& light) {
    if (index >= lights_.size()) { lights_.resize(index + 1); light_enabled_.resize(index + 1); }
    lights_[index] = light;
}
void D3d9Device::light_enable(std::uint32_t index, bool enable) {
    if (index >= lights_.size()) {
        // D3D9 creates a default directional light for LightEnable on an unset index.
        lights_.resize(index + 1);
        light_enabled_.resize(index + 1);
        lights_[index] = {.type = 3, .diffuse = {1, 1, 1, 0}, .specular = {}, .ambient = {}, .direction = {0, 0, 1}};
    }
    light_enabled_[index] = enable;
}
void D3d9Device::set_texture(std::uint32_t stage, const D3dTexture* texture) {
    if (stage >= stages) unmapped("texture stage", stage, 0);
    textures_[stage] = texture;
}
void D3d9Device::set_vertex_declaration(std::span<const D3dVertexElement> elements) {
    declaration_.assign(elements.begin(), elements.end());
}
void D3d9Device::set_stream_source(std::uint32_t stream, const D3dBuffer* buffer, std::uint32_t offset,
                                   std::uint32_t stride) {
    if (stream >= streams_.size()) unmapped("stream", stream, stride);
    streams_[stream] = {buffer, offset, stride};
}
void D3d9Device::set_indices(const D3dBuffer* buffer, bool index32) {
    indices_ = buffer;
    index32_ = index32;
}

void D3d9Device::clear(std::span<const D3dRect> rects, std::uint32_t flags, std::uint32_t color, float z,
                       std::uint32_t stencil) {
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glStencilMask(0xffu);
    const auto c = color_of(color);
    glClearColor(c[0], c[1], c[2], c[3]);
    glClearDepth(z);
    glClearStencil(static_cast<GLint>(stencil));
    GLbitfield mask = 0;
    if (flags & d3d::CLEAR_TARGET) mask |= GL_COLOR_BUFFER_BIT;
    if (flags & d3d::CLEAR_ZBUFFER) mask |= GL_DEPTH_BUFFER_BIT;
    if (flags & d3d::CLEAR_STENCIL) mask |= GL_STENCIL_BUFFER_BIT;
    if (flags & ~7u) unmapped("clear flags", 0, flags);
    glEnable(GL_SCISSOR_TEST);
    const D3dRect whole{static_cast<std::int32_t>(viewport_.x), static_cast<std::int32_t>(viewport_.y),
                        static_cast<std::int32_t>(viewport_.x + viewport_.width),
                        static_cast<std::int32_t>(viewport_.y + viewport_.height)};
    auto one = [&](const D3dRect& r) {
        const auto x1 = std::max(r.x1, whole.x1), y1 = std::max(r.y1, whole.y1);
        const auto x2 = std::min(r.x2, whole.x2), y2 = std::min(r.y2, whole.y2);
        if (x2 <= x1 || y2 <= y1) return;
        glScissor(x1, static_cast<GLint>(height_) - static_cast<GLint>(y2), x2 - x1, y2 - y1);
        glClear(mask);
    };
    if (rects.empty()) one(whole);
    for (const auto& r : rects) one(r);
    glDisable(GL_SCISSOR_TEST);
    gl_check("Clear");
}

void D3d9Device::apply_fixed_state() {
    const auto& rs = render_states_;
    auto require = [&](std::uint32_t state, std::uint32_t value) {
        if (rs[state] != value) unmapped("render state", state, rs[state]);
    };
    require(d3d::RS_SHADEMODE, 2);
    require(d3d::RS_STENCILENABLE, 0);
    if (rs[d3d::RS_FOGENABLE] && (rs[d3d::RS_FOGTABLEMODE] != 3 || rs[d3d::RS_FOGVERTEXMODE] != 0))
        unmapped("fog mode", rs[d3d::RS_FOGTABLEMODE], rs[d3d::RS_FOGVERTEXMODE]);
    require(d3d::RS_VERTEXBLEND, 0);
    require(d3d::RS_CLIPPLANEENABLE, 0);
    require(d3d::RS_SCISSORTESTENABLE, 0);
    require(d3d::RS_SLOPESCALEDEPTHBIAS, 0);
    require(d3d::RS_DEPTHBIAS, 0);
    require(d3d::RS_SRGBWRITEENABLE, 0);
    require(d3d::RS_SEPARATEALPHABLENDENABLE, 0);
    glViewport(static_cast<GLint>(viewport_.x),
               static_cast<GLint>(height_) - static_cast<GLint>(viewport_.y + viewport_.height),
               static_cast<GLsizei>(viewport_.width), static_cast<GLsizei>(viewport_.height));
    glDepthRange(viewport_.min_z, viewport_.max_z);
    if (rs[d3d::RS_ZENABLE] > 1) unmapped("render state", d3d::RS_ZENABLE, rs[d3d::RS_ZENABLE]);
    if (rs[d3d::RS_ZENABLE]) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(compare(rs[d3d::RS_ZFUNC]));
    } else glDisable(GL_DEPTH_TEST);
    // D3D9 ignores ZWRITEENABLE when the z test is off; GL does not write depth then either.
    glDepthMask(rs[d3d::RS_ZWRITEENABLE] ? GL_TRUE : GL_FALSE);
    switch (rs[d3d::RS_FILLMODE]) {
    case 1: glPolygonMode(GL_FRONT_AND_BACK, GL_POINT); break;
    case 2: glPolygonMode(GL_FRONT_AND_BACK, GL_LINE); break;
    case 3: glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); break;
    default: unmapped("render state", d3d::RS_FILLMODE, rs[d3d::RS_FILLMODE]);
    }
    switch (rs[d3d::RS_CULLMODE]) {
    case 1: glDisable(GL_CULL_FACE); break;
    case 2: glEnable(GL_CULL_FACE); glFrontFace(GL_CCW); glCullFace(GL_FRONT); break;
    case 3: glEnable(GL_CULL_FACE); glFrontFace(GL_CCW); glCullFace(GL_BACK); break;
    default: unmapped("render state", d3d::RS_CULLMODE, rs[d3d::RS_CULLMODE]);
    }
    if (rs[d3d::RS_ALPHABLENDENABLE]) {
        glEnable(GL_BLEND);
        GLenum source = 0, destination = 0;
        if (rs[d3d::RS_SRCBLEND] == 12 || rs[d3d::RS_SRCBLEND] == 13) {  // BOTHSRCALPHA / BOTHINVSRCALPHA
            const bool inverse = rs[d3d::RS_SRCBLEND] == 13;
            source = inverse ? GL_ONE_MINUS_SRC_ALPHA : GL_SRC_ALPHA;
            destination = inverse ? GL_SRC_ALPHA : GL_ONE_MINUS_SRC_ALPHA;
        } else {
            source = blend_factor(d3d::RS_SRCBLEND, rs[d3d::RS_SRCBLEND]);
            destination = blend_factor(d3d::RS_DESTBLEND, rs[d3d::RS_DESTBLEND]);
        }
        glBlendFunc(source, destination);
        static constexpr std::array<GLenum, 5> ops{GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT, GL_MIN,
                                                   GL_MAX};
        if (rs[d3d::RS_BLENDOP] < 1 || rs[d3d::RS_BLENDOP] > 5) unmapped("render state", d3d::RS_BLENDOP, rs[d3d::RS_BLENDOP]);
        glBlendEquation(ops[static_cast<std::size_t>(rs[d3d::RS_BLENDOP] - 1)]);
    } else glDisable(GL_BLEND);
    const auto mask = rs[d3d::RS_COLORWRITEENABLE];
    glColorMask(static_cast<GLboolean>(mask & 1u), static_cast<GLboolean>((mask >> 1) & 1u),
                static_cast<GLboolean>((mask >> 2) & 1u), static_cast<GLboolean>((mask >> 3) & 1u));
    if (rs[d3d::RS_DITHERENABLE]) glEnable(GL_DITHER); else glDisable(GL_DITHER);
}

void D3d9Device::bind_program() {
    glUseProgram(program_);
    auto location = [&](const char* name) { return glGetUniformLocation(program_, name); };
    auto matrix = [&](const char* name, const std::array<float, 16>& m) {
        glUniformMatrix4fv(location(name), 1, GL_FALSE, m.data());
    };
    auto rgba = [](const D3dColorValue& c) { return std::array<float, 4>{c.r, c.g, c.b, c.a}; };
    auto vec4 = [&](const char* name, std::array<float, 4> v) { glUniform4fv(location(name), 1, v.data()); };
    const auto& rs = render_states_;
    matrix("u_world", transforms_[d3d::TS_WORLD]);
    matrix("u_view", transforms_[d3d::TS_VIEW]);
    matrix("u_proj", transforms_[d3d::TS_PROJECTION]);
    glUniform2f(location("u_pixel"), 1.f / static_cast<float>(viewport_.width),
                1.f / static_cast<float>(viewport_.height));
    // Vertex declaration: which inputs exist, and texcoord dimensions.
    std::array<GLint, 8> dims{};
    bool color0 = false, color1 = false, position = false;
    glBindVertexArray(vao_);
    for (GLuint i = 0; i < 12; ++i) glDisableVertexAttribArray(i);
    glVertexAttrib4f(2, 1, 1, 1, 1);
    glVertexAttrib4f(3, 0, 0, 0, 0);
    for (const auto& e : declaration_) {
        if (e.type == d3d::DECLTYPE_UNUSED) break;  // D3DDECL_END
        if (e.method != 0) unmapped("declaration method", e.usage, e.method);
        GLuint index = 0;
        switch (e.usage) {
        case d3d::DECLUSAGE_POSITION: if (e.usage_index) unmapped("declaration usage index", e.usage, e.usage_index);
            index = 0; position = true; break;
        case d3d::DECLUSAGE_NORMAL: if (e.usage_index) unmapped("declaration usage index", e.usage, e.usage_index);
            index = 1; break;
        case d3d::DECLUSAGE_COLOR:
            if (e.usage_index > 1) unmapped("declaration usage index", e.usage, e.usage_index);
            index = 2u + e.usage_index;
            (e.usage_index ? color1 : color0) = true;
            break;
        case d3d::DECLUSAGE_TEXCOORD:
            if (e.usage_index > 7) unmapped("declaration usage index", e.usage, e.usage_index);
            index = 4u + e.usage_index;
            break;
        // Fixed function ignores these without D3DRS_VERTEXBLEND/shaders.
        case d3d::DECLUSAGE_BLENDWEIGHT: case d3d::DECLUSAGE_BLENDINDICES:
        case d3d::DECLUSAGE_TANGENT: case d3d::DECLUSAGE_BINORMAL: continue;
        default: unmapped("declaration usage", e.usage, e.type);
        }
        const auto& stream = streams_.at(e.stream);
        if (!stream.buffer) unmapped("unbound stream", e.stream, 0);
        glBindBuffer(GL_ARRAY_BUFFER, stream.buffer->id());
        const auto offset = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(stream.offset + e.offset));
        const auto stride = static_cast<GLsizei>(stream.stride);
        if (e.type <= d3d::DECLTYPE_FLOAT4) {
            const GLint size = e.type + 1;
            glVertexAttribPointer(index, size, GL_FLOAT, GL_FALSE, stride, offset);
            if (e.usage == d3d::DECLUSAGE_TEXCOORD) dims[e.usage_index] = size;
        } else if (e.type == d3d::DECLTYPE_D3DCOLOR) {
            glVertexAttribPointer(index, GL_BGRA, GL_UNSIGNED_BYTE, GL_TRUE, stride, offset);
            if (e.usage == d3d::DECLUSAGE_TEXCOORD) dims[e.usage_index] = 4;
        } else unmapped("declaration type", e.usage, e.type);
        glEnableVertexAttribArray(index);
    }
    if (!position) throw std::runtime_error("fixed-function draw without a POSITION element");
    glUniform1iv(location("u_tc_dims"), 8, dims.data());
    glUniform1i(location("u_has_color0"), color0);
    glUniform1i(location("u_has_color1"), color1);
    // Lighting.
    glUniform1i(location("u_lighting"), rs[d3d::RS_LIGHTING] != 0);
    glUniform1i(location("u_color_vertex"), rs[d3d::RS_COLORVERTEX] != 0);
    glUniform1i(location("u_normalize"), rs[d3d::RS_NORMALIZENORMALS] != 0);
    glUniform1i(location("u_specular"), rs[d3d::RS_SPECULARENABLE] != 0);
    glUniform1i(location("u_specular_add"), rs[d3d::RS_SPECULARENABLE] != 0);
    glUniform1i(location("u_local_viewer"), rs[d3d::RS_LOCALVIEWER] != 0);
    for (auto state : {d3d::RS_DIFFUSEMATERIALSOURCE, d3d::RS_SPECULARMATERIALSOURCE, d3d::RS_AMBIENTMATERIALSOURCE,
                       d3d::RS_EMISSIVEMATERIALSOURCE})
        if (rs[state] > 2) unmapped("render state", state, rs[state]);
    glUniform1i(location("u_diffuse_src"), static_cast<GLint>(rs[d3d::RS_DIFFUSEMATERIALSOURCE]));
    glUniform1i(location("u_specular_src"), static_cast<GLint>(rs[d3d::RS_SPECULARMATERIALSOURCE]));
    glUniform1i(location("u_ambient_src"), static_cast<GLint>(rs[d3d::RS_AMBIENTMATERIALSOURCE]));
    glUniform1i(location("u_emissive_src"), static_cast<GLint>(rs[d3d::RS_EMISSIVEMATERIALSOURCE]));
    vec4("u_global_ambient", color_of(rs[d3d::RS_AMBIENT]));
    vec4("u_mat_diffuse", rgba(material_.diffuse));
    vec4("u_mat_ambient", rgba(material_.ambient));
    vec4("u_mat_specular", rgba(material_.specular));
    vec4("u_mat_emissive", rgba(material_.emissive));
    glUniform1f(location("u_mat_power"), material_.power);
    GLint count = 0;
    for (std::size_t i = 0; i < lights_.size(); ++i) {
        if (!light_enabled_[i]) continue;
        if (count == 8) throw std::runtime_error("more than 8 enabled D3D9 fixed-function lights");
        const auto& l = lights_[i];
        if (l.type < 1 || l.type > 3) unmapped("light type", static_cast<std::uint32_t>(i), l.type);
        const std::string at = "[" + std::to_string(count) + "]";
        glUniform1i(location(("u_light_type" + at).c_str()), static_cast<GLint>(l.type));
        vec4(("u_light_diffuse" + at).c_str(), rgba(l.diffuse));
        vec4(("u_light_specular" + at).c_str(), rgba(l.specular));
        vec4(("u_light_ambient" + at).c_str(), rgba(l.ambient));
        glUniform3fv(location(("u_light_position" + at).c_str()), 1, l.position.data());
        glUniform3fv(location(("u_light_direction" + at).c_str()), 1, l.direction.data());
        glUniform1f(location(("u_light_range" + at).c_str()), l.range);
        glUniform1f(location(("u_light_falloff" + at).c_str()), l.falloff);
        glUniform1f(location(("u_light_a0" + at).c_str()), l.attenuation0);
        glUniform1f(location(("u_light_a1" + at).c_str()), l.attenuation1);
        glUniform1f(location(("u_light_a2" + at).c_str()), l.attenuation2);
        glUniform1f(location(("u_light_theta" + at).c_str()), l.theta);
        glUniform1f(location(("u_light_phi" + at).c_str()), l.phi);
        ++count;
    }
    glUniform1i(location("u_light_count"), count);
    // Texture stages: active prefix up to the first COLOROP DISABLE.
    GLint active = 0;
    std::array<GLint, 8> colorop{}, alphaop{}, result{}, tt{}, tc{};
    std::array<GLint, 24> carg{}, aarg{};
    std::array<float, 32> constants{};
    std::array<GLint, 8> units{};
    for (std::uint32_t s = 0; s < stages; ++s) {
        const auto& t = stage_states_[s];
        units[s] = static_cast<GLint>(s);
        tc[s] = static_cast<GLint>(t[d3d::TSS_TEXCOORDINDEX] & 0xffffu);
        if (t[d3d::TSS_TEXCOORDINDEX] >> 16) unmapped("texture stage state", d3d::TSS_TEXCOORDINDEX, t[d3d::TSS_TEXCOORDINDEX]);
        if (tc[s] > 7) unmapped("texture stage state", d3d::TSS_TEXCOORDINDEX, t[d3d::TSS_TEXCOORDINDEX]);
        const auto flags = t[d3d::TSS_TEXTURETRANSFORMFLAGS];
        if ((flags & 0xffu) > 4 || (flags & ~0xffu)) unmapped("texture stage state", d3d::TSS_TEXTURETRANSFORMFLAGS, flags);
        tt[s] = static_cast<GLint>(flags);
        const std::string at = "u_texture[" + std::to_string(s) + "]";
        glUniformMatrix4fv(location(at.c_str()), 1, GL_FALSE, transforms_[d3d::TS_TEXTURE0 + s].data());
        const auto c = color_of(t[d3d::TSS_CONSTANT]);
        std::copy(c.begin(), c.end(), constants.begin() + s * 4);
        glActiveTexture(GL_TEXTURE0 + s);
        glBindTexture(GL_TEXTURE_2D, 0);
        if (active == static_cast<GLint>(s) && t[d3d::TSS_COLOROP] != 1) {
            for (auto op : {t[d3d::TSS_COLOROP], t[d3d::TSS_ALPHAOP]})
                if (op < 2 || op > 26 || op == 17 || op == 22 || op == 23)
                    unmapped("texture stage op", s, op);
            colorop[s] = static_cast<GLint>(t[d3d::TSS_COLOROP]);
            alphaop[s] = static_cast<GLint>(t[d3d::TSS_ALPHAOP]);
            const std::array<std::uint32_t, 3> cargs{t[d3d::TSS_COLORARG0], t[d3d::TSS_COLORARG1], t[d3d::TSS_COLORARG2]};
            const std::array<std::uint32_t, 3> aargs{t[d3d::TSS_ALPHAARG0], t[d3d::TSS_ALPHAARG1], t[d3d::TSS_ALPHAARG2]};
            bool samples = false;
            for (std::size_t k = 0; k < 3; ++k) {
                if ((cargs[k] & ~0x3fu) || (cargs[k] & 15u) > 6) unmapped("texture stage argument", s, cargs[k]);
                if ((aargs[k] & ~0x3fu) || (aargs[k] & 15u) > 6) unmapped("texture stage argument", s, aargs[k]);
                carg[s * 3 + k] = static_cast<GLint>(cargs[k]);
                aarg[s * 3 + k] = static_cast<GLint>(aargs[k]);
            }
            const bool three = t[d3d::TSS_COLOROP] == 25 || t[d3d::TSS_COLOROP] == 26;
            const bool athree = t[d3d::TSS_ALPHAOP] == 25 || t[d3d::TSS_ALPHAOP] == 26;
            for (std::size_t k = three ? 0 : 1; k < 3; ++k) samples |= (cargs[k] & 15u) == 2;
            for (std::size_t k = athree ? 0 : 1; k < 3; ++k) samples |= (aargs[k] & 15u) == 2;
            samples |= t[d3d::TSS_COLOROP] == 13 || t[d3d::TSS_COLOROP] == 15 ||
                       t[d3d::TSS_ALPHAOP] == 13 || t[d3d::TSS_ALPHAOP] == 15;
            if (t[d3d::TSS_RESULTARG] != 1 && t[d3d::TSS_RESULTARG] != 5)
                unmapped("texture stage state", d3d::TSS_RESULTARG, t[d3d::TSS_RESULTARG]);
            result[s] = static_cast<GLint>(t[d3d::TSS_RESULTARG]);
            if (samples) {
                const auto* texture = textures_[s];
                if (!texture) throw std::runtime_error("texture stage " + std::to_string(s) +
                                                       " samples D3DTA_TEXTURE with no texture set");
                glBindTexture(GL_TEXTURE_2D, texture->id());
                const auto& sm = sampler_states_[s];
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, address(s, d3d::SAMP_ADDRESSU, sm[d3d::SAMP_ADDRESSU]));
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, address(s, d3d::SAMP_ADDRESSV, sm[d3d::SAMP_ADDRESSV]));
                const auto border = color_of(sm[d3d::SAMP_BORDERCOLOR]);
                glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border.data());
                auto filter = [&](std::uint32_t type) {
                    const auto v = sm[type];
                    if (v == 1) return GL_NEAREST;
                    if (v == 2) return GL_LINEAR;
                    unmapped("sampler state", s * 16u + type, v);
                };
                const GLint mag = filter(d3d::SAMP_MAGFILTER);
                const GLint min = filter(d3d::SAMP_MINFILTER);
                GLint minification = min;
                switch (sm[d3d::SAMP_MIPFILTER]) {
                case 0: break;
                case 1: minification = min == GL_NEAREST ? GL_NEAREST_MIPMAP_NEAREST : GL_LINEAR_MIPMAP_NEAREST; break;
                case 2: minification = min == GL_NEAREST ? GL_NEAREST_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_LINEAR; break;
                default: unmapped("sampler state", s * 16u + d3d::SAMP_MIPFILTER, sm[d3d::SAMP_MIPFILTER]);
                }
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minification);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL,
                                static_cast<GLint>(sm[d3d::SAMP_MAXMIPLEVEL] ? std::min(sm[d3d::SAMP_MAXMIPLEVEL], texture->levels() - 1u) : texture->levels() - 1u));
                glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, std::bit_cast<float>(sm[d3d::SAMP_MIPMAPLODBIAS]));
                if (sm[d3d::SAMP_SRGBTEXTURE]) unmapped("sampler state", s * 16u + d3d::SAMP_SRGBTEXTURE, 1);
            }
            ++active;
        }
    }
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(location("u_stage_count"), active);
    glUniform1iv(location("u_colorop"), 8, colorop.data());
    glUniform1iv(location("u_alphaop"), 8, alphaop.data());
    glUniform1iv(location("u_carg"), 24, carg.data());
    glUniform1iv(location("u_aarg"), 24, aarg.data());
    glUniform1iv(location("u_result"), 8, result.data());
    glUniform1iv(location("u_tt_flags"), 8, tt.data());
    glUniform1iv(location("u_tc_index"), 8, tc.data());
    glUniform1iv(location("u_sampler"), 8, units.data());
    glUniform4fv(location("u_constant"), 8, constants.data());
    vec4("u_tfactor", color_of(rs[d3d::RS_TEXTUREFACTOR]));
    glUniform1i(location("u_alpha_func"), rs[d3d::RS_ALPHATESTENABLE] ? static_cast<GLint>(rs[d3d::RS_ALPHAFUNC]) : 8);
    if (rs[d3d::RS_ALPHATESTENABLE]) static_cast<void>(compare(rs[d3d::RS_ALPHAFUNC]));
    glUniform1i(location("u_alpha_ref"), static_cast<GLint>(rs[d3d::RS_ALPHAREF] & 0xffu));
    glUniform1i(location("u_fog_enable"), rs[d3d::RS_FOGENABLE] != 0);
    vec4("u_fog_color", color_of(rs[d3d::RS_FOGCOLOR]));
    glUniform1f(location("u_fog_start"), std::bit_cast<float>(rs[d3d::RS_FOGSTART]));
    glUniform1f(location("u_fog_end"), std::bit_cast<float>(rs[d3d::RS_FOGEND]));
}

void D3d9Device::draw_indexed_primitive(std::uint32_t type, std::int32_t base_vertex, std::uint32_t,
                                        std::uint32_t, std::uint32_t start_index,
                                        std::uint32_t primitive_count) {
    if (type != d3d::PT_TRIANGLELIST) unmapped("primitive type", 0, type);
    if (!indices_) throw std::runtime_error("DrawIndexedPrimitive without SetIndices");
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    apply_fixed_state();
    bind_program();
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices_->id());
    const std::size_t width = index32_ ? 4 : 2;
    if ((start_index + std::size_t(primitive_count) * 3u) * width > indices_->size())
        throw std::runtime_error("DrawIndexedPrimitive beyond the index buffer");
    glDrawElementsBaseVertex(GL_TRIANGLES, static_cast<GLsizei>(primitive_count * 3u),
                             index32_ ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT,
                             reinterpret_cast<const void*>(static_cast<std::uintptr_t>(start_index * width)),
                             base_vertex);
    ++draw_calls_;
    gl_check("DrawIndexedPrimitive");
}

std::vector<std::uint32_t> D3d9Device::back_buffer() const {
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    std::vector<std::uint8_t> rgba(std::size_t(width_) * height_ * 4u);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, static_cast<GLsizei>(width_), static_cast<GLsizei>(height_), GL_RGBA, GL_UNSIGNED_BYTE,
                 rgba.data());
    gl_check("back buffer readback");
    std::vector<std::uint32_t> argb(std::size_t(width_) * height_);
    for (std::uint32_t y = 0; y < height_; ++y)
        for (std::uint32_t x = 0; x < width_; ++x) {
            const auto* p = rgba.data() + (std::size_t(height_ - 1u - y) * width_ + x) * 4u;
            argb[std::size_t(y) * width_ + x] = std::uint32_t(p[3]) << 24 | std::uint32_t(p[0]) << 16 |
                                                std::uint32_t(p[1]) << 8 | p[2];
        }
    return argb;
}

} // namespace supercan::render
