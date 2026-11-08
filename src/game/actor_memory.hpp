#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <locale.h>
#include <memory>
#include <string>
#include <vector>

struct SDL_Window;

namespace supercan {

enum class ActorHeapMode { direct, rounded16 };
enum class ActorReportMode { modal, console };
enum class ActorAllocationFamily { arena, heap, custom_fallback };

// All installation values are supplied by the session, never read from a PE image.
struct ActorPlatformConfig {
    std::string locale_name;
    std::string codepage;
    std::string title;
    std::string overflow_format;
    std::FILE* log;
    SDL_Window* window;
    ActorReportMode report_mode;
    std::uint32_t status;
    std::uint32_t edition_q10;
    bool console_sleep;
};

class ActorPlatform {
public:
    explicit ActorPlatform(ActorPlatformConfig config);
    ~ActorPlatform();
    ActorPlatform(const ActorPlatform&) = delete;
    ActorPlatform& operator=(const ActorPlatform&) = delete;
    void log_overflow(std::uint32_t used);
    // 10019520: vfprintf to the installed log, then fflush; no log installed writes nothing.
    void log(const char* format, ...) __attribute__((format(printf, 2, 3)));
    bool has_log() const noexcept { return config_.log != nullptr; }
    void report_error(std::uint32_t identifier, std::int32_t detail);
    void drain_events();
    std::int32_t parse_count(const char* input);
    std::string to_utf8(const char* input) const;
    // VS2005 CRT _stricmp: ASCII fast path for the installed "C" locale,
    // otherwise per-byte tolower_l with the installed locale. Returns the
    // difference of the first unequal folded bytes.
    std::int32_t stricmp(const char* left, const char* right) const;
    std::uint32_t& status() noexcept { return config_.status; }
    const std::uint32_t& status() const noexcept { return config_.status; }
    SDL_Window*& window() noexcept { return config_.window; }
    std::uint32_t edition_q10() const noexcept { return config_.edition_q10; }
private:
    void reset_input(bool override_input);
    void consume_event(const void* event);
    void checked_log(const char* text);
    ActorPlatformConfig config_;
    locale_t locale_{};
    std::array<std::uint32_t, 16> input_ring_{};
    std::array<std::uint8_t, 128> pending_keys_{};
    std::array<std::uint8_t, 128> physical_keys_{};
    std::uint32_t input_read_{};
    std::uint32_t input_write_{};
    bool input_override_{};
    std::array<char, 512> text_{};
};

struct ActorMemoryConfig {
    std::uint32_t arena_extent;
    std::uint32_t reserved;
    std::uint32_t used;
    std::uint32_t overflow_count;
    std::uint32_t shortage_threshold;
    std::uint32_t capacity_q10;
    std::uint32_t divisor_policy_q10;
    std::uint32_t accounting;
    ActorHeapMode heap_mode;
    bool retry_new_handler;
    ActorPlatformConfig platform;
};

struct ActorPoolState {
    std::uint32_t free_head{};
    std::uint32_t allocated_head{};
    void* backing{};
    std::uint32_t end{};
    std::uint32_t allocated_count{};
    std::uint32_t capacity{};
    std::uint32_t stride{};
    std::uint32_t* identity_map{};
};
struct ActorFallbackRecord {
    void* pointer;
    std::uint32_t size;
};
struct ActorMemoryState {
    volatile std::uint32_t total;
    volatile std::uint32_t reserved;
    volatile std::uint32_t used;
    volatile std::uint32_t overflow_count;
    volatile std::uint32_t shortage_threshold;
    void* arena;
    volatile std::uint32_t divisor;
    volatile std::uint32_t capacity_q10;
    volatile std::uint32_t divisor_policy_q10;
    volatile std::uint32_t accounting;
    volatile std::uint32_t* capacity_cell;
    volatile std::uint32_t* divisor_policy_cell;
    volatile std::uint32_t* accounting_cell;
    ActorFallbackRecord* fallback_table;
    volatile std::uint32_t fallback_count;
    ActorPoolState pool;
    std::array<std::uint8_t, 4095> bootstrap_table;
    std::uint32_t bootstrap_first;
    std::uint32_t bootstrap_second;
};
struct ActorAllocation {
    void* pointer;
    std::uint32_t requested;
    std::uint32_t internal_extent;
    std::uint32_t backend_extent;
    std::uint32_t source_extent;
    ActorAllocationFamily family;
    bool borrower_retired{};
    std::uint64_t mapping_extent{};
};

struct ActorMemoryLedger {
    std::uint64_t mappings{};
    std::uint64_t mapped_bytes{};
    std::uint64_t heap_allocations{};
    std::uint64_t heap_releases{};
    std::uint64_t live_heap_allocations{};
    std::uint64_t arena_allocations{};
    std::uint64_t arena_retirements{};
    std::uint64_t live_arena_allocations{};
};

enum class ActorMemoryFailureKind { none, heap_request_rejected, heap_exhausted, null_fill, report_abort };
struct ActorMemoryFailure {
    ActorMemoryFailureKind kind{};
    std::uint32_t requested{};
    std::uint32_t backend_extent{};
    int error{};
};

class ActorMemory {
public:
    explicit ActorMemory(ActorMemoryConfig config);
    ~ActorMemory();
    ActorMemory(const ActorMemory&) = delete;
    ActorMemory& operator=(const ActorMemory&) = delete;
    void* allocate(std::uint32_t requested, std::uint32_t clearing_control = 0);
    void* heap_allocate(std::uint32_t requested, std::uint32_t source_extent = 0);
    void* object_allocate(std::uint32_t requested, std::uint32_t source_extent);
    void heap_release(void* pointer) { release(pointer); }
    void release(void* pointer);
    ActorAllocation provenance(const void* pointer) const;
    bool bootstrap();
    void reset_pool();
    void* pop_actor();
    void register_actor(void* slot, std::uint32_t tag);
    void reset_arena(std::uint32_t mark, std::uint32_t clearing_control = 0);
    void reclaim_fallback();
    void update_divisor();
    std::uint32_t mark() const noexcept { return state_.used; }
    ActorMemoryState& state() noexcept { return state_; }
    const ActorMemoryState& state() const noexcept { return state_; }
    ActorPlatform& platform() noexcept { return platform_; }
    std::shared_ptr<const ActorMemoryLedger> ledger() const noexcept { return ledger_; }
    const ActorMemoryFailure& failure() const noexcept { return failure_; }
private:
    void* backend_allocate(std::uint32_t requested, std::uint32_t source_extent);
    void* payload_allocate(std::uint32_t requested);
    void* fallback_allocate(std::uint32_t internal_extent);
    void release_heap_owner(void* pointer);
    void unmap_heap(const ActorAllocation& allocation);
    void fill(void* pointer, std::uint8_t value, std::uint32_t extent);
    void forget_arena_tail(std::uint32_t mark);
    ActorMemoryConfig config_;
    ActorPlatform platform_;
    ActorMemoryState state_{};
    std::vector<ActorAllocation> allocations_;
    std::uint64_t page_size_{};
    std::shared_ptr<ActorMemoryLedger> ledger_{std::make_shared<ActorMemoryLedger>()};
    ActorMemoryFailure failure_{};
};

} // namespace supercan
