#pragma once

#include "game/actor_runtime.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace supercan {

// Source std::vector triple (begin/end/storage end). Storage comes from the
// 10049ea0 -> 1015a0a1 heap family; erasure (1014d160) never frees it, only the
// native owner's destructor does.
template <class T>
struct ActorSourceVector {
    T* begin{};
    T* end{};
    T* capacity{};
    std::uint32_t size() const noexcept { return begin ? static_cast<std::uint32_t>(end - begin) : 0; }
};

// Linked enumerator (10083860, vtable 101953cc) publication state for 10088330.
// Nodes are canonical T records of ActorResources models chained by T+54; the
// engine-owner +260 head and the 1005d9f0 owner entity (virtual+4c) are
// caller-authored engine state. Must be destroyed before its ActorRuntime.
struct ActorLinkedTerrain {
    ActorLinkedTerrain(ActorRuntime& runtime, std::byte* head, void* owner);
    ~ActorLinkedTerrain(); // 10087500, then 10085ac0
    ActorLinkedTerrain(const ActorLinkedTerrain&) = delete;
    ActorLinkedTerrain& operator=(const ActorLinkedTerrain&) = delete;

    void publish();                                // 10088330, output this+8
    void release_targets();                        // 10087500
    ActorBody* target(std::uint32_t ordinal) const; // 10087240

    ActorRuntime& runtime;
    std::byte* head;
    void* owner;
    // +14..+28, 10085bb0 values; later expansion is caller-authored (its
    // linked-mode producer is not established).
    FloatVector minimum{99999.f, 99999.f, 99999.f};
    FloatVector maximum{-99999.f, -99999.f, -99999.f};
    ActorBody* body{};             // +08 overall type1 Body
    float* vertices{};             // +38 stride16, padding word never written
    std::uint32_t* indices{};      // +3c reversed uint32 triples
    std::uint32_t vertex_bytes{}, index_bytes{};
    ActorSourceVector<ActorBody*> targets; // +6c wrapper, +70/+74/+78
};

// Level collection 105be788 and its contexts 105be780/105be77c. Records are
// 0x7c canonical T records (+78 G) of ActorResources models whose G+58 CPU
// receiver is already published. Must be destroyed before its ActorRuntime.
struct ActorLevelCollection {
    // +50 has no established static initial value: caller-authored here;
    // 10092b70 overwrites it with 1.
    ActorLevelCollection(ActorRuntime& runtime, std::uint8_t own_vertices);
    ~ActorLevelCollection(); // native session release after every borrower
    ActorLevelCollection(const ActorLevelCollection&) = delete;
    ActorLevelCollection& operator=(const ActorLevelCollection&) = delete;

    bool enter(std::byte* input);       // 10092b70 (AL)
    void reset_bounds();                // 10086950, ECX=+38
    void append(std::byte* record);     // 10092830
    void pass(std::uint32_t password);  // 10092540(collection, password)
    void dispose();                     // 10092810 -> 10092d70
    // 101104e0 at end(): the established DWORD insertion endpoint. The +10
    // secondary producer is not established, so its contents are caller-authored.
    void append_word(ActorSourceVector<std::uint32_t>& vector, std::uint32_t value);

    ActorRuntime& runtime;
    ActorSourceVector<std::uint32_t> indices;   // +00 wrapper, +04..+0c
    ActorSourceVector<std::uint32_t> secondary; // +10 wrapper, +14..+1c
    ActorSourceVector<float> vertices;          // +20 wrapper, +24..+2c
    ActorBody* primary_target{};                // +30
    ActorBody* secondary_target{};              // +34
    FloatVector minimum{}, maximum{};           // +38..+40 / +44..+4c
    std::uint8_t own_vertices;                  // +50
    std::byte* input_context{};                 // 105be780
    std::byte* level_context{};                 // 105be77c
    bool bounds_published{};  // native: false until 10086950/10092d70 publishes +38..+4c
    std::vector<ActorBody*> published; // native ledger incl. slot-overwritten (source-leaked) targets
};

} // namespace supercan
