#pragma once

#include "game/actor_memory.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace supercan {

// Native port of the Original MDL canonical aggregate route: 100e6de0/100eb760
// (MDLxR selecting its sub-reader by magic in 100eb3f0: MDL7R 10175520 kind 8,
// MDL4R 101783e0 kind 5; every other sub-reader is an explicit native error),
// 100e9560 -> 100e8830 working records, 10070660 runtime G materialization
// (incl. 100e7330 bones, 100e85d0 matrix frames, 100e86d0/100e87e0 weights),
// 1006d5e0/1005d200 bounds and 1005cdb0 missing-normal regeneration.
// Evidence: analysis/ghidra/native-actor-source/model-canonical-gap-decode.json
// and canonical-static-decode/*.objdump.txt; 10070660/100e6f90/100e8830 machine.
//
// Type record T (the 124-byte cache identity): +0 flags, +4c registered frame
// count, +54 next resource node, +5c..+64 minimum, +68..+70 maximum, +78 G.
// Runtime G (0xa0 arena record, 32-bit pointer words):
//   +00 frame-pointer list      +04 s16 vertex-frame count  +06 s16 registered frames
//   +08 s16 bones               +0a s16 skins               +0c bone table (stride 0x24)
//   +10 weight records (0x20)   +1c immutable expanded base +30 render generation key
//   +40 first duplicate index   +44 expanded count          +58 CPU upload receiver
//   +5c u16 expanded triangle IDs                           +60 u16 source-remapped IDs
//   +64 triangle count          +68..+70 additional set counts
//   +74 per-triangle set0 material  +81 u8 additional set levels  +82 u8 influence count
// Vertex frame: +00 type 0, +04 name-group start, +08..+1c bounds, +20 name16,
// +34 expanded records stride 0x38: XYZ +0, normal +0c, UV0 +18, UV1 +20,
// binding +28, source alias +2c, duplicate-next +30.
// Matrix frame: +00 matrix count, +04 name group, +20 name16, +34 entries stride
// 0x44: bone i32 +0, raw float16 +4. Bone: xyz +0, parent i32 +0c, name +10.
// Weight record: float weights[4] +0, i32 bones[4] +10.
// Entity pose buffers E+4ac..+4b8 (stride 0x94 per bone): parent entry +0,
// status +4, bind point +8, derived float16 +14, local float16 +54.
// Not materialized (render/material receivers, explicit non-goals): skin texture
// table G+14, material table G+18, mesh caches G+20..+2c, G+7c/+7e/+80 material
// limits and 1006cf10 skin flags.
struct ActorCanonicalInput {
    std::span<const std::uint8_t> file;
    std::byte* type_record;
    // Engine DAT_101e130c snapshot (bit 0x200000 appends additional triangle
    // sets to G+5c); caller-authored installation state, not an Original default.
    std::uint32_t engine_flags;
    // *DAT_1020be90 snapshot: 10070660 caps the reader influence count to its >>10
    // (signed) on the bit-0x1000000 weight path; caller-authored installation state.
    std::int32_t bone_weight_limit_raw;
    // Live CRT runtime word 105d39a8 read by sqrt 10155040 (1005cdb0 -> 1004b790).
    std::uint32_t math_runtime_mode;
    // 1006f750 external skin -> created descriptor +0c/+10 (width, height).
    std::function<std::array<std::uint32_t, 2>(std::string_view)> external_skin_dimensions;
    // D3DXGetImageInfoFromFileInMemory width/height for in-memory type-6 skins.
    std::function<std::array<std::uint32_t, 2>(std::span<const std::uint8_t>)> embedded_dds_dimensions;
};

// Publishes T+78 before any later failure, exactly as 10070660. Every arena
// allocation is appended to `allocations` in creation order as it is made, so a
// thrown failure leaves the partial G owned by the caller. Heap temporaries
// (working records, native 32-bit file copy) are always released before return.
void build_actor_canonical_model(ActorMemory& memory, const ActorCanonicalInput& input,
                                 std::vector<void*>& allocations);

// 1005d9f0 with the CPU receiver (no D3D device: 1005bce0 returns null, 1005da80
// is a no-op): if G+58 is already published nothing is uploaded; otherwise
// 1005d960/10059750/1005d340(1) upload once: 10059ba0 hierarchy, then 1005d000
// (primary-pose CPU skinning 1005b590 when E+4ac and G+08 are set, otherwise the
// selected-frame lerp), packed G+10 weight/bone words on the first upload.
// Skinning also widens T+5c..+70, then refreshes the owner's E+490/E+49c bounds
// with 10044bd0 (entity_bounds; a no-op while E+260 is zero). Returns the new
// G+58 arena allocation, or nullptr when none was made.
void* lock_actor_canonical_model(ActorMemory& memory, std::byte* type_record, std::byte* entity);
// 1005d340 body shared by both receivers: 10059ba0 hierarchy, 1005d000 pose (primary-pose
// skinning or selected-frame lerp), then the 64-byte record writer into `receiver()`'s
// 32-bit-addressable G+44 records (UV/weight words only while T & 0x10000), and the
// T/E+64/G+30 publication. `receiver` is called after the pose, at the 1005bce0 point; a
// null receiver returns null before publication. Returns null without calling `receiver`
// when G+40 <= 0. `require_no_mesh` keeps the no-device G+20 fault (CPU receiver path).
void* write_actor_canonical_vertices(ActorMemory& memory, std::byte* type_record, std::byte* entity,
                                     bool require_no_mesh, const std::function<void*()>& receiver);

// 10045960 bone branch with the explicit T (E+0c/E+260/E+228 publication is the
// caller's, e.g. ActorLevel::bind; not done here): frees
// prior poses (10045700), then when T flags & 0x20 and G+0c are set publishes
// E+4ac = 10045750(G) and resets it with 10045840(E, 2). Pose buffers come from
// 100387e0 (heap) and stay owned by the entity until release_actor_canonical_poses.
void bind_actor_canonical_pose(ActorMemory& memory, std::byte* type_record, std::byte* entity);
// 10045700 pose loop: releases and clears the four buffers E+4ac..+4b8.
void release_actor_canonical_poses(ActorMemory& memory, std::byte* entity);
// 10045a40 -> 10059c80 for the entity frame E+38 / next E+3c with the caller's
// authored ent_animate retained-weight percent and additive flags.
void animate_actor_canonical_bones(ActorMemory& memory, std::byte* type_record, std::byte* entity,
                                   std::int32_t retained_old_weight_raw, std::uint32_t additive);

inline std::uint32_t actor_record_word(const void* record, std::uint32_t offset) noexcept {
    std::uint32_t value;
    std::memcpy(&value, static_cast<const std::byte*>(record) + offset, sizeof value);
    return value;
}
inline std::byte* actor_word_pointer(std::uint32_t word) noexcept {
    return reinterpret_cast<std::byte*>(static_cast<std::uintptr_t>(word));
}

} // namespace supercan
