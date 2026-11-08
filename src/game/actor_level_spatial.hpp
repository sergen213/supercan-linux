#pragma once

#include "game/actor_memory.hpp"
#include "game/numeric.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace supercan {

// Entity bounds / level cell-tree / BSP leaf registration leaves of LevelInit.
// Evidence: canonical-static-decode/level_spatial_*.objdump.txt and
// level_completion_10065eb0.objdump.txt (guarded acknex SHA 83b39f0e...).
// Entity E (0x55c) and resource T/G/descriptor records are arena memory
// addressed through 32-bit pointer words (actor_record_word/actor_word_pointer).

// Engine globals read but produced elsewhere: caller-authored live values.
struct ActorLevelSpatialInput {
    std::int32_t video_threshold{};       // *1020bbc8 (10044eb1: signed compare with 0x2800)
    std::uint32_t lod_flags{};            // *1020bfc0 (bit 0x800 forces LOD level 3)
    GameValue lod_reference_raw{};        // *(*10225570 + 4)
    GameValue lod_far_raw{};              // *(*1020bfb0 + 4)
    GameValue lod_near_raw{};             // *(*1020bfb8 + 4)
    GameValue cell_size_raw{};            // *1020be54
    bool conversion_sse2{};               // 105d4680 (10153b20 _ftol2)
    bool crt_sse2{};                      // 105d467c (_CIlog/_CIpow dispatch)
    bool crt_handler_bypass{};            // 105d39a8 (CRT error dispatch bypass)
};

// 10065eb0 publishes the absolute word of pass_record (global 105bc7c8) into
// its table, so this object must live in 32-bit-addressable memory (checked).
struct ActorLevelSpatial {
    ActorLevelSpatialInput input;
    std::byte* root{};        // 1022c878 level root ENTITY (set by LevelInit)
    std::byte* resource{};    // 1022c87c WMB resource identity (set by LevelInit)
    std::byte* descriptor{};  // 1022c880 level descriptor (set by LevelInit; null before)
    std::byte* grid{};                 // 105bc928 cell tree, 32-byte nodes (10069c20)
    std::int32_t grid_depth{};         // 105bc84c leaf depth, clamped 4..15
    std::uint32_t grid_count{};        // 105bc830 nodes built by 100657e0
    // Zeroed by 10069c20 only when the descriptor has no mesh records.
    std::int32_t word_105bc800{};
    float float_105bc804{};
    std::int32_t word_105bc834{};
    std::int32_t word_105bc918{};
    std::array<std::uint32_t, 11> pass_table{};          // 105bc8e4..105bc90f (10065e00)
    alignas(4) std::array<std::byte, 0x38> pass_record{}; // 105bc7c8..105bc7ff
};

// 10069c20 (no register/stack arguments): cell-tree sizing, allocation and
// mesh-record registration. Reads the descriptor live as word resource+0x78.
void level_grid_prepare(ActorLevelSpatial&, ActorMemory&);
// 10065eb0 -> 10065e00(ESI=&105bc8e4, 6): six pass records and planes.
void level_render_passes(ActorLevelSpatial&, ActorMemory&);
// 10043fd0: ECX fixed source, EDX float destination.
void entity_fixed_to_float(const std::byte* fixed3, std::byte* float3);
// 10043f90: ECX float source, EDX fixed destination; sse2 = live 105d4680.
void entity_float_to_fixed(const std::byte* float3, std::byte* fixed3, bool sse2);
// 10044e10 (ECX entity): LOD level E+64 and fixed bounds E+68/E+74.
void entity_lod_bounds(ActorLevelSpatial&, std::byte* entity);
// 10044bd0 (ECX entity): float bounds E+490/E+49c; bakes T-chain nodes via
// 100443e0, whose D3DX mesh branch (1005bce0) throws std::runtime_error. Reads
// no level state (10044210 seeds are file-initialized constants), so the
// canonical lock 1005d000 calls it too.
void entity_bounds(std::byte* entity);
// 10066040 (cdecl entity): widens resource bounds, root fixed bounds, BSP leaves.
void entity_link_cells(ActorLevelSpatial&, std::byte* entity);
// 10065a30 (cdecl entity): returns the fixed radius, writes E+258 (no globals).
std::int32_t entity_cell_radius(std::byte* entity);
// 10065d30 (cdecl entity): registers the entity/its baked nodes in the cell tree.
void entity_register_cells(ActorLevelSpatial&, std::byte* entity);
// 1003f190 (ECX entity) = 1003f160{1003f0c0, 10044bd0, E+481=0,
// copy 0x11 dwords E+0c->E+290} then 10066040.
void entity_snapshot_bounds(ActorLevelSpatial&, std::byte* entity);
// 1003f370 (thiscall ECX entity, stack float = live 1022c840).
void entity_previous_position(std::byte* entity, float time);

} // namespace supercan
