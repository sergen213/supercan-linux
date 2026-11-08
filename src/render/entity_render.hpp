#pragma once

#include "game/actor_level.hpp"
#include "render/d3d9_device.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

// Native port of the original acknex.dll per-VIEW render body for level entities
// (10064110 view-loop body -> 10063ea0), issuing its D3D9 calls on render::D3d9Device.
// Evidence: analysis/ghidra/native-actor-source/canonical-static-decode/{view_*, vis_*,
// device_*, state_*, sprite_*, mdl_*, bmap_*}.objdump.txt (guarded acknex SHA 83b39f0e...).
//
// Ported, in source order: 10061d20/10061df0 (no render target), 10061c80 (10061b80 via
// screen_prepare_view), 10061aa0, 10052020/10051fc0, 10052210, 10048030, 10063ea0 with 10063050
// (100606a0 view, 10060790 perspective, 10062560/100603a0 frustum, 10053170 cull flag),
// 10054090/1001df00/1001df70 (no material), 10060890, 100601f0, 10063c00 (10060b30, 10061160,
// 10060e50, 10060a60, 10060ca0/10060bf0, 1005f520, qsort comparators), 100533e0/10051b10/10050ee0,
// 1005f400 (no BSP/mesh records -> 10052410), 10062cf0, 1005dcb0/10057dd0 (sprites),
// 1005e2d0/1005caa0/1005d340 device path/1005bce0/10057590 (MDL fixed function),
// 10056610 and the cached state wrappers, 10035ce0/10034940 (encoded DDS textures),
// 1004c9b0 with an empty particle list. Every other source branch throws
// std::runtime_error naming the unported address at the point the source would enter it.
//
// Native receivers (no original byte layout): the D3D texture word bmap+0x24 holds a
// 1-based handle into textures_; the D3DX mesh G+20 is meshes_ keyed by G; the 10070660
// skin table G+14/G+18 and limits G+7c/G+7e/G+80 (not materialized by the canonical port)
// are ModelSkins keyed by G, produced from the MDL source at first draw.

namespace supercan::render {

// Engine cells read by the ported path, named by source address. All caller-authored
// live values (registry defaults are the caller's choice, never assumed here).
struct RenderEngine {
    std::uint32_t g101e130c{};   // engine flags (&0x1000 render targets/clip plane, &0x200 state cache)
    std::uint32_t g105bc958{};   // D3D capability bits (10019cd0)
    std::uint32_t g1022af98{};   // run flags (&3: depth-only clear when sky colour is zero)
    std::uint32_t g1022afb8{}, g10228fbc{}; // device flag / app object (10035ce0 gates)
    std::uint32_t g1020c53c{};   // mtl_unlit MATERIAL record word (0x2c4 bytes, 1001e070)
    std::uint32_t g10200a80{}, g10200d0c{}, g10200f6c{}, g10200a88{}; // 100608e0 render events
    std::uint32_t g1021e794{};   // 10014940 layer-view gate
    std::uint32_t g1022e0d4{};   // particle list head (1004c9b0)
    std::uint32_t g1020c5a4{};   // render_stencil BMAP (10058ff0/10048030)
    std::uint32_t g1022db48{}, g1022dbb8{}, g1022dba8{}; // light pool: identity map, capacity, allocated head
    std::uint32_t g101f4e08{};   // dynamic light stamp (10049040)
    std::uint32_t g101f5494{};   // clip-plane capability (10052110)
    std::uint32_t g105bb534{};   // portal pass gate (10064110)
    std::int32_t g1022de68{}, g1022de5c{}; // mouse position (10064110 pick gate)
    std::array<std::uint8_t, 256> g105bc968{}; // gamma LUT (10048190)
    std::array<std::uint32_t, 6> g105bca68{};  // fog colour table 105bca68..80 (10050d70)
    // Engine variables (raw Q10 cells the source reads through *DAT pointers).
    std::int32_t mouse_mode{};          // *1020bcf8
    std::array<std::int32_t, 3> sky_color{}; // *1020be8c
    std::int32_t d3d_flags{};           // *1020bdbc
    std::int32_t d3d_alpharef{};        // *1020be1c
    std::int32_t d3d_entsort{};         // *1020be30
    std::int32_t d3d_noents{};          // *10225a18
    std::int32_t d3d_nobsp{};           // *1020bdac
    std::int32_t draw_entities{};       // *10225594
    std::array<std::int32_t, 3> d3d_lodfactor{}; // *102256f0
    std::int32_t shadow_stencil{};      // *1020bdf4
    std::int32_t d3d_shaderversion{};   // *1020bde4
    std::int32_t particle_mode{};       // *1020be68
    std::int32_t d3d_mipmapping{};      // *102255b0 (100524d0, 1005f400)
    std::int32_t mip_flat{};            // *10225a80
    std::int32_t sprite_mipmapping{};   // *1020be38 (100525e0 mip)
    std::int32_t mip_sprites{};         // *1020be74 (100525e0 bias)
    std::int32_t d3d_anisotropy{};      // *102255d8
    std::int32_t debug_mode{};          // *102255dc
    std::int32_t d3d_lines{};           // *1020bdc8
    std::int32_t max_lights{};          // *1020be88
    std::int32_t fog_color{};           // *102256a8
    std::int32_t d3d_near_sprites{}, d3d_near_models{}; // *102281b8, *10225b28
    std::int32_t mip_levels{};          // *1020bd98
    std::int32_t d3d_texlimit{};        // 105bc954 (pixels)
    std::int32_t d3d_autotransparency{}; // *1020bddc
    std::int32_t shadow_lod{};          // *1020be00
    std::int32_t detail_size{};         // *1020bef0
    std::array<std::int32_t, 3> time_step{}; // *10225b1c (10051b10 scratch)
    std::int32_t total_ticks{};         // *102254b4
    std::int32_t tex_light{}, tex_fog{}; // *1020bff0, *1020bff8 (written by 100666c0)
    std::array<std::int32_t, 3> tex_color{}; // *10225758 (written by 100666c0)
    std::int32_t physics{};             // *1020bfc0 selects native 1008c070 over overlay trace 1000d520
    std::int32_t floor_offset{};        // *1020be64, subtracted from the fixed trace start z
    std::int32_t trace_mode{};          // *1020be78, ORed with 0x44010400
    std::int32_t shadow_threshold{};    // *1020bdec (10047fa6)
    std::int32_t fog_density{};         // *10225b50 (100479c0 shadow distance)
    std::array<std::int32_t, 3> trace_camera{}; // *102256a4 (E+88 publication)
    ScreenRenderInputs screen{};         // 105bb5b4.., 1022b054.., 101e130c projection flags
};

struct RenderSubsetDraw { const std::byte* entity; const std::byte* skin; std::int32_t subset; };

class EntityRenderer {
public:
    EntityRenderer(D3d9Device& device, ActorLevel& level, ActorResources& resources, ActorMemory& memory,
                   RenderEngine engine);
    ~EntityRenderer();
    EntityRenderer(const EntityRenderer&) = delete;
    EntityRenderer& operator=(const EntityRenderer&) = delete;
    // 10064110 loop body for one VIEW (32-bit-addressable original VIEW record, node+4 next,
    // +0x1c flags, +0x14.. fields read at their source offsets). Returns false where the
    // source skips the view (10061df0 begin failure).
    bool render_view(std::byte* view);

    RenderEngine engine;
    ScreenCache screen{};                 // 105bb4xx/105bb5xx/1022dc48 live globals
    std::array<float, 16> world{}, view_matrix{}, projection{}, texture_matrix{}; // 105bb428/680/368/3e8
    std::vector<std::byte*> solid, transparent; // 1022bdd0 / 1022bdd4 lists
    std::vector<RenderSubsetDraw> draws;  // per frame: every fixed-function subset/sprite draw issued
private:
    struct Mesh;
    struct ModelSkins;
    void prepare_frame_view(std::byte* view);  // 10063050
    void clear_view(std::uint32_t flags);      // 10052210
    void set_viewport(std::int32_t left, std::int32_t top, std::int32_t right, std::int32_t bottom); // 10051fc0
    bool box_visible(const float* box, std::int32_t planes);   // 100601f0 (classify 0)
    void build_lists();                        // 10063c00
    bool entity_visible(std::byte* entity);    // 10060e50
    void frame_state();                        // 10051b10 (with 10050ee0)
    void level_root();                         // 1005f400
    void draw_list(std::int32_t mode);         // 10062cf0
    void draw_sprite();                        // 1005dcb0 -> 10057dd0
    void draw_model(std::byte* type, std::int32_t mode); // 1005e2d0
    void draw_subset(std::int32_t subset, std::int32_t first); // 10057590
    std::int32_t select_subset(std::int32_t subset);           // 1005caa0
    void upload_model(std::int32_t mode);      // 1005d340(0)
    void particles();                          // 1004c9b0(0)
    void entity_light();                       // 10048100 (10047ca0)
    std::int32_t trace_floor(const std::int32_t* start, const std::int32_t* end, std::uint32_t mode); // 10047a50/1008c070
    // State wrappers with their shadow caches.
    void entity_state(std::uint32_t flags);    // 10056610
    void restore_state();                      // 100565c0
    void stage_ops(std::uint32_t stage, std::uint32_t colorop, std::uint32_t alphaop); // 10051640
    void stage_args(std::uint32_t color, std::uint32_t alpha); // 100515c0
    void texcoord_index(std::uint32_t stage, std::uint32_t index); // 10051610
    void stage_disable(std::uint32_t stage);   // 10051850
    void stages_default();                     // 10051880
    void sampler_address(std::uint32_t sampler, std::uint32_t mode); // 10051550
    void mip_state(std::int32_t mip, std::int32_t bias); // 100519b0
    void blend_z(std::int32_t blend, std::int32_t z);    // 100512e0
    void cull(std::int32_t value);             // 100514e0
    void alpha_test(std::uint32_t value);      // 100514b0
    void fog(std::int32_t color);              // 10051720
    void filter(std::uint32_t on);             // 100518a0
    void ambient(std::uint32_t color);         // 10051520
    void set_texture(std::uint32_t stage, std::uint32_t texture); // 10050e00
    void color_vertex(std::uint32_t on);       // 100517b0
    void fvf(std::uint32_t value);             // 10050e80
    void multisample(std::int32_t value);      // 10050dc0
    void texture_transform(const std::uint32_t* bmap, float u, float v); // 10051e20
    void depth_range(float max_z);             // 10051df0
    void set_material(std::byte* d3dmaterial); // 10051770
    void prepare_material(std::byte* material); // 1001f980 / 1001f680
    void light_zero(std::int32_t albedo, std::int32_t light); // 100491e0
    void entity_ambient(std::uint32_t flags);  // 10051f10
    void dynamic_lights(std::uint32_t stamp, const std::byte* list); // 10049040
    void model_stage_defaults(bool sprite);    // 100524d0 / 100525e0
    void select_material(std::uint32_t material); // 10053f90
    std::uint32_t realize(std::uint32_t* bmap, std::uint32_t flag); // 10035ce0
    bool create_texture(std::uint32_t* bmap); // 10034940
    ModelSkins& skins_of(std::byte* type);

    D3d9Device& device_;
    ActorLevel& level_;
    ActorResources& resources_;
    ActorMemory& memory_;
    std::vector<std::byte> scratch_entity_; // temporary 0x55c entity record for particle setup
    std::unique_ptr<D3dBuffer> quad_vertices_, quad_indices_; // 1022e91c / 1022e920 (10053d90)
    std::vector<std::unique_ptr<D3dTexture>> textures_;
    std::map<const std::byte*, std::unique_ptr<Mesh>> meshes_;
    std::map<const std::byte*, std::unique_ptr<ModelSkins>> skins_;
    struct BmapSource;
    std::map<const std::uint32_t*, std::unique_ptr<BmapSource>> bmap_sources_;
    std::byte* view_{};                     // 105bb5bc
    std::byte* entity_{};                   // 105ba334
    std::byte* type_{};                     // 105b9304
    std::byte* geometry_{};                 // 10235f64
    Mesh* mesh_{};                          // 1020c510
    std::array<std::uint32_t*, 4> render_map_{}; // 1020c500..50c (bmap descriptors)
    std::uint32_t* render_map_extra_{};     // 1020c5b0
    std::uint32_t mtl_{}, render_material_{}, effect_{}, d3dmaterial_{}; // 1020c514, 1020c59c, 1020c598, 1020c594
    std::uint32_t override_material_{};     // 1022eac0
    // Globals produced on the ported path.
    std::uint32_t frame_stamp_{};           // 101f54c4
    std::uint32_t genius_{};                // 1022c874
    std::int32_t view_ambient_{};           // 105bb4d8
    std::uint32_t view_alpha_byte_{0xff};   // 105bb4dc
    float view_alpha_{1.f};                 // 105bb4e0
    std::int32_t shadow_mode_{};            // 105b9300
    std::uint32_t pick_{};                  // 105b910c
    std::uint32_t mirror_{};                // 105bb530
    std::int32_t pass_mode_{};              // 105bb340
    std::uint32_t views_drawn_{};           // 105b91f0
    std::uint32_t mode_33c_{2};             // 105bb33c (10064110 sets 2 before the view loop)
    std::uint32_t sky_flag_{};              // 1022e8c8 (10052b70)
    std::uint32_t cull_flag_{};             // 1022eac4 (10053170)
    std::int32_t fog_index_{};              // 1022db98 (100479c0)
    std::uint32_t fog_word_{};              // 1022db4c (10050d70)
    std::byte* light_hit_{};             // 1020c4ec, entity hit by the native ray
    float shadow_distance2_{};           // 1022da8c (100479c0)
    std::uint32_t sprite_kind_{};           // 1022e9c0
    std::uint32_t texture_bound_{};         // 1022ea88
    std::uint32_t transform_active_{};      // 101f5490
    std::uint32_t state_key_{};             // 1022e2d8
    std::uint32_t light0_on_{};             // 1022daa0 bit 0x20
    std::uint32_t ambient_word_{};          // 1022e98c
    std::array<float, 5 * 6> planes_{};     // 105b9150 (nx,ny,nz,d) x6 (stride kept as 5 floats)
    std::array<std::array<std::int32_t, 6>, 6> plane_corner_{}; // 105b7c60 positive/negative box indices
    std::array<float, 7> lod_{};            // 105ba30c..324
    std::array<float, 3> eye_{};            // 105b91e4..ec / 105b7cf0..f8
    float viewport_max_z_{1.f};             // 105bb5e8
    D3dViewport viewport9_{};               // 105bb5d4
    // Shadow caches (initial producers 10050ee0 / bss).
    std::int32_t c_blend_{-1}, c_z_{-1}, c_alphatest_{-1}, c_filter_{-1}, c_fog_{-1}, c_carg_{-2}, c_aarg_{-2},
        c_mip_{-1}, c_bias_{-1}, c_cull_{-1}, c_fvf_{-1}, c_msaa_{};
    std::array<std::int32_t, 4> c_colorop_{-2, -2, -2, -2}, c_alphaop_{-2, -2, -2, -2}, c_tci_{-1, -1, -1, -1};
    std::array<std::int32_t, 4> c_address_{-1, -1, 0, 0};
    std::array<std::uint32_t, 8> c_texture_{};
    std::uint32_t c_material_{}, c_ambient_{}, c_color_vertex_{};
    float c_material_alpha_{-1.f};
    std::int32_t alphaop_valid_{-1};        // 101f4f18
};

} // namespace supercan::render
