#pragma once

#include "engine/bmap.hpp"
#include "engine/engine_state.hpp"
#include "engine/platform.hpp"
#include "engine/script_image.hpp"
#include "engine/wdf.hpp"
#include "game/continuation.hpp"
#include "game/actor_level.hpp"
#include "engine/script_vm.hpp"
#include "render/entity_render.hpp"
#include "game/timing.hpp"

#include <deque>
#include <memory>
#include <optional>

namespace supercan::engine {

// Process-start inputs replacing GetModuleFileNameA/GetCurrentDirectoryA. The
// command line itself is the original lpCmdLine (parsed by 1001af00, no new flags).
struct HostConfig {
    std::filesystem::path exe_path;          // .../supercan.exe
    std::filesystem::path current_directory; // process CWD at start
};

class Engine {
public:
    explicit Engine(HostConfig config);
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    std::uint32_t open(std::string_view command, std::uint32_t secondary); // engine_open 1003db80
    std::uint32_t frame();                                                  // engine_frame 1003cc40
    std::uint32_t close();                                                  // engine_close 1003ccf0

    EngineCore& core() noexcept { return core_; }
    EngineState& state() noexcept { return state_; }
    StartupResources& resources() noexcept { return resources_; }
    ScriptImage& script() noexcept { return script_; }
    ScriptRegistry& registry() noexcept { return registry_; }
    BmapState& bmaps() noexcept { return bmaps_; }
    Platform& platform() noexcept { return platform_; }
    const WdfWindow* start_window() const noexcept { return start_window_; }
    bool initialize_level(std::string_view filename); // native 10042d80
    ActorLevel* level() noexcept { return actor_level_.get(); }

private:
    void post(WindowMessage message);
    void send(WindowMessage message);
    bool dispatch_one();             // GetMessage+Translate+Dispatch (posted first)
    void drain();                    // 1003ce00
    void window_proc(const WindowMessage& message); // 1003d170
    void paint_start_window();       // 100383a0
    void reset_input_ring(std::uint32_t override);  // 1002c7c0/1002c7f0
    int start_application();         // 1001baa0 (0 failure, 1 quit, 2 success)
    std::uint32_t step_frame();      // 1001b630
    int input_frame();               // 1002e640
    bool dispatch_script_and_input();// 10019150
    void scan_plugins();             // 100198f0
    void update_particles();       // 1004cdb0
    void update_media();           // 10031c70
    void update_volumes();         // 10028dc0
    std::uint32_t process_requests(); // 10028320
    void update_world();           // 10043600
    void render_frame();           // 1001a4a0
    render::RenderEngine make_render_engine() const;
    void mount_wrs_files();          // 10019840
    void apply_video_mode();         // 1006aab0 (+1004c700 particle pool)
    std::int32_t call_event(std::uint32_t cell);
    double clock5();
    void sync_timing_from_vars();
    void sync_timing_to_vars();

    HostConfig config_;
    EngineCore core_;
    EngineImage image_;
    EngineState state_;
    StartupResources resources_;
    FileLoader loader_;
    Platform platform_;
    BmapState bmaps_;
    ScriptImage script_;
    ScriptRegistry registry_;
    std::optional<WdfFile> wdf_;
    const WdfWindow* start_window_{};
    std::deque<WindowMessage> posted_;
    std::vector<std::string> plugins_;       // 10210e10 native plugin records (loaded, unported)
    ContinuationInputQueue input_queue_{};
    ContinuationRuntime runtime_{};
    CounterClock clock_{native_counter_frequency};
    TimingState timing_{0.0f};
    std::unique_ptr<Continuation> continuation_;
    bool continuation_ready_{};
    std::unique_ptr<ActorRuntime> actor_runtime_;
    std::unique_ptr<ActorLevel> actor_level_;
    std::array<ActorDdsFormat, 8> level_dds_rows{};
    std::array<ActorDdsFormatInfo, 8> level_dds_info{};
    ActorDdsFormatInfo level_dds_fallback{0, 0, 32};
    std::vector<ActorActionSymbol> level_actions_;
    std::unordered_map<std::string, std::uint32_t> level_materials_;
    std::uint32_t level_material_head{}, level_view_head{};
    std::byte* level_default_record{};
    std::unique_ptr<ScriptVM> script_vm_;
    std::unique_ptr<render::D3d9Device> render_device_;
    std::unique_ptr<render::EntityRenderer> entity_renderer_;
};
} // namespace supercan::engine
