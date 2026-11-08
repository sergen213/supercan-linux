#pragma once

#include "game/actor_memory.hpp"
#include "game/screen.hpp"

#include <array>
#include <cstdint>

namespace supercan {
// Engine cells 10047740 reads but never writes, by source address. Caller-owned live values.
struct ActorLevelEnvironmentInput {
    std::array<std::int32_t, 3> v1020bec4{}; // *1020bec4[0..2] sun angles (FILD32, Q10)
    std::array<std::int32_t, 3> v1020bec0{}; // *1020bec0[0..2] sun color (FILD32)
    std::int32_t v1020bebc{};                // *1020bebc (CMP 0, then FIMUL32)
    std::array<float, 3> g1022dc70{};        // 1022dc70..78 (FLD32 minuends)
    std::int32_t v1020bde8{};                // *1020bde8 (FILD32)
    std::array<std::int32_t, 3> v1020bd9c{}; // *1020bd9c[0..2] ambient color (SAR 10)
};
// Every global 10047740 (and its 1004b840/1004ab40/1004b790/10043f90 leaves) writes.
// 1022db78..80 are outputs: 1004ab40 publishes them before 10047740 reads them.
struct ActorLevelEnvironment {
    ActorLevelEnvironmentInput input;
    std::int32_t g1022da90{};                // written by 10047740, read by 10047a90 (parent)
    std::int32_t g1022db24{}, g1022db28{}, g1022db2c{}; // idem
    float g1022db74{};
    std::array<float, 3> g1022db78{};        // 1004ab40 direction, then 1004b840 scaled
    std::array<float, 3> g1022db88{};        // copy of db78, then 1004b840 scaled
    std::array<float, 3> g1022dbd4{};        // dbd4,dbd8,dbdc = color[2],[1],[0], then scaled
    float g1022dbe0{};                       // 1.0 if *1020bebc else 0.0
    float g1022dbe4{}, g1022dbe8{}, g1022dbec{}; // 1004b790-normalized (dc70-db78) x,z,y
    float g1022dbf0{};
    std::array<std::int32_t, 3> v1020bec8{}; // *1020bec8[0..2]: 10043f90 fixed db78
};
// 10047740: after 1006ef30. Walks the ENTITY allocated list from pool allocated_head (1022d9e8;
// ActorMemory::state().pool.allocated_head, next word at node+4) updating E+484..+48a (int16).
// 10155040 (via 1004b790) CRT error services throw as in actor_producer_sqrt.
void level_environment_publish(ActorLevelEnvironment& environment, ActorMemory& memory,
                               const ScreenNumericRuntime& runtime);
// 100866f0(dest, pan, tilt, roll): B32 inputs scaled by DOUBLE 101954d0, CRT cos/sin entries
// 10154860/10154f50; writes dest[0..2],[4..6],[8..10] in machine order (3 and 7 untouched).
void actor_angle_matrix(float* destination, float pan, float tilt, float roll,
                        const ScreenNumericRuntime& runtime);
} // namespace supercan
