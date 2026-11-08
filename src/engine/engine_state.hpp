#pragma once

#include "engine/bmap.hpp"
#include "engine/engine_core.hpp"
#include "engine/engine_objects.hpp"
#include "engine/engine_vars.hpp"
#include "engine/file_loader.hpp"
#include "game/input.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace supercan { struct Effect; struct AudioClip; }

namespace supercan::engine {
class Platform;
struct DeviceCaps;

// Scalar engine cells with no native reader yet (bss zero by default). Cells the
// ported code reads are typed members below instead.
struct ScalarCells {
    std::uint32_t& operator[](std::uint32_t address) { return values[address]; }
    std::uint32_t get(std::uint32_t address) const {
        const auto found = values.find(address);
        return found == values.end() ? 0u : found->second;
    }
    std::unordered_map<std::uint32_t, std::uint32_t> values;
};

// 1002afd0/1002ae40 STRING object (0x20 bytes): +0xc text, +0x10 capacity,
// +0x14 flags, +0x18 line count, +0x1c cursor.
struct StringObject : EngineObject {
    std::vector<char> owned;                    // calloc(len+1) when not borrowed
    std::function<const char*()> external;      // borrowed engine buffer (flags|4)
    std::string cache;                          // native text of a borrowed path cell
    std::int32_t capacity{};
    std::uint32_t flags{};
    std::int32_t line_count{1};
    std::int32_t cursor{-1};
    const char* text() { return external ? external() : owned.data(); }
};


// 1001d160 material (0x2c4 bytes); field accessors use source offsets.
struct Material : EngineObject {
    std::array<std::uint8_t, 0x2c4> data{};
    std::int32_t& i32(std::size_t offset) { return *reinterpret_cast<std::int32_t*>(data.data() + offset); }
    std::uint32_t& u32(std::size_t offset) { return *reinterpret_cast<std::uint32_t*>(data.data() + offset); }
    std::shared_ptr<supercan::Effect> effect_program;
    std::string effect_name, inline_effect_source, event_name;
    std::array<Bmap*, 4> skins{};
};

// 1002ba40 view (0xf8 bytes).
struct ViewObject : EngineObject {
    std::array<std::uint8_t, 0xf8> data{};
    std::int32_t& i32(std::size_t offset) { return *reinterpret_cast<std::int32_t*>(data.data() + offset); }
    std::uint32_t& u32(std::size_t offset) { return *reinterpret_cast<std::uint32_t*>(data.data() + offset); }
    Material* material{};
    Bmap* bmap{};
};

// 1002b100 _loc vector (0x1c bytes, n = 3).
struct VectorObject : EngineObject {
    std::array<GameValue, 3> value{};
};

struct SoundObject : EngineObject {
    std::array<std::uint8_t, 0x18> data{};
    std::shared_ptr<supercan::AudioClip> clip;
};
struct PanelObject : EngineObject {
    std::array<std::uint8_t, 0x64> data{};
    struct Button {
        std::int32_t x{}, y{};
        std::array<Bmap*, 3> maps{};
        std::uint32_t action{}, event{}, mouseover{};
    };
    struct Digits {
        std::int32_t x{}, y{};
        std::string format;
        Font* font{};
        float factor{1.f};
        std::string target;
    };
    struct Window {
        std::int32_t x{}, y{}, width{}, height{};
        Bmap* bmap{};
        std::string target_x, target_y;
    };
    Bmap* bmap{};
    std::vector<Button> buttons;
    std::vector<Digits> digits;
    std::vector<Window> windows;
};
struct TextObject : EngineObject {
    std::array<std::uint8_t, 0x64> data{};
    std::vector<StringObject*> strings;
    StringObject* pstring{};
};
struct MetadataObject {
    std::uint32_t data_relative_slot{};
    std::string type;
    EngineObject* object{};
};

struct EngineState {
    BmapState* bmaps{};
    SymbolTable symbols;
    ObjectStore objects;
    VarTable vars;
    ScalarCells cells;

    // keyboard/motion (10028480, 1002e2c0, 1002e640 kernels)
    KeyboardInputState keyboard{};
    KeyboardMotionState motion{};
    std::array<GameValue, 12> joy_buttons{}, joy2_buttons{};
    std::array<GameValue, 12> joy_edges{}, joy2_edges{};

    // scheduler arenas 10016fa0 (two af9c*0x18000 blocks)
    std::vector<std::byte> arena_first, arena_second;

    // strings 1002b6c0
    ObjectList string_list;                     // 10228538
    StringObject* user_name{};                  // 1020c578
    StringObject* command_str{};                // 1020c584
    std::unordered_map<std::string, StringObject*> named_strings;
    struct CompiledVariable { std::string name, type; std::uint32_t data_relative_slot; };
    std::vector<CompiledVariable> compiled_variables;

    // materials/views
    ObjectList material_list;                   // 10211178
    std::unordered_map<std::string, Material*> materials;
    Material* mtl_unlit{};                      // 1020c53c
    ObjectList view_list;                       // 10228564
    ViewObject* camera{};                       // 10228568
    ViewObject* render_view[2]{};               // 1020c4d8/1020c4dc

    // _loc vectors 1002b420, id table 1002b4a0
    ObjectList loc_list;                        // 1022854c
    VectorObject* loc0{};                       // 10228530
    std::vector<EngineObject*> var_id_table;    // 10228550
    ObjectList sound_list, panel_list, text_list;
    std::vector<MetadataObject> metadata_objects;
    std::unordered_map<std::string, EngineObject*> metadata_by_name;
    std::unordered_map<std::uint32_t, EngineObject*> metadata_templates;

    // nexus/arenas 10041c60
    std::vector<std::byte> nexus;               // 1004c5f0(af9c<<20)
    std::vector<std::byte> entity_pool;         // 1006ae40(af9c*0x3070+0x1f000)
    std::array<std::vector<std::byte>, 3> arenas; // 10041c40 sizes af9c<<12, <<12, <<10

    // device/caps cells
    std::int32_t texture_limit_dim{0x2000};     // 105bc954
    std::uint32_t q_scale{0x400};               // 101f550c
    std::uint32_t max_lights{8};                // 105bc95c
    std::uint32_t max_primitives{0x8000};       // 105bc964
    std::uint32_t max_vertex_index{0x8000};     // 105bca84
    float max_point_size{1.0f};                 // 105bca68
    std::int32_t texture_mem{-1}, texture_free{-1}; // 10228fb0/10228f9c
    std::int32_t device_result{};               // 10228f98
    bool device_created{};                      // 10228fbc != 0 (DXFrame enumeration object)
    bool sound_open{};                          // 1020c650 != 0
    std::string sound_name{"[Primary Sound Driver]"};
    std::string level_name;                     // 1022b174
    std::string server_ip;                      // 1022bc14
    std::string path_name;                      // 10228288

    // pointer-variable descriptors 100292f0
    struct PointerVar { std::string name; std::uint32_t type{}; std::uintptr_t address{}; };
    std::vector<std::unique_ptr<PointerVar>> pointer_vars;

    // event function cells 10200a40..10200f6c: address -> registry entry identity
    std::unordered_map<std::uint32_t, std::uintptr_t> events;

    // frame timing / world doubles
    float previous_timestamp{};                 // 10210d70
    double world_time{1.0};                     // 1022c830
    double world_time_scale{1.0};               // 1022c840
    double elapsed_seconds{0.05};               // 1022c838
    std::uint32_t world_frames{};               // 1022c85c
    std::array<std::uint8_t, 768> palette{};    // 105bca8c generated palette
    std::array<std::uint8_t, 256> gamma{};      // 105bc968
    std::array<std::array<std::int32_t, 2>, 12> mode_43{}, mode_169{}, mode_1610{}; // 101f5510/70/d0
};

// --- engine_open support ---
void init_render_defaults(EngineCore& core, EngineState& state);       // 1006a630
void init_resource_tables(EngineState& state);                          // 10029c90
void select_edition(EngineCore& core, const EngineImage& image);        // 10019790/10019740
void publish_author(EngineCore& core, const EngineImage& image);        // 1002ac50 (arg 0)
void init_engine_interface(EngineState& state);                         // 100115c0
// --- 1001baa0 init chain ---
void init_plugin_state(EngineState& state);                             // 1000d5a0
void load_ackport(EngineCore& core, EngineState& state);                // 10019c10 (+1002d360)
void clear_input_values(EngineState& state);                            // 10028480
void clear_event_cells(EngineState& state);                             // 10002a00 (+10001c80 subset)
void init_scheduler(EngineCore& core, EngineState& state);              // 10016fa0/10016f60
void init_request_state(EngineCore& core, EngineState& state);          // 10026120
void init_engine_lists(EngineState& state);                             // 10011f30
void init_font_lists(EngineState& state);                               // 10015750
void install_pointer_vars(EngineCore& core, EngineState& state);        // 10029850 (+100292f0)
void install_engine_vars(EngineCore& core, EngineState& state, const EngineImage& image); // 10028650
void install_engine_strings(EngineCore& core, EngineState& state);      // 1002b6c0
void install_local_vectors(EngineCore& core, EngineState& state);       // 1002b420
void init_callback_table(EngineState& state);                           // 10030c50
void detect_input_devices(EngineCore& core, EngineState& state, Platform& platform); // 1002e2c0
void report_sound(EngineCore& core, EngineState& state);                // 100288e0
void select_device(EngineCore& core, EngineState& state, const DeviceCaps& caps); // 10019cd0
void init_world_state(EngineCore& core, EngineState& state);            // 10041c60
void create_default_materials(EngineCore& core, EngineState& state);    // 1001e0d0
void create_default_view(EngineCore& core, EngineState& state);         // 1002c5c0
std::uint32_t windows_version();                                        // 10072100
void build_var_id_table(EngineState& state);                            // 1002b4a0
std::int32_t load_sound(EngineCore& core, EngineState& state, FileLoader& loader,
                        std::string_view name, const std::function<void()>& progress); // 10029250
float frame_timing_prefix(EngineCore& core, EngineState& state, Platform& platform, int argument,
                         const std::function<double()>& clock5);         // 1001a030 prefix
void init_video_vars(EngineCore& core, EngineState& state, Platform& platform, FileLoader& loader,
                     const EngineImage& image);                         // 1006a9a0
} // namespace supercan::engine
