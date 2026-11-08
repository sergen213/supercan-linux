#include "engine/engine_state.hpp"

#include "engine/platform.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>

namespace supercan::engine {
namespace {
std::uint32_t& cell(EngineState& state, std::uint32_t address) { return state.cells[address]; }
GameValue& var(EngineState& state, std::string_view name) { return state.vars[name].x(); }
std::string upper(std::string text) {
    for (char& c : text) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    return text;
}
std::int32_t i32(std::uint32_t value) { return static_cast<std::int32_t>(value); }
} // namespace

void init_render_defaults(EngineCore& core, EngineState& state) {
    (void)core;
    state.max_point_size = 1.0f;             // 105bca68 FLD1/FSTP32
    // 105bc958 lives in core.options.render_flags (1001af00 applies 0x1001/-W3D).
    state.q_scale = 0x400;                   // 101f550c
    cell(state, 0x105bc960) = 0;
    state.texture_limit_dim = 0x2000;        // 105bc954
    cell(state, 0x105bca80) = 1;
    state.max_lights = 8;                    // 105bc95c
    state.max_primitives = 0x8000;           // 105bc964
    state.max_vertex_index = 0x8000;         // 105bca84
    cell(state, 0x1022b054) = 640;           // back-buffer width
    cell(state, 0x1022b058) = 480;
    cell(state, 0x105bc94c) = 0;             // video mode not applied yet
}

void init_resource_tables(EngineState& state) {
    cell(state, 0x1022827c) = 0;             // memory registry count
    cell(state, 0x10228270) = 0;             // archive count (StartupResources owns it)
    cell(state, 0x1022838c) = 0;             // member count (Resources::entry_count)
    cell(state, 0x10228280) = 0x80;
    cell(state, 0x10228388) = 0x400;
    cell(state, 0x1022826c) = 0x400;
}

void select_edition(EngineCore& core, const EngineImage& image) {
    core.publish_key = image.u32(0x101e4360);
    for (int i = 0; i < 4; ++i) core.edition_row[static_cast<std::size_t>(i)] = image.u32(0x101e1300u + 4u * static_cast<unsigned>(i));
    if (const auto name = image.u32(0x101e1310)) core.edition_name = image.string(name);
    // 10019740
    core.edition = static_cast<std::int32_t>(core.publish_key & 0xf);
    core.edition_flag = (core.publish_key >> 4) & 1u;
    if (core.edition == 6) { core.team = 1; core.edition = 4; }
    else if (core.edition == 7) { core.team = 1; core.edition = 5; }
    else core.team = 0;
    // 10019790
    if (core.edition < 0) { core.publish_message.clear(); return; }
    if (core.edition == 6 || core.edition == 10) {
        core.publish_message = "\nPublish disabled";
        core.edition = -1;
        return;
    }
    if (core.edition > 0) {
        if (core.edition < 2) core.edition = 2;
        else if (core.edition > 7) core.edition = 7;
        const std::uint32_t row = 0x1018e378u + static_cast<std::uint32_t>(core.edition * 5 - 10) * 4u;
        for (int i = 0; i < 4; ++i) core.edition_row[static_cast<std::size_t>(i)] = image.u32(row + 4u * static_cast<unsigned>(i));
        core.edition_name = image.string(image.u32(row + 16));
    }
}

void publish_author(EngineCore& core, const EngineImage& image) {
    const std::string app = image.string(0x101e4348);
    if (!app.empty()) core.app_file = upper(app.substr(0, 0x14)); // strncpy_s 0x100/0x14 + _strupr
    const std::uint32_t nexus = image.u32(0x101e435c);
    if (nexus != 0 && static_cast<std::uint32_t>(core.options.nexus_mb) <= nexus)
        core.options.nexus_mb = static_cast<std::int32_t>(nexus);
    for (int i = 0; i < 19; ++i)
        core.author[static_cast<std::size_t>(i)] = static_cast<char>(image.u8(0x101e431cu + static_cast<unsigned>(i)) ^ 0xa5);
    core.author[19] = 0;
    core.log_printf("\nAuthor: %s", core.author.data());
    const std::uint32_t stored = image.u32(0x101e4298);
    if (core.options.no_check != 0) { core.checksum = core.checksum_stored = stored; return; }
    const auto bytes = read_asset_file(core.module_path);
    const auto header = find_compiled_header(bytes);
    if (header == std::numeric_limits<std::size_t>::max()) {
        core.script_error("Can't open", "engine damaged", nullptr, core.module_path.string().c_str());
        ++core.script.error_count;
        return;
    }
    if (core.checksum == 0) {
        core.checksum_stored = stored;
        for (std::size_t i = 0; i < header + 8; ++i) core.checksum += bytes[i];
        for (std::size_t i = header + 0xc; i < bytes.size(); ++i) core.checksum += bytes[i];
    }
    if (core.checksum != stored) {
        core.script_error("Can't open", "engine damaged", nullptr, core.module_path.string().c_str());
        ++core.script.error_count;
    }
}

void init_engine_interface(EngineState& state) {
    cell(state, 0x1020c6c4) = 0x1ff;
    cell(state, 0x1020c6c8) = 0x1020c5ec;
    cell(state, 0x1020c5ec) = 0x100114b0;
    cell(state, 0x1020c5f0) = 0x10011550;
    cell(state, 0x1020c5fc) = 0x10018b70;
    cell(state, 0x1020c604) = 0x101dee98;
    cell(state, 0x1020c5f4) = 0x1020c4e8;
    cell(state, 0x1020c5f8) = 0x1020c4ec;
    cell(state, 0x1020c6cc) = 0x10210880;
    cell(state, 0x1020c6d0) = 0x1020c630;
    cell(state, 0x1020c6d4) = 0x1020c5d8;
}

void init_plugin_state(EngineState& state) {
    cell(state, 0x10203da0) = 0x19000;
    cell(state, 0x10201084) = 0;
    cell(state, 0x1020379c) = 0;
    cell(state, 0x10203f1c) = 0;
    cell(state, 0x10203da4) = 0;
}

void load_ackport(EngineCore& core, EngineState& state) {
    if (core.runtime_caps() & 0x40000u) {
        std::filesystem::path found;
        if (resolve_path(core.work_dir, "ackport.dll", found))
            throw std::runtime_error("1000cea0: LoadLibraryA(ackport.dll) has no native equivalent");
        cell(state, 0x10201084) = 0; // LoadLibraryA failed: no InPort/OutPort
    }
    // 1002d360(0)
    for (std::uint32_t address : {0x102287f8u, 0x102287fcu, 0x10228800u, 0x10228804u, 0x10228830u})
        cell(state, address) = 0;
    if (core.runtime_caps() & 0x40u) cell(state, 0x10228ac0) = 0;
}

void clear_input_values(EngineState& state) {
    clear_keyboard_values(state.keyboard);
    state.joy_buttons.fill(0);
    state.joy2_buttons.fill(0);
    for (std::uint32_t address : {0x102257b8u, 0x102257bcu, 0x102257c0u, 0x102257c4u}) cell(state, address) = 0;
}

void clear_event_cells(EngineState& state) {
    state.events.clear(); // 10002a00 + 10001c80 zero every on_* cell
    cell(state, 0x10200ac4) = 0x10200b48;
    cell(state, 0x10200aed) = 0;
    cell(state, 0x10200ac8) = 0;
    cell(state, 0x10200c4c) = 0;
}

void init_scheduler(EngineCore& core, EngineState& state) {
    const auto size = static_cast<std::size_t>(core.options.nexus_mb) * 0x18000u;
    cell(state, 0x10210bec) = static_cast<std::uint32_t>(size);
    state.arena_first.assign(size, std::byte{});
    state.arena_second.assign(size, std::byte{});
    for (std::uint32_t address : {0x10210d18u, 0x10210bd4u, 0x10210cf4u, 0x10210cf8u, 0x10210d00u,
                                  0x10210be4u, 0x10210d04u, 0x10210bb8u, 0x10210d10u})
        cell(state, address) = 0;
    cell(state, 0x10210d08) = 0x1018e0c4; // "main"
}

void init_request_state(EngineCore& core, EngineState& state) {
    cell(state, 0x102251b0) = 0;
    core.exit_requests = 0;
    cell(state, 0x10223158) = 0;
    cell(state, 0x1022315c) = 0;
    cell(state, 0x102252b8) = 0;
}

void init_engine_lists(EngineState& state) {
    for (std::uint32_t address : {0x10210ba0u, 0x10210b2cu, 0x10210ba4u, 0x10210b28u, 0x1021e714u,
                                  0x1021e7a4u, 0x1021e79cu, 0x1021e794u, 0x10210aa4u, 0x10210a84u,
                                  0x10210a88u, 0x10210a98u, 0x1020c4f8u, 0x1020c58cu, 0x10210aa0u})
        cell(state, address) = 0;
}

void init_font_lists(EngineState& state) {
    cell(state, 0x10210ac4) = 0;
    cell(state, 0x10210aec) = 0;
    cell(state, 0x10210ae8) = 0;
    cell(state, 0x10210ac0) = 0;
}

void install_pointer_vars(EngineCore& core, EngineState& state) {
    static constexpr std::array<std::pair<std::string_view, std::uint32_t>, 18> entries{{
        {"MOUSE_MAP", 0xc}, {"MY_MAP", 0xc}, {"MY_ACTION", 6}, {"MY_FUNCTION", 6}, {"YOU", 4},
        {"YOUR", 4}, {"MY", 4}, {"ME", 4}, {"PLAYER", 4}, {"TOUCHED", 4}, {"WATCHED", 4},
        {"PASSABLE_ENT", 4}, {"MOUSE_ENT", 4}, {"SKY_CUBE_LEVEL", 4}, {"SKY_DOME_LEVEL", 4},
        {"RENDER_VIEW", 0x16}, {"MY_STRING", 2}, {"MTL", 0xd}}};
    for (const auto& [name, type] : entries) {
        if (state.symbols.define(core, name, 0x1e, nullptr, 0) == -2)
            throw std::runtime_error("100292f0: symbol allocation failed");
        Symbol* sym = state.symbols.last();
        if (!sym) throw std::runtime_error("100292f0: symbol rejected: " + std::string(name));
        sym->flags |= 1u;
        auto descriptor = std::make_unique<EngineState::PointerVar>();
        descriptor->name = std::string(name);
        descriptor->type = type;
        sym->data = descriptor.get();
        state.pointer_vars.push_back(std::move(descriptor));
    }
}

void install_engine_vars(EngineCore& core, EngineState& state, const EngineImage& image) {
    state.vars.install(image);
    for (std::size_t i = 0; i < state.vars.size(); ++i) {
        auto& variable = state.vars.at(i);
        if (state.symbols.define(core, variable.name, 9, nullptr, 0) == -2)
            throw std::runtime_error("10028520: symbol allocation failed");
        Symbol* sym = state.symbols.last();
        if (!sym) throw std::runtime_error("10028520: variable rejected: " + variable.name);
        sym->flags |= 1u;
        sym->data = &variable;
    }
    cell(state, 0x1020c5c4) = 0x105bb680;
    cell(state, 0x1020c5c8) = 0x105bb640;
    cell(state, 0x1020c5cc) = 0x105bb368;
    cell(state, 0x1020c5d0) = 0x105bb428;
    cell(state, 0x1020c5d4) = 0x105bb6c0;
    cell(state, 0x1020c5bc) = 0x105bb3e8;
    cell(state, 0x1020c5b8) = 0x10225b70;
    if ((core.app_flags & 1u) == 0) {
        cell(state, 0x102256a4) = cell(state, 0x1020bfdc) = 0x10225b74;
        cell(state, 0x102255a8) = cell(state, 0x1020bfd4) = 0x10225b80;
        cell(state, 0x10225758) = cell(state, 0x1020bff4) = 0x10225bb4;
    }
    cell(state, 0x1022820c) = 1;
}

void install_engine_strings(EngineCore& core, EngineState& state) {
    const auto make = [&](std::string_view name, std::size_t length, std::uint32_t flags) {
        auto* object = state.objects.create<StringObject>(core, state.symbols, name, 2, 0x2000000, state.string_list);
        if (!object) throw std::runtime_error("1002afd0: string object rejected: " + std::string(name));
        state.named_strings[std::string(name)] = object;
        object->capacity = static_cast<std::int32_t>(length) + 1;
        object->flags |= flags;
        object->cursor = -1;
        return object;
    };
    const auto owned = [&](std::string_view name, std::size_t length) {
        auto* object = make(name, length, 0x20);
        object->owned.assign(length + 1, 0);
        return object;
    };
    const auto borrowed = [&](std::string_view name, std::size_t length, std::uint32_t flags,
                              std::function<const char*()> text) {
        auto* object = make(name, length, flags);
        object->flags |= 4u;
        object->external = std::move(text);
        return object;
    };
    const auto lines = [](StringObject* object) {
        std::int32_t count = 1;
        for (const char* p = object->text(); *p; ++p) if (*p == '\n') ++count;
        object->line_count = count;
    };
    owned("MESSAGE", 0x100);
    owned("TEX_NAME", 0x50);
    owned("DEBUG_STR", 0x400);
    owned("WATCH_STR", 0x800);
    lines(borrowed("APP_NAME", 0x20, 0x20, [&core] { return core.exe_name.c_str(); }));
    lines(borrowed("LEVEL_NAME", 0x20, 0x20, [&state] { return state.level_name.c_str(); }));
    state.user_name = borrowed("USER_NAME", 0x14, 0x20, [&core] { return core.author.data(); });
    lines(state.user_name);
    lines(borrowed("PLAYER_NAME", 0x20, 0x20, [&core] { return core.options.player_name.c_str(); }));
    lines(borrowed("SESSION_NAME", 0x20, 0x20, [&core] { return core.options.session_name.c_str(); }));
    lines(borrowed("SERVER_NAME", 0x100, 0x20, [&core] { return core.options.server_ip.c_str(); }));
    lines(borrowed("SERVER_IP", 0x20, 0x20, [&state] { return state.server_ip.c_str(); }));
    auto* work_dir = make("WORK_DIR", 0x100, 0x20);
    work_dir->flags |= 4u;
    work_dir->external = [&core, work_dir] { work_dir->cache = core.work_dir.string(); return work_dir->cache.c_str(); };
    lines(work_dir);
    lines(borrowed("SAVE_DIR", 0x100, 0, [&core] { return core.script.save_dir.c_str(); }));
    auto* exe_dir = make("EXE_DIR", 0x100, 0);
    exe_dir->flags |= 4u;
    exe_dir->external = [&core, exe_dir] { exe_dir->cache = core.exe_dir.string(); return exe_dir->cache.c_str(); };
    lines(exe_dir);
    lines(borrowed("delimit_str", 2, 0, [] { return ","; }));
    lines(borrowed("path_name", 2, 0, [&state] { return state.path_name.c_str(); }));
    state.command_str = borrowed("command_str", 0x400, 0x20, [&core] { return core.command.c_str(); });
    lines(state.command_str);
}

void install_local_vectors(EngineCore& core, EngineState& state) {
    for (int i = 255; i >= 0; --i) {
        const std::string name = "_loc" + std::to_string(i);
        auto* object = state.objects.create<VectorObject>(core, state.symbols, name, 3, 0x13000000, state.loc_list);
        if (!object) throw std::runtime_error("1002b100: vector object rejected: " + name);
    }
    state.loc0 = static_cast<VectorObject*>(state.loc_list.head); // _loc0 is the list head
}

void init_callback_table(EngineState& state) {
    cell(state, 0x10228e4c) = 0x100307a0;
    cell(state, 0x10228e50) = 0x100307d0;
    cell(state, 0x10228e54) = 0x10030850;
    cell(state, 0x10228e58) = 0x10030890;
    cell(state, 0x10228e5c) = 0x10030b40;
    cell(state, 0x10228e60) = 0x1003e4e0;
    cell(state, 0x10228e68) = 0x100409b0;
    cell(state, 0x10228e6c) = 0x10030c00;
    cell(state, 0x10228e70) = 0x10030ab0;
    cell(state, 0x10228e74) = 0x10030c20;
}

void detect_input_devices(EngineCore& core, EngineState& state, Platform& platform) {
    // 1002d1f0 + button/axis housekeeping cells
    state.keyboard.physical.fill(std::byte{});
    state.keyboard.pending.fill(std::byte{});
    for (std::uint32_t address : {0x10228834u, 0x10228838u, 0x1022883cu, 0x10228818u, 0x1022881cu,
                                  0x10228820u, 0x1022860cu, 0x10228610u, 0x10228614u})
        cell(state, address) = 0;
    if (core.options.input_devices & 1u) {
        const bool present = platform.poll_mouse().present; // GetSystemMetrics(SM_MOUSEPRESENT)
        cell(state, 0x10228a60) = present ? 1u : 0u;
        if (!present) core.options.input_devices &= ~1u;
    }
    if (core.options.input_devices & 2u) {
        const auto count = platform.joystick_count();
        cell(state, 0x1022878c) = count;
        if (count == 0) core.options.input_devices &= ~2u;
        else {
            // 1002d690: joyGetDevCaps + joyGetPos for device 1 then device 0.
            // Cell values intentionally preserve the original's field arithmetic.
            const auto half_difference = [](std::uint32_t a, std::uint32_t b) {
                return static_cast<std::int32_t>(a >> 1) - static_cast<std::int32_t>(b >> 1);
            };
            if (const auto joystick = platform.read_joystick(1); joystick.available) {
                cell(state, 0x102287b4) = static_cast<std::uint32_t>(half_difference(joystick.buttons, joystick.axis_min[2]));
                cell(state, 0x102287b8) = static_cast<std::uint32_t>(half_difference(joystick.axis_min[4], joystick.axis_max[3]));
                cell(state, 0x102287bc) = static_cast<std::uint32_t>(half_difference(joystick.axis_max[4], joystick.axis_min[5]));
                cell(state, 0x102287c0) = static_cast<std::uint32_t>(half_difference(joystick.axis_max[5], joystick.caps));
                cell(state, 0x102287a4) = 0;
                cell(state, 0x102287ac) = joystick.position[4];
                cell(state, 0x102287b0) = joystick.position[5];
                cell(state, 0x10228798) = 1;
                if (joystick.position[4] || joystick.position[5]) cell(state, 0x1022879c) = 1;
                core.log_printf("\nDI %s %i axes %i buttons initialized", joystick.name.c_str(),
                                static_cast<int>(joystick.axes), static_cast<int>(joystick.buttons));
            }
            if (const auto joystick = platform.read_joystick(0); joystick.available) {
                cell(state, 0x102286bc) = static_cast<std::uint32_t>(half_difference(joystick.axis_max[2], joystick.axis_min[2]));
                cell(state, 0x102286c0) = static_cast<std::uint32_t>(half_difference(joystick.axis_max[3], joystick.axis_min[3]));
                cell(state, 0x102286c4) = static_cast<std::uint32_t>(half_difference(joystick.axis_max[4], joystick.axis_min[4]));
                cell(state, 0x102286c8) = static_cast<std::uint32_t>(half_difference(joystick.axis_max[5], joystick.axis_min[5]));
                cell(state, 0x102286a0) = 0;
                cell(state, 0x102286ac) = 0;
                cell(state, 0x102286b4) = joystick.position[3];
                cell(state, 0x102286b8) = joystick.position[4];
                if (joystick.position[3] || joystick.position[4]) cell(state, 0x102286a4) = 1;
                core.log_printf("\nDI %s %i axes %i buttons initialized", joystick.name.c_str(),
                                static_cast<int>(joystick.axes), static_cast<int>(joystick.buttons));
            }
        }
    }
    if (core.options.input_devices & 4u) core.options.input_devices &= ~4u; // no TDxInput COM objects
}

void report_sound(EngineCore& core, EngineState& state) {
    if (!state.sound_open) { core.options.sound = 0; return; }
    core.status("\n%s opened", state.sound_name.c_str());
}

void select_device(EngineCore& core, EngineState& state, const DeviceCaps& caps) {
    state.device_created = true;      // 10032fe0 DXFrame object
    state.device_result = 0;          // 10228f98 (enumeration succeeded)
    state.texture_mem = state.texture_free = -1;
    std::uint32_t& flags = core.options.render_flags; // 105bc958
    auto& d3d_caps = var(state, "D3D_CAPS");
    if (flags != 0) {
        const auto ops = caps.texture_op_caps;
        if (caps.max_simultaneous_textures >= 2 && (ops & 0x80u)) flags |= 0x10u;
        if ((ops & 0x40u) && (ops & 0x280u)) flags |= 0x8u;
        if ((ops & 0x40u) && (ops & 0x10u) && caps.max_texture_width > 0x200) flags |= 0x20u;
        if (!(caps.max_simultaneous_textures >= 2 && (ops & 0x40u) && (ops & 0x280u) && (ops & 0x10u) &&
              caps.max_texture_width >= 0x200))
            flags &= ~1u;
        if (caps.texture_caps & 0x4000u) flags |= 0x40u;
        if (caps.texture_filter_caps & 0x20000u) flags |= 0x100u;
        if (caps.raster_caps & 0x100u) flags |= 0x80u;
        if (caps.raster_caps & 0x20000u) flags |= 0x200u;
        if (caps.dev_caps & 0x10000u) { flags |= 0x400u; d3d_caps |= 0x400; }
        if (caps.dev_caps & 0x100000u) { flags |= 0x800u; d3d_caps |= 0x800; }
        if (caps.stencil_caps & 0x40u) d3d_caps |= 0x1000;
        else flags &= ~0x1000u;
        if (caps.texture_caps & 0x800u) d3d_caps |= 0x4000;
        if (caps.max_user_clip_planes >= 1) d3d_caps |= 0x8000;
    }
    const std::uint32_t max_dim = std::min(caps.max_texture_width, caps.max_texture_height);
    if (caps.max_active_lights != 0) state.max_lights = caps.max_active_lights;
    if (caps.max_primitive_count != 0) state.max_primitives = caps.max_primitive_count;
    if (caps.max_vertex_index != 0) state.max_vertex_index = caps.max_vertex_index;
    if (caps.max_point_size != 0.0f && !std::isnan(caps.max_point_size)) state.max_point_size = caps.max_point_size;
    const auto vs = caps.vertex_shader_version, ps = caps.pixel_shader_version;
    var(state, "d3d_shaderversion") = static_cast<GameValue>(
        (((vs & 0xffu) * 100u + (ps & 0xffu)) << 10) + 40u * ((vs & 0xff00u) * 100u + (ps & 0xff00u)));
    if (core.runtime_caps() & 4u) {
        if (caps.dev_caps & 0x80000u) core.status("\n%s  device %x detected", caps.description.c_str(), flags);
    } else var(state, "d3d_shaderversion") = 0;
    cell(state, 0x105bca80) = 1;
    state.texture_limit_dim = std::min(state.texture_limit_dim, static_cast<std::int32_t>(max_dim));
    if (flags != 0) state.texture_limit_dim = std::clamp(state.texture_limit_dim, 0x100, 0x400);
    else if (state.texture_limit_dim < 0x100) state.texture_limit_dim = 0x100;
    // Unsigned DIV by 101f550c, with the not-yet-measured -1 counters.
    var(state, "D3D_TEXMEMORY") = static_cast<GameValue>(static_cast<std::uint32_t>(state.texture_mem) / state.q_scale);
    var(state, "D3D_TEXTOTAL") = static_cast<GameValue>(static_cast<std::uint32_t>(state.texture_mem - state.texture_free) / state.q_scale);
    var(state, "D3D_TEXFREE") = static_cast<GameValue>(static_cast<std::uint32_t>(state.texture_free) / state.q_scale);
    var(state, "D3D_TEXLIMIT") = static_cast<GameValue>(static_cast<std::uint32_t>(state.texture_limit_dim) << 10);
    var(state, "D3D_TEXMAX") = var(state, "D3D_TEXLIMIT");
}

void init_world_state(EngineCore& core, EngineState& state) {
    const auto nexus_bytes = static_cast<std::size_t>(core.options.nexus_mb) << 20;
    state.nexus.assign(nexus_bytes, std::byte{});          // 1004c5f0
    var(state, "nexus") = 0;
    var(state, "max_nexus") = static_cast<GameValue>(nexus_bytes / state.q_scale);
    cell(state, 0x1022e0a8) = static_cast<std::uint32_t>(nexus_bytes);
    state.entity_pool.assign(static_cast<std::size_t>(core.options.nexus_mb) * 0x3070u + 0x1f000u, std::byte{});
    cell(state, 0x105bcab8) = cell(state, 0x105bcae8) = cell(state, 0x105bcb24) = 0;
    // 1005f6e0 (+10049100/+10048590)
    cell(state, 0x1022da88) = 0;
    cell(state, 0x1022db54) = 0;
    cell(state, 0x1022da94) = 1;
    cell(state, 0x1022db94) = 0x1234;
    cell(state, 0x1022dba0) = 0;
    cell(state, 0x1022db44) = 0xffffffffu;
    cell(state, 0x1022daac) = 0x3f800000u;                 // 1.0f
    cell(state, 0x1022daa0) = 0x1a000010u;
    cell(state, 0x1022db0c) = 0x3f800000u;
    cell(state, 0x1022dab8) = 3;
    cell(state, 0x1022db10) = 0;
    cell(state, 0x1022db14) = 0;
    for (std::uint32_t address : {0x1022daf8u, 0x1022dafcu, 0x1022db00u, 0x1022dabcu, 0x1022dac0u,
                                  0x1022dac4u, 0x1022daccu, 0x1022dad0u, 0x1022dad4u, 0x1022dad8u})
        cell(state, address) = 0; // bss sources 1022dbe4.. are zero at this point
    for (std::uint32_t address : {0x1022e8ccu, 0x1022e8ecu, 0x1022e354u, 0x1022e920u, 0x1022e91cu})
        cell(state, address) = 0;
    const auto span = static_cast<std::size_t>(core.options.nexus_mb) << 12;
    state.arenas[0].assign(span, std::byte{});
    state.arenas[1].assign(span, std::byte{});
    state.arenas[2].assign(static_cast<std::size_t>(core.options.nexus_mb) << 10, std::byte{});
    // 1015522d(1): CRT holdrand = 1 (srand(1)); native RNG consumers use their own state.
    state.world_time = 1.0;
    state.world_time_scale = 1.0;
    state.elapsed_seconds = 0.05;
    state.world_frames = 0;
    cell(state, 0x1022c518) = 0x1022be28;
    cell(state, 0x1022be28) = 0;
    cell(state, 0x1022be9c) = 0;                           // mtl_unlit, not yet created
    cell(state, 0x1022c860) = 0;
    cell(state, 0x1022be24) = 1;
}

void create_default_materials(EngineCore& core, EngineState& state) {
    struct Spec { std::string_view name; std::int32_t a2, a3, a4, a5, a6, a7; };
    static constexpr std::array<Spec, 10> specs{{
        {"mtl_flat", 0x19000, 0x32000, 0x25800, 0, 0, 0x800},
        {"mtl_shaded", 0, 0x32000, 0x32000, 0, 0, 0x800},
        {"mtl_terrain", 0x19000, 0x32000, 0x32000, 0, 0, 0x800},
        {"mtl_model", 0x19000, 0x32000, 0x32000, 0, 0, 0x800},
        {"mtl_sprite", 0xc800, 0x32000, 0x19000, 0, 0, 0x800},
        {"mtl_particle", 0, 0, 0, 0, 0x20000, 0x800},
        {"mtl_unlit", 0, 0, 0, 0, 0x20000, 0x800},
        {"mtl_metal", 0x19000, 0x19000, 0x19000, 0x3fc00, 0, 0x2800},
        {"mtl_sky", 0, 0x3fc00, 0, 0, 0, 0x800},
        {"mtl_shadow", 0, 0, 0, 0, 0, 0x800}}};
    cell(state, 0x10211170) = 0;
    cell(state, 0x102110d0) = 0;
    for (const auto& spec : specs) {
        auto* material = state.objects.create<Material>(core, state.symbols, spec.name, 0xd, 0x0d000000,
                                                       state.material_list);
        if (!material) throw std::runtime_error("1001d160: material rejected: " + std::string(spec.name));
        for (int offset : {0x0c, 0x10, 0x14, 0x18, 0x1c, 0x20, 0x3c, 0x40, 0x44}) material->i32(static_cast<std::size_t>(offset)) = 0x3fc00;
        material->i32(0x48) = 0x19000;
        material->i32(0x4c) = 0x800;
        material->i32(0x50) = 0x190df;
        material->i32(0x5c) = 0x78000;
        material->i32(0x50) = spec.a2;
        for (int offset : {0x0c, 0x10, 0x14}) material->i32(static_cast<std::size_t>(offset)) = spec.a3;
        for (int offset : {0x18, 0x1c, 0x20}) material->i32(static_cast<std::size_t>(offset)) = spec.a4;
        for (int offset : {0x24, 0x28, 0x2c}) material->i32(static_cast<std::size_t>(offset)) = spec.a5;
        for (int offset : {0x30, 0x34, 0x38}) material->i32(static_cast<std::size_t>(offset)) = spec.a6;
        material->i32(0x4c) = spec.a7;
        state.materials.emplace(spec.name, material);
        if (spec.name == "mtl_unlit") state.mtl_unlit = material;
    }
    state.materials.at("mtl_shadow")->i32(0x48) = 0xc800;
    state.materials.at("mtl_shadow")->u32(0xf0) |= 0x400000u;
    state.materials.at("mtl_particle")->u32(0xf0) |= 0x400000u;
}

void create_default_view(EngineCore& core, EngineState& state) {
    auto* view = state.objects.create<ViewObject>(core, state.symbols, "camera", 0x16, 0x16000000, state.view_list);
    if (!view) throw std::runtime_error("1002ba40: default view rejected");
    view->i32(0x4c) = 0x400;
    view->i32(0x58) = 0xc8df;
    view->i32(0x48) = 0xf0df;
    view->i32(0x74) = 0x190df;
    view->i32(0x78) = 0xfa0df;
    view->i32(0x8c) = 0x28df;
    view->i32(0x90) = 0x30d40df;
    view->i32(0x7c) = 0x400;
    view->i32(0x70) = 1;
    state.camera = view;
    state.render_view[0] = state.render_view[1] = view;
    view->u32(0x1c) |= 0xc000u;
}

std::uint32_t windows_version() { return 6; } // native host: NT 6.x-or-later class (10072100)

void build_var_id_table(EngineState& state) {
    const std::uint32_t count = state.loc_list.head ? state.loc_list.head->id & 0xfffffu : 0u;
    state.var_id_table.assign(count + 1, nullptr);
    for (EngineObject* node = state.loc_list.head; node; node = node->next)
        state.var_id_table[node->id & 0xfffffu] = node;
    state.var_id_table[0] = nullptr;
}

std::int32_t load_sound(EngineCore& core, EngineState& state, FileLoader& loader, std::string_view name,
                        const std::function<void()>& progress) {
    // 10029100: record allocated and linked (10228224/10228228); the native sound
    // object itself is only needed once a file exists.
    if (core.options.sound != 0 && (core.script.parse_flags & 8u) == 0) progress();
    (void)state;
    const auto file = loader.load(name, 1);
    if (!file) return -1; // missing file: silent with warn_level 0
    const auto dot = name.rfind('.');
    const auto ext = dot == std::string_view::npos ? std::string_view{} : name.substr(dot + 1);
    if (ascii_stricmp(ext, "wav") == 0)
        throw std::runtime_error("1003bf30/1003c1e0: WAVE sound object loading is not ported");
    if (ascii_stricmp(ext, "ogg") == 0)
        throw std::runtime_error("1003bfd0: Vorbis sound object loading is not ported");
    core.script_error("Wrong typ", name.data(), "not supported");
    return -1;
}

float frame_timing_prefix(EngineCore& core, EngineState& state, Platform& platform, int argument,
                         const std::function<double()>& clock5) {
    state.texture_limit_dim = var(state, "D3D_TEXLIMIT") >> 10;
    state.q_scale = var(state, "compatibility") >= 0x3800 ? 0x400u : 1u;
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    var(state, "SYS_SECONDS") = local.tm_sec << 10;
    var(state, "SYS_MINUTES") = local.tm_min << 10;
    var(state, "SYS_HOURS") = local.tm_hour << 10;
    var(state, "SYS_DAY") = local.tm_mday << 10;
    var(state, "SYS_MONTH") = (local.tm_mon + 1) << 10;
    var(state, "SYS_YEAR") = (local.tm_year + 1900) << 10;
    var(state, "SYS_DOW") = ((local.tm_wday + 6) % 7 + 1) << 10;
    var(state, "SYS_DOY") = (local.tm_yday + 1) << 10;
    var(state, "sys_memory") = static_cast<GameValue>(i32(cell(state, 0x10229a68)) / static_cast<std::int32_t>(state.q_scale));
    const float fps = static_cast<float>(static_cast<double>(var(state, "fps_max")) / 1024.0);
    const double d = (fps >= 1.0f || std::isnan(fps)) ? static_cast<double>(fps) : 1.0;
    const float period = static_cast<float>(1.0 / d);
    float ts = static_cast<float>(clock5());
    float remaining = static_cast<float>((period - (ts - state.previous_timestamp)) * 1000.0);
    if (argument != 0 && var(state, "fps_max") != 0) {
        if (remaining > 12.0f) platform.sleep_ms(static_cast<std::uint32_t>(static_cast<int>(remaining - 10.0f)));
        do {
            if (core.options.network != 0)
                throw std::runtime_error("10030cc0: network pump inside frame pacing is not ported");
            ts = static_cast<float>(clock5());
            remaining = static_cast<float>((period - (ts - state.previous_timestamp)) * 1000.0);
        } while (remaining > 0.0f);
    }
    return ts;
}

void init_video_vars(EngineCore& core, EngineState& state, Platform& platform, FileLoader& loader,
                     const EngineImage& image) {
    // 1006a7f0: palette.raw or the generated 332 palette, then the gamma ramp.
    if (cell(state, 0x105bca8c) == 0) {
        const std::string raw = core.exe_name.substr(0, 0x3b) + ".raw";
        auto file = loader.load(raw, 0);
        if (!file) file = loader.load("palette.raw", 0);
        if (file) {
            if (file->bytes.size() < 768) throw std::runtime_error("1006a7f0: palette file shorter than 768 bytes");
            std::copy_n(file->bytes.begin(), 768, state.palette.begin());
        } else {
            for (int i = 0; i < 256; ++i) {
                state.palette[static_cast<std::size_t>(3 * i)] = static_cast<std::uint8_t>(i & 0xe0);
                state.palette[static_cast<std::size_t>(3 * i + 1)] = static_cast<std::uint8_t>((i & 0x1c) << 3);
                state.palette[static_cast<std::size_t>(3 * i + 2)] = static_cast<std::uint8_t>((i << 6) & 0xff);
            }
        }
        cell(state, 0x105bca8c) = 1; // palette present (native owner: state.palette)
        const float exponent = 1.0f / 2.2f;
        float x = 0.001f;
        for (int i = 0; i < 256; ++i) {
            const float v = std::pow(x, exponent);
            const int value = static_cast<int>(v * 255.0f);
            state.gamma[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(std::clamp(value, 0, 255));
            x = x + 1.0f / 255.0f;
        }
    }
    auto& mode = var(state, "D3D_MODE");
    if (core.options.video == 0) mode = 0;
    else if (core.options.render_flags & 0x800u) mode = 0x1000;
    else if (core.options.render_flags & 1u) mode = 0xc00;
    else if (core.options.render_flags != 0) mode = 0x800;
    else mode = 0x400;
    if ((core.options.render_flags & 0x40u) == 0) var(state, "D3D_MIPMAPPING") = 0;
    auto& aspect = var(state, "video_aspect");
    if (aspect == 0) {
        const auto [w, h] = platform.desktop_size();
        aspect = static_cast<GameValue>(static_cast<double>(w) / static_cast<double>(h) * 1024.0);
    }
    for (int table = 0; table < 3; ++table) {
        auto& destination = table == 0 ? state.mode_43 : table == 1 ? state.mode_169 : state.mode_1610;
        const std::uint32_t base = table == 0 ? 0x101f5510u : table == 1 ? 0x101f5570u : 0x101f55d0u;
        for (std::size_t row = 0; row < 12; ++row)
            for (int axis = 0; axis < 2; ++axis)
                destination[row][static_cast<std::size_t>(axis)] =
                    static_cast<std::int32_t>(image.u32(base + static_cast<std::uint32_t>(row * 8 + axis * 4)));
    }
    const std::int32_t index = (var(state, "video_mode") >> 10) - 1;
    if (index >= 0 && index < 12) {
        const auto row = static_cast<std::size_t>(index);
        if (!platform.display_mode_available(state.mode_169[row][0], state.mode_169[row][1])) state.mode_169[row] = state.mode_43[row];
        if (!platform.display_mode_available(state.mode_1610[row][0], state.mode_1610[row][1])) state.mode_1610[row] = state.mode_169[row];
        const float a = static_cast<float>(static_cast<double>(aspect) * (1.0 / 1024.0));
        const auto& selected = a < 1.58416f ? state.mode_43 : a < 1.75824f ? state.mode_169 : state.mode_1610;
        var(state, "screen_size") = selected[row][0] << 10;
        state.vars["screen_size"].value[1] = selected[row][1] << 10;
    }
    cell(state, 0x105bc950) = static_cast<std::uint32_t>(var(state, "screen_size"));
    cell(state, 0x105bc948) = static_cast<std::uint32_t>(state.vars["screen_size"].value[1]);
    state.max_lights = std::min(state.max_lights, static_cast<std::uint32_t>(var(state, "MAX_LIGHTS") >> 10));
}
} // namespace supercan::engine
