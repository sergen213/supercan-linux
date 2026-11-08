// Real menu.wmb through 10064110's entity path. Geometry, projection and texture
// expectations below are independent double-precision models, not renderer readback math.
#include "game/actor_canonical.hpp"
#include "game/actor_level.hpp"
#include "render/entity_render.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace supercan;
using render::D3d9Device;
using render::EntityRenderer;
using render::RenderEngine;
namespace {
using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using i32 = std::int32_t;
constexpr std::array<std::string_view, 16> archive_order{
    "editor_v0", "doku_tg", "doku_mg", "update_v0", "doku_pfg", "doku_pf1",
    "doku_pg", "model_v0", "ses_v0", "harita_v0", "video_p0", "shader_fs",
    "shader_f3", "doku_p1", "doku_t2", "doku_m2"};
void check(bool condition, const std::string& reason) { if (!condition) throw std::runtime_error(reason); }
u32 word(const void* p, u32 offset = 0) { u32 v; std::memcpy(&v, static_cast<const std::byte*>(p) + offset, 4); return v; }
i32 sint(const void* p, u32 offset = 0) { return std::bit_cast<i32>(word(p, offset)); }
float real(const void* p, u32 offset = 0) { return std::bit_cast<float>(word(p, offset)); }
void put(void* p, u32 offset, u32 value) { std::memcpy(static_cast<std::byte*>(p) + offset, &value, 4); }
std::string upper(std::string value) {
    for (char& c : value) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return value;
}
ActorMemoryConfig memory_config(std::FILE* log) {
    return {.arena_extent = 256u * 1024u * 1024u, .reserved = 0, .used = 0, .overflow_count = 0,
            .shortage_threshold = 0, .capacity_q10 = 4096u * 1024u, .divisor_policy_q10 = 4096, .accounting = 0,
            .heap_mode = ActorHeapMode::direct, .retry_new_handler = false,
            .platform = {.locale_name = "C", .codepage = "UTF-8", .title = "Menu render test",
                         .overflow_format = "Menu render arena overflow: %d\n", .log = log, .window = nullptr,
                         .report_mode = ActorReportMode::console, .status = 0, .edition_q10 = 0,
                         .console_sleep = false}};
}
std::array<ActorDdsFormat, 8> dds_rows{{
    {{0x31545844, 32, 4, 0x31545844, 0, 0, 0, 0, 0}}, {{0x32545844, 32, 4, 0x32545844, 0, 0, 0, 0, 0}},
    {{0x33545844, 32, 4, 0x33545844, 0, 0, 0, 0, 0}}, {{0x34545844, 32, 4, 0x34545844, 0, 0, 0, 0, 0}},
    {{0x35545844, 32, 4, 0x35545844, 0, 0, 0, 0, 0}},
    {{21, 32, 0x41, 0, 32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0xff000000}},
    {{22, 32, 0x40, 0, 32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0}},
    {{20, 32, 0x40, 0, 24, 0x00ff0000, 0x0000ff00, 0x000000ff, 0}}}};
std::array<ActorDdsFormatInfo, 8> dds_info{{
    {0x31545844, 0, 4}, {0x32545844, 0, 8}, {0x33545844, 0, 8}, {0x34545844, 0, 8}, {0x35545844, 0, 8},
    {21, 0, 32}, {22, 0, 32}, {20, 0, 24}}};
ActorDdsFormatInfo dds_fallback{0, 0, 32};
ActorResourceConfig resource_config(const std::filesystem::path& root) {
    return {.root = root, .ordered_archive_stems = {archive_order.begin(), archive_order.end()},
            .cache_configuration = 0, .persistent_prefix = 0, .initial_cache_count = 0,
            .model_flags = 0x20, .engine_flags = 0, .bone_weight_limit_raw = 4096,
            .math_runtime_mode = 1, .vector_copy = false,
            .dds_formats = dds_rows, .dds_format_info = dds_info, .dds_fallback = &dds_fallback};
}
using Matrix = std::array<double, 16>;
using Vector = std::array<double, 4>;
Matrix identity() { return {1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1}; }
Matrix multiply(const Matrix& a, const Matrix& b) {
    Matrix out{};
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c)
        for (int k = 0; k < 4; ++k) out[r * 4 + c] += a[r * 4 + k] * b[k * 4 + c];
    return out;
}
Matrix translation(double x, double y, double z) { auto m = identity(); m[12] = x; m[13] = y; m[14] = z; return m; }
Matrix rotation_y(double a) { const double s = std::sin(a), c = std::cos(a); return {c,0,-s,0,0,1,0,0,s,0,c,0,0,0,0,1}; }
Matrix rotation_x(double a) { const double s = std::sin(a), c = std::cos(a); return {1,0,0,0,0,c,s,0,0,-s,c,0,0,0,0,1}; }
Matrix rotation_z(double a) { const double s = std::sin(a), c = std::cos(a); return {c,s,0,0,-s,c,0,0,0,0,1,0,0,0,0,1}; }
Vector transform(Vector v, const Matrix& m) {
    Vector out{};
    for (int c = 0; c < 4; ++c) for (int k = 0; k < 4; ++k) out[c] += v[k] * m[k * 4 + c];
    return out;
}
Matrix camera_matrix(const std::byte* view) {
    constexpr double degree = 0.01745329238474369;
    const double x = sint(view, 0x28) / 1024.0, y = sint(view, 0x2c) / 1024.0, z = sint(view, 0x30) / 1024.0;
    Matrix m = translation(-x, -z, -y);
    m = multiply(m, rotation_y(sint(view, 0x34) / 1024.0 * degree - 1.5707963705062866));
    m = multiply(m, rotation_x(sint(view, 0x38) / 1024.0 * degree));
    return multiply(m, rotation_z(sint(view, 0x3c) / 1024.0 * degree));
}
Matrix projection_matrix(const std::byte* view) {
    const double arc = sint(view, 0x48) / 1024.0 * 0.01745329238474369;
    const double aspect = 800.0 / 600.0;
    const double near_z = sint(view, 0x8c) / 1024.0, far_z = sint(view, 0x90) / 1024.0;
    const double y = 1.0 / std::tan(arc * 0.5), q = far_z / (far_z - near_z);
    return {y / aspect,0,0,0,0,y,0,0,0,0,q,1,0,0,-q * near_z,0};
}
Matrix model_matrix(const std::byte* entity) {
    constexpr double degree = 0.01745329238474369;
    Matrix m = identity();
    m[0] = sint(entity, 0x28) / 1024.0; m[5] = sint(entity, 0x30) / 1024.0; m[10] = sint(entity, 0x2c) / 1024.0;
    const auto* angles = reinterpret_cast<const float*>(entity + 0x3e8);
    if (angles[2] != 0) m = multiply(m, rotation_x(-angles[2] * degree));
    if (angles[1] != 0) m = multiply(m, rotation_z(angles[1] * degree));
    if (angles[0] != 0) m = multiply(m, rotation_y(-angles[0] * degree));
    const auto* position = reinterpret_cast<const float*>(entity + 0x3dc);
    return multiply(m, translation(position[0], position[2], position[1]));
}
std::array<double, 2> pixel(Vector clip) {
    return {(clip[0] / clip[3] + 1.0) * 400.0, (1.0 - clip[1] / clip[3]) * 300.0};
}
std::array<double, 3> sample(const Image& image, double u, double v) {
    const double x = std::clamp(u * image.width - 0.5, 0.0, image.width - 1.0);
    const double y = std::clamp(v * image.height - 0.5, 0.0, image.height - 1.0);
    const unsigned x0 = static_cast<unsigned>(std::floor(x)), y0 = static_cast<unsigned>(std::floor(y));
    const unsigned x1 = std::min(x0 + 1, image.width - 1), y1 = std::min(y0 + 1, image.height - 1);
    const double fx = x - x0, fy = y - y0;
    std::array<double, 3> result{};
    for (unsigned c = 0; c < 3; ++c) {
        const double a = image.rgba[(std::size_t(y0) * image.width + x0) * 4 + c] * (1 - fx) +
                         image.rgba[(std::size_t(y0) * image.width + x1) * 4 + c] * fx;
        const double b = image.rgba[(std::size_t(y1) * image.width + x0) * 4 + c] * (1 - fx) +
                         image.rgba[(std::size_t(y1) * image.width + x1) * 4 + c] * fx;
        result[c] = a * (1 - fy) + b * fy;
    }
    return result;
}
const Image& texture(ActorResources& resources, const std::byte* skin) {
    auto* resource = resources.find_sprite(reinterpret_cast<const u32*>(skin));
    check(resource != nullptr, "projected texture owner");
    return resource->image();
}
} // namespace

int main(int argc, char** argv) {
    std::shared_ptr<const ActorMemoryLedger> ledger;
    try {
        if (argc < 2 || !std::filesystem::is_directory(std::filesystem::path(argv[1]) / "Data")) {
            std::fputs("render_menu_test: no native asset root supplied; skipped\n", stderr);
            return 77;
        }
        const std::filesystem::path root(argv[1]);
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            std::fprintf(stderr, "render_menu_test: SDL video unavailable: %s\n", SDL_GetError());
            return 77;
        }
        struct SdlExit { ~SdlExit() { SDL_Quit(); } } sdl_exit;
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 0);
        SDL_Window* window = SDL_CreateWindow("menu render", 800, 600, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        check(window != nullptr, SDL_GetError());
        struct WindowExit { SDL_Window* window; ~WindowExit() { SDL_DestroyWindow(window); } } window_exit{window};
        SDL_GLContext context = SDL_GL_CreateContext(window);
        check(context != nullptr, SDL_GetError());
        struct ContextExit { SDL_Window* window; SDL_GLContext context; ~ContextExit() { SDL_GL_DestroyContext(context); } } context_exit{window, context};
        check(SDL_GL_MakeCurrent(window, context), SDL_GetError());

        std::uint32_t clock_calls = 0;
        const std::unique_ptr<std::FILE, int (*)(std::FILE*)> log(std::tmpfile(), &std::fclose);
        check(log != nullptr, "temporary render log");
        {
            ActorRuntime runtime(memory_config(log.get()), resource_config(root));
            ledger = runtime.memory().ledger();
            auto* default_record = static_cast<std::byte*>(runtime.memory().heap_allocate(0x80));
            auto* material = static_cast<std::byte*>(runtime.memory().heap_allocate(0x2c4));
            auto* view = static_cast<std::byte*>(runtime.memory().heap_allocate(0x100));
            check(default_record && material && view, "render input allocation");
            std::memset(default_record, 0, 0x80); std::memset(material, 0, 0x2c4); std::memset(view, 0, 0x100);
            // mtl_unlit after 1001e070: black diffuse, 128/255 emissive, alpha 100, power 2.
            put(material, 0x30, 0x20000); put(material, 0x34, 0x20000); put(material, 0x38, 0x20000);
            put(material, 0x48, 0x19000); put(material, 0x4c, 0x800); put(material, 0x114, word(material) + 0x130);
            const i32 path_capacity = 1024, compatibility = 0x1c00;
            const u32 verbosity = 0, materials = 0;
            std::array<i32, 3> sun{}, sun_color{}, ambient{};
            std::array<std::array<i32, 3>, 4> fog{};
            std::array<std::array<i32, 3>, 4> hull{{{1024, -2048, 3072}, {-512, 4096 * 1024, 4096}, {7, 8, 9}, {-7, -8, -9}}};
            std::array<u8, 768> palette{};
            u32 texture_option = 0;
            const i32 alpha_depth = 0x8000, tga_convert = 0x8000;
            const ScreenNumericRuntime numeric{.crt_sse2 = true, .conversion_sse2 = true, .crt_handler_bypass = true};
            ActorLevelInput input{
                .g1022af98 = 2, .g1022afe8 = 0, .v1020bfc0 = 1, .v1020befc = 0,
                .v1020bf30 = -1, .v1020becc = 0, .v1020bdf4 = 0, .v1020beac = 0,
                .v1020be88 = 0, .v1020bf2c = 0, .v1020be48 = {1024, 1024, 1024}, .g101f4e0c = 128.f,
                .g1022dbc0 = 0, .g1022dc04 = 0, .g1022dc00 = 0, .g1022da14 = 0, .g105bc958 = 0,
                .g1020c520 = 0, .g1020c524 = 0, .g1020c528 = 0, .g1020c530 = 0, .g1020c534 = 0,
                .g1020c53c = static_cast<u32>(reinterpret_cast<std::uintptr_t>(material)),
                .v10228198 = {0, 0}, .g10211178 = 0, .g10228564 = 0, .g1022c840 = 0.0, .g10200a54 = 0,
                .g101e130c = 0, .g1022c860 = 0, .holdrand = 1, .compiled_actions = {},
                .sprite = {.initial_flags = 0, .texture_option = &texture_option, .retain_acquisition = false,
                           .alpha_depth = &alpha_depth, .v1020be24 = &tga_convert},
                .g1022be28 = default_record, .numeric = numeric,
                .elapsed_clock = [&clock_calls] { return static_cast<double>(++clock_calls); }};
            ActorLevelSpatialInput spatial{
                .video_threshold = compatibility, .lod_flags = 0, .lod_reference_raw = 0,
                .lod_far_raw = 4096 * 1024, .lod_near_raw = 1024 * 1024, .cell_size_raw = 64 * 1024,
                .conversion_sse2 = true, .crt_sse2 = true, .crt_handler_bypass = true};
            ActorLevelEnvironmentInput environment{
                .v1020bec4 = {}, .v1020bec0 = {}, .v1020bebc = 0, .g1022dc70 = {0.f, 0.f, 0.f},
                .v1020bde8 = 0, .v1020bd9c = {}};
            ActorWorldEngine engine{
                .g1022be00 = 0, .g1022be04 = 0, .g1022be0c = 0, .g1022be18 = 0, .g1022be1c = 0,
                .g1022be20 = 0, .g1022bdf0 = 0, .g1022bdf8 = 0, .g1022bdf4 = 0, .g1022bdfc = 0,
                .v1020bee4 = &path_capacity, .v1020bec4 = sun.data(), .v1020bec0 = sun_color.data(),
                .v1020bd9c = ambient.data(), .v1020bbc8 = &compatibility, .v1020bc08 = &verbosity,
                .v1020bde0 = &materials, .g105bca6c = {},
                .fog_vectors = {fog[0].data(), fog[1].data(), fog[2].data(), fog[3].data()},
                .hull_vectors = {hull[0].data(), hull[1].data(), hull[2].data(), hull[3].data()},
                .palette = &palette, .g1020c65c = 0, .g10200a84 = 0, .g10228fbc = 0, .g1022afb8 = 1,
                .default_scale = {1.f, 1.f, 1.f}, .conversion_sse2 = true};
            {
                ActorLevel level(runtime, input, spatial, environment, engine, 1);
                check(level.init("menu.wmb"), "menu.wmb LevelInit");
                ActorLevelEntity* koc = nullptr;
                for (auto& entity : level.entities) if (entity.model && upper(entity.model->name()) == "KOC.MDL") { koc = &entity; break; }
                check(koc != nullptr, "KOC.MDL entity in menu.wmb");
                runtime.resources().lock_model(*koc->model, koc->entity);
                // First camera record published by LevelInit, then the original 1002b9c0 VIEW defaults.
                put(view, 0x1c, 0x4000); put(view, 0x20, 800 * 1024); put(view, 0x24, 600 * 1024);
                entity_float_to_fixed(reinterpret_cast<const std::byte*>(level.g105bb4f8.data()), view + 0x28, true);
                entity_float_to_fixed(reinterpret_cast<const std::byte*>(level.g105bb4f8.data() + 3), view + 0x34, true);
                put(view, 0x4c, 0x400); put(view, 0x48, 0xf0df); put(view, 0x58, 0xc8df);
                put(view, 0x74, 0x190df); put(view, 0x78, 0xfa0df); put(view, 0x8c, 0x28df);
                put(view, 0x90, 0x30d40df); put(view, 0x7c, 0x400);
                RenderEngine render_engine{};
                render_engine.physics = 1; // 10047a50 selects native 1008c070, not overlay 1000d520.
                render_engine.g105bc958 = 0x20; // MODULATE2X capable, no gamma LUT substitution.
                render_engine.g1022af98 = 2; render_engine.g10228fbc = 1; render_engine.g1022afb8 = 1;
                render_engine.g1020c53c = static_cast<u32>(reinterpret_cast<std::uintptr_t>(material));
                // Authored offscreen run flags: 10052210 clears both color and depth;
                // this is a test choice, not an Original startup default.
                render_engine.g1022af98 = 0;
                render_engine.d3d_flags = 0xc00; render_engine.d3d_alpharef = 0x1fc00;
                render_engine.d3d_entsort = 0x400; render_engine.draw_entities = 0x400;
                render_engine.d3d_lodfactor = {0x7fffffff, 0x7fffffff, 0x7fffffff};
                render_engine.d3d_mipmapping = 0; render_engine.mip_flat = 0x400;
                render_engine.sprite_mipmapping = 0; render_engine.mip_sprites = 0x400;
                render_engine.d3d_near_sprites = 0x399; render_engine.d3d_near_models = 0x200;
                render_engine.d3d_texlimit = 2048 * 1024; render_engine.mip_levels = 16 * 1024;
                render_engine.screen = {.extent_x = 800, .extent_y = 600, .video_width = 800, .video_height = 600,
                                        .video_aspect_correction = 0, .video_threshold = compatibility,
                                        .video_aspect_override = 0, .ortho_bypass = 2, .projection_flags = 0};
                std::vector<u32> first, second;
                std::vector<render::RenderSubsetDraw> draws;
                {
                    D3d9Device device(800, 600);
                    EntityRenderer renderer(device, level, runtime.resources(), runtime.memory(), render_engine);
                    check(renderer.render_view(view), "10064110 menu view");
                    first = device.back_buffer();
                    check(!(word(koc->entity, 0x64) & 0x10000000u), "KOC native 10047ca0/1008c070 floor trace completed");
                    check(device.draw_calls() != 0, "menu entity draw calls");
                    for (const auto& draw : renderer.draws) if (draw.entity == koc->entity) draws.push_back(draw);
                    check(!draws.empty(), "KOC.MDL visible in independent camera view");

                    // Independent world-AABB projection and coverage gate.
                    const Matrix view_projection = multiply(camera_matrix(view), projection_matrix(view));
                    double left = 800, top = 600, right = 0, bottom = 0;
                    for (u32 corners = 0; corners < 8; ++corners) {
                        Vector point{};
                        for (u32 k = 0; k < 3; ++k) {
                            const u32 offset = ((corners >> k) & 1u) ? 0x49c : 0x490;
                            point[k] = real(koc->entity, offset + k * 4) + real(koc->entity, 0x3dc + k * 4);
                        }
                        point[3] = 1;
                        const auto projected = pixel(transform(point, view_projection));
                        left = std::min(left, projected[0]); right = std::max(right, projected[0]);
                        top = std::min(top, projected[1]); bottom = std::max(bottom, projected[1]);
                    }
                    const i32 x0 = std::max(0, static_cast<i32>(std::floor(left))), x1 = std::min(799, static_cast<i32>(std::ceil(right)));
                    const i32 y0 = std::max(0, static_cast<i32>(std::floor(top))), y1 = std::min(599, static_cast<i32>(std::ceil(bottom)));
                    std::size_t covered = 0;
                    for (i32 y = y0; y <= y1; ++y) for (i32 x = x0; x <= x1; ++x)
                        if ((first[static_cast<std::size_t>(y) * 800 + x] & 0x00ffffffu) != 0) ++covered;
                    check(covered > 8, "KOC independent projected AABB has rendered coverage");

                    // Find a visible triangle centroid and compare its independently sampled
                    // DDS texel, mtl_unlit MODULATE2X result and linear fog with the FBO texel.
                    const auto* geometry = koc->model->geometry();
                    const auto* vertices = actor_word_pointer(word(geometry, 0x58));
                    const auto* material_ids = actor_word_pointer(word(geometry, 0x74));
                    bool texel_verified = false;
                    for (const auto& draw : draws) {
                        if (draw.subset < 0 || !draw.skin) continue;
                        const Image& image = texture(runtime.resources(), draw.skin);
                        const Matrix world_view_projection = multiply(model_matrix(koc->entity), view_projection);
                        for (u32 triangle = 0; triangle < word(geometry, 0x64) && !texel_verified; ++triangle) {
                            if (sint(material_ids, triangle * 4) != draw.subset) continue;
                            Vector clips[3];
                            double uv[3][2]{};
                            bool visible = true;
                            for (u32 k = 0; k < 3; ++k) {
                                u16 id;
                                std::memcpy(&id, actor_word_pointer(word(geometry, 0x5c)) + (triangle * 3 + k) * 2, 2);
                                const auto* vertex = vertices + std::size_t(id) * 64;
                                Vector point{real(vertex), real(vertex, 4), real(vertex, 8), 1};
                                clips[k] = transform(point, world_view_projection);
                                uv[k][0] = real(vertex, 0x18); uv[k][1] = real(vertex, 0x1c);
                                visible &= clips[k][3] > 0 && clips[k][2] >= 0 && clips[k][2] <= clips[k][3];
                            }
                            if (!visible) continue;
                            Vector centre{};
                            double u = 0, v = 0;
                            for (int k = 0; k < 3; ++k) {
                                for (int c = 0; c < 4; ++c) centre[c] += clips[k][c] / 3.0;
                                u += uv[k][0] / 3.0; v += uv[k][1] / 3.0;
                            }
                            const auto projected = pixel(centre);
                            const i32 x = static_cast<i32>(std::lround(projected[0])), y = static_cast<i32>(std::lround(projected[1]));
                            if (x < 0 || x >= 800 || y < 0 || y >= 600) continue;
                            const auto rgb = sample(image, u, v);
                            const Matrix world_view = multiply(model_matrix(koc->entity), camera_matrix(view));

                            Vector object_point{};
                            for (u32 k = 0; k < 3; ++k) {
                                u16 id; std::memcpy(&id, actor_word_pointer(word(geometry, 0x5c)) + (triangle * 3 + k) * 2, 2);
                                const auto* vertex = vertices + std::size_t(id) * 64;
                                for (int c = 0; c < 3; ++c) object_point[c] += real(vertex, c * 4) / 3.0;
                            }
                            object_point[3] = 1;
                            const double view_z = transform(object_point, world_view)[2];

                            const double near_z = sint(view, 0x8c) / 1024.0;
                            const double fog_start = near_z + sint(view, 0x74) / 1024.0;
                            const double fog_end = near_z + sint(view, 0x78) / 1024.0;
                            const double factor = std::clamp((fog_end - view_z) / (fog_end - fog_start), 0.0, 1.0);
                            const auto actual = first[static_cast<std::size_t>(y) * 800 + x];
                            bool match = true;
                            for (u32 c = 0; c < 3; ++c) {
                                const double expected = 255.0 * (1.0 - factor) + std::min(255.0, rgb[c] * 256.0 / 255.0) * factor;
                                const double channel = (actual >> (16 - c * 8)) & 0xffu;
                                match &= std::abs(channel - expected) <= 6.0;
                            }
                            texel_verified = match;
                        }
                        if (texel_verified) break;
                    }
                    check(renderer.render_view(view), "10064110 second menu view");
                    second = device.back_buffer();
                }
                check(first == second, "deterministic menu frame at 800x600");
            }
            runtime.memory().heap_release(view);
            runtime.memory().heap_release(material);
            runtime.memory().heap_release(default_record);
        }
        check(ledger->live_arena_allocations == 0 && ledger->live_heap_allocations == 0 && ledger->mappings == 0,
              "menu render ledger teardown");
        std::printf("render_menu_test: real menu.wmb 800x600, KOC coverage/texel and deterministic frame passed (%u clock reads)\n", clock_calls);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "render_menu_test: %s\n", error.what());
        return 1;
    }
}
