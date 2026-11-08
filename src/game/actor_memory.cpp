#include "game/actor_memory.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <iconv.h>
#include <new>
#include <stdexcept>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>

#if !defined(__linux__) || !defined(__x86_64__) || !defined(MAP_32BIT)
#error "Native actor storage requires Linux x86-64 MAP_32BIT"
#endif

namespace supercan {
namespace {
std::int32_t signed_word(std::uint32_t value) noexcept {
    std::int32_t result;
    std::memcpy(&result, &value, sizeof(result));
    return result;
}
std::uint32_t pointer_word(const void* pointer) {
    const auto value = reinterpret_cast<std::uintptr_t>(pointer);
    if (value > UINT32_MAX)
        throw std::runtime_error("Actor pool requires an actual 32-bit-addressable allocation");
    return static_cast<std::uint32_t>(value);
}
void* word_pointer(std::uint32_t value) noexcept {
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(value));
}
std::uint32_t read_word(std::uint32_t address) {
    return *static_cast<volatile std::uint32_t*>(word_pointer(address));
}
void write_word(std::uint32_t address, std::uint32_t value) {
    *static_cast<volatile std::uint32_t*>(word_pointer(address)) = value;
}
// Actual IDIV keeps #DE and publication-before-fault observable, without C UB.
std::uint32_t divide_word(std::uint32_t numerator, std::uint32_t divisor) {
    std::uint32_t quotient, remainder;
    asm volatile("cltd; idivl %[divisor]"
                 : "=&a"(quotient), "=&d"(remainder)
                 : "0"(numerator), [divisor] "rm"(divisor)
                 : "cc", "memory");
    return quotient;
}
std::int32_t kilobytes(std::uint32_t value) noexcept {
    return signed_word(value) / 1024;
}
std::uint32_t sdl_subsystem(ActorReportMode mode) noexcept {
    return mode == ActorReportMode::modal ? SDL_INIT_VIDEO : SDL_INIT_EVENTS;
}
void check_integer_format(const std::string& format) {
    unsigned conversions = 0;
    for (std::size_t i = 0; i < format.size(); ++i) {
        if (format[i] != '%') continue;
        if (++i == format.size()) throw std::invalid_argument("Incomplete actor log format");
        if (format[i] == '%') continue;
        if (format[i] != 'd' && format[i] != 'i')
            throw std::invalid_argument("Actor overflow format requires one signed integer conversion");
        ++conversions;
    }
    if (conversions != 1) throw std::invalid_argument("Actor overflow format requires one integer");
}
class SelectedLocale {
public:
    explicit SelectedLocale(locale_t locale) : previous_(uselocale(locale)) {
        if (!previous_) throw std::runtime_error("Unable to select actor thread locale");
    }
    ~SelectedLocale() { uselocale(previous_); }
private:
    locale_t previous_;
};
} // namespace

ActorPlatform::ActorPlatform(ActorPlatformConfig config) : config_(std::move(config)) {
    if (config_.locale_name.empty() || config_.codepage.empty())
        throw std::invalid_argument("Actor locale and codepage must be explicitly installed");
    check_integer_format(config_.overflow_format);
    locale_ = newlocale(LC_ALL_MASK, config_.locale_name.c_str(), nullptr);
    if (!locale_) throw std::runtime_error("Cannot create actor locale: " + config_.locale_name);
    iconv_t converter = iconv_open("UTF-8", config_.codepage.c_str());
    if (converter == reinterpret_cast<iconv_t>(-1)) {
        freelocale(locale_);
        locale_ = nullptr;
        throw std::runtime_error("Cannot select actor codepage: " + config_.codepage);
    }
    iconv_close(converter);
    if (!SDL_InitSubSystem(sdl_subsystem(config_.report_mode))) {
        freelocale(locale_);
        locale_ = nullptr;
        throw std::runtime_error(std::string("Actor SDL services: ") + SDL_GetError());
    }
}
ActorPlatform::~ActorPlatform() {
    SDL_QuitSubSystem(sdl_subsystem(config_.report_mode));
    if (locale_) freelocale(locale_);
}
std::string ActorPlatform::to_utf8(const char* input) const {
    if (!input) throw std::invalid_argument("Null actor encoded string");
    iconv_t converter = iconv_open("UTF-8", config_.codepage.c_str());
    if (converter == reinterpret_cast<iconv_t>(-1))
        throw std::runtime_error("Actor codepage converter unavailable");
    std::string result;
    char* source = const_cast<char*>(input);
    std::size_t remaining = std::strlen(input);
    try {
        do {
            char buffer[256];
            char* destination = buffer;
            std::size_t space = sizeof(buffer);
            const auto status = iconv(converter, &source, &remaining, &destination, &space);
            result.append(buffer, sizeof(buffer) - space);
            if (status == static_cast<std::size_t>(-1) && errno != E2BIG)
                throw std::runtime_error("Invalid text for installed actor codepage");
        } while (remaining != 0);
        iconv_close(converter);
        return result;
    } catch (...) {
        iconv_close(converter);
        throw;
    }
}
std::int32_t ActorPlatform::stricmp(const char* left, const char* right) const {
    if (!left || !right) throw std::invalid_argument("Null actor stricmp operand");
    const bool ascii = config_.locale_name == "C";
    int first, second;
    do {
        first = static_cast<unsigned char>(*left++);
        second = static_cast<unsigned char>(*right++);
        if (ascii) {
            if (first >= 'A' && first <= 'Z') first += 'a' - 'A';
            if (second >= 'A' && second <= 'Z') second += 'a' - 'A';
        } else {
            first = tolower_l(first, locale_);
            second = tolower_l(second, locale_);
        }
    } while (first && first == second);
    return first - second;
}
void ActorPlatform::checked_log(const char* text) {
    std::FILE* file = config_.log ? config_.log : stderr;
    const auto length = std::strlen(text);
    if (std::fwrite(text, 1, length, file) != length || std::fflush(file) != 0)
        throw std::runtime_error("Actor diagnostic write failed");
}
void ActorPlatform::log_overflow(std::uint32_t used) {
    SelectedLocale selected(locale_);
    char buffer[1024];
    const int length = std::snprintf(buffer, sizeof(buffer), config_.overflow_format.c_str(), signed_word(used));
    if (length < 0 || static_cast<std::size_t>(length) >= sizeof(buffer))
        throw std::runtime_error("Actor overflow diagnostic formatting failed");
    checked_log(buffer);
}
void ActorPlatform::log(const char* format, ...) {
    if (!config_.log) return;
    SelectedLocale selected(locale_);
    std::va_list arguments;
    va_start(arguments, format);
    const int written = std::vfprintf(config_.log, format, arguments);
    va_end(arguments);
    if (written < 0 || std::fflush(config_.log) != 0) throw std::runtime_error("Actor diagnostic write failed");
}
void ActorPlatform::reset_input(bool override_input) {
    input_ring_.fill(0);
    input_write_ = 0;
    input_read_ = 0;
    input_override_ = override_input;
    pending_keys_.fill(0);
    physical_keys_.fill(0);
}
void ActorPlatform::consume_event(const void* raw_event) {
    const auto& event = *static_cast<const SDL_Event*>(raw_event);
    if (event.type == SDL_EVENT_QUIT ||
        (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && config_.window &&
         event.window.windowID == SDL_GetWindowID(config_.window))) {
        config_.status = (config_.status & ~8u) | 0x10u;
    }
    if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) {
        const auto key = static_cast<std::uint32_t>(event.key.scancode);
        if (key < physical_keys_.size()) {
            physical_keys_[key] = event.type == SDL_EVENT_KEY_DOWN;
            pending_keys_[key] = event.type == SDL_EVENT_KEY_DOWN;
        }
        if (event.type == SDL_EVENT_KEY_DOWN && !input_override_) {
            input_ring_[input_write_ & 15u] = static_cast<std::uint32_t>(event.key.key);
            input_write_ = (input_write_ + 1u) & 15u;
        }
    }
    if (event.type == SDL_EVENT_TEXT_INPUT && !input_override_) {
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(event.text.text); *p; ++p) {
            input_ring_[input_write_ & 15u] = *p;
            input_write_ = (input_write_ + 1u) & 15u;
        }
    }
}
void ActorPlatform::drain_events() {
    SDL_Event event;
    while (SDL_PollEvent(&event)) consume_event(&event);
}
void ActorPlatform::report_error(std::uint32_t identifier, std::int32_t detail) {
    if ((config_.status & 0x10u) != 0) return;
    text_.fill(0); // 10037200 clears shared text even before identifier validation.
    if (identifier == 0) { drain_events(); return; }
    SelectedLocale selected(locale_);
    // Only the two source-selected catalog rows are allocator dependencies.
    const bool known = identifier == 0x3edu || identifier == 0x4b1u;
    const std::uint32_t flags = known ? 0x42u : 0x2020u;
    const char* format = identifier == 0x3edu ? "Out of memory" :
                         identifier == 0x4b1u ? "Nexus too small (%d)" : "Unnamed Error No. %d";
    const int length = std::snprintf(text_.data(), text_.size(), format,
                                   known ? detail : signed_word(identifier));
    if (length < 0 || static_cast<std::size_t>(length) >= text_.size())
        throw std::runtime_error("Actor error text formatting failed");
    char title[256];
    const int title_length = std::snprintf(title, sizeof(title), known ? "Error E%d" : "Malfunction W%d", signed_word(identifier));
    if (title_length < 0 || static_cast<std::size_t>(title_length) >= sizeof(title))
        throw std::runtime_error("Actor error title formatting failed");
    config_.title = title;
    checked_log(title);
    checked_log(": ");
    checked_log(text_.data());
    checked_log("\n");
    int response = 0;
    if (config_.report_mode == ActorReportMode::modal) {
        reset_input(false);
        const auto display_text = to_utf8(text_.data());
        const auto display_title = to_utf8(title);
        const SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "OK"},
            {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 2, "Cancel"}
        };
        SDL_MessageBoxData message{};
        message.flags = known ? SDL_MESSAGEBOX_ERROR : SDL_MESSAGEBOX_WARNING;
        message.window = config_.window;
        message.title = display_title.c_str();
        message.message = display_text.c_str();
        message.numbuttons = known ? 1 : 2;
        message.buttons = buttons;
        if (!SDL_ShowMessageBox(&message, &response))
            throw std::runtime_error(std::string("Actor modal report failed: ") + SDL_GetError());
        reset_input(true);
    } else {
        response = 2;
        if (config_.console_sleep) SDL_Delay(1000);
        else {
            checked_log("Press a key to continue\n");
            if (std::getc(stdin) == EOF)
                throw std::runtime_error("Actor console input failed or reached end of input");
        }
    }
    if ((flags & 2u) != 0 || response == 2) {
        checked_log("\a");
        checked_log("\nProgram aborted");
        config_.status = (config_.status & ~8u) | 0x10u;
    }
    drain_events(); // Real returning message tail precedes allocator status rereads.
}
std::int32_t ActorPlatform::parse_count(const char* input) {
    SelectedLocale selected(locale_);
    if (!input) { errno = EINVAL; throw std::invalid_argument("Null actor count string"); }
    const auto* cursor = reinterpret_cast<const unsigned char*>(input);
    unsigned char current = *cursor++;
    while (isspace_l(current, locale_)) current = *cursor++;
    bool negative = false;
    if (current == '-' || current == '+') {
        negative = current == '-';
        current = *cursor++;
    }
    std::uint32_t value = 0;
    bool any = false, overflow = false;
    for (;;) {
        std::uint32_t digit;
        if (isdigit_l(current, locale_)) digit = static_cast<std::uint32_t>(static_cast<std::int8_t>(current) - '0');
        else if (isalpha_l(current, locale_)) {
            int letter = static_cast<std::int8_t>(current);
            if (current >= 'a' && current <= 'z') letter -= 32;
            digit = static_cast<std::uint32_t>(letter - '7');
        } else break;
        if (digit >= 10) break;
        any = true;
        if (value > UINT32_MAX / 10u || (value == UINT32_MAX / 10u && digit > UINT32_MAX % 10u)) {
            overflow = true;
            break; // Original NULL-endPtr path does not read the next input byte.
        }
        value = value * 10u + digit;
        current = *cursor++;
    }
    if (!any) return 0;
    if (overflow || value > (negative ? 0x80000000u : 0x7fffffffu)) {
        errno = ERANGE;
        value = negative ? 0x80000000u : 0x7fffffffu;
    }
    return signed_word(negative ? 0u - value : value);
}

ActorMemory::ActorMemory(ActorMemoryConfig config)
    : config_(std::move(config)), platform_(std::move(config_.platform)) {
    if (config_.arena_extent == 0)
        throw std::invalid_argument("Actor arena extent must be explicitly nonzero");
    const long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) throw std::runtime_error("Cannot determine actor arena mapping extent");
    page_size_ = static_cast<std::uint64_t>(page_size);
    void* arena = mmap(nullptr, config_.arena_extent, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    if (arena == MAP_FAILED) throw std::bad_alloc();
    const auto base = reinterpret_cast<std::uintptr_t>(arena);
    if (base + config_.arena_extent > static_cast<std::uint64_t>(UINT32_MAX) + 1u) {
        munmap(arena, config_.arena_extent);
        throw std::runtime_error("Actor arena exceeds the source pointer-word domain");
    }
    state_.arena = arena;
    ledger_->mappings = 1;
    ledger_->mapped_bytes = ((static_cast<std::uint64_t>(config_.arena_extent) +
                             static_cast<std::uint64_t>(page_size) - 1u) /
                            static_cast<std::uint64_t>(page_size)) *
                           static_cast<std::uint64_t>(page_size);
    state_.total = config_.arena_extent;
    state_.reserved = config_.reserved;
    state_.used = config_.used;
    state_.overflow_count = config_.overflow_count;
    state_.shortage_threshold = config_.shortage_threshold;
    state_.capacity_q10 = config_.capacity_q10;
    state_.divisor_policy_q10 = config_.divisor_policy_q10;
    state_.accounting = config_.accounting;
    state_.capacity_cell = &state_.capacity_q10;
    state_.divisor_policy_cell = &state_.divisor_policy_q10;
    state_.accounting_cell = &state_.accounting;
    update_divisor();
}
ActorMemory::~ActorMemory() {
    // Session destruction is the final owner boundary, not source reset rollback.
    for (const auto& allocation : allocations_) {
        if (allocation.family != ActorAllocationFamily::arena) {
            unmap_heap(allocation);
        } else {
            ++ledger_->arena_retirements;
            --ledger_->live_arena_allocations;
        }
    }
    if (state_.arena) {
        if (munmap(state_.arena, config_.arena_extent) != 0) std::terminate();
        --ledger_->mappings;
        ledger_->mapped_bytes -= ((static_cast<std::uint64_t>(config_.arena_extent) +
                                  page_size_ - 1u) / page_size_) * page_size_;
    }
}
void ActorMemory::update_divisor() {
    state_.divisor = signed_word(*state_.divisor_policy_cell) < 3800 ? 1u : 1024u;
}
void* ActorMemory::backend_allocate(std::uint32_t requested, std::uint32_t source_extent) {
    if (requested > 0xffffffe0u) {
        if (auto handler = std::get_new_handler()) handler();
        errno = ENOMEM;
        failure_ = {ActorMemoryFailureKind::heap_request_rejected, requested, 0, ENOMEM};
        return nullptr;
    }
    const std::uint32_t effective = requested == 0 ? 1u : requested;
    const std::uint32_t extent = config_.heap_mode == ActorHeapMode::direct ? effective :
                                 (effective + 15u) & 0xfffffff0u;
    const auto mapping_extent = ((static_cast<std::uint64_t>(extent) + page_size_ - 1u) /
                                 page_size_) * page_size_;
    for (;;) {
        // Host syscall errno is not the source CRT failure-tail publication.
        const int incoming_errno = errno;
        void* result = mmap(nullptr, static_cast<std::size_t>(mapping_extent),
                            PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
        if (result != MAP_FAILED &&
            reinterpret_cast<std::uintptr_t>(result) + mapping_extent >
                static_cast<std::uint64_t>(UINT32_MAX) + 1u) {
            if (munmap(result, static_cast<std::size_t>(mapping_extent)) != 0) std::terminate();
            result = MAP_FAILED;
        }
        errno = incoming_errno;
        if (result != MAP_FAILED) {
            const ActorAllocation allocation{result, requested, requested, extent, source_extent,
                                             ActorAllocationFamily::heap, false, mapping_extent};
            ++ledger_->heap_allocations;
            ++ledger_->live_heap_allocations;
            ++ledger_->mappings;
            ledger_->mapped_bytes += mapping_extent;
            try {
                allocations_.push_back(allocation);
            } catch (...) {
                unmap_heap(allocation);
                throw;
            }
            return result;
        }
        failure_ = {ActorMemoryFailureKind::heap_exhausted, requested, extent, ENOMEM};
        if (!config_.retry_new_handler) { errno = ENOMEM; return nullptr; }
        auto handler = std::get_new_handler();
        if (!handler) { errno = ENOMEM; return nullptr; }
        handler(); // Native void handler: normal return retries; throws/errno effects persist.
    }
}
void* ActorMemory::heap_allocate(std::uint32_t requested, std::uint32_t source_extent) {
    for (;;) {
        if (void* result = backend_allocate(requested, source_extent == 0 ? requested : source_extent))
            return result;
        auto handler = std::get_new_handler();
        if (!handler) throw std::bad_alloc();
        // Throwing-family retry is independent of the nullable backend's new-mode.
        handler();
    }
}
void* ActorMemory::object_allocate(std::uint32_t requested, std::uint32_t source_extent) {
    return backend_allocate(requested, source_extent);
}
void* ActorMemory::payload_allocate(std::uint32_t requested) {
    const auto transformed = (requested + 4u) & 0xfffffffcu;
    void* result = backend_allocate(transformed, requested);
    if (!result) platform_.report_error(0x3edu, 0);
    if (result) {
        auto found = std::find_if(allocations_.begin(), allocations_.end(),
                                 [result](const auto& item) { return item.pointer == result; });
        found->family = ActorAllocationFamily::custom_fallback;
    }
    return result;
}
void ActorMemory::fill(void* pointer, std::uint8_t value, std::uint32_t extent) {
    if (!pointer && extent != 0) {
        failure_ = {ActorMemoryFailureKind::null_fill, extent, extent, errno};
        throw std::runtime_error("Native actor null byte-fill boundary");
    }
    if (extent != 0) std::memset(pointer, value, extent);
}
void* ActorMemory::fallback_allocate(std::uint32_t internal_extent) {
    auto* table = state_.fallback_table;
    if (!table) {
        // Full native pointers require native-sized slots; source logical capacity remains 10000.
        table = static_cast<ActorFallbackRecord*>(backend_allocate(
            static_cast<std::uint32_t>(10000u * sizeof(ActorFallbackRecord) + 4u), 80000u));
        if (table) std::memset(table, 0, 10000u * sizeof(ActorFallbackRecord));
        else platform_.report_error(0x3edu, 0);
        state_.fallback_table = table;
        state_.fallback_count = 0;
    }
    const auto captured_count = state_.fallback_count;
    auto* slot = table ? table + captured_count : nullptr;
    void* payload = payload_allocate(internal_extent);
    const auto live_count = state_.fallback_count;
    if (!slot || captured_count >= 10000u)
        throw std::runtime_error("Native actor fallback record publication outside its extent");
    slot->pointer = payload;
    slot->size = internal_extent;
    if (signed_word(live_count) > 9000) {
        platform_.report_error(0x4b1u, kilobytes(internal_extent));
        if ((platform_.status() & 0x10u) != 0) return nullptr;
    }
    const auto final_count = state_.fallback_count;
    auto* final_table = state_.fallback_table;
    if (!final_table || final_count >= 10000u)
        throw std::runtime_error("Native actor fallback late return outside its extent");
    void* result = final_table[final_count].pointer;
    state_.fallback_count = final_count + 1u;
    return result;
}
void* ActorMemory::allocate(std::uint32_t requested, std::uint32_t clearing_control) {
    if (requested == 0) return nullptr;
    const auto total = state_.total;
    const auto reserved = state_.reserved;
    auto used = state_.used;
    const auto size = ((requested + 15u) & 0xfffffff0u) + 8u;
    const auto available = total - reserved - used;
    if (signed_word(available) < signed_word(size)) {
        const auto old_overflow = state_.overflow_count;
        state_.overflow_count = old_overflow + 1u;
        if (signed_word(old_overflow) < 1) {
            platform_.log_overflow(used);
            used = state_.used;
        }
        const auto sum = pointer_word(state_.arena) + used;
        if (signed_word(sum) < signed_word(state_.shortage_threshold)) {
            platform_.report_error(0x4b1u, kilobytes(size));
            if ((platform_.status() & 0x10u) != 0) {
                failure_ = {ActorMemoryFailureKind::report_abort, requested, size, errno};
                return nullptr;
            }
        }
        void* result = fallback_allocate(size);
        if (clearing_control == 0) fill(result, 0, size);
        *state_.accounting_cell = *state_.accounting_cell + size;
        if (result) {
            auto found = std::find_if(allocations_.begin(), allocations_.end(),
                                     [result](const auto& item) { return item.pointer == result; });
            if (found != allocations_.end()) {
                found->requested = requested;
                found->internal_extent = size;
                found->source_extent = requested;
            }
        }
        return result;
    }
    const auto header_word = pointer_word(state_.arena) + used;
    const auto new_used = used + size;
    state_.used = new_used;
    const auto quotient = divide_word(new_used + reserved, state_.divisor);
    *state_.accounting_cell = quotient;
    void* header = word_pointer(header_word);
    if (clearing_control == 0) fill(header, 0, size);
    write_word(header_word + 4u, size);
    write_word(header_word, 0xaffeaffeu);
    void* result = word_pointer(header_word + 8u);
    allocations_.push_back({result, requested, size, size, requested, ActorAllocationFamily::arena});
    ++ledger_->arena_allocations;
    ++ledger_->live_arena_allocations;
    return result;
}
ActorAllocation ActorMemory::provenance(const void* pointer) const {
    const auto found = std::find_if(allocations_.rbegin(), allocations_.rend(),
                                   [pointer](const auto& item) { return item.pointer == pointer; });
    if (found == allocations_.rend()) throw std::invalid_argument("Unowned actor allocation");
    return *found;
}
void ActorMemory::release(void* pointer) {
    if (!pointer) return;
    auto found = std::find_if(allocations_.begin(), allocations_.end(),
                             [pointer](const auto& item) { return item.pointer == pointer; });
    if (found == allocations_.end()) throw std::invalid_argument("Foreign or retired actor allocation");
    if (found->borrower_retired)
        throw std::invalid_argument("Actor fallback borrower is already retired");
    if (found->family == ActorAllocationFamily::custom_fallback) {
        found->borrower_retired = true;
        return; // Table owns this real heap allocation until its bulk reclamation boundary.
    }
    if (found->family == ActorAllocationFamily::heap) {
        unmap_heap(*found);
    } else {
        ++ledger_->arena_retirements;
        --ledger_->live_arena_allocations;
    }
    allocations_.erase(found);
    // Arena storage is reclaimed only by reset_arena, never by libc free.
}
void ActorMemory::release_heap_owner(void* pointer) {
    if (!pointer) return;
    auto found = std::find_if(allocations_.begin(), allocations_.end(),
                             [pointer](const auto& item) { return item.pointer == pointer; });
    if (found == allocations_.end() || found->family == ActorAllocationFamily::arena)
        throw std::invalid_argument("Foreign or retired actor heap owner");
    unmap_heap(*found);
    allocations_.erase(found);
}
void ActorMemory::unmap_heap(const ActorAllocation& allocation) {
    if (munmap(allocation.pointer, static_cast<std::size_t>(allocation.mapping_extent)) != 0)
        std::terminate();
    ++ledger_->heap_releases;
    --ledger_->live_heap_allocations;
    --ledger_->mappings;
    ledger_->mapped_bytes -= allocation.mapping_extent;
}
bool ActorMemory::bootstrap() {
    std::memset(state_.bootstrap_table.data(), 0xff, 4095);
    state_.pool.capacity = static_cast<std::uint32_t>(signed_word(*state_.capacity_cell) >> 10);
    const auto bytes = state_.pool.capacity * 0x55cu;
    state_.pool.stride = 0x55cu;
    state_.pool.backing = allocate(bytes, 0);
    if (!state_.pool.backing) return false;
    state_.pool.identity_map = static_cast<std::uint32_t*>(allocate(state_.pool.capacity * 4u, 0));
    if (!state_.pool.identity_map) return false;
    reset_pool();
    state_.bootstrap_first = 0;
    state_.bootstrap_second = 0;
    return true;
}
void ActorMemory::reset_pool() {
    volatile auto& pool = state_.pool;
    if (!pool.backing) return;
    const auto base = pointer_word(pool.backing);
    const auto capacity = pool.capacity;
    const auto stride = pool.stride;
    const auto end = base + stride * capacity;
    auto remaining = capacity - 1u;
    pool.allocated_count = 0;
    pool.end = end;
    pool.free_head = base;
    pool.allocated_head = 0;
    auto current = base;
    if (signed_word(remaining) > 0) {
        do {
            const auto next = current + pool.stride;
            --remaining;
            write_word(current + 4u, next);
            current = next;
        } while (remaining != 0);
    }
    write_word(current + 4u, 0);
    auto* map = pool.identity_map;
    if (map) fill(map, 0, pool.capacity * 4u);
}
void* ActorMemory::pop_actor() {
    volatile auto& pool = state_.pool;
    const auto node = pool.free_head;
    if (!node) return nullptr;
    pool.allocated_count = pool.allocated_count + 1u;
    pool.free_head = read_word(node + 4u);
    write_word(node + 4u, pool.allocated_head);
    pool.allocated_head = node;
    return word_pointer(node);
}
void ActorMemory::register_actor(void* slot, std::uint32_t tag) {
    volatile auto& pool = state_.pool;
    const auto node = pointer_word(slot);
    write_word(node, tag);
    const auto index = tag & 0xfffffu;
    if (!pool.identity_map || index >= pool.capacity)
        throw std::runtime_error("Native actor identity-map publication outside its extent");
    write_word(pointer_word(pool.identity_map) + index * 4u, node);
}
void ActorMemory::reclaim_fallback() {
    auto* original_table = state_.fallback_table;
    if (!original_table) return;
    auto* slot = original_table;
    const bool nonempty = slot->pointer != nullptr;
    if (nonempty) {
        do {
            void* payload = slot->pointer;
            release_heap_owner(payload);
            slot->pointer = nullptr; // Free returns before the source pointer is cleared.
            ++slot;
        } while (slot->pointer != nullptr);
    }
    release_heap_owner(nonempty ? state_.fallback_table : original_table);
    state_.fallback_table = nullptr;
}
void ActorMemory::forget_arena_tail(std::uint32_t mark) {
    const auto base = reinterpret_cast<std::uintptr_t>(state_.arena);
    allocations_.erase(std::remove_if(allocations_.begin(), allocations_.end(), [this, base, mark](const auto& item) {
        return item.family == ActorAllocationFamily::arena &&
               reinterpret_cast<std::uintptr_t>(item.pointer) - base >= static_cast<std::uint64_t>(mark) + 8u
               ? (++ledger_->arena_retirements, --ledger_->live_arena_allocations, true) : false;
    }), allocations_.end());
}
void ActorMemory::reset_arena(std::uint32_t mark, std::uint32_t clearing_control) {
    if (clearing_control == 0) {
        const auto used = state_.used;
        const auto base = pointer_word(state_.arena);
        fill(word_pointer(base + mark), 0, used - mark);
    }
    const auto reserved = state_.reserved;
    const auto quotient = divide_word(reserved + mark, state_.divisor);
    auto* accounting = state_.accounting_cell;
    state_.used = mark;
    *accounting = quotient;
    reclaim_fallback();
    forget_arena_tail(mark);
}

} // namespace supercan
