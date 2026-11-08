// Native original-asset inspection, not recovered gameplay or original shaders.
#define GL_GLEXT_PROTOTYPES
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include "assets/model.hpp"
#include "game/actor_resource.hpp"
#include "game/actor_canonical.hpp"
#include "assets/resource.hpp"
#include "assets/effect.hpp"
#include "assets/d3d9_glsl.hpp"
#include "game/skeleton.hpp"

#include <algorithm>
#include <bit>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <iomanip>
#include <initializer_list>
#include <limits>
#include <memory>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
namespace {
[[noreturn]] void fail(const std::string& reason) { throw std::runtime_error(reason); }
void sdl_check(bool okay, const char* operation) {
    if (!okay) fail(std::string(operation) + ": " + SDL_GetError());
}
std::string lower(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}
struct ResourceNameLess {
    using is_transparent = void;
    bool operator()(std::string_view a, std::string_view b) const {
        return std::lexicographical_compare(a.begin(),a.end(),b.begin(),b.end(),
            [](unsigned char left, unsigned char right) {
                const auto fold=[](unsigned char c) { return c>='A' && c<='Z' ? c+('a'-'A') : c; };
                return fold(left)<fold(right);
            });
    }
};
unsigned number(std::string_view value, const char* label) {
    unsigned result{};
    auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    if (error != std::errc{} || end != value.data() + value.size() || !result)
        fail(std::string(label) + " requires a positive integer");
    return result;
}
std::int32_t raw_number(std::string_view value, const char* label) {
    if (value.starts_with('+')) {
        value.remove_prefix(1);
        if (value.starts_with('-')) fail(std::string(label) + " requires a signed 32-bit integer");
    }
    std::int32_t result{};
    auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    if (error != std::errc{} || end != value.data() + value.size())
        fail(std::string(label) + " requires a signed 32-bit integer (-2147483648..2147483647)");
    return result;
}
struct Options {
    fs::path assets, screenshot;
    std::string scene, model, pose;
    std::vector<std::string> compile_effects;
    bool shader_self_check{};
    unsigned frames{};
    bool self_check{};
    bool pose_given{}, frame_given{}, skin_influences_given{};
    std::int32_t pose_percent_raw{};
    std::uint32_t pose_flags{};
    unsigned skin_influences{4};
    supercan::ModelAnimationState animation;
};
Options options(int argc, char** argv) {
    Options out;
    std::set<std::string> seen;
    for (int i = 1; i < argc; ++i) {
        const std::string flag = argv[i];
        if (flag == "--help") {
            std::cout << "supercan-scene --assets IMPORTED_ROOT (--scene menu|orman|test|tunel | --model NAME)\n"
                         "  Reads original WRS3/WRS4 packages in IMPORTED_ROOT/Data; no extracted members or Python required.\n"
                         "  [--frames N] [--screenshot FILE.bmp]; --scene and --model together supply the original scene palette.\n"
                         "  --model NAME [--pose NAME [--pose-percent-raw INT32] [--pose-flags 0..7]]\n"
                         "  --model NAME [--frame-raw INT32 [--next-frame-raw INT32]]\n"
                         "  [--skin-influences 1..4] with --model and either pose selector: original MAX_BONES limit (default 4).\n"
                         "  Pose diagnostics inspect one static recovered MDL7 model pose using CPU morphing or skeletal skinning.\n"
                         "  Pose and direct frame selectors are mutually exclusive; skin influences require actual model bones.\n"
                         "  Empty pose NAME selects the full frame range; percent/flags/next default to 0.\n"
                         "  Raw frame fields are original one-based Q22.10; INT32 range is -2147483648..2147483647.\n"
                         "  --frames counts rendered images, not an original animation clock; no live actors or animated menu.\n"
                         "supercan-scene --self-check\n"
                         "supercan-scene --compile-effect FILE.fxo [--compile-effect FILE.fxo ...]\n"
                         "supercan-scene --assets IMPORTED_ROOT --compile-effect RESOURCE.fxo\n"
                         "  Compiler-only: every root GPU object; only source-resolved compatible authored pairs link; never draws.\n"
                         "  Repeated --compile-effect entries share one SDL/OpenGL context and retain per-file logs/results.\n"
                         "supercan-scene --shader-self-check\n"
                         "  Owned synthetic bytecode/geometry/constants/textures/state pixel checks, not original rendering parity.\n"
                         "Mouse left: orbit; right/middle: pan; wheel: zoom; Home: refit; Escape: quit.\n"
                         "Inspection camera and minimal lighting; not original gameplay/material rendering.\n";
            std::exit(0);
        }
        if (!seen.insert(flag).second && flag!="--compile-effect") fail("duplicate option: " + flag);
        if (flag == "--self-check") { out.self_check = true; continue; }
        if (flag == "--shader-self-check") { out.shader_self_check = true; continue; }
        if (flag != "--assets" && flag != "--scene" && flag != "--model" &&
            flag != "--frames" && flag != "--screenshot" && flag != "--pose" &&
            flag != "--pose-percent-raw" && flag != "--pose-flags" &&
            flag != "--frame-raw" && flag != "--next-frame-raw" &&
            flag != "--skin-influences" && flag != "--compile-effect") fail("unknown option: " + flag);
        if (++i == argc) fail("missing value for " + flag);
        const std::string value = argv[i];
        if (flag == "--assets") out.assets = value;
        if (flag == "--scene") out.scene = value;
        if (flag == "--model") out.model = value;
        if (flag == "--compile-effect") {
            if (value.empty()) fail("--compile-effect requires a nonempty FXO file/resource name");
            out.compile_effects.push_back(value);
        }
        if (flag == "--screenshot") out.screenshot = value;
        if (flag == "--frames") out.frames = number(value, "--frames");
        if (flag == "--pose") { out.pose = value; out.pose_given = true; }
        if (flag == "--pose-percent-raw") out.pose_percent_raw = raw_number(value, "--pose-percent-raw");
        if (flag == "--pose-flags") {
            const auto flags = raw_number(value, "--pose-flags");
            if (flags < 0 || flags > 7) fail("--pose-flags requires an integer in 0..7");
            out.pose_flags = static_cast<std::uint32_t>(flags);
        }
        if (flag == "--frame-raw") { out.animation.frame_raw = raw_number(value, "--frame-raw"); out.frame_given = true; }
        if (flag == "--next-frame-raw") out.animation.next_frame_raw = raw_number(value, "--next-frame-raw");
        if (flag == "--skin-influences") {
            out.skin_influences = number(value, "--skin-influences");
            if (out.skin_influences > 4) fail("--skin-influences requires an integer in 1..4");
            out.skin_influences_given = true;
        }
    }
    if (out.shader_self_check) {
        if (seen.size() != 1) fail("--shader-self-check takes no other options");
        return out;
    }
    if (!out.compile_effects.empty()) {
        if (seen.size() != (out.assets.empty() ? 1u : 2u))
            fail("--compile-effect accepts only an optional --assets root");
        return out;
    }
    if (out.self_check) {
        if (seen.size() != 1) fail("--self-check does not take asset options");
        return out;
    }
    if (out.pose_given && out.frame_given) fail("--pose and --frame-raw are mutually exclusive");
    if ((seen.contains("--pose-percent-raw") || seen.contains("--pose-flags")) && !out.pose_given)
        fail("--pose-percent-raw and --pose-flags require --pose");
    if (seen.contains("--next-frame-raw") && !out.frame_given) fail("--next-frame-raw requires --frame-raw");
    if ((out.pose_given || out.frame_given) && out.model.empty()) fail("model-pose inspection requires --model NAME");
    if (out.skin_influences_given && (out.model.empty() || (!out.pose_given && !out.frame_given)))
        fail("--skin-influences requires --model NAME and --pose or --frame-raw");
    if (out.assets.empty()) fail("--assets must name the verified native import root containing Data");
    if (out.scene.empty() && out.model.empty()) fail("choose --scene or --model (both uses the scene palette for one model)");
    if (!out.scene.empty() && out.scene != "menu" && out.scene != "orman" &&
        out.scene != "test" && out.scene != "tunel") fail("unknown original scene: " + out.scene);
    if (!out.screenshot.empty() && !out.frames) out.frames = 1;
    return out;
}

// Exact supercan.wdl order, chosen ORIGINAL branch: defGKT_1, !defGPQ_0,
// defGSQ_3, defGTQ_2. Never merge the incompatible low-quality variants.
constexpr std::array<std::string_view,16> archive_order{
    "editor_v0", "doku_tg", "doku_mg", "update_v0", "doku_pfg", "doku_pf1",
    "doku_pg", "model_v0", "ses_v0", "harita_v0", "video_p0", "shader_fs",
    "shader_f3", "doku_p1", "doku_t2", "doku_m2"};

using Vec = std::array<float, 3>;
using Mat = std::array<float, 16>;
// Inspector view of one converted 0x174 runtime entity record (1006e4a0 output).
struct Entity { Vec position{}, angles{}, scale{}; std::string name, model; };
// Level-loads the world through ActorResources::import_world (mode 4) and reads the
// converted records by source offset: +4 position, +10 angles, +1c scale, +28 name, +49 filename.
// Inspection-authored engine cells: no device, no log, no progress event, no path capacity.
std::vector<Entity> world_entities(const Options& config, std::array<std::uint8_t,768>& palette) {
    using namespace supercan;
    ActorMemory memory({.arena_extent=64u*1024u*1024u, .reserved=0, .used=0, .overflow_count=0,
        .shortage_threshold=0, .capacity_q10=8u*1024u, .divisor_policy_q10=4096, .accounting=0,
        .heap_mode=ActorHeapMode::direct, .retry_new_handler=false,
        .platform={.locale_name="C", .codepage="UTF-8", .title="supercan-scene",
            .overflow_format="Inspector arena overflow: %d\n", .log=nullptr, .window=nullptr,
            .report_mode=ActorReportMode::console, .status=0, .edition_q10=0, .console_sleep=false}});
    ActorResources resources(memory, {.root=config.assets,
        .ordered_archive_stems={archive_order.begin(),archive_order.end()},
        .cache_configuration=0, .persistent_prefix=0, .initial_cache_count=0, .model_flags=0,
        .engine_flags=0, .bone_weight_limit_raw=0,
        .math_runtime_mode=1, // authored: source hardware fast path, not an Original default
        .vector_copy=false,
        .dds_formats={}, .dds_format_info={}, .dds_fallback=nullptr});
    const std::int32_t path_capacity=0, compatibility=0;
    const std::uint32_t verbosity=0, materials=0;
    std::array<std::int32_t,3> sun{}, sun_color{}, ambient{};
    std::array<std::array<std::int32_t,3>,4> fog{}, hull{};
    ActorWorldEngine engine{.g1022be00=0, .g1022be04=0, .g1022be0c=0, .g1022be18=0, .g1022be1c=0,
        .g1022be20=0, .g1022bdf0=0, .g1022bdf8=0, .g1022bdf4=0, .g1022bdfc=0,
        .v1020bee4=&path_capacity, .v1020bec4=sun.data(), .v1020bec0=sun_color.data(),
        .v1020bd9c=ambient.data(), .v1020bbc8=&compatibility, .v1020bc08=&verbosity, .v1020bde0=&materials,
        .g105bca6c={}, .fog_vectors={fog[0].data(),fog[1].data(),fog[2].data(),fog[3].data()},
        .hull_vectors={hull[0].data(),hull[1].data(),hull[2].data(),hull[3].data()},
        .palette=&palette, .g1020c65c=0, .g10200a84=0, .g10228fbc=0, .g1022afb8=1,
        .default_scale={1.f,1.f,1.f}, .conversion_sse2=true};
    auto& world=resources.import_world(config.scene+".wmb",4,engine);
    const auto* descriptor=world.descriptor();
    const auto count=std::bit_cast<std::int32_t>(actor_record_word(descriptor,8));
    const auto* record=actor_word_pointer(actor_record_word(descriptor,0xc));
    const auto text=[](const std::byte* field) {
        const auto* first=reinterpret_cast<const char*>(field);
        return std::string(first,std::find(first,first+33,'\0'));
    };
    std::vector<Entity> entities;
    for (std::int32_t i=0; i<count; ++i, record+=0x174) {
        Entity entity;
        std::memcpy(entity.position.data(),record+4,12);
        std::memcpy(entity.angles.data(),record+0x10,12);
        std::memcpy(entity.scale.data(),record+0x1c,12);
        entity.name=text(record+0x28);
        entity.model=text(record+0x49);
        entities.push_back(std::move(entity));
    }
    resources.retire(world);
    return entities;
}
Vec add(Vec a, Vec b) { return {a[0]+b[0], a[1]+b[1], a[2]+b[2]}; }
Vec sub(Vec a, Vec b) { return {a[0]-b[0], a[1]-b[1], a[2]-b[2]}; }
Vec mul(Vec a, float s) { return {a[0]*s, a[1]*s, a[2]*s}; }
float dot(Vec a, Vec b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
Vec cross(Vec a, Vec b) { return {a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]}; }
float length(Vec a) { return std::hypot(a[0], a[1], a[2]); }
Vec unit(Vec a) {
    const float size = length(a);
    if (!std::isfinite(size) || size < 1.e-20f) fail("invalid zero/nonfinite camera direction");
    return mul(a, 1.f/size);
}
Mat identity() { return {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}; }
Mat product(const Mat& a, const Mat& b) {
    Mat result{};
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) result[c*4+r] += a[k*4+r]*b[c*4+k];
    return result;
}
Vec point(const Mat& m, Vec p) {
    return {m[0]*p[0]+m[4]*p[1]+m[8]*p[2]+m[12],
            m[1]*p[0]+m[5]*p[1]+m[9]*p[2]+m[13],
            m[2]*p[0]+m[6]*p[1]+m[10]*p[2]+m[14]};
}
Mat rotation(int axis, float degrees) {
    const float angle = degrees * (std::numbers::pi_v<float>/180.f);
    const float c = std::cos(angle), s = std::sin(angle);
    Mat m = identity();
    const int a = (axis+1)%3, b = (axis+2)%3;
    m[a*4+a] = c; m[b*4+b] = c; m[a*4+b] = s; m[b*4+a] = -s;
    return m;
}
Mat transform(const Entity& entity) {
    // Acknex RHZUP: pan about world Z; positive tilt raises +X; roll about
    // the panned/tilted X. Column vectors: T * Rz(pan) * Ry(-tilt) * Rx(roll) * S.
    // http://www.conitec.net/beta/aentity-pan.htm and avec_rotate.htm
    Mat s = identity();
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(entity.position[i]) || !std::isfinite(entity.angles[i]) ||
            !std::isfinite(entity.scale[i]) || entity.scale[i] == 0.f)
            fail("nonfinite or singular transform for entity " + entity.name);
        s[i*4+i] = entity.scale[i];
    }
    Mat m = product(product(product(rotation(2, entity.angles[0]), rotation(1, -entity.angles[1])),
                            rotation(0, entity.angles[2])), s);
    for (int i = 0; i < 3; ++i) m[12+i] = entity.position[i];
    return m;
}
using Normal = std::array<float,9>;
Normal normal_matrix(const Mat& matrix, Vec scale) {
    // Entity transforms are R*S, so inverse-transpose is R*S^-1.
    Normal result{};
    for (int column=0; column<3; ++column) for (int row=0; row<3; ++row) {
        result[column*3+row]=static_cast<float>(matrix[column*4+row]/
            (static_cast<double>(scale[column])*scale[column]));
        if (!std::isfinite(result[column*3+row])) fail("original scale exceeds normal-transform precision");
    }
    return result;
}
Mat view(Vec eye, Vec target) {
    const Vec f = unit(sub(target, eye)), right = unit(cross(f, {0,0,1})), up = cross(right, f);
    return {right[0],up[0],-f[0],0, right[1],up[1],-f[1],0, right[2],up[2],-f[2],0,
            -dot(right,eye),-dot(up,eye),dot(f,eye),1};
}
Mat projection(float aspect, float near, float far) {
    const float focal = 1.f/std::tan(std::numbers::pi_v<float>/8.f);
    return {focal/aspect,0,0,0, 0,focal,0,0, 0,0,(far+near)/(near-far),-1,
            0,0,(2.f*far*near)/(near-far),0};
}
struct Bounds {
    Vec min{std::numeric_limits<float>::max(),std::numeric_limits<float>::max(),std::numeric_limits<float>::max()};
    Vec max{-std::numeric_limits<float>::max(),-std::numeric_limits<float>::max(),-std::numeric_limits<float>::max()};
    void include(Vec v) {
        for (int i = 0; i < 3; ++i) {
            if (!std::isfinite(v[i])) fail("nonfinite transformed original geometry");
            min[i] = std::min(min[i],v[i]); max[i] = std::max(max[i],v[i]);
        }
    }
};
struct Camera {
    Vec target{};
    float yaw{.65f}, elevation{.4f}, distance{}, radius{};
    void fit(const Bounds& bounds) {
        target = add(mul(bounds.min,.5f),mul(bounds.max,.5f));
        radius = length(sub(bounds.max,bounds.min))*.5f;
        if (!std::isfinite(radius) || radius <= 0.f) fail("original geometry has empty or invalid bounds");
        distance = radius*3.5f; yaw = .65f; elevation = .4f;
    }
    Vec eye() const { return add(target, mul({std::cos(elevation)*std::cos(yaw), std::cos(elevation)*std::sin(yaw),std::sin(elevation)},distance)); }
};
void self_check() {
    Entity e; e.scale = {1,1,1};
    auto close = [](Vec a, Vec b) { return length(sub(a,b)) < 1.e-4f; };
    e.angles = {90,0,0}; if (!close(point(transform(e),{1,0,0}),{0,1,0})) fail("pan check");
    e.angles = {0,90,0}; if (!close(point(transform(e),{1,0,0}),{0,0,1})) fail("tilt check");
    e.angles = {0,0,90}; if (!close(point(transform(e),{0,1,0}),{0,0,1})) fail("roll check");
    e.angles = {}; e.scale = {-2,3,4}; e.position = {5,6,7};
    if (!close(point(transform(e),{1,1,1}),{3,9,11})) fail("scale/translation check");
    const auto normal=normal_matrix(transform(e),e.scale);
    if (!close({normal[0],normal[4],normal[8]},{-.5f,1.f/3.f,.25f})) fail("inverse-transpose normal check");
    if (!close(point(view({10,0,0},{0,0,0}),{0,0,0}),{0,0,-10})) fail("view check");
    e.scale[0] = 0; bool rejected = false;
    try { (void)transform(e); } catch (const std::runtime_error&) { rejected = true; }
    if (!rejected) fail("singular transform check");
    std::cout << "Inspector transform/camera boundary checks passed.\n";
}

struct Window {
    SDL_Window* window{};
    SDL_GLContext context{};
    explicit Window(bool diagnostic = false) {
        if (diagnostic) sdl_check(SDL_SetHintWithPriority(SDL_HINT_VIDEO_WAYLAND_ALLOW_LIBDECOR,"0",SDL_HINT_OVERRIDE),
                                  "disable unused diagnostic Wayland client decorations");
        sdl_check(SDL_Init(SDL_INIT_VIDEO), "SDL video initialization");
        try {
            sdl_check(SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,3), "GL major version");
            sdl_check(SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,3), "GL minor version");
            sdl_check(SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE), "GL core profile");
            sdl_check(SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER,1), "GL double buffering");
            sdl_check(SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE,24), "GL depth buffer");
            // Compiler/FBO checks do not need a mapped desktop window or client decorations.
            const auto flags = diagnostic ? SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN | SDL_WINDOW_BORDERLESS :
                SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
            window = SDL_CreateWindow(diagnostic ? "SuperCan shader diagnostics (no original drawing)" :
                "SuperCan original assets — inspection camera (not gameplay)",diagnostic ? 16 : 1280,
                diagnostic ? 16 : 800,flags);
            if (!window) fail(std::string("SDL OpenGL window: ") + SDL_GetError());
            context = SDL_GL_CreateContext(window);
            if (!context) fail(std::string("OpenGL 3.3 core context required: ") + SDL_GetError());
            std::cout << "SDL video driver: " << SDL_GetCurrentVideoDriver() << '\n';
            GLint major{}, minor{}; glGetIntegerv(GL_MAJOR_VERSION,&major); glGetIntegerv(GL_MINOR_VERSION,&minor);
            if (major < 3 || (major == 3 && minor < 3)) fail("OpenGL 3.3 or newer required");
            std::cout << "GL " << glGetString(GL_VERSION) << "; renderer " << glGetString(GL_RENDERER) << '\n';
            if (!diagnostic && !SDL_GL_SetSwapInterval(1)) std::cerr << "Vsync unavailable: " << SDL_GetError() << '\n';
        } catch (...) { cleanup(); throw; }
    }
    void cleanup() { if (context) SDL_GL_DestroyContext(context); if (window) SDL_DestroyWindow(window); SDL_Quit(); }
    ~Window() { cleanup(); }
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
};
void gl_check(const char* operation) {
    const auto error = glGetError();
    if (error != GL_NO_ERROR) fail(std::string(operation)+": OpenGL error "+std::to_string(error));
}
GLuint shader(GLenum type, const char* source) {
    GLuint id = glCreateShader(type);
    if (!id) fail("OpenGL shader allocation failed");
    glShaderSource(id,1,&source,nullptr); glCompileShader(id);
    GLint okay{}; glGetShaderiv(id,GL_COMPILE_STATUS,&okay);
    if (!okay) {
        std::array<char,4096> log{}; glGetShaderInfoLog(id,static_cast<GLsizei>(log.size()),nullptr,log.data());
        glDeleteShader(id); fail(std::string("inspector shader compilation: ")+log.data());
    }
    return id;
}
// These modes share the inspector's context lifetime, never its inspection shaders.
void shader_metadata() {
    std::cout << "GL_VENDOR=" << glGetString(GL_VENDOR) << "\nGL_VERSION=" << glGetString(GL_VERSION)
              << "\nGL_RENDERER=" << glGetString(GL_RENDERER)
              << "\nGLSL_VERSION=" << glGetString(GL_SHADING_LANGUAGE_VERSION) << '\n';
    for (const auto& [name, token] : std::array<std::pair<const char*,GLenum>,7>{{
        {"vertex_uniform_components",GL_MAX_VERTEX_UNIFORM_COMPONENTS},
        {"fragment_uniform_components",GL_MAX_FRAGMENT_UNIFORM_COMPONENTS},
        {"vertex_attributes",GL_MAX_VERTEX_ATTRIBS},{"varying_components",GL_MAX_VARYING_COMPONENTS},
        {"vertex_texture_units",GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS},
        {"fragment_texture_units",GL_MAX_TEXTURE_IMAGE_UNITS},
        {"combined_texture_units",GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS}}}) {
        GLint value{}; glGetIntegerv(token,&value); std::cout << "GL_LIMIT " << name << '=' << value << '\n';
    }
    gl_check("query shader diagnostic context");
}
void payload_identity(std::string_view label, std::span<const std::uint8_t> bytes) {
    std::cout << label << " bytes=" << bytes.size() << " raw_hex=";
    constexpr char digits[]="0123456789abcdef";
    for (const auto byte : bytes) std::cout << digits[byte>>4] << digits[byte&15];
    std::cout << '\n';
}
std::string driver_log(GLuint object, bool program) {
    GLint size{};
    if (program) glGetProgramiv(object,GL_INFO_LOG_LENGTH,&size);
    else glGetShaderiv(object,GL_INFO_LOG_LENGTH,&size);
    if (size<=0) return {};
    std::string result(static_cast<std::size_t>(size),'\0'); GLsizei written{};
    if (program) glGetProgramInfoLog(object,size,&written,result.data());
    else glGetShaderInfoLog(object,size,&written,result.data());
    result.resize(static_cast<std::size_t>(std::max(written,0))); return result;
}
GLuint compile_diagnostic(const supercan::D3d9Glsl& lowered) {
    const GLuint id=glCreateShader(lowered.stage==supercan::D3d9Stage::vertex ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
    if (!id) fail("diagnostic shader allocation failed");
    try {
        const char* text=lowered.source.c_str(); glShaderSource(id,1,&text,nullptr); glCompileShader(id);
        GLint okay{}; glGetShaderiv(id,GL_COMPILE_STATUS,&okay);
        std::cout << "COMPILE status=" << okay << "\nLOG_BEGIN\n" << driver_log(id,false) << "\nLOG_END\n";
        if (!okay) { glDeleteShader(id); return 0; }
        return id;
    } catch (...) { glDeleteShader(id); throw; }
}
GLuint link_diagnostic(GLuint vertex, GLuint pixel) {
    const GLuint id=glCreateProgram(); if (!id) fail("diagnostic program allocation failed");
    try {
        glAttachShader(id,vertex); glAttachShader(id,pixel); glLinkProgram(id);
        GLint okay{}; glGetProgramiv(id,GL_LINK_STATUS,&okay);
        std::cout << "LINK status=" << okay << "\nLOG_BEGIN\n" << driver_log(id,true) << "\nLOG_END\n";
        if (!okay) { glDeleteProgram(id); return 0; }
        return id;
    } catch (...) { glDeleteProgram(id); throw; }
}
bool effect_gl_errors(std::string_view origin) {
    bool failed{};
    for (auto error=glGetError(); error!=GL_NO_ERROR; error=glGetError()) {
        failed=true;
        std::cout << "EFFECT_GL_ERROR origin=" << std::quoted(std::string(origin)) << " code=" << error << '\n';
    }
    return failed;
}
struct ShaderContext {
    std::vector<supercan::D3d9GlslSemanticMapping> semantics;
    std::vector<supercan::D3d9GlslBankDomain> banks;
    supercan::D3d9GlslContext get() const {
        return {{},semantics,banks,supercan::D3d9GlslClipConvention::d3d_zero_to_one,
                supercan::D3d9GlslFragmentConvention::gl_lower_left};
    }
};
ShaderContext compiler_context(const supercan::D3d9Shader& program) {
    ShaderContext result;
    const auto& root=program.streams.at(0);
    std::set<std::uint32_t> declared, inputs;
    for (const auto& instruction : program.instructions) if (instruction.stream==0) {
        if (instruction.opcode==31 && instruction.operand_count==2 && instruction.operands[1].reg.type==1)
            declared.insert(instruction.operands[1].reg.index);
        for (unsigned i=0; i<instruction.operand_count; ++i) {
            const auto& operand=instruction.operands[i];
            if (operand.role==supercan::D3d9OperandRole::source && operand.reg.type==1)
                inputs.insert(operand.reg.index);
        }
    }
    if (root.stage==supercan::D3d9Stage::vertex) for (const auto index : inputs) if (!declared.contains(index)) {
        if (index>255) fail("diagnostic-register vertex interface index exceeds semantic encoding");
        result.semantics.push_back({1,5,static_cast<std::uint8_t>(index),index,index,false});
        std::cout << "CONTEXT diagnostic-register-interface v" << index << " -> attribute " << index
                  << ", TEXCOORD" << index << "; NOT an original recovered vertex declaration\n";
    }
    for (const auto& table : program.constant_tables) if (table.stream==0)
        for (const auto& constant : table.constants) if (constant.register_set<3 && constant.register_count)
            result.banks.push_back({constant.register_set,constant.register_index,constant.register_count});
    std::cout << "CONTEXT clip=d3d-zero-to-one converted-to-GL fragment=GL-lower-left"
                 " sampler_dimensions=DCL/CTAB-only relative_domains=CTAB-only; no original draw\n";
    for (const auto& bank : result.banks)
        std::cout << "CONTEXT bank set=" << bank.register_set << " first=" << bank.first << " count=" << bank.count << '\n';
    return result;
}
void lowered_metadata(const supercan::D3d9Glsl& result) {
    for (const auto& binding : result.constants)
        std::cout << "CONSTANT set=" << binding.register_set << " first=" << binding.first << " count=" << binding.count
                  << " relative=" << binding.relative << " uniform=" << binding.uniform << " offset=" << binding.source_offset << '\n';
    for (const auto& binding : result.samplers)
        std::cout << "SAMPLER register=" << binding.index << " dimension=" << static_cast<int>(binding.dimension)
                  << " uniform=" << binding.uniform << " offset=" << binding.source_offset << '\n';
    for (const auto& binding : result.interfaces)
        std::cout << "INTERFACE name=" << binding.name << " input=" << binding.input << " attribute=" << binding.attribute
                  << " register_type=" << static_cast<unsigned>(binding.register_type) << " register=" << binding.register_index
                  << " usage=" << static_cast<unsigned>(binding.usage) << " usage_index=" << static_cast<unsigned>(binding.usage_index)
                  << " mask=" << static_cast<unsigned>(binding.mask) << " location=" << binding.location
                  << " centroid=" << binding.centroid << " offset=" << binding.source_offset << '\n';
    for (const auto& literal : result.literals) {
        std::cout << "DEF_LITERAL set=" << literal.register_set << " register=" << literal.index << " bits=";
        for (const auto bits : literal.bits) std::cout << bits << ',';
        std::cout << " offset=" << literal.source_offset << '\n';
    }
    for (const auto& required : result.required_values) {
        std::cout << "DRAW_REQUIRED_VALUE set=" << required.register_set << " register=" << required.index << " bits=";
        for (const auto bits : required.bits) std::cout << bits << ',';
        std::cout << " offset=" << required.source_offset << "; compiler-only supplies no value\n";
    }
    std::cout << "ARITHMETIC_QUALIFICATION partial_precision=" << result.partial_precision
              << "; GLSL hardware precision/NaN/denormal/zero behavior is not original D3D parity\n";
    std::cout << "GLSL_BEGIN\n" << result.source << "\nGLSL_END\n";
}
struct CompiledObject {
    GLuint shader{};
    supercan::D3d9Glsl lowered;
};
struct CompiledObjects {
    std::vector<CompiledObject> objects;
    ~CompiledObjects() { for (const auto& object : objects) if (object.shader) glDeleteShader(object.shader); }
};
struct EffectBinding {
    std::uint32_t object{supercan::effect_no_index};
    std::string prerequisite{"inherited/fixed-function shader binding"};
};
EffectBinding object_binding(const supercan::Effect& effect, std::uint32_t value_id,
                             supercan::EffectParameterType expected) {
    const auto& value=effect.values.at(value_id);
    if (effect.types.at(value.type).type!=expected || value.kind!=supercan::EffectValueKind::object)
        return {supercan::effect_no_index,"typed shader value requires runtime expression/array selection"};
    if (value.object_id>=effect.object_slots.size()) return {supercan::effect_no_index,"shader object slot unavailable"};
    const auto slot=effect.object_slots[value.object_id];
    if (slot==supercan::effect_no_index || effect.objects.at(slot).raw.empty())
        return {supercan::effect_no_index,"explicit null/fixed-function shader"};
    const auto& object=effect.objects.at(slot);
    if (object.program==supercan::effect_no_index)
        return {supercan::effect_no_index,"typed shader object has no GPU program"};
    const auto stage=effect.programs.at(object.program).streams.at(0).stage;
    if (stage!=(expected==supercan::EffectParameterType::vertex_shader ?
                supercan::D3d9Stage::vertex : supercan::D3d9Stage::pixel))
        return {supercan::effect_no_index,"typed shader slot requires CPU expression result or correct-stage object"};
    return {slot,{}};
}
EffectBinding state_binding(const supercan::Effect& effect, const supercan::EffectState& state,
                            supercan::EffectParameterType expected) {
    auto result=object_binding(effect,state.value,expected);
    for (const auto resource_id : state.resources) {
        const auto& resource=effect.resources.at(resource_id);
        if (resource.usage==supercan::EffectResourceUsage::array_selector)
            result={supercan::effect_no_index,"array-selector CPU result and persistent parameter values required"};
        else if (resource.usage==supercan::EffectResourceUsage::parameter) {
            if (resource.matching_symbols.size()!=1)
                result={supercan::effect_no_index,"ambiguous typed parameter reference requires runtime resolution"};
            else {
                const auto& symbol=effect.symbols.at(resource.matching_symbols.front());
                result=object_binding(effect,symbol.value,expected);
            }
        } else {
            const auto& object=effect.objects.at(resource.object);
            if (object.raw.empty()) result={supercan::effect_no_index,"explicit null/fixed-function shader replacement"};
            else if (object.program==supercan::effect_no_index)
                result={supercan::effect_no_index,"shader replacement has no root GPU program"};
            else {
                const auto stage=effect.programs.at(object.program).streams.at(0).stage;
                const bool matches=expected==supercan::EffectParameterType::vertex_shader ?
                    stage==supercan::D3d9Stage::vertex : stage==supercan::D3d9Stage::pixel;
                result=matches ? EffectBinding{resource.object,{}} :
                    EffectBinding{supercan::effect_no_index,"CPU expression result required for shader binding"};
            }
        }
        std::cout << "RESOLUTION state_offset=" << state.offset << " resource=" << resource_id
                  << " usage=" << static_cast<unsigned>(resource.usage) << " object=" << result.object
                  << " prerequisite=" << result.prerequisite << '\n';
    }
    return result;
}
bool compatible_pair(const supercan::D3d9Glsl& vertex, const supercan::D3d9Glsl& pixel) {
    for (const auto& input : pixel.interfaces) if (input.input && !input.attribute) {
        const auto output=std::find_if(vertex.interfaces.begin(),vertex.interfaces.end(),[&](const auto& candidate) {
            return !candidate.input && candidate.usage==input.usage && candidate.usage_index==input.usage_index &&
                   candidate.name==input.name && (candidate.mask&input.mask)==input.mask;
        });
        if (output==vertex.interfaces.end()) return false;
    }
    return true;
}
int compile_effect_file(const supercan::ResourceData& data) {
    const auto effect=supercan::load_effect(data.bytes);
    std::cout << "COMPILER_ONLY origin=" << std::quoted(data.origin)
              << "; immutable FXO, no original draws, no live constant/texture/state fabrication\n";
    payload_identity("FXO_IDENTITY",data.bytes);
    CompiledObjects compiled; compiled.objects.resize(effect.objects.size());
    unsigned gpu_objects{}, failures{}, links{};
    for (std::size_t i=0; i<effect.objects.size(); ++i) {
        const auto& object=effect.objects[i];
        if (object.program==supercan::effect_no_index) continue;
        const auto& program=effect.programs.at(object.program); const auto& root=program.streams.at(0);
        if (root.stage!=supercan::D3d9Stage::vertex && root.stage!=supercan::D3d9Stage::pixel) continue;
        ++gpu_objects;
        std::cout << "GPU_OBJECT assignment=" << i << " slot=" << object.object_id << " fxo_offset=" << object.offset
                  << " version_token=" << root.version_token << " profile="
                  << (root.stage==supercan::D3d9Stage::vertex ? "vs_" : "ps_")
                  << static_cast<unsigned>(root.major) << '_' << static_cast<unsigned>(root.minor) << '\n';
        payload_identity("GPU_PAYLOAD_IDENTITY",object.raw);
        try {
            const auto context=compiler_context(program);
            auto& result=compiled.objects[i]; result.lowered=supercan::lower_d3d9_glsl(program,context.get());
            lowered_metadata(result.lowered); result.shader=compile_diagnostic(result.lowered);
            if (!result.shader) ++failures;
        } catch (const std::exception& error) {
            ++failures; std::cout << "LOWERING_PREREQUISITE_OR_ERROR " << error.what() << '\n';
        }
    }
    for (const auto& technique : effect.techniques) for (const auto& pass : technique.passes) {
        std::cout << "PASS technique=" << std::quoted(std::string(technique.name.text))
                  << " pass=" << std::quoted(std::string(pass.name.text)) << " offset=" << pass.offset << '\n';
        EffectBinding vertex, pixel;
        for (const auto state_id : pass.states) {
            const auto& state=effect.states.at(state_id);
            std::cout << "ORDERED_STATE id=" << state_id << " offset=" << state.offset << " operation=" << state.operation
                      << " name=" << state.operation_name << " index=" << state.index
                      << " type=" << state.type << " value=" << state.value << '\n';
            if (state.operation_name=="Vertexshader")
                vertex=state_binding(effect,state,supercan::EffectParameterType::vertex_shader);
            if (state.operation_name=="Pixelshader")
                pixel=state_binding(effect,state,supercan::EffectParameterType::pixel_shader);
        }
        if (vertex.object==supercan::effect_no_index || pixel.object==supercan::effect_no_index) {
            std::cout << "NO_ORIGINAL_LINK vertex=" << vertex.prerequisite << " pixel=" << pixel.prerequisite
                      << "; pixel-only root compilation is valid, no generic partner supplied\n"; continue;
        }
        const auto& vs=compiled.objects.at(vertex.object); const auto& ps=compiled.objects.at(pixel.object);
        if (!vs.shader || !ps.shader) { std::cout << "NO_ORIGINAL_LINK root GPU compilation unavailable\n"; continue; }
        if (!compatible_pair(vs.lowered,ps.lowered)) {
            ++failures; std::cout << "NO_ORIGINAL_LINK authored interfaces are incompatible/incomplete\n"; continue;
        }
        std::cout << "AUTHORED_PAIR vertex_assignment=" << vertex.object << " pixel_assignment=" << pixel.object << '\n';
        const auto id=link_diagnostic(vs.shader,ps.shader);
        if (id) { ++links; glDeleteProgram(id); } else ++failures;
    }
    if (effect_gl_errors(data.origin)) ++failures;
    std::cout << "SUMMARY root_GPU_objects=" << gpu_objects << " authored_links=" << links << " failures=" << failures
              << "\nDRAW_PREREQUISITES original declaration, selected material/technique/caps, persistent CPU/PRES banks,"
                 " per-draw producer values, sampler resources/state, targets/viewport/inherited fixed-function state;"
                 " compilation is not original numeric or rendering parity\n";
    return failures ? 1 : 0;
}
int compile_effect(const Options& config) {
    Window window(true); shader_metadata();
    std::unique_ptr<supercan::Resources> resources;
    if (!config.assets.empty()) resources=std::make_unique<supercan::Resources>(config.assets,archive_order);
    std::size_t failed{};
    std::cout << "COMPILER_BATCH requested=" << config.compile_effects.size() << " SDL_GL_contexts=1\n";
    for (const auto& name : config.compile_effects) {
        std::cout << "EFFECT_BEGIN name=" << std::quoted(name) << '\n';
        int result=1;
        try {
            supercan::ResourceData data;
            if (resources) data=resources->get(name);
            else { data.origin=name; data.bytes=supercan::read_asset_file(name); }
            result=compile_effect_file(data);
        } catch (const std::exception& error) {
            std::cout << "EFFECT_ERROR name=" << std::quoted(name) << " reason=" << std::quoted(error.what()) << '\n';
        }
        // Includes exception and per-file GL-object destruction paths; never carry an error to the next FXO.
        if (effect_gl_errors(name)) result=1;
        if (result) ++failed;
        std::cout << "EFFECT_END name=" << std::quoted(name) << " status=" << result << '\n';
    }
    std::cout << "BATCH_SUMMARY requested=" << config.compile_effects.size()
              << " attempted=" << config.compile_effects.size() << " failed_effects=" << failed
              << " SDL_GL_contexts=1\n" << std::flush;
    return failed ? 1 : 0;
}
using ShaderBytes = std::vector<std::uint8_t>;
void shader_word(ShaderBytes& bytes, std::uint32_t value) {
    for (unsigned i=0; i<4; ++i) bytes.push_back(static_cast<std::uint8_t>(value>>(i*8)));
}
std::uint32_t shader_register(unsigned type, unsigned index, std::uint32_t fields) {
    return 0x80000000u | ((type&7u)<<28) | ((type&24u)<<8) | index | fields;
}
std::uint32_t shader_dst(unsigned type, unsigned index=0, unsigned mask=15) {
    return shader_register(type,index,mask<<16);
}
std::uint32_t shader_src(unsigned type, unsigned index=0, unsigned swizzle=0xe4, unsigned modifier=0) {
    return shader_register(type,index,(swizzle<<16)|(modifier<<24));
}
void shader_instruction(ShaderBytes& bytes, unsigned major, unsigned opcode,
                        std::initializer_list<std::uint32_t> operands, std::uint32_t flags=0) {
    shader_word(bytes,opcode|flags|(major>=2 ? static_cast<std::uint32_t>(operands.size())<<24 : 0));
    for (const auto operand : operands) shader_word(bytes,operand);
}
void shader_def(ShaderBytes& bytes, unsigned major, unsigned index, std::array<float,4> value) {
    shader_instruction(bytes,major,81,{shader_dst(2,index),std::bit_cast<std::uint32_t>(value[0]),
        std::bit_cast<std::uint32_t>(value[1]),std::bit_cast<std::uint32_t>(value[2]),std::bit_cast<std::uint32_t>(value[3])});
}
ShaderBytes owned_vertex(bool relative) {
    ShaderBytes bytes; shader_word(bytes,0xfffe0200);
    shader_instruction(bytes,2,31,{0x80000000,shader_dst(1)});
    shader_instruction(bytes,2,1,{shader_dst(4),shader_src(1)});
    if (relative) {
        shader_instruction(bytes,2,46,{shader_dst(3,0,1),shader_src(2,2,0)});
        shader_instruction(bytes,2,1,{shader_dst(6),shader_src(2)|0x2000,shader_src(3,0,0)});
    } else {
        shader_instruction(bytes,2,31,{0x80000005,shader_dst(1,1)});
        shader_instruction(bytes,2,1,{shader_dst(6),shader_src(1,1)});
    }
    shader_word(bytes,0xffff); return bytes;
}
ShaderBytes owned_control_pixel(bool branch) {
    ShaderBytes bytes; shader_word(bytes,0xffff0300);
    shader_instruction(bytes,3,31,{0x80000005,shader_dst(1)});
    shader_def(bytes,3,0,{.25f,.5f,.75f,1});
    shader_def(bytes,3,1,{1,0,.125f,0});
    shader_instruction(bytes,3,47,{shader_dst(14),branch ? 1u : 0u});
    shader_instruction(bytes,3,1,{shader_dst(0),shader_src(1)});
    shader_instruction(bytes,3,94,{shader_dst(19),shader_src(2,1,0),shader_src(2,1,0x55)},1u<<16);
    shader_instruction(bytes,3,1,{shader_dst(0,0,1),shader_src(19,0,0),shader_src(2,0,0)},1u<<28);
    shader_instruction(bytes,3,1,{shader_dst(0,0,2),shader_src(19,0,0,13),shader_src(2,1,0)},1u<<28);
    shader_instruction(bytes,3,40,{shader_src(14,0,0)});
    shader_instruction(bytes,3,1,{shader_dst(0,0,4),shader_src(2,0,0xaa)});
    shader_instruction(bytes,3,43,{});
    shader_instruction(bytes,3,1,{shader_dst(8),shader_src(0)});
    shader_word(bytes,0xffff); return bytes;
}
ShaderBytes owned_coissue_pixel() {
    ShaderBytes bytes; shader_word(bytes,0xffff0101);
    shader_def(bytes,1,0,{.25f,.5f,.75f,.125f});
    shader_def(bytes,1,1,{0,0,0,.75f});
    shader_instruction(bytes,1,1,{shader_dst(0),shader_src(2)});
    shader_instruction(bytes,1,1,{shader_dst(0,0,7),shader_src(2,1,0xff)});
    shader_instruction(bytes,1,1,{shader_dst(0,0,8),shader_src(0,0,0)},1u<<30);
    shader_word(bytes,0xffff); return bytes;
}
ShaderBytes owned_texture_pixel(unsigned control) {
    ShaderBytes bytes; shader_word(bytes,0xffff0300);
    shader_instruction(bytes,3,31,{0x80000005,shader_dst(1)});
    shader_instruction(bytes,3,31,{0x90000000,shader_dst(10)});
    shader_instruction(bytes,3,66,{shader_dst(0),shader_src(1),shader_src(10)},control<<16);
    shader_instruction(bytes,3,1,{shader_dst(8),shader_src(0)});
    shader_word(bytes,0xffff); return bytes;
}
ShaderBytes owned_packed_vertex() {
    ShaderBytes bytes; shader_word(bytes,0xfffe0300);
    shader_instruction(bytes,3,31,{0x80000000,shader_dst(1)});
    shader_instruction(bytes,3,31,{0x80000003,shader_dst(6,0,7)}); // NORMAL0.xyz
    shader_instruction(bytes,3,31,{0x80000001,shader_dst(6,0,8)}); // BLENDWEIGHT0.w
    shader_instruction(bytes,3,31,{0x80000000,shader_dst(6,1)});
    shader_def(bytes,3,0,{.25f,.5f,.75f,1});
    shader_instruction(bytes,3,1,{shader_dst(6,1),shader_src(1)});
    shader_instruction(bytes,3,1,{shader_dst(6),shader_src(2)});
    shader_word(bytes,0xffff); return bytes;
}
ShaderBytes owned_packed_pixel() {
    ShaderBytes bytes; shader_word(bytes,0xffff0300);
    shader_instruction(bytes,3,31,{0x80000003,shader_dst(1,0,7)});
    shader_instruction(bytes,3,31,{0x80000001,shader_dst(1,0,8)});
    shader_instruction(bytes,3,1,{shader_dst(8),shader_src(1)});
    shader_word(bytes,0xffff); return bytes;
}
ShaderBytes owned_color_vertex(bool attribute) {
    ShaderBytes bytes; shader_word(bytes,0xfffe0200);
    shader_instruction(bytes,2,31,{0x80000000,shader_dst(1)});
    if (attribute) shader_instruction(bytes,2,31,{0x8000000a,shader_dst(1,1)});
    else shader_def(bytes,2,0,{.2f,.4f,.6f,1});
    shader_instruction(bytes,2,1,{shader_dst(4),shader_src(1)});
    shader_instruction(bytes,2,1,{shader_dst(5),shader_src(attribute ? 1u : 2u,attribute ? 1u : 0u)});
    shader_word(bytes,0xffff); return bytes;
}
ShaderBytes owned_color_pixel(bool edge) {
    ShaderBytes bytes; shader_word(bytes,0xffff0200);
    // SM2 v0's register class implies COLOR0; no explicit centroid modifier.
    shader_instruction(bytes,2,31,{0x80000000,shader_dst(1)});
    if (edge) {
        shader_def(bytes,2,0,{0,1,0,1}); shader_def(bytes,2,1,{1,0,0,1});
        shader_instruction(bytes,2,88,{shader_dst(0),shader_src(1,0,0),shader_src(2),shader_src(2,1)});
        shader_instruction(bytes,2,1,{shader_dst(8),shader_src(0)});
    } else shader_instruction(bytes,2,1,{shader_dst(8),shader_src(1)});
    shader_word(bytes,0xffff); return bytes;
}
struct OwnedShaderGpu {
    GLuint framebuffer{}, color{}, texture{}, vao{}, vertices{}, program{}, vertex_shader{}, pixel_shader{};
    GLuint multisample_framebuffer{}, multisample_color{};
    ~OwnedShaderGpu() {
        if (program) glDeleteProgram(program);
        if (vertex_shader) glDeleteShader(vertex_shader);
        if (pixel_shader) glDeleteShader(pixel_shader);
        glDeleteBuffers(1,&vertices); glDeleteVertexArrays(1,&vao);
        glDeleteTextures(1,&texture); glDeleteTextures(1,&color); glDeleteFramebuffers(1,&framebuffer);
        glDeleteRenderbuffers(1,&multisample_color); glDeleteFramebuffers(1,&multisample_framebuffer);
    }
};
void owned_constants(GLuint program, const supercan::D3d9Glsl& vertex, float index) {
    const std::array<std::array<float,4>,3> bank{{{.125f,.125f,.125f,1},{.9f,.5f,.2f,1},{index,0,0,0}}};
    for (const auto& binding : vertex.constants) {
        if (binding.register_set!=2 || binding.first>bank.size() || binding.count>bank.size()-binding.first)
            fail("owned check encountered an unauthored constant requirement");
        const auto location=glGetUniformLocation(program,binding.uniform.c_str());
        if (location<0) fail("owned relative constant uniform inactive/missing");
        glUniform4fv(location,static_cast<GLsizei>(binding.count),bank[binding.first].data());
    }
}
void owned_pixel_case(std::string_view label, const ShaderBytes& vs_bytes, const ShaderBytes& ps_bytes,
                      bool relative, float index, const std::array<float,4>& expected) {
    std::cout << "OWNED_CASE " << label << '\n';
    payload_identity("OWNED_VERTEX_BYTECODE",vs_bytes); payload_identity("OWNED_PIXEL_BYTECODE",ps_bytes);
    const auto vs=supercan::load_d3d9_shader(vs_bytes), ps=supercan::load_d3d9_shader(ps_bytes);
    const std::array<supercan::D3d9GlslBankDomain,1> banks{{{2,0,3}}};
    supercan::D3d9GlslContext context{{},{},relative ? std::span<const supercan::D3d9GlslBankDomain>(banks) :
        std::span<const supercan::D3d9GlslBankDomain>{},supercan::D3d9GlslClipConvention::d3d_zero_to_one,
        supercan::D3d9GlslFragmentConvention::gl_lower_left};
    std::cout << "OWNED_CONTEXT clip=D3D-to-GL fragment=GL-lower-left"
              << (relative ? " relative_FLOAT4_domain=[0,3)\n" : " no-relative-domain\n");
    const auto vertex=supercan::lower_d3d9_glsl(vs,context), pixel=supercan::lower_d3d9_glsl(ps,context);
    lowered_metadata(vertex); lowered_metadata(pixel);
    OwnedShaderGpu gpu;
    gpu.vertex_shader=compile_diagnostic(vertex); gpu.pixel_shader=compile_diagnostic(pixel);
    if (!gpu.vertex_shader || !gpu.pixel_shader) fail("owned shader compilation failed");
    gpu.program=link_diagnostic(gpu.vertex_shader,gpu.pixel_shader);
    if (!gpu.program) fail("owned shader linkage failed");
    glUseProgram(gpu.program); if (relative) owned_constants(gpu.program,vertex,index);
    // Owned full-screen triangle and doubled UVs/w=2 make projection visibly observable.
    constexpr std::array<float,24> vertices{
        -1,-1,.5f,1, 0,0,0,2, 3,-1,.5f,1, 4,0,0,2, -1,3,.5f,1, 0,4,0,2};
    glGenVertexArrays(1,&gpu.vao); glBindVertexArray(gpu.vao);
    glGenBuffers(1,&gpu.vertices); glBindBuffer(GL_ARRAY_BUFFER,gpu.vertices);
    glBufferData(GL_ARRAY_BUFFER,sizeof(vertices),vertices.data(),GL_STATIC_DRAW);
    for (const auto& input : vertex.interfaces) if (input.input && input.attribute) {
        if (input.register_index>1) fail("owned geometry lacks required vertex input");
        glEnableVertexAttribArray(input.location);
        glVertexAttribPointer(input.location,4,GL_FLOAT,GL_FALSE,8*sizeof(float),
            reinterpret_cast<const void*>(static_cast<std::uintptr_t>(input.register_index*4*sizeof(float))));
    }
    glGenTextures(1,&gpu.color); glBindTexture(GL_TEXTURE_2D,gpu.color);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,4,4,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glGenFramebuffers(1,&gpu.framebuffer); glBindFramebuffer(GL_FRAMEBUFFER,gpu.framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,gpu.color,0);
    glDrawBuffer(GL_COLOR_ATTACHMENT0); glReadBuffer(GL_COLOR_ATTACHMENT0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) fail("owned framebuffer incomplete");
    glActiveTexture(GL_TEXTURE0); glGenTextures(1,&gpu.texture); glBindTexture(GL_TEXTURE_2D,gpu.texture);
    std::array<std::uint8_t,64> base{};
    for (unsigned y=0; y<4; ++y) for (unsigned x=0; x<4; ++x) {
        base[(y*4+x)*4+(x<2 ? 0 : 1)]=255; base[(y*4+x)*4+3]=255;
    }
    constexpr std::array<std::uint8_t,16> mip1{0,0,255,255,0,0,255,255,0,0,255,255,0,0,255,255};
    constexpr std::array<std::uint8_t,4> mip2{255,255,255,255};
    glPixelStorei(GL_UNPACK_ALIGNMENT,1);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,4,4,0,GL_RGBA,GL_UNSIGNED_BYTE,base.data());
    glTexImage2D(GL_TEXTURE_2D,1,GL_RGBA8,2,2,0,GL_RGBA,GL_UNSIGNED_BYTE,mip1.data());
    glTexImage2D(GL_TEXTURE_2D,2,GL_RGBA8,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,mip2.data());
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_BASE_LEVEL,0); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAX_LEVEL,2);
    for (const auto& sampler : pixel.samplers) {
        if (sampler.index!=0 || sampler.dimension!=supercan::D3d9SamplerDimension::texture2d)
            fail("owned texture dimension/register mismatch");
        const auto location=glGetUniformLocation(gpu.program,sampler.uniform.c_str());
        if (location<0) fail("owned sampler uniform unavailable");
        glUniform1i(location,0);
    }
    glViewport(0,0,4,4); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DITHER); glDisable(GL_FRAMEBUFFER_SRGB);
    glDisable(GL_MULTISAMPLE); glDisable(GL_RASTERIZER_DISCARD);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glDepthMask(GL_TRUE);
    glClearColor(0,0,0,0); glClear(GL_COLOR_BUFFER_BIT); glDrawArrays(GL_TRIANGLES,0,3);
    std::array<std::uint8_t,4> actual{}; glPixelStorei(GL_PACK_ALIGNMENT,1);
    glReadPixels(1,1,1,1,GL_RGBA,GL_UNSIGNED_BYTE,actual.data()); gl_check("owned shader draw/readback");
    GLint program{}, framebuffer{}; std::array<GLint,4> viewport{};
    glGetIntegerv(GL_CURRENT_PROGRAM,&program); glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&framebuffer);
    glGetIntegerv(GL_VIEWPORT,viewport.data());
    if (static_cast<GLuint>(program)!=gpu.program || static_cast<GLuint>(framebuffer)!=gpu.framebuffer ||
        viewport!=std::array<GLint,4>{0,0,4,4} || glIsEnabled(GL_BLEND) || glIsEnabled(GL_DEPTH_TEST) ||
        glIsEnabled(GL_CULL_FACE) || glIsEnabled(GL_SCISSOR_TEST) || glIsEnabled(GL_FRAMEBUFFER_SRGB) ||
        glIsEnabled(GL_RASTERIZER_DISCARD)) fail("owned draw state mismatch");
    GLboolean depth_write{}; std::array<GLboolean,4> color_write{};
    glGetBooleanv(GL_DEPTH_WRITEMASK,&depth_write); glGetBooleanv(GL_COLOR_WRITEMASK,color_write.data());
    GLint texture{}, min_filter{}, mag_filter{}, max_level{};
    glGetIntegerv(GL_TEXTURE_BINDING_2D,&texture);
    glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,&min_filter);
    glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,&mag_filter);
    glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_MAX_LEVEL,&max_level);
    if (!depth_write || color_write!=std::array<GLboolean,4>{GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE} ||
        glIsEnabled(GL_DITHER) || glIsEnabled(GL_MULTISAMPLE) || static_cast<GLuint>(texture)!=gpu.texture ||
        min_filter!=GL_NEAREST_MIPMAP_NEAREST || mag_filter!=GL_NEAREST || max_level!=2)
        fail("owned write-mask/texture/mipmap state mismatch");
    gl_check("query owned draw state");
    for (unsigned lane=0; lane<4; ++lane) {
        const int wanted=static_cast<int>(std::lround(expected[lane]*255));
        std::cout << "PIXEL lane=" << lane << " actual=" << static_cast<unsigned>(actual[lane]) << " expected=" << wanted << '\n';
        if (std::abs(static_cast<int>(actual[lane])-wanted)>1) fail("owned shader pixel mismatch: "+std::string(label));
    }
    glBindFramebuffer(GL_FRAMEBUFFER,0); glBindVertexArray(0); glUseProgram(0);
    std::cout << "OWNED_CASE_PASS " << label << "; actual RGBA8 pixel and GL state, tolerance=1 code value\n";
}
void owned_centroid_case() {
    constexpr std::string_view label="SM2-implicit-COLOR0-centroid-multisample-edge";
    std::cout << "OWNED_CASE " << label << '\n';
    const auto vs_bytes=owned_color_vertex(true), ps_bytes=owned_color_pixel(true);
    payload_identity("OWNED_VERTEX_BYTECODE",vs_bytes); payload_identity("OWNED_PIXEL_BYTECODE",ps_bytes);
    const auto vs=supercan::load_d3d9_shader(vs_bytes), ps=supercan::load_d3d9_shader(ps_bytes);
    const supercan::D3d9GlslContext context{{},{},{},supercan::D3d9GlslClipConvention::d3d_zero_to_one,
        supercan::D3d9GlslFragmentConvention::gl_lower_left};
    const auto vertex=supercan::lower_d3d9_glsl(vs,context), pixel=supercan::lower_d3d9_glsl(ps,context);
    lowered_metadata(vertex); lowered_metadata(pixel);
    OwnedShaderGpu gpu;
    gpu.vertex_shader=compile_diagnostic(vertex); gpu.pixel_shader=compile_diagnostic(pixel);
    if (!gpu.vertex_shader || !gpu.pixel_shader) fail("owned centroid shader compilation failed");
    gpu.program=link_diagnostic(gpu.vertex_shader,gpu.pixel_shader);
    if (!gpu.program) fail("owned centroid shader linkage failed");
    glGenRenderbuffers(1,&gpu.multisample_color); glBindRenderbuffer(GL_RENDERBUFFER,gpu.multisample_color);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER,4,GL_RGBA8,4,4);
    glGenFramebuffers(1,&gpu.multisample_framebuffer); glBindFramebuffer(GL_FRAMEBUFFER,gpu.multisample_framebuffer);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_RENDERBUFFER,gpu.multisample_color);
    glDrawBuffer(GL_COLOR_ATTACHMENT0); glReadBuffer(GL_COLOR_ATTACHMENT0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) fail("owned multisample framebuffer incomplete");
    GLint samples{}; glGetIntegerv(GL_SAMPLES,&samples);
    if (samples<2) fail("owned centroid check requires real multisample coverage");
    std::vector<std::array<GLfloat,2>> positions(static_cast<std::size_t>(samples));
    GLfloat minimum=1, maximum=0;
    for (GLint i=0; i<samples; ++i) {
        glGetMultisamplefv(GL_SAMPLE_POSITION,static_cast<GLuint>(i),positions[static_cast<std::size_t>(i)].data());
        const auto& position=positions[static_cast<std::size_t>(i)];
        minimum=std::min(minimum,position[0]); maximum=std::max(maximum,position[0]);
        std::cout << "OWNED_SAMPLE index=" << i << " x=" << position[0] << " y=" << position[1] << '\n';
    }
    const bool left=minimum<.5f;
    if (!left && maximum<=.5f) fail("owned sample locations cannot expose centroid versus center interpolation");
    const float edge_fraction=((left ? minimum : maximum)+.5f)*.5f;
    const float edge=1+edge_fraction, edge_clip=edge*.5f-1;
    const float x0=left ? -1.f : edge_clip, x1=left ? edge_clip : 1.f;
    const float color0=left ? edge : 0.f, color1=left ? 0.f : 4-edge;
    // COLOR.x is positive inside the covered primitive and negative at the tested pixel center.
    const std::array<float,48> vertices{
        x0,-1,.5f,1, color0,0,0,0, x1,-1,.5f,1, color1,0,0,0, x1,1,.5f,1, color1,0,0,0,
        x0,-1,.5f,1, color0,0,0,0, x1,1,.5f,1, color1,0,0,0, x0,1,.5f,1, color0,0,0,0};
    unsigned covered{};
    for (const auto& position : positions) if (left ? position[0]<edge_fraction : position[0]>edge_fraction) ++covered;
    if (!covered) fail("owned centroid geometry covers no samples");
    std::cout << "OWNED_GEOMETRY edge_window_x=" << edge << " interior=" << (left ? "left" : "right")
              << " covered_samples=" << covered << '/' << samples
              << " pixel_center_COLOR_x=" << (left ? edge-1.5f : 1.5f-edge) << '\n';
    glUseProgram(gpu.program); glGenVertexArrays(1,&gpu.vao); glBindVertexArray(gpu.vao);
    glGenBuffers(1,&gpu.vertices); glBindBuffer(GL_ARRAY_BUFFER,gpu.vertices);
    glBufferData(GL_ARRAY_BUFFER,sizeof(vertices),vertices.data(),GL_STATIC_DRAW);
    for (const auto& input : vertex.interfaces) if (input.input && input.attribute) {
        if (input.register_index>1) fail("owned centroid geometry lacks required vertex input");
        glEnableVertexAttribArray(input.location);
        glVertexAttribPointer(input.location,4,GL_FLOAT,GL_FALSE,8*sizeof(float),
            reinterpret_cast<const void*>(static_cast<std::uintptr_t>(input.register_index*4*sizeof(float))));
    }
    glViewport(0,0,4,4); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DITHER); glDisable(GL_FRAMEBUFFER_SRGB);
    glDisable(GL_RASTERIZER_DISCARD); glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE); glDisable(GL_SAMPLE_ALPHA_TO_ONE);
    glDisable(GL_SAMPLE_COVERAGE); glDisable(GL_SAMPLE_MASK); glEnable(GL_MULTISAMPLE);
    glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glDepthMask(GL_TRUE);
    glClearColor(0,0,0,0); glClear(GL_COLOR_BUFFER_BIT); glDrawArrays(GL_TRIANGLES,0,6);
    GLint active_program{}, framebuffer{}; std::array<GLint,4> viewport{}; std::array<GLboolean,4> color_write{};
    glGetIntegerv(GL_CURRENT_PROGRAM,&active_program); glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&framebuffer);
    glGetIntegerv(GL_VIEWPORT,viewport.data()); glGetBooleanv(GL_COLOR_WRITEMASK,color_write.data());
    if (static_cast<GLuint>(active_program)!=gpu.program || static_cast<GLuint>(framebuffer)!=gpu.multisample_framebuffer ||
        viewport!=std::array<GLint,4>{0,0,4,4} || !glIsEnabled(GL_MULTISAMPLE) || glIsEnabled(GL_BLEND) ||
        glIsEnabled(GL_DEPTH_TEST) || glIsEnabled(GL_CULL_FACE) || glIsEnabled(GL_SCISSOR_TEST) ||
        glIsEnabled(GL_FRAMEBUFFER_SRGB) || glIsEnabled(GL_SAMPLE_COVERAGE) || glIsEnabled(GL_SAMPLE_MASK) ||
        glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE) || glIsEnabled(GL_SAMPLE_ALPHA_TO_ONE) ||
        color_write!=std::array<GLboolean,4>{GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE})
        fail("owned centroid multisample draw state mismatch");
    glGenTextures(1,&gpu.color); glBindTexture(GL_TEXTURE_2D,gpu.color);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,4,4,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glGenFramebuffers(1,&gpu.framebuffer); glBindFramebuffer(GL_DRAW_FRAMEBUFFER,gpu.framebuffer);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,gpu.color,0);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) fail("owned centroid resolve framebuffer incomplete");
    glBindFramebuffer(GL_READ_FRAMEBUFFER,gpu.multisample_framebuffer); glReadBuffer(GL_COLOR_ATTACHMENT0);
    glBlitFramebuffer(0,0,4,4,0,0,4,4,GL_COLOR_BUFFER_BIT,GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER,gpu.framebuffer); glReadBuffer(GL_COLOR_ATTACHMENT0);
    std::array<std::uint8_t,4> actual{}; glPixelStorei(GL_PACK_ALIGNMENT,1);
    glReadPixels(1,1,1,1,GL_RGBA,GL_UNSIGNED_BYTE,actual.data()); gl_check("owned centroid multisample draw/resolve/readback");
    const int coverage=static_cast<int>(std::lround(static_cast<double>(covered)*255/samples));
    const std::array<int,4> expected{0,coverage,0,coverage};
    for (unsigned lane=0; lane<4; ++lane) {
        std::cout << "PIXEL lane=" << lane << " actual=" << static_cast<unsigned>(actual[lane]) << " expected=" << expected[lane] << '\n';
        if (std::abs(static_cast<int>(actual[lane])-expected[lane])>1) fail("owned implicit COLOR centroid pixel mismatch");
    }
    glBindFramebuffer(GL_FRAMEBUFFER,0); glBindVertexArray(0); glUseProgram(0); glDisable(GL_MULTISAMPLE);
    std::cout << "OWNED_CASE_PASS " << label << "; actual multisample edge RGBA8 resolve and GL state\n";
}
int shader_self_check() {
    Window window(true); shader_metadata();
    std::cout << "OWNED_SYNTHETIC_ONLY authored bytecode/fullscreen triangle/FLOAT4 bank/texture mip chain/"
                 "4x4 RGBA8 framebuffer/state; no original game shader execution or numeric parity claim\n";
    const auto relative=owned_vertex(true), textured=owned_vertex(false);
    owned_pixel_case("predicate-true/inverted-false/control-true/masks/relative-index1",
        relative,owned_control_pixel(true),true,1,{.25f,.5f,.75f,1});
    owned_pixel_case("control-false/relative-index0",relative,owned_control_pixel(false),true,0,{.25f,.125f,.125f,1});
    owned_pixel_case("SM1-coissue-read-before-parallel-write",textured,owned_coissue_pixel(),false,0,{.75f,.75f,.75f,.25f});
    owned_pixel_case("TEX-projected-coordinate",textured,owned_texture_pixel(1),false,0,{1,0,0,1});
    owned_pixel_case("TEX-bias-authored-mip2",textured,owned_texture_pixel(2),false,0,{1,1,1,1});
    owned_pixel_case("SM3-packed-NORMAL0.xyz-BLENDWEIGHT0.w",owned_packed_vertex(),owned_packed_pixel(),
        false,0,{.25f,.5f,.75f,1});
    owned_pixel_case("SM2-implicit-COLOR0-linkage",owned_color_vertex(false),owned_color_pixel(false),
        false,0,{.2f,.4f,.6f,1});
    owned_centroid_case();
    std::cout << "OWNED_SHADER_SELF_CHECK_PASS cases=8; no original draw fallback\n" << std::flush;
    return 0;
}
struct GpuMesh { GLuint vao{}, vertices{}, indices{}, texture{}; GLsizei count{}; float opacity{1}; };
struct GpuModel { std::vector<GpuMesh> meshes; Bounds bounds; bool sprite{}; };
struct Gpu {
    GLuint program{};
    GLint matrix{}, normal{}, textured{}, opacity{};
    std::map<std::string,GpuModel> models;
    std::map<std::string,GLuint> textures;
    std::map<std::string,GpuModel*,ResourceNameLess> model_names;
    std::map<std::string,GLuint,ResourceNameLess> texture_names;
    Gpu() {
        constexpr const char* vertex = R"(#version 330 core
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
uniform mat4 uMatrix;
uniform mat3 uNormal;
out vec3 n;
out vec2 texcoord;
void main() { gl_Position=uMatrix*vec4(position,1); n=uNormal*normal; texcoord=uv; }
)";
        constexpr const char* fragment = R"(#version 330 core
in vec3 n;
in vec2 texcoord;
uniform sampler2D skin;
uniform bool textured;
uniform float opacity;
out vec4 color;
void main() {
    vec4 base=textured ? texture(skin,texcoord) : vec4(.72,.74,.77,1);
    // ponytail: inspector cutout lighting; original multipass materials are not recovered.
    if (base.a < .5) discard;
    float light=.36+.64*abs(dot(normalize(n),normalize(vec3(.4,.3,.85))));
    color=vec4(base.rgb*light,opacity);
}
)";
        GLuint vs = shader(GL_VERTEX_SHADER,vertex), fs{};
        try {
            fs = shader(GL_FRAGMENT_SHADER,fragment); program = glCreateProgram();
            if (!program) fail("OpenGL program allocation failed");
            glAttachShader(program,vs); glAttachShader(program,fs); glLinkProgram(program);
            GLint okay{}; glGetProgramiv(program,GL_LINK_STATUS,&okay);
            if (!okay) {
                std::array<char,4096> log{}; glGetProgramInfoLog(program,static_cast<GLsizei>(log.size()),nullptr,log.data());
                fail(std::string("inspector shader link: ")+log.data());
            }
            matrix=glGetUniformLocation(program,"uMatrix"); normal=glGetUniformLocation(program,"uNormal");
            textured=glGetUniformLocation(program,"textured"); opacity=glGetUniformLocation(program,"opacity");
            if (matrix<0 || normal<0 || textured<0 || opacity<0) fail("inspector shader uniform unavailable");
            glUseProgram(program); glUniform1i(glGetUniformLocation(program,"skin"),0);
            glDeleteShader(vs); glDeleteShader(fs);
        } catch (...) { glDeleteShader(vs); if (fs) glDeleteShader(fs); if (program) glDeleteProgram(program); throw; }
    }
    ~Gpu() {
        for (auto& [key,m] : models) for (auto& mesh : m.meshes) {
            glDeleteBuffers(1,&mesh.vertices); glDeleteBuffers(1,&mesh.indices); glDeleteVertexArrays(1,&mesh.vao);
        }
        for (const auto& [key,id] : textures) glDeleteTextures(1,&id);
        glDeleteProgram(program);
    }
    Gpu(const Gpu&) = delete;
    Gpu& operator=(const Gpu&) = delete;
    GLuint texture(const std::string& key, const supercan::Image& image) {
        if (const auto found=textures.find(key); found!=textures.end()) return found->second;
        GLint maximum{}; glGetIntegerv(GL_MAX_TEXTURE_SIZE,&maximum);
        if (!image.width || !image.height || image.width>static_cast<unsigned>(maximum) || image.height>static_cast<unsigned>(maximum) ||
            image.rgba.size()!=static_cast<std::size_t>(image.width)*image.height*4) fail("invalid/unsupported GPU image: "+key);
        auto [entry, inserted] = textures.emplace(key,0); (void)inserted;
        glGenTextures(1,&entry->second); glBindTexture(GL_TEXTURE_2D,entry->second);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_REPEAT); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR);
        glPixelStorei(GL_UNPACK_ALIGNMENT,1);
        // Decoder rows and original UVs are top-first. Upload unchanged: UV v=0 samples row0.
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,static_cast<GLsizei>(image.width),static_cast<GLsizei>(image.height),0,
                     GL_RGBA,GL_UNSIGNED_BYTE,image.rgba.data());
        glGenerateMipmap(GL_TEXTURE_2D); gl_check("upload original texture");
        return entry->second;
    }
    GLuint resource_texture(const std::string& name, supercan::Resources& resources) {
        if (const auto found=texture_names.find(std::string_view(name)); found!=texture_names.end()) return found->second;
        const auto resource=resources.get(name);
        GLuint id{};
        if (const auto found=textures.find(resource.origin); found!=textures.end()) id=found->second;
        else {
            try { id=texture(resource.origin,supercan::load_image(resource.bytes,name)); }
            catch (const std::exception& error) { fail("original texture '"+name+"' ("+resource.origin+"): "+error.what()); }
        }
        texture_names.emplace(name,id);
        return id;
    }
    GpuModel& load(const std::string& name, supercan::Resources& resources, const std::array<std::uint8_t,768>* palette,
                   const Options* inspection = nullptr) {
        if (const auto found=model_names.find(std::string_view(name)); found!=model_names.end()) return *found->second;
        const auto resource=resources.get(name);
        const auto& key=resource.origin;
        if (const auto found=models.find(key); found!=models.end()) {
            model_names.emplace(name,&found->second);
            return found->second;
        }
        auto& out=models.try_emplace(key).first->second;
        model_names.emplace(name,&out);
        supercan::Model decoded;
        const fs::path logical_path(name);
        const auto extension=lower(logical_path.extension().string());
        if (extension==".mdl") {
            try {
                decoded=supercan::load_model(resource.bytes,palette,inspection != nullptr);
                if (inspection) {
                    if (inspection->skin_influences_given && decoded.bones.empty())
                        fail("--skin-influences requires a skeletal MDL7 model, not a bone-free model");
                    auto state=inspection->animation;
                    if (inspection->pose_given &&
                        !supercan::select_model_animation(decoded,state,inspection->pose,inspection->pose_percent_raw,inspection->pose_flags))
                        fail("recovered model-pose selector returned 0 for pose '"+inspection->pose+"'");
                    if (decoded.bones.empty()) {
                        for (std::size_t i=0; i<decoded.meshes.size(); ++i)
                            supercan::sample_model_mesh(decoded,i,state,decoded.meshes[i].vertices);
                        std::cout << "Static recovered morph-pose inspection: frame_raw=" << state.frame_raw
                                  << ", next_frame_raw=" << state.next_frame_raw << '\n';
                    } else {
                        const auto max_bones_raw=static_cast<supercan::GameValue>(inspection->skin_influences*1024);
                        auto pose=supercan::make_model_skeletal_pose(decoded,max_bones_raw,true);
                        supercan::animate_model_bones(decoded,pose,state,0,inspection->pose_flags);
                        supercan::update_model_bone_hierarchy(decoded,pose);
                        for (std::size_t i=0; i<decoded.meshes.size(); ++i)
                            supercan::sample_skinned_model_mesh(decoded,pose,i,decoded.meshes[i].vertices);
                        std::cout << "Static recovered skeletal-pose inspection: CPU skinning, bones=" << decoded.bones.size()
                                  << ", K=" << static_cast<unsigned>(pose.influence_count)
                                  << ", MAX_BONES_raw=" << max_bones_raw
                                  << ", frame_raw=" << state.frame_raw << ", next_frame_raw=" << state.next_frame_raw << '\n';
                    }
                }
            }
            catch (const std::exception& error) { fail("original model '"+key+"': "+error.what()); }
        }
        else if (extension==".tga" || extension==".dds") {
            if (inspection) fail("recovered model-pose inspection requires an MDL7 model, not a sprite: "+key);
            out.sprite=true;
            supercan::Image image;
            try { image=supercan::load_image(resource.bytes,name); }
            catch (const std::exception& error) { fail("original sprite '"+key+"': "+error.what()); }
            unsigned frames=1;
            const auto stem=logical_path.stem().string();
            if (const auto plus=stem.rfind('+'); plus!=std::string::npos) frames=number(std::string_view(stem).substr(plus+1),"sprite frame suffix");
            if (image.width%frames) fail("sprite frame count does not divide image width: "+key);
            const float w=static_cast<float>(image.width/frames)*.5f, h=static_cast<float>(image.height)*.5f;
            const float u=1.f/static_cast<float>(frames);
            supercan::Mesh mesh;
            mesh.vertices={{{0,-w,-h},{1,0,0},{0,1}},{{0,w,-h},{1,0,0},{u,1}},
                           {{0,w,h},{1,0,0},{u,0}},{{0,-w,h},{1,0,0},{0,0}}};
            mesh.indices={0,1,2,0,2,3};
            decoded.meshes.push_back(std::move(mesh));
            decoded.materials.push_back({{},std::move(image),1.f});
            if (lower(stem).ends_with("_x2") || lower(stem).ends_with("_x3"))
                fail("crossed-plane sprite geometry not supported: "+key);
        } else fail("unsupported original entity geometry extension: "+key);
        if (decoded.meshes.empty()) fail("original model has no renderable geometry: "+key);
        std::vector<GLuint> skin_ids;
        skin_ids.reserve(decoded.materials.size());
        for (std::size_t i=0; i<decoded.materials.size(); ++i) {
            const auto& skin=decoded.materials[i];
            if (!std::isfinite(skin.opacity) || skin.opacity<0 || skin.opacity>1) fail("invalid original material opacity: "+key);
            GLuint id{};
            if (!skin.embedded.rgba.empty()) id=texture(out.sprite ? key : key+"#"+std::to_string(i),skin.embedded);
            else if (!skin.texture.empty()) id=resource_texture(skin.texture,resources);
            else std::cerr << "Untextured original material: " << key << " skin " << i << " (neutral inspector shading)\n";
            skin_ids.push_back(id);
        }
        out.meshes.reserve(decoded.meshes.size());
        for (const auto& mesh : decoded.meshes) {
            if (mesh.vertices.empty() || mesh.indices.empty() || mesh.indices.size()%3 || mesh.material>=skin_ids.size() ||
                mesh.indices.size()>static_cast<std::size_t>(std::numeric_limits<GLsizei>::max()) ||
                mesh.vertices.size()>static_cast<std::size_t>(std::numeric_limits<GLsizeiptr>::max())/sizeof(supercan::Vertex) ||
                mesh.indices.size()>static_cast<std::size_t>(std::numeric_limits<GLsizeiptr>::max())/sizeof(std::uint32_t))
                fail("invalid original GPU mesh: "+key);
            for (auto index : mesh.indices) if (index>=mesh.vertices.size()) fail("original mesh index out of range: "+key);
            for (const auto& v : mesh.vertices) out.bounds.include(v.position);
            out.meshes.emplace_back(); auto& gpu=out.meshes.back();
            gpu.texture=skin_ids[mesh.material]; gpu.opacity=decoded.materials[mesh.material].opacity;
            gpu.count=static_cast<GLsizei>(mesh.indices.size());
            glGenVertexArrays(1,&gpu.vao); glBindVertexArray(gpu.vao);
            glGenBuffers(1,&gpu.vertices); glBindBuffer(GL_ARRAY_BUFFER,gpu.vertices);
            glBufferData(GL_ARRAY_BUFFER,static_cast<GLsizeiptr>(mesh.vertices.size()*sizeof(supercan::Vertex)),mesh.vertices.data(),GL_STATIC_DRAW);
            glGenBuffers(1,&gpu.indices); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,gpu.indices);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER,static_cast<GLsizeiptr>(mesh.indices.size()*sizeof(std::uint32_t)),mesh.indices.data(),GL_STATIC_DRAW);
            glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,sizeof(supercan::Vertex),reinterpret_cast<const void*>(offsetof(supercan::Vertex,position)));
            glVertexAttribPointer(1,3,GL_FLOAT,GL_FALSE,sizeof(supercan::Vertex),reinterpret_cast<const void*>(offsetof(supercan::Vertex,normal)));
            glVertexAttribPointer(2,2,GL_FLOAT,GL_FALSE,sizeof(supercan::Vertex),reinterpret_cast<const void*>(offsetof(supercan::Vertex,uv)));
            glEnableVertexAttribArray(0); glEnableVertexAttribArray(1); glEnableVertexAttribArray(2);
            gl_check("upload original indexed mesh");
        }
        return out;
    }
};
struct Instance { Entity entity; GpuModel* geometry{}; Mat matrix{}; Normal normal{}; };
Mat instance_matrix(const Instance& instance, Vec eye) {
    if (!instance.geometry->sprite || instance.entity.angles[0]!=0 || instance.entity.angles[1]!=0) return instance.matrix;
    const auto& entity=instance.entity;
    const Vec direction=sub(eye,entity.position);
    const float pan=std::atan2(direction[1],direction[0])*180.f/std::numbers::pi_v<float>;
    const float tilt=entity.angles[2]!=0 ?
        std::atan2(direction[2],std::hypot(direction[0],direction[1]))*180.f/std::numbers::pi_v<float> : 0.f;
    Mat scale=identity(); for (int i=0; i<3; ++i) scale[i*4+i]=entity.scale[i];
    Mat matrix=product(product(product(rotation(2,pan),rotation(1,-tilt)),rotation(0,entity.angles[2])),scale);
    for (int i=0; i<3; ++i) matrix[12+i]=entity.position[i];
    return matrix;
}
struct Draw { const GpuMesh* mesh{}; std::size_t instance{}; Vec center{}; float depth{}; };
void screenshot(const fs::path& path, int width, int height) {
    if (width<=0 || height<=0 || width>std::numeric_limits<int>::max()/4 ||
        static_cast<std::size_t>(width)>std::numeric_limits<std::size_t>::max()/4/static_cast<std::size_t>(height)) fail("invalid screenshot size");
    const auto pitch=static_cast<std::size_t>(width)*4;
    std::vector<std::uint8_t> pixels(pitch*static_cast<std::size_t>(height));
    glReadBuffer(GL_BACK); glPixelStorei(GL_PACK_ALIGNMENT,1);
    glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data()); gl_check("read actual framebuffer");
    for (int y=0; y<height/2; ++y)
        std::swap_ranges(pixels.begin()+static_cast<std::ptrdiff_t>(static_cast<std::size_t>(y)*pitch),
                         pixels.begin()+static_cast<std::ptrdiff_t>((static_cast<std::size_t>(y)+1)*pitch),
                         pixels.begin()+static_cast<std::ptrdiff_t>(static_cast<std::size_t>(height-1-y)*pitch));
    SDL_Surface* surface=SDL_CreateSurfaceFrom(width,height,SDL_PIXELFORMAT_RGBA32,pixels.data(),static_cast<int>(pitch));
    if (!surface) fail(std::string("screenshot surface: ")+SDL_GetError());
    const bool saved=SDL_SaveBMP(surface,path.string().c_str()); SDL_DestroySurface(surface);
    sdl_check(saved,"save framebuffer BMP"); std::cout << "Framebuffer BMP: " << path << " (" << width << 'x' << height << ")\n";
}
int run(const Options& config) {
    supercan::Resources resources(config.assets,archive_order);
    std::cout << "Original resource branch: defGKT_1, !defGPQ_0, defGSQ_3, defGTQ_2; first WDL match wins.\n";
    std::vector<Entity> entities;
    std::array<std::uint8_t,768> palette{};
    if (!config.scene.empty()) {
        try { entities=world_entities(config,palette); }
        catch (const std::exception& error) { fail("original world '"+config.scene+".wmb': "+error.what()); }
    }
    if (!config.model.empty()) {
        entities.clear();
        Entity e; e.name=config.model; e.model=config.model; e.scale={1,1,1};
        entities.push_back(std::move(e));
    }
    Window window;
    Gpu gpu; // destroyed before Window/context, including startup/render exceptions
    std::vector<Instance> instances;
    instances.reserve(entities.size());
    Bounds bounds;
    std::size_t sprite_count{}, triangle_count{};
    for (auto& entity : entities) {
        if (entity.model.empty()) fail("entity has no model resource: "+entity.name);
        try {
            auto& geometry=gpu.load(entity.model,resources,config.scene.empty() ? nullptr : &palette,
                                    config.pose_given || config.frame_given ? &config : nullptr);
            const Mat matrix=transform(entity);
            for (int corner=0; corner<8; ++corner) {
                Vec p{}; for (int axis=0; axis<3; ++axis) p[axis]=(corner&(1<<axis)) ? geometry.bounds.max[axis] : geometry.bounds.min[axis];
                bounds.include(point(matrix,p));
            }
            if (geometry.sprite) ++sprite_count;
            for (const auto& mesh : geometry.meshes) triangle_count+=static_cast<std::size_t>(mesh.count)/3;
            instances.push_back({std::move(entity),&geometry,matrix});
        } catch (const std::exception& error) { fail("entity '"+entity.name+"' resource '"+entity.model+"': "+error.what()); }
    }
    if (instances.empty()) fail("original scene contains no renderable entities");
    Camera camera; camera.fit(bounds);
    std::vector<Mat> matrices(instances.size());
    std::vector<Normal> normals(instances.size());
    for (auto& instance : instances) instance.normal=normal_matrix(instance.matrix,instance.entity.scale);
    std::vector<Draw> opaque, translucent;
    for (std::size_t i=0; i<instances.size(); ++i) {
        const auto& instance=instances[i];
        const Vec center=point(instance.matrix,add(mul(instance.geometry->bounds.min,.5f),mul(instance.geometry->bounds.max,.5f)));
        for (const auto& mesh : instance.geometry->meshes)
            (mesh.opacity<1 ? translucent : opaque).push_back({&mesh,i,center});
    }
    const auto label=config.model.empty() ? config.scene : config.model;
    const bool pose_inspection=config.pose_given || config.frame_given;
    const std::string title="SuperCan "+label+(pose_inspection ?
        " — STATIC RECOVERED MODEL-POSE INSPECTION (CPU); not live actors or gameplay" :
        " — ORIGINAL ASSET INSPECTION; fitted camera, not gameplay");
    sdl_check(SDL_SetWindowTitle(window.window,title.c_str()),"window title");
    std::cout << "Loaded " << instances.size() << " entities, " << gpu.models.size() << " unique geometry resources, "
              << gpu.textures.size() << " textures, " << triangle_count << " placed triangles, " << sprite_count << " sprites.\n"
              << "RHZUP geometry, actual entity transforms; inspection orbit camera fitted to original bounds.\n"
              << (pose_inspection ?
                  "One static recovered model pose, CPU morphing or skeletal skinning; render count is not an original animation clock.\n"
                  "No live actor, animated menu, head/accessory animation, gameplay or original shader/material parity.\n" :
                  "Rest/base models, sprite first frames, simple two-sided cutout lighting; no gameplay, original shaders, shadows or animation.\n"
                  "All authored placements inspected; gameplay visibility/action flags are not executed.\n")
              << "Left drag orbit; right/middle drag pan; wheel zoom; Home refit; Escape quit.\n";
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE); // preserve original winding, including two-sided foliage and mirrored entities
    glFrontFace(GL_CCW); glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    glActiveTexture(GL_TEXTURE0); glUseProgram(gpu.program);
    bool running=true; unsigned rendered{};
    while (running && (!config.frames || rendered<config.frames)) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type==SDL_EVENT_QUIT) running=false;
            if (event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat) {
                if (event.key.key==SDLK_ESCAPE) running=false;
                if (event.key.key==SDLK_HOME) camera.fit(bounds);
            }
            if (event.type==SDL_EVENT_MOUSE_MOTION) {
                if (event.motion.state & SDL_BUTTON_LMASK) {
                    camera.yaw-=event.motion.xrel*.006f;
                    camera.elevation=std::clamp(camera.elevation+event.motion.yrel*.006f,-1.5f,1.5f);
                }
                if (event.motion.state & (SDL_BUTTON_RMASK | SDL_BUTTON_MMASK)) {
                    int w{},h{}; sdl_check(SDL_GetWindowSize(window.window,&w,&h),"window size");
                    const Vec f=unit(sub(camera.target,camera.eye())), right=unit(cross(f,{0,0,1})), up=cross(right,f);
                    const float scale=2.f*camera.distance*std::tan(std::numbers::pi_v<float>/8.f)/static_cast<float>(std::max(h,1));
                    camera.target=add(camera.target,mul(add(mul(right,-event.motion.xrel),mul(up,event.motion.yrel)),scale));
                }
            }
            if (event.type==SDL_EVENT_MOUSE_WHEEL) {
                const float y=event.wheel.direction==SDL_MOUSEWHEEL_FLIPPED ? -event.wheel.y : event.wheel.y;
                camera.distance=std::clamp(camera.distance*std::exp(-y*.12f),camera.radius*.01f,camera.radius*100.f);
            }
        }
        if (!running) break;
        int width{},height{}; sdl_check(SDL_GetWindowSizeInPixels(window.window,&width,&height),"drawable pixel size");
        if (width<=0 || height<=0) {
            if (config.frames) fail("bounded inspection has no drawable framebuffer");
            SDL_Delay(10); continue;
        }
        const Vec eye=camera.eye();
        const float near=std::max(camera.radius*.0001f,camera.distance*.00001f);
        const float far=std::max(camera.distance+camera.radius*4.f,length(sub(eye,add(mul(bounds.min,.5f),mul(bounds.max,.5f))))+camera.radius*2.f);
        const Mat vp=product(projection(static_cast<float>(width)/static_cast<float>(height),near,far),view(eye,camera.target));
        for (std::size_t i=0; i<instances.size(); ++i) {
            const auto& instance=instances[i];
            const Mat model=instance_matrix(instance,eye);
            matrices[i]=product(vp,model);
            normals[i]=instance.geometry->sprite && instance.entity.angles[0]==0 && instance.entity.angles[1]==0 ?
                normal_matrix(model,instance.entity.scale) : instance.normal;
        }
        glViewport(0,0,width,height); glClearColor(.065f,.085f,.11f,1); glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        auto draw=[&](const Draw& command) {
            const auto& mesh=*command.mesh;
            glUniformMatrix4fv(gpu.matrix,1,GL_FALSE,matrices[command.instance].data());
            glUniformMatrix3fv(gpu.normal,1,GL_FALSE,normals[command.instance].data());
            glUniform1i(gpu.textured,mesh.texture!=0); glUniform1f(gpu.opacity,mesh.opacity);
            glBindTexture(GL_TEXTURE_2D,mesh.texture); glBindVertexArray(mesh.vao); glDrawElements(GL_TRIANGLES,mesh.count,GL_UNSIGNED_INT,nullptr);
        };
        glDisable(GL_BLEND); glDepthMask(GL_TRUE); for (const auto& command : opaque) draw(command);
        for (auto& command : translucent) { const Vec offset=sub(command.center,eye); command.depth=dot(offset,offset); }
        std::sort(translucent.begin(),translucent.end(),[](const Draw& a,const Draw& b) { return a.depth>b.depth; });
        glEnable(GL_BLEND); glDepthMask(GL_FALSE); for (const auto& command : translucent) draw(command);
        glDepthMask(GL_TRUE); gl_check("draw original scene");
        ++rendered;
        if (!config.screenshot.empty() && rendered==config.frames) screenshot(config.screenshot,width,height);
        sdl_check(SDL_GL_SwapWindow(window.window),"swap GL window");
    }
    if (config.frames && rendered!=config.frames) fail("inspection closed before requested frame count/screenshot");
    std::cout << "Rendered " << rendered << " actual-geometry frames.\n";
    return 0;
}
} // namespace
int main(int argc, char** argv) {
    try {
        const auto config=options(argc,argv);
        if (config.self_check) { self_check(); return 0; }
        if (config.shader_self_check) return shader_self_check();
        if (!config.compile_effects.empty()) return compile_effect(config);
        return run(config);
    }
    catch (const std::exception& error) { std::cerr << "supercan-scene: " << error.what() << '\n'; return 1; }
}
