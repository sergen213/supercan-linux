#include "engine/engine.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace supercan::engine {
namespace {
std::string_view extension_of(std::string_view name) {
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || name.size() - dot > 4) return {};
    return name.substr(dot + 1);
}
std::string basename_of(std::string_view name) {
    const auto slash = name.find_last_of("\\/");
    return std::string(slash == std::string_view::npos ? name : name.substr(slash + 1));
}
std::string strip_extension(std::string_view name) {
    const auto ext = extension_of(name);
    return std::string(ext.empty() ? name : name.substr(0, name.size() - ext.size() - 1));
}
std::uint32_t u16(const std::vector<std::uint8_t>& b, std::size_t o) {
    if (o + 2 > b.size()) throw std::runtime_error("PE read outside file");
    return static_cast<std::uint32_t>(b[o] | b[o + 1] << 8);
}
std::uint32_t u32(const std::vector<std::uint8_t>& b, std::size_t o) {
    if (o + 4 > b.size()) throw std::runtime_error("PE read outside file");
    return std::uint32_t(b[o]) | std::uint32_t(b[o + 1]) << 8 | std::uint32_t(b[o + 2]) << 16 |
           std::uint32_t(b[o + 3]) << 24;
}
// Static PE export-table check used by the plugin scan (10011630): no code runs.
bool pe_has_export(const std::filesystem::path& file, std::string_view wanted) {
    const auto b = read_asset_file(file);
    const auto pe = u32(b, 0x3c);
    const auto sections = u16(b, pe + 6);
    const auto optional = u16(b, pe + 20);
    const auto directory = pe + 24 + 96; // PE32 export directory entry
    const auto export_rva = u32(b, directory);
    if (export_rva == 0) return false;
    const auto map = [&](std::uint32_t rva) -> std::size_t {
        for (std::uint32_t i = 0; i < sections; ++i) {
            const auto section = pe + 24 + optional + 40 * i;
            const auto size = u32(b, section + 8), va = u32(b, section + 12), raw = u32(b, section + 20);
            if (rva >= va && rva - va < size) return raw + (rva - va);
        }
        throw std::runtime_error("PE export RVA outside sections");
    };
    const auto exports = map(export_rva);
    const auto count = u32(b, exports + 24);
    const auto names = map(u32(b, exports + 32));
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto name = map(u32(b, names + 4 * i));
        std::string text;
        for (std::size_t p = name; p < b.size() && b[p]; ++p) text.push_back(static_cast<char>(b[p]));
        if (text == wanted) return true;
    }
    return false;
}
} // namespace

Engine::Engine(HostConfig config)
    : config_(std::move(config)), image_(config_.exe_path.parent_path() / "acknex.dll"), loader_(core_, resources_) {
    core_.exe_path = config_.exe_path;
    core_.exe_dir = config_.exe_path.parent_path();
    core_.exe_name = config_.exe_path.filename().string().substr(0, 0x1f);
    core_.module_path = config_.exe_path.parent_path() / "acknex.dll";
    core_.work_dir = config_.current_directory;
    state_.bmaps = &bmaps_;
}

Engine::~Engine() {
    if (!core_.closed) {
        try { close(); } catch (...) {}
    }
    if (core_.log) std::fclose(core_.log);
}

double Engine::clock5() { return clock_.sample(5, native_counter_nanoseconds()); }

void Engine::post(WindowMessage message) { posted_.push_back(message); }
void Engine::send(WindowMessage message) { window_proc(message); }

bool Engine::dispatch_one() {
    if (posted_.empty()) {
        std::vector<WindowMessage> native;
        platform_.pump(native);
        for (const auto& message : native) posted_.push_back(message);
    }
    if (posted_.empty()) return false;
    const auto message = posted_.front();
    posted_.pop_front();
    window_proc(message);
    return true;
}

void Engine::drain() { while (dispatch_one()) {} }

void Engine::reset_input_ring(std::uint32_t override) {
    input_queue_.words.fill(0);
    input_queue_.read = input_queue_.write = 0;
    core_.input_override = override;
}

void Engine::paint_start_window() {
    if (!start_window_) return;
    std::vector<DibImage> images;
    for (const auto& image : start_window_->images) {
        if (image.type != 0) continue;
        DibImage dib;
        dib.x = image.x;
        dib.y = image.y;
        dib.width = image.width;
        dib.height = image.height;
        dib.bottom_up = image.dib_height > 0;
        dib.width = static_cast<std::uint32_t>(image.dib_width < 0 ? -image.dib_width : image.dib_width);
        dib.height = static_cast<std::uint32_t>(image.dib_height < 0 ? -image.dib_height : image.dib_height);
        for (std::size_t i = 0; i < image.palette.size() && i < 256; ++i) dib.palette[i] = image.palette[i];
        dib.pixels = image.bits;
        images.push_back(dib);
    }
    platform_.paint(start_window_->background, images);
}

std::uint32_t Engine::open(std::string_view command, std::uint32_t secondary) {
    core_.closed = 0;                       // 101f4db0
    core_.phase = 1;                        // 1022bd5c
    core_.command = std::string(command.substr(0, 0x3ff));
    core_.options = {};
    core_.window_style = 0x90000000;
    state_.cells[0x1022b050] = 0x40;
    state_.cells[0x1022b0e8] = 0x7fffffff;
    if (secondary != 0) { core_.script.parse_flags |= 0x20; core_.secondary = secondary; }
    init_resource_tables(state_);           // 10029c90
    select_edition(core_, image_);          // 10019790
    loader_.add_path(core_.exe_dir.string()); // 1002a3c0
    register_embedded_archive(resources_, image_); // 1003ddb9
    std::optional<std::vector<std::uint8_t>> wdf_bytes;
    if (core_.runtime_caps() & 0x4000u) {
        if (auto file = loader_.load("acknex.wdf", 1)) {
            wdf_bytes = std::move(file->bytes);
            core_.loaded_acknex_wdf = 1;
        }
    }
    if (!wdf_bytes)
        if (auto file = loader_.load("a8.wdf", 4)) wdf_bytes = std::move(file->bytes);
    loader_.clear_paths();                  // 10029c40
    if (wdf_bytes) wdf_ = load_wdf(std::move(*wdf_bytes));
    else throw std::runtime_error("10038580/10030720: built-in default WDF needs the unported WrTextF control class");
    core_.com_count = 1;                    // 1003d100 (native COM not needed)
    start_window_ = find_wdf_window(wdf_, 0);
    if (start_window_ && start_window_->has_option_string) {
        core_.command += ' ';
        core_.command += start_window_->options;
        if (core_.command.size() > 0x400) core_.command.resize(0x400);
    }
    parse_command_line(core_.command, core_.options, core_.script); // 1001af00
    init_render_defaults(core_, state_);    // 1006a630
    if (core_.options.diagnostics) {        // 1001ada0
        const auto path = core_.work_dir / (core_.options.network == 2 ? "acklog_cl.txt" :
                                            (core_.options.network & 1) ? "acklog_sv.txt" : "acklog.txt");
        core_.log = std::fopen(path.string().c_str(), "wt");
    }
    core_.log_printf("\nOptions %s", core_.command.c_str());
    core_.log_printf("\nApp: %s%s in %s", core_.exe_dir.string().c_str(), core_.exe_name.c_str(),
                     core_.work_dir.string().c_str());
    publish_author(core_, image_);          // 1002ac50
    init_engine_interface(state_);          // 100115c0
    if (!platform_.create_window("", 0, 0)) { // 100374a0
        close();
        return 0;
    }
    // 100374a0 class icon: LoadImageA("32.ico") from the process directory.
    if (std::filesystem::path icon; resolve_path(core_.work_dir, "32.ico", icon))
        platform_.set_icon_from_ico(read_asset_file(icon));
    // WM_CREATE 10037410: desktop rect and "Gamestudio" title buffer.
    const auto [dw, dh] = platform_.desktop_size();
    state_.cells[0x1022affc] = 0;
    state_.cells[0x1022b000] = static_cast<std::uint32_t>(dw);
    state_.cells[0x1022b004] = static_cast<std::uint32_t>(dh);
    // 10037410 copies "Gamestudio" into the 1022aa60 title buffer only; the
    // CreateWindowEx title stays NULL until 10037d20 sets the WDF title.
    state_.sound_open = false;
    if (core_.options.sound) {              // 100375b0 / 1003b750
        std::string name;
        state_.sound_open = platform_.open_audio(name);
        if (state_.sound_open) state_.sound_name = name;
    }
    state_.cells[0x10229a50] = 0x200 | (state_.sound_open ? 0x20 : 0);
    post({0x150e, 0, 0});
    while ((core_.window_flags & 0x18u) == 0) {
        if (!dispatch_one()) platform_.wait_event();
    }
    platform_.raise_and_focus();
    if ((core_.window_flags & 8u) == 0) { close(); return 0; }
    return 0x1020bbc0;
}

int Engine::start_application() {
    if (core_.edition < 0) {
        core_.status("%s", core_.publish_message.c_str());
        platform_.sleep_ms(5000);
        std::exit(0);
    }
    core_.status("(c) Conitec - www.3dgamestudio.com");
    core_.title = "\nA8 Engine - " + std::string(core_.team ? "Team " : "") + core_.edition_name +
                  " Edition V8.20.1 - May 12 2011";
    core_.status("%s", core_.title.c_str());
    core_.status("%s", core_.publish_message.c_str());
    core_.work_dir = core_.exe_dir;          // 101590be _chdir(exe dir)
    // 1000fd90 compiled-image cells (native registry replaces the compiler objects)
    for (std::uint32_t address : {0x1020c7dcu, 0x1020c6b0u, 0x1020c6b4u, 0x10210874u, 0x1020c7d8u,
                                  0x1020c7ecu, 0x1020c6c0u, 0x1020c6bcu})
        state_.cells[address] = 0;
    if (core_.app_file.empty() && ascii_stricmp(core_.exe_name, "acknex.exe") != 0) core_.app_file = core_.exe_name;
    if (!core_.app_file.empty()) {
        const auto ext = extension_of(core_.app_file);
        if (ext.empty()) {
            core_.archive_name = core_.app_file.substr(0, 0x7b) + ".WRS";
            const ExeImage exe(core_.exe_path);
            if (load_compiled_application(core_, exe, script_) != 0) { core_.app_file += ".EXE"; core_.app_flags |= 0x102; }
            else { core_.app_file += ".WDL"; core_.app_flags |= 1; }
        } else if (ascii_stricmp(ext, "WRS") == 0) {
            core_.archive_name = core_.app_file.substr(0, 0x7b);
            core_.app_file = strip_extension(core_.app_file) + ".EXE";
            core_.app_flags |= 0x102;
        } else if (ascii_stricmp(ext, "EXE") == 0) core_.app_flags |= 0x102;
        else if (ascii_stricmp(ext, "C") == 0) core_.app_flags |= 2;
        else if (ascii_stricmp(ext, "WDL") == 0) {
            if (core_.runtime_caps() & 0x2000000u) core_.app_flags |= 1;
            else core_.status("\nWDL not supported in this version!");
        } else if (ascii_stricmp(ext, "WMB") == 0) core_.app_flags |= 4;
        else if (ascii_stricmp(ext, "HMP") == 0 || ascii_stricmp(ext, "X") == 0 || ascii_stricmp(ext, "OBJ") == 0 ||
                 ascii_stricmp(ext, "MDL") == 0) core_.app_flags |= 0x84;
        else if (ascii_stricmp(ext, "AVI") == 0 || ascii_stricmp(ext, "MPG") == 0 || ascii_stricmp(ext, "WMV") == 0)
            core_.app_flags |= 0x40;
        else if (ascii_stricmp(ext, "TGA") == 0 || ascii_stricmp(ext, "DDS") == 0 || ascii_stricmp(ext, "BMP") == 0 ||
                 ascii_stricmp(ext, "PCX") == 0) {
            core_.app_flags |= 4;
            if (ext.size() >= 2 && core_.app_file.size() >= 3) {
                const auto marker = core_.app_file.substr(core_.app_file.size() - 3, 2);
                if (marker == "+6") core_.app_flags |= 0x10;
                else if (marker == "+2") core_.app_flags |= 0x20;
                else core_.app_flags |= 0x80;
            }
        } else if ((core_.app_flags & 3u) == 0) {
            core_.status("\nUnknown file format: %s", core_.app_file.c_str());
            return 0;
        }
        // 1001bef0: application basename and script file cell.
        const auto base = strip_extension(core_.app_file);
        core_.exe_name = basename_of(base);
        core_.script_file = core_.app_file;
    }
    core_.status("\n");
    init_plugin_state(state_);
    load_ackport(core_, state_);
    clear_input_values(state_);
    clear_event_cells(state_);
    init_scheduler(core_, state_);
    init_request_state(core_, state_);
    init_engine_lists(state_);
    init_font_lists(state_);
    install_pointer_vars(core_, state_);
    install_engine_vars(core_, state_, image_);
    install_engine_strings(core_, state_);
    install_local_vectors(core_, state_);
    init_callback_table(state_);
    clock_.sample(1, native_counter_nanoseconds()); // 100788c0(1), result discarded
    detect_input_devices(core_, state_, platform_);
    if (core_.options.input_devices & 1u) core_.status("\nMouse found");
    if (core_.options.input_devices & 2u) core_.status("\nJoystick found");
    if (core_.options.input_devices & 4u) core_.status("\n3D navigation device found");
    if (core_.options.sound) report_sound(core_, state_);
    if (core_.options.video) select_device(core_, state_, platform_.device_caps());
    const auto archives = register_archive(resources_, core_.archive_name, core_.work_dir);
    if (archives > 2) {
        if ((core_.runtime_caps() & 0x8000u) == 0) return 0;
        throw std::runtime_error("1002f230: main WRS checksum verification is not ported");
    }
    init_world_state(core_, state_);
    create_default_materials(core_, state_);
    create_default_view(core_, state_);
    if (core_.app_flags & 0x74u) state_.vars["collision_mode"].x() = 0;
    state_.vars["MAX_ENTITIES"].x() = core_.options.nexus_mb * 0x6400;
    state_.vars["edition"].x() = (core_.edition << 10) - 0x400;
    state_.vars["sys_winversion"].x() = static_cast<GameValue>(windows_version() << 10);
    if ((core_.runtime_caps() & 0x4000u) == 0 && core_.options.no_check) return 0;
    if ((core_.runtime_caps() & 0x80u) == 0 && core_.options.network) { core_.options.network = 0; }
    if ((core_.runtime_caps() & 0x4000u) == 0 && core_.options.monitor) return 0;
    const auto progress = [this] { core_.status("."); send({0x1501, 0, 0}); };
    load_default_font(core_, bmaps_, state_.objects, state_.symbols, loader_, progress); // 10011bf0
    if (core_.app_flags & 1u)
        throw std::runtime_error("10025fe0: internal WDL script startup is not ported");
    if ((core_.app_flags & 3u) != 0) {
        if ((core_.app_flags & 1u) == 0) {
            const std::string wdl = core_.exe_name.substr(0, 0x1b) + ".WDL";
            const int result = load_wdl_resources(resources_, core_.work_dir, wdl, core_.script, core_script_services(core_));
            if (result >= 0 && core_.script.error_count != 0) {
                core_.status("\nWDL error!");
                return 0;
            }
            scan_plugins();
            mount_wrs_files();
            load_link_application(core_, state_, script_, registry_, loader_, image_); // native metadata and registry link
            if (!script_.present || script_.bytes.empty() || script_.bytes[0] == 0) {
                if ((core_.app_flags & 0x100u) == 0) {
                    core_.status("\nError compiling %s", core_.app_file.c_str());
                    return 0;
                }
                core_.app_flags &= ~2u;
            }
        } else throw std::runtime_error("10024750: WDL text application compilation is not ported");
        core_.log_printf("\nRunning %s", core_.app_file.c_str());
    } else if (core_.app_flags & 0x74u)
        throw std::runtime_error("100117a0: viewer application (#include <viewer.c>) is not ported");
    const auto warn = state_.vars["warn_level"].x();
    state_.vars["warn_level"].x() = 0;
    load_sound(core_, state_, loader_, "beep.wav", progress);
    state_.vars["warn_level"].x() = warn;
    build_var_id_table(state_);
    if (core_.script.error_count != 0) {
        core_.status("\n%d runtime errors", static_cast<int>(core_.script.error_count));
        return 0;
    }
    if (core_.script.parse_flags & 8u) return 1;
    core_.startup_print = 0;
    core_.startup_print_word = 0;
    state_.previous_timestamp = static_cast<float>(clock5());
    timing_ = TimingState(state_.previous_timestamp);
    sync_timing_from_vars();
    continuation_ = std::make_unique<Continuation>(state_.arena_first, state_.arena_second, runtime_);
    continuation_ready_ = true;
    ScriptVM::Services vm_services{core_, state_, script_, registry_, *continuation_, platform_,
        [this](std::string_view name) { return initialize_level(name); },
        [this](std::int32_t width, std::int32_t height, std::int32_t depth, std::int32_t fullscreen) {
            state_.vars["screen_size"].value[0] = width;
            state_.vars["screen_size"].value[1] = height;
            state_.vars["video_depth"].x() = depth;
            state_.vars["video_screen"].x() = fullscreen ? 0x400 : 0x800;
            apply_video_mode();
        }};
    script_vm_ = std::make_unique<ScriptVM>(std::move(vm_services));
    input_frame(); // 1002e640 (result ignored)
    if (core_.options.network) throw std::runtime_error("1001abd0: network session open is not ported");
    auto& run_mode = state_.vars["run_mode"].x();
    if (core_.app_flags & 3u) run_mode = 0x400;
    else if (core_.app_flags & 0x80u) run_mode = 0xc00;
    else if (core_.app_flags & 0x30u) run_mode = 0x1000;
    else if (core_.app_flags & 0x40u) run_mode = 0x1400;
    else if (core_.app_flags & 4u) run_mode = 0x800;
    run_mode |= 0x2000;
    const float startup_ts = frame_timing_prefix(core_, state_, platform_, 0, [this] { return clock5(); });
    prepare_frame_timing(timing_, startup_ts, static_cast<std::int32_t>(core_.frame_index));
    sync_timing_to_vars();
    init_video_vars(core_, state_, platform_, loader_, image_);
    return 2;
}

void Engine::scan_plugins() {
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path directory = core_.work_dir / core_.script.plugin_dir;
    std::vector<std::string> names;
    for (const auto& entry : fs::directory_iterator(directory, error)) {
        const auto name = entry.path().filename().string();
        if (ascii_stricmp(extension_of(name), "dll") != 0) continue;
        names.push_back(name);
    }
    std::sort(names.begin(), names.end());
    for (const auto& name : names) {
        if (ascii_stricmp(name, "ackport.dll") == 0 || ascii_stricmp(name, "acknex.dll") == 0 ||
            ascii_stricmp(std::string_view(name).substr(0, 4), "d3dx") == 0 ||
            ascii_stricmp(std::string_view(name).substr(0, 5), "physx") == 0 ||
            ascii_stricmp(std::string_view(name).substr(0, 6), "nxchar") == 0)
            continue;
        const auto path = directory / name;
        // 10011630: a DLL without A6_DLLAPI/A5_DLLAPI is unloaded again.
        if (!pe_has_export(path, "A6_DLLAPI") && !pe_has_export(path, "A5_DLLAPI")) continue;
        if (ascii_stricmp(name, "ackwii.dll") == 0)
            throw std::runtime_error("1002d360: ackwii Bluetooth input is not ported");
        // Native plugin record: loaded but unported; its exports throw if a script
        // binding ever resolves to them (no Windows DLL code is executed).
        if (plugins_.size() >= 64) break; // 10210e10 slot capacity
        plugins_.push_back(name);
        core_.status("\n%s opened", name.c_str());
    }
}

void Engine::mount_wrs_files() {
    namespace fs = std::filesystem;
    std::error_code error;
    std::vector<std::string> names;
    for (const auto& entry : fs::directory_iterator(core_.work_dir, error)) {
        const auto name = entry.path().filename().string();
        if (ascii_stricmp(extension_of(name), "wrs") == 0) names.push_back(name);
    }
    std::sort(names.begin(), names.end());
    for (std::size_t i = 0; i < names.size() && i < 32; ++i) {
        register_archive(resources_, names[i], core_.work_dir);
        core_.status("\n%s opened", names[i].c_str());
    }
}

void Engine::sync_timing_from_vars() {
    auto& v = state_.vars;
    timing_.time_step = v["time_step"].x();
    timing_.time_factor = v["time_factor"].x();
    timing_.time_smooth = v["time_smooth"].x();
    timing_.time_frame = v["time_frame"].x();
    timing_.total_ticks = v["total_ticks"].x();
    timing_.total_secs = v["total_secs"].x();
    timing_.total_frames = v["total_frames"].x();
    timing_.fps_max = v["fps_max"].x();
    timing_.fps_min = v["fps_min"].x();
    timing_.fps_lock = v["fps_lock"].x();
    timing_.TIME_TOTAL = v["TIME_TOTAL"].x();
    timing_.TIME_FAC = v["TIME_FAC"].x();
    timing_.record_mode = v["record_mode"].x();
    timing_.freeze_mode = v["freeze_mode"].x();
    timing_.debug_mode = v["debug_mode"].x();
    timing_.previous_timestamp = state_.previous_timestamp;
    timing_.elapsed_seconds = state_.elapsed_seconds;
}

void Engine::sync_timing_to_vars() {
    auto& v = state_.vars;
    v["time_step"].x() = timing_.time_step;
    v["time_factor"].x() = timing_.time_factor;
    v["time_smooth"].x() = timing_.time_smooth;
    v["time_frame"].x() = timing_.time_frame;
    v["total_ticks"].x() = timing_.total_ticks;
    v["total_secs"].x() = timing_.total_secs;
    v["total_frames"].x() = timing_.total_frames;
    v["fps_max"].x() = timing_.fps_max;
    v["fps_min"].x() = timing_.fps_min;
    v["fps_lock"].x() = timing_.fps_lock;
    v["TIME_TOTAL"].x() = timing_.TIME_TOTAL;
    v["TIME_FAC"].x() = timing_.TIME_FAC;
    v["record_mode"].x() = timing_.record_mode;
    v["freeze_mode"].x() = timing_.freeze_mode;
    v["debug_mode"].x() = timing_.debug_mode;
    state_.previous_timestamp = timing_.previous_timestamp;
    state_.elapsed_seconds = timing_.elapsed_seconds;
}

int Engine::input_frame() {
    auto& v = state_.vars;
    if (publish_keyboard_buffers(state_.keyboard, input_queue_, v["inkey_active"].x())) return 1;
    // 1002d8c0 window/keyboard projection.
    v["key_any"].x() = 0;
    v["window_focus"].x() = platform_.foreground() ? 0x400 : 0;
    const auto [wx, wy] = platform_.window_position();
    const bool fullscreen = state_.cells[0x1022b00c] != 0;
    v["window_pos"].value[0] = fullscreen ? 0 : wx << 10;
    v["window_pos"].value[1] = fullscreen ? 0 : wy << 10;
    if (state_.keyboard.last_key) {
        v["key_lastpressed"].x() = static_cast<GameValue>(state_.keyboard.last_key << 10);
        state_.keyboard.last_key = 0;
    }
    project_keyboard_values(state_.keyboard, input_queue_);
    if (core_.options.input_devices & 1u) {
        const auto mouse = platform_.poll_mouse();
        const auto width = static_cast<std::int32_t>(state_.cells[0x1022b054]);
        const auto height = static_cast<std::int32_t>(state_.cells[0x1022b058]);
        v["MOUSE_VALID"].x() = mouse.client_x >= 0 && mouse.client_y >= 0 && mouse.client_x < width &&
                               mouse.client_y < height ? 0x400 : 0;
        v["MOUSE_CURSOR"].value[0] = mouse.client_x << 10;
        v["MOUSE_CURSOR"].value[1] = mouse.client_y << 10;
        v["MICKEY"].value[0] = mouse.dx << 10;
        v["MICKEY"].value[1] = mouse.dy << 10;
        v["MICKEY"].value[2] = mouse.dz << 10;
        const auto focused = v["window_focus"].x() != 0;
        state_.cells[0x102257b8] = (mouse.buttons & 1u) && focused ? 0x400 : 0;
        state_.cells[0x102257bc] = (mouse.buttons & 2u) && focused ? 0x400 : 0;
        state_.cells[0x102257c0] = (mouse.buttons & 4u) && focused ? 0x400 : 0;
    }
    // 1002dd20: no TDxInput 3D-mouse COM objects exist, so it writes nothing.
    advance_keyboard_motion(state_.motion, state_.keyboard, input_queue_);
    return 0;
}

std::int32_t Engine::call_event(std::uint32_t cell) {
    const auto found = state_.events.find(cell);
    if (found == state_.events.end() || found->second == 0) return state_.vars["result"].x();
    const auto index = static_cast<std::size_t>(found->second - 1);
    const auto result = script_vm_->invoke(registry_.at(index).code_offset);
    state_.vars["result"].x() = result;
    return result;
}

bool Engine::dispatch_script_and_input() {
    if (!continuation_ready_) throw std::runtime_error("10019150: scheduler arenas are not initialized");
    runtime_.dispatched_count = 0;
    runtime_.dispatch_flags &= ~2u;
    runtime_.time_step = timing_.time_step;
    runtime_.time_frame = timing_.time_frame;
    runtime_.debug_mode = timing_.debug_mode;
    runtime_.freeze_mode = timing_.freeze_mode;
    runtime_.proc_mode = state_.vars["proc_mode"].x();
    if (!continuation_->dispatch()) return false;
    call_event(0x10200a48); // on_frame
    if (state_.vars["MOUSE_MOVING"].x() == 0 && state_.vars["ENABLE_MOUSE"].x() != 0) call_event(0x10200cb0);
    if (core_.window_flags & 0x200u) {
        if (state_.events.contains(0x10200c5c) && state_.events[0x10200c5c] != 0) call_event(0x10200c5c);
        else core_.exit_requests |= 0x40u; // sys_exit("")
    }
    if (core_.window_flags & 0x10000u) call_event(0x10200d08);
    if (core_.window_flags & 0x20000u) call_event(0x10200b3c);
    if (core_.window_flags & 0x40000u) call_event(0x10200cb4);
    core_.window_flags &= 0xfff8fdffu;
    if (state_.vars["enable_key"].x() != 0) {
        for (std::size_t i = 0; i < 128; ++i) {
            if (input_queue_.key_edges[i] == std::byte{}) continue;
            input_queue_.key_edges[i] = std::byte{};
            call_event(0x10200d38u + 4u * static_cast<std::uint32_t>(i));
            call_event(0x10200a8c);
        }
    } else input_queue_.key_edges.fill(std::byte{});
    advance_timing_seconds(timing_);
    sync_timing_to_vars();
    return true;
}

void Engine::apply_video_mode() {
    if (core_.options.video == 0 || state_.cells[0x105bc94c] != 0) return;
    state_.cells[0x105bc94c] = 1;
    const auto& size = state_.vars["screen_size"].value;
    const bool fullscreen = core_.options.windowed == 0 && state_.vars["video_screen"].x() == 0x400;
    if (!platform_.set_display_mode(size[0] >> 10, size[1] >> 10, fullscreen))
        throw std::runtime_error("10034720: no native display mode for the selected video mode");
    state_.cells[0x1022b054] = static_cast<std::uint32_t>(size[0] >> 10);
    state_.cells[0x1022b058] = static_cast<std::uint32_t>(size[1] >> 10);
    state_.cells[0x1022b00c] = fullscreen ? 1u : 0u;
    if (!render_device_) render_device_ = std::make_unique<render::D3d9Device>(
        static_cast<std::uint32_t>(size[0] >> 10), static_cast<std::uint32_t>(size[1] >> 10));
    // 1004c700 particle pool: count*120 bytes zeroed.
    const auto count = std::clamp(state_.vars["MAX_PARTICLES"].x() >> 10, 0, 0x100000);
    state_.cells[0x1022e0e4] = static_cast<std::uint32_t>(count);
    state_.cells[0x1022e0e8] = 0x78;
}

std::uint32_t Engine::step_frame() {
    const char* user = state_.user_name->text();
    if (*user != 0) {
        if (ascii_stricmp(user, core_.author.data()) != 0 ||
            (state_.vars["version"].x() >> 10) != static_cast<GameValue>(core_.edition_flag) + 7) {
            core_.window_flags &= ~8u;
            return 0;
        }
    }
    // 1001aa40 demo playback: no demo file is open on this path.
    if (input_frame() != 0) {
        core_.log_printf("\nForced exit");
        core_.window_flags &= ~8u;
        return 0;
    }
    sync_timing_from_vars();
    const float frame_ts = frame_timing_prefix(core_, state_, platform_, 1, [this] { return clock5(); });
    prepare_frame_timing(timing_, frame_ts, static_cast<std::int32_t>(core_.frame_index));
    sync_timing_to_vars();
    if (core_.frame_index == 0) {
        if (state_.vars["video_screen"].x() != 0 && (core_.runtime_caps() & 0x4000u) == 0)
            platform_.sleep_ms(1003);
        script_vm_->start_main();
        platform_.set_cursor_visible(true); // 100330d0
        state_.vars["total_frames"].x() = 0x400;
        if (state_.vars["video_screen"].x() <= 0) {
            core_.options.no_video_window = 1;
            core_.options.video = 0;
            core_.status("\n\n");
        } else if ((core_.exit_requests & 0x40u) == 0) apply_video_mode();
        if (core_.app_flags & 4u)
            static_cast<void>(initialize_level(core_.app_file));
        if (core_.app_flags & 0x40u) throw std::runtime_error("1000a9d0: media application start is not ported");
        if (core_.app_flags & 1u) throw std::runtime_error("10017490: WDL main-object start is not ported");
        core_.first_frame_log = 1;
    }
    ++core_.frame_index;
    if (core_.first_frame_log) core_.log_printf("\nMain loop at %3.3f", clock5());
    if (!dispatch_script_and_input()) {
        core_.log_printf("\nForced exit");
        return 0;
    }
    update_particles();
    update_media();
    update_volumes();
    if (process_requests() != 0) {
        core_.log_printf("\nNormal exit at %3.3f", clock5());
        core_.window_flags &= ~8u;
        return 0;
    }
    update_world();
    render_frame();
    core_.first_frame_log = 0;
    return 1;
    // Source order after this boundary: 10031c70, 10028dc0, 10028320 (exit/level),
    // 10043600 (world), 1001a4a0 (render).
}

std::uint32_t Engine::frame() {
    if (core_.closed) return 0;
    if (core_.phase < 4) core_.phase = 4;
    while (core_.window_flags & 8u) {
        if (!dispatch_one()) break;
    }
    if ((core_.window_flags & 0x108u) == 8u) {
        const auto result = step_frame();
        if (core_.phase < 5) core_.phase = 5;
        return result;
    }
    return 0;
}

std::uint32_t Engine::close() {
    if (core_.closed) return core_.exit_code;
    core_.closed = 1;
    core_.phase = 0;
    if ((core_.app_flags & 8u) == 0) {
        if ((core_.window_flags & 0x400u) == 0) {
            core_.window_flags |= 0x100u;
            reset_input_ring(0);
        }
        platform_.destroy_window();
        core_.log_printf("\nClose window at %3.3f", clock5());
    }
    platform_.close_audio();
    script_vm_.reset();
    entity_renderer_.reset();
    render_device_.reset();
    actor_level_.reset();
    actor_runtime_.reset();
    if (core_.log) { std::fclose(core_.log); core_.log = nullptr; } // 1015a3f4 _fcloseall
    continuation_.reset();
    continuation_ready_ = false;
    return core_.exit_code;
}

void Engine::window_proc(const WindowMessage& message) {
    const auto msg = message.message;
    switch (msg) {
    case 0xf: // WM_PAINT
        paint_start_window();
        return;
    case 2: // WM_DESTROY
        send({0x102, 0x20, 0});
        core_.window_flags &= ~8u;
        send({0x1520, 0, 0});
        core_.window_flags |= 0x400u;
        return;
    case 5: // WM_SIZE
        if (core_.window_flags & 8u) {
            if (message.wparam == 0) core_.window_flags |= 0x40000u;
            else if (message.wparam == 1) core_.window_flags |= 0x20000u;
            else if (message.wparam == 2) core_.window_flags |= 0x10000u;
        }
        return;
    case 0x10: // WM_CLOSE
        if (core_.window_flags & 8u) { core_.window_flags |= 0x200u; return; }
        post({0x102, 0x1b, 0});
        return;
    case 0x1c: { // WM_ACTIVATEAPP (1003cdb0)
        auto& previous = state_.cells[0x1022ab90];
        if (previous != message.wparam) {
            previous = message.wparam;
            input_queue_.words.fill(0);
            input_queue_.read = input_queue_.write = 0;
        }
        return;
    }
    case 0x100:
    case 0x104: { // KEYDOWN
        const auto scan = static_cast<std::uint32_t>(message.lparam) >> 16 & 0x7f;
        if (state_.keyboard.physical[scan] == std::byte{}) {
            state_.keyboard.pending[scan] = std::byte{1};
            state_.keyboard.last_key = scan;
        }
        state_.keyboard.physical[scan] = std::byte{1};
        if (core_.input_override == 0 && message.wparam < 256) {
            input_queue_.words[input_queue_.write] = message.wparam;
            input_queue_.write = (input_queue_.write + 1) & 0xf;
        }
        return;
    }
    case 0x101:
    case 0x105: {
        const auto scan = static_cast<std::uint32_t>(message.lparam) >> 16 & 0x7f;
        state_.keyboard.physical[scan] = std::byte{};
        return;
    }
    case 0x102:
    case 0x106: { // CHAR
        input_queue_.words[input_queue_.write] = message.wparam & 0xff;
        input_queue_.write = (input_queue_.write + 1) & 0xf;
        if ((core_.window_flags & 8u) == 0 && message.wparam == 0x1b) core_.window_flags |= 0x10u;
        return;
    }
    case 0x111: // WM_COMMAND
        if (message.wparam == 2) {
            if ((core_.window_flags & 2u) && (core_.window_flags & 8u) == 0 && (core_.window_flags & 0x100u) == 0) {
                send({0x1520, 0, 0});
                core_.window_flags |= 8u;
                reset_input_ring(1);
            }
        } else if (message.wparam == 3) {
            core_.window_flags |= 0x10u;
            if ((core_.window_flags & 8u) == 0) {
                post({0x102, 0x1b, 0});
                if (core_.end_window_state != 0x150f) post({0x1522, 0, 0});
                drain();
            }
        }
        return;
    case 0x1501: // progress
        ++core_.progress_count;
        drain();
        return;
    case 0x150e:
        core_.log_printf("\n%s opened", "Start Window");
        core_.window_flags &= ~0x10u;
        start_window_ = find_wdf_window(wdf_, 0);
        if (start_window_) {
            platform_.set_client_size(start_window_->width, start_window_->height);
            platform_.set_title(start_window_->title);
            paint_start_window();
            if (!((core_.runtime_caps() & 0x4000u) && core_.options.no_window)) platform_.show(true);
        }
        send({0x151a, 0, 0});
        drain();
        core_.start_window_shown = 1;
        post({0x1502, 0, 0});
        return;
    case 0x150f:
        if (core_.end_window_state != 0x150f) {
            core_.end_window_state = 0x150f;
            input_queue_.words.fill(0);
            input_queue_.read = input_queue_.write = 0;
            core_.window_flags &= ~0x10u;
            if (!find_wdf_window(wdf_, 1)) core_.window_flags |= 0x10u;
            send({0x151a, 0, 0});
            drain();
        }
        return;
    case 0x1502: {
        core_.progress_count = 0;
        const int result = start_application();
        if (result > 1 && (core_.window_flags & 0x10u) == 0) {
            core_.window_flags |= 2u;
            send({0x151f, 0, 0});
            post({0x111, 2, 0}); // no start button in the shipped WDF
            if (core_.phase < 3) core_.phase = 3;
            return;
        }
        platform_.show(true);
        if (core_.window_flags & 0x10u) {
            core_.status("\nShutdown");
            platform_.sleep_ms(2000);
        } else if (result == 1) {
            core_.status("\nFinished");
            platform_.sleep_ms(1000);
        } else if (result == 0) {
            post({0x102, 0x20, 0});
            post({0x1521, 0, 0});
            drain();
        }
        core_.window_flags |= 0x10u;
        post({0x1509, 0, 0});
        return;
    }
    case 0x1509:
        if ((core_.window_flags & 0x400u) == 0) {
            core_.window_flags = (core_.window_flags & ~8u) | 0x400u;
            if (core_.options.no_video_window == 0 && (core_.window_flags & 0x100u)) {
                core_.start_window_shown = 0;
                send({0x150f, 0, 0});
                core_.start_window_shown = 1;
            }
            if (core_.window_flags & 2u) core_.window_flags &= ~2u;
            if (start_window_ && core_.options.no_video_window == 0) {
                // 1003cf80: override, pending ring word, or a native pump ends the wait.
                while ((core_.window_flags & 0x10u) == 0 && core_.input_override == 0 &&
                       input_queue_.read == input_queue_.write && (platform_.poll_mouse().buttons & 1u) == 0) {
                    platform_.sleep_ms(100);
                    drain();
                }
            }
            core_.log_printf("\nClose window");
            platform_.destroy_window();
            core_.log_printf("\nClose log");
        }
        return;
    case 0x151a:
    case 0x151e:
    case 0x151f:
    case 0x1520:
    case 0x1521:
    case 0x1522:
        if (start_window_ && start_window_->callbacks)
            throw std::runtime_error("10037cb0/10037d10: WDF window callbacks are not ported");
        return;
    default:
        return; // DefWindowProc equivalent: no engine-state effect
    }
}
} // namespace supercan::engine
