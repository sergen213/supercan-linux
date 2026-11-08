#include "engine/engine.hpp"

#include "game/actor_canonical.hpp"
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace supercan::engine {
namespace {
template <class Container> std::uint32_t read_word(const Container& bytes, std::size_t at) {
    if (at + 4 > bytes.size()) throw std::runtime_error("compiled image read outside backing");
    return std::uint32_t(bytes[at]) | std::uint32_t(bytes[at + 1]) << 8 |
           std::uint32_t(bytes[at + 2]) << 16 | std::uint32_t(bytes[at + 3]) << 24;
}
std::int32_t& word(std::array<std::uint8_t, 120>& data, std::size_t offset) {
    return *reinterpret_cast<std::int32_t*>(data.data() + offset);
}
}

void Engine::update_particles() {
    // 1004cdb0: debug/freeze gates precede all list writes.
    if (state_.vars["debug_mode"].x() > 0 || state_.vars["freeze_mode"].x() > 0) return;
    auto& head = state_.cells[0x1022e0d4];
    if (head) {
        // Active particles are native records only after a producer creates them;
        // preserve the source's list traversal instead of skipping the subsystem.
        struct Particle { std::uint32_t next; std::array<std::uint8_t, 120> data; };
        auto* particle = reinterpret_cast<Particle*>(static_cast<std::uintptr_t>(head));
        Particle* previous = nullptr;
        while (particle) {
            auto& data = particle->data;
            word(data, 0x34) &= ~0x800000;
            if (word(data, 0x30)) {
                const auto offset = static_cast<std::uint32_t>(word(data, 0x30));
                const auto index = static_cast<std::size_t>(offset);
                if (index >= registry_.size()) throw std::runtime_error("10018840: invalid particle event offset");
                registry_.invoke(index); // original compiled particle event
            }
            auto& lifespan = word(data, 0x0c);
            if (lifespan <= 0) {
                const auto next = particle->next;
                if (previous) previous->next = next;
                else head = next;
                particle = reinterpret_cast<Particle*>(static_cast<std::uintptr_t>(next));
                continue;
            }
            lifespan -= state_.vars["time_frame"].x();
            if (word(data, 0x34) & 0x800) {
                for (std::size_t offset = 0x10; offset <= 0x18; offset += 4)
                    word(data, offset) += static_cast<std::int32_t>((static_cast<std::int64_t>(word(data, offset + 0x0c)) * state_.vars["time_frame"].x()) >> 10);
                if (word(data, 0x44))
                    word(data, 0x24) -= static_cast<std::int32_t>((static_cast<std::int64_t>(word(data, 0x44)) * state_.vars["time_frame"].x()) >> 10);
            }
            previous = particle;
            particle = reinterpret_cast<Particle*>(static_cast<std::uintptr_t>(particle->next));
        }
    }
    state_.vars["DPLAY_ENTRATE"].x() = static_cast<GameValue>(state_.cells.get(0x1022e0e0) << 10);
}

void Engine::update_media() {
    // 10031c70: the shipped startup has no open media stream list. MIDI volume is
    // still reconciled exactly; an active stream must use the native stream API.
    state_.vars["NUM_MEDIASTREAMS"].x() = 0;
    if (state_.cells.get(0x10228f88))
        throw std::runtime_error("10031c70: active media stream update is not ported");
    state_.cells[0x101f45d0] = static_cast<std::uint32_t>(state_.vars["MIDI_VOL"].x());
}

void Engine::update_volumes() {
    const auto clamp = [](GameValue& value, bool lower) {
        if (lower && value < 0) value = 0;
        if (value > 0x19000) value = 0x19000;
    };
    clamp(state_.vars["SOUND_VOL"].x(), true);
    clamp(state_.vars["MIDI_VOL"].x(), true);
    clamp(state_.vars["CDAUDIO_VOL"].x(), false);
    clamp(state_.vars["MASTER_VOL"].x(), false);
    if (state_.sound_open) platform_.set_audio_volume(std::max(0.0f, static_cast<float>(state_.vars["MASTER_VOL"].x()) / 102400.0f));
    state_.cells[0x101e3cd0] = static_cast<std::uint32_t>(state_.vars["CDAUDIO_VOL"].x());
    state_.cells[0x101e3ccc] = static_cast<std::uint32_t>(state_.vars["MASTER_VOL"].x());
    state_.cells[0x101e3cc8] = static_cast<std::uint32_t>(state_.vars["MIDI_VOL"].x());
    state_.vars["NUM_SOUNDS"].x() = state_.vars["MIDI_VOL"].x();
}

std::uint32_t Engine::process_requests() {
    if (core_.exit_requests & 0x40u) {
        static_cast<void>(call_event(0x10200a58));
        return 1;
    }
    if (state_.vars["inkey_active"].x() == 0) {
        if (core_.exit_requests & 1u) throw std::runtime_error("100282c0: native save request is not ported");
        if (core_.exit_requests & 2u) throw std::runtime_error("100282e0: native load request is not ported");
        if (core_.exit_requests & 0x10u) throw std::runtime_error("100282f0: native save-info request is not ported");
        if (core_.exit_requests & 0x20u) throw std::runtime_error("10028310: native load-info request is not ported");
        if (core_.exit_requests & 8u) throw std::runtime_error("10043250: native level request is not ported");
    }
    core_.exit_requests = 0;
    return 0;
}

void Engine::update_world() {
    // 10043600: clocks and DPLAY gates are always updated before the network-only
    // entity/session traversal (10030cc0 and the 1003e*/1004* leaves).
    state_.world_time += state_.elapsed_seconds;
    ++state_.world_frames;
    if ((core_.runtime_caps() & 0x80000u) && state_.world_time > 601.0 && state_.world_frames > 601000)
        throw std::runtime_error("1001ba60: original runtime limit (0x513)");
    auto& play_rate = state_.cells[0x1022d9dc];
    play_rate += state_.vars["time_frame"].x();
    if (play_rate >= std::abs(state_.vars["DPLAY_ENTRATE"].x())) {
        state_.cells[0x1022c864] |= 0x880;
        play_rate = 0;
    } else state_.cells[0x1022c864] &= ~0x800u;
    auto& play_fps = state_.cells[0x1022d9d8];
    play_fps += state_.vars["time_frame"].x();
    if (state_.vars["DPLAY_PINGRATE"].x() >= 0 && play_fps >= static_cast<std::uint32_t>(state_.vars["DPLAY_PINGRATE"].x())) {
        state_.cells[0x1022c864] |= 0x400;
        play_fps = 0;
    }
    if (state_.vars["DPLAY_ENTRATE"].x() < 0 && state_.vars["TIME_FAC"].x() <= 0x400)
        state_.cells[0x1022c864] &= ~0x80u;
    if (core_.options.network & 1u) {
        if (state_.vars["freeze_mode"].x() <= 0) state_.world_time_scale = state_.elapsed_seconds;
        throw std::runtime_error("10030cc0: native network world update is not ported");
    }
}

render::RenderEngine Engine::make_render_engine() const {
    render::RenderEngine out{};
    out.g101e130c = core_.runtime_caps();
    out.g105bc958 = core_.options.render_flags;
    out.g1022af98 = core_.app_flags;
    out.g1022afb8 = core_.options.video;
    out.g10228fbc = state_.device_created;
    out.g1020c53c = level_materials_.at("mtl_unlit");
    out.g1022e0d4 = state_.cells.get(0x1022e0d4);
    out.g1022db48 = actor_level_ ? actor_level_->g1022db48 : 0;
    out.g1022dbb8 = actor_level_ ? actor_level_->lights.capacity : 0;
    out.g1022dba8 = actor_level_ ? actor_level_->lights.allocated_head : 0;
    out.g105bc968 = state_.gamma;
    out.mouse_mode = state_.vars["MOUSE_MODE"].x();
    out.sky_color = state_.vars["sky_color"].value;
    out.d3d_flags = state_.vars["D3D_FLAGS"].x();
    out.d3d_alpharef = state_.vars["D3D_ALPHAREF"].x();
    out.d3d_entsort = state_.vars["D3D_ENTSORT"].x();
    out.d3d_noents = state_.vars["D3D_NOENTS"].x();
    out.d3d_nobsp = state_.vars["D3D_NOBSP"].x();
    out.draw_entities = state_.vars["DRAW_ENTITIES"].x();
    out.d3d_lodfactor = state_.vars["D3D_LODFACTOR"].value;
    out.shadow_stencil = state_.vars["SHADOW_STENCIL"].x();
    out.d3d_shaderversion = state_.vars["D3D_SHADERVERSION"].x();
    out.particle_mode = state_.vars["PARTICLE_MODE"].x();
    out.d3d_mipmapping = state_.vars["D3D_MIPMAPPING"].x();
    out.mip_flat = state_.vars["MIP_FLAT"].x();
    out.sprite_mipmapping = state_.vars["D3D_MIPMAPPING"].x();
    out.mip_sprites = state_.vars["MIP_SPRITES"].x();
    out.d3d_anisotropy = state_.vars["D3D_ANISOTROPY"].x();
    out.debug_mode = state_.vars["DEBUG_MODE"].x();
    out.d3d_lines = state_.vars["D3D_LINES"].x();
    out.max_lights = state_.vars["MAX_LIGHTS"].x();
    out.fog_color = state_.vars["FOG_COLOR"].x();
    out.d3d_near_sprites = state_.vars["D3D_NEAR_SPRITES"].x();
    out.d3d_near_models = state_.vars["D3D_NEAR_MODELS"].x();
    out.mip_levels = state_.vars["MIP_LEVELS"].x();
    out.d3d_texlimit = state_.texture_limit_dim * 1024;
    out.d3d_autotransparency = state_.vars["D3D_AUTOTRANSPARENCY"].x();
    out.shadow_lod = state_.vars["SHADOW_LOD"].x();
    out.detail_size = state_.vars["DETAIL_SIZE"].x();
    out.time_step = state_.vars["time_step"].value;
    out.total_ticks = state_.vars["total_ticks"].x();
    out.tex_light = state_.vars["TEX_LIGHT"].x();
    out.tex_fog = state_.vars["TEX_FOG"].x();
    out.tex_color = state_.vars["TEX_COLOR"].value;
    out.physics = state_.vars["collision_mode"].x();
    out.floor_offset = state_.vars["FLOOR_RANGE"].x();
    out.trace_mode = state_.vars["TRACE_MODE"].x();
    out.shadow_threshold = state_.vars["SHADOW_THRESHOLD"].x();
    out.fog_density = state_.vars["SHADOW_RANGE"].x();
    out.trace_camera = state_.vars["TARGET"].value;
    const auto width = static_cast<std::int32_t>(state_.cells.get(0x1022b054));
    const auto height = static_cast<std::int32_t>(state_.cells.get(0x1022b058));
    out.screen = {.extent_x = width, .extent_y = height, .video_width = width, .video_height = height,
                  .video_aspect_correction = static_cast<std::int32_t>(state_.cells.get(0x1022b00c)),
                  .video_threshold = state_.vars["compatibility"].x(), .video_aspect_override = state_.vars["video_aspect"].x(),
                  .ortho_bypass = 2, .projection_flags = static_cast<std::uint8_t>(core_.runtime_caps())};
    return out;
}

void Engine::render_frame() {
    platform_.set_cursor_visible(true); // 100330d0
    // 10042bc0 runs before view rendering. Network-specific list processing is
    // rejected inside update_world rather than skipped here.
    if (actor_level_) actor_level_->update_entities();
    // 1001f910: material timer and flagged-material update.
    state_.cells[0x1021129c] += static_cast<std::uint32_t>(state_.vars["time_frame"].x());
    const bool advance = state_.cells.get(0x1021129c) > 0x1000;
    if (advance) state_.cells[0x1021129c] -= 0x1000;
    state_.cells[0x10211180] = advance ? 1u : 0u;
    for (auto* material = state_.material_list.head; material; material = material->next) {
        const auto& data = static_cast<Material*>(material)->data;
        if ((static_cast<std::uint32_t>(data[0xf0] | data[0xf1] << 8 | data[0xf2] << 16 | data[0xf3] << 24) & 0x40000000u) ||
            (core_.script.parse_flags & 0x1000u))
            throw std::runtime_error("1001f680: flagged material frame update is not ported");
    }
    if ((core_.options.network & 1u) == 0 && render_device_) {
        platform_.make_current();
        if (!entity_renderer_ && actor_level_)
            entity_renderer_ = std::make_unique<render::EntityRenderer>(*render_device_, *actor_level_,
                actor_runtime_->resources(), actor_runtime_->memory(), make_render_engine());
        if (entity_renderer_) {
            auto* view = actor_word_pointer(level_view_head);
            while (view) {
                if (!entity_renderer_->render_view(view)) throw std::runtime_error("10064110: native view rendering failed");
                view = actor_word_pointer(actor_record_word(view, 4));
            }
            platform_.swap();
        }
    }
    const auto shadow_level = [&] {
        for (const auto& variable : state_.compiled_variables)
            if (ascii_stricmp(variable.name, "GA_Shadow_Seviyesi") == 0)
                return read_word(script_.bytes, read_word(script_.bytes, 5) + variable.data_relative_slot);
        throw std::runtime_error("100416b0: missing GA_Shadow_Seviyesi cell");
    }();
    if (shadow_level != 0)
        throw std::runtime_error("100416b0: shadow-map render is not ported");
}
} // namespace supercan::engine
