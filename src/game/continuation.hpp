#pragma once

#include "game/timing.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace supercan {

class Continuation;
struct ContinuationFunction;

// A concrete native resume entry, not a reconstructed machine stack/register context.
using ContinuationEntry = void (*)(Continuation&, const ContinuationFunction&,
                                  std::span<std::byte>) noexcept;

struct ContinuationFunction {
    std::uintptr_t function_identity;
    std::uintptr_t resume_identity;
    std::uintptr_t resume_displacement;
    std::uintptr_t function_name_identity;
    ContinuationEntry entry;
    // Original compiled-entry code ID for a source port; authored consumers supply
    // their own explicit nonzero code ID. Never derived by truncating a native pointer.
    std::uint32_t source_function_identity;
};

// All source globals affecting admission/traversal are supplied by the consumer.
// proc_mode is raw Q10; saved my/you are native identities, never engine DWORD pointers.
struct ContinuationRuntime {
    GameValue time_step;
    GameValue time_frame;
    GameValue debug_mode;
    GameValue freeze_mode;
    GameValue proc_mode;
    GameValue resume_eax;
    GameValue dispatched_count;
    std::uint32_t dispatch_flags;
    std::uintptr_t my;
    std::uintptr_t you;
};

// Persistent native string objects form the source's ordered linked identifier registry.
// storage is the physical allocation, capacity the independent signed source +10 value.
// Bytes after NUL are meaningful to the source's capacity-based insertion/deletion loops.
struct ContinuationInputString {
    std::uint32_t tagged_identity;
    ContinuationInputString* next;
    std::span<char> storage;
    std::int32_t capacity;
    std::uint32_t flags;
    std::int32_t line_count;
    std::int32_t cursor;
};

struct ContinuationInputQueue {
    std::array<std::uint32_t, 16> words;
    std::uint32_t read;
    std::uint32_t write;
    std::uint32_t availability_override;
    std::array<std::byte, 128> key_state;
    std::array<std::byte, 128> key_edges;
};

// Only the OS event-pump boundary is supplied by the caller. It dispatches at most
// one actual native platform message into this queue; the editor itself is native.
using ContinuationPlatformPump = void (*)(ContinuationInputQueue&, void*) noexcept;

struct ContinuationInput {
    ContinuationInputQueue queue;
    ContinuationInputString* strings;
    // References preserve source aliasing (e.g. a cleanup output may be the mode).
    GameValue& mode;
    GameValue& length;
    GameValue& no_input_marker;
    GameValue& active_identifier;
    std::span<char> backup;
    bool backup_live;
    ContinuationPlatformPump pump_one_platform_message;
    void* platform_state;
};

// Source ring helpers reject native indices outside [0,15] with out_of_range,
// never a fabricated empty result. Empty probes pump one platform message but
// still return zero on that probe, even if it queued input.
std::uint32_t continuation_input_available(ContinuationInput& input);
std::uint32_t continuation_input_pop(ContinuationInputQueue& queue);
ContinuationInputString* continuation_input_lookup(ContinuationInputString* first,
                                                   GameValue identifier) noexcept;

enum class ContinuationAdmission {
    appended, debug_bypass, capacity_rejected, invalid_function, typed_input_required,
    not_input_string, input_busy, invalid_input_storage
};

// Borrow exactly two disjoint, persistent arenas. Payload bytes are copied exactly;
// consumers decode their own payload using memcpy (packed records need not be aligned).
// Source byte accounting remains 48+payload. Full native pointers live in bounded
// sidecars allocated once, not truncated into source DWORD slots. Not a wire ABI.
class Continuation {
public:
    Continuation(std::span<std::byte> first, std::span<std::byte> second,
                 ContinuationRuntime& runtime);
    ~Continuation();
    Continuation(const Continuation&) = delete;
    Continuation& operator=(const Continuation&) = delete;

    // Successful wait saves this function only: its native caller continues normally.
    // Re-yield with the callback's payload goes into the destination, never this pass.
    // Raw numeric values whose wrapped absolute value is >=0xfa001 belong to the
    // original tagged-object branch, not a legal numeric wait. They are rejected here.
    ContinuationAdmission wait(GameValue argument, const ContinuationFunction& function,
                               std::span<const std::byte> payload) noexcept;
    // Setup precedes arena append, as in 1000fa00: failed append does not undo the
    // source input-mode/backup/queue changes. Input and string storage must persist.
    ContinuationAdmission wait_input(ContinuationInputString& string, ContinuationInput& input,
                                     const ContinuationFunction& function,
                                     std::span<const std::byte> payload) noexcept;
    ContinuationAdmission direct(const ContinuationFunction& function) noexcept;
    // Three source priority passes. False reports failed carry, recursive traversal,
    // or invalid native input storage/registry; no retry queue or fabricated resume.
    // Failed carry leaves the old live marker untouched.
    bool dispatch() noexcept;

    ContinuationRuntime& runtime() noexcept { return runtime_; }
    std::size_t pending_bytes() const noexcept;
    static std::size_t record_overhead() noexcept;

private:
    struct Record;
    struct Arena {
        std::span<std::byte> bytes;
        std::size_t used;
        std::unique_ptr<Record[]> records;
        std::size_t count;
    };
    ContinuationAdmission append(GameValue delay, std::uint32_t producer_flags,
                                 const ContinuationFunction& function,
                                 std::span<const std::byte> payload,
                                 ContinuationInput* input = nullptr) noexcept;
    bool carry(Record& record, std::span<const std::byte> payload) noexcept;
    bool fits(std::size_t payload_bytes) const noexcept;
    void store(Record& record, std::span<const std::byte> payload) noexcept;

    Arena arenas_[2];
    ContinuationRuntime& runtime_;
    unsigned destination_ = 0;
    bool traversing_ = false;
};

} // namespace supercan
