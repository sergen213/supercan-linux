#include "game/continuation.hpp"

#include <cstring>
#include <bit>
#include <limits>
#include <stdexcept>

namespace supercan {

namespace {
constexpr std::size_t source_header_bytes = 48;
void store_word(std::span<std::byte> bytes, std::size_t offset, std::uint32_t value) noexcept {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

// Fresh 1000d870/1000d880 machine: SHL EAX,10 and SAR EAX,10.
// Use unsigned bits for the wrapping SHL; signed right shifts preserve SAR.
GameValue input_fixed(std::uint32_t value) noexcept {
    return std::bit_cast<GameValue>(value << 10);
}

bool input_queue_valid(const ContinuationInputQueue& queue) noexcept {
    return queue.read < 16 && queue.write < 16;
}

void input_queue_reset(ContinuationInputQueue& queue, std::uint32_t override_value) noexcept {
    // 1002d240/1002d270 -> 1002c7f0 -> 1002c7c0.
    queue.words.fill(0);
    queue.read = queue.write = 0;
    queue.availability_override = override_value;
    queue.key_state.fill(std::byte{0});
    queue.key_edges.fill(std::byte{0});
}

bool input_length(std::span<const char> storage, std::int32_t& length) noexcept {
    if (storage.empty()) return false;
    const auto* end = static_cast<const char*>(std::memchr(storage.data(), 0, storage.size()));
    if (end == nullptr) return false;
    const auto size = static_cast<std::size_t>(end - storage.data());
    if (size > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) return false;
    length = static_cast<std::int32_t>(size);
    return true;
}

bool input_index_valid(std::span<const char> storage, std::int32_t index) noexcept {
    return index >= 0 && static_cast<std::size_t>(index) < storage.size();
}

bool input_spans_disjoint(std::span<const char> first, std::span<const char> second) noexcept {
    const auto a = reinterpret_cast<std::uintptr_t>(first.data());
    const auto b = reinterpret_cast<std::uintptr_t>(second.data());
    return a <= b ? first.size() <= b - a : second.size() <= a - b;
}

enum class InputStep { invalid, pending, finished };

InputStep input_editor(ContinuationInputString& string, ContinuationInput& input,
                       ContinuationRuntime& runtime) noexcept {
    std::int32_t length;
    auto storage = string.storage;
    const auto last = fixed_add(string.capacity, -2);
    // 10017b00 touches flags first; only cursor -1 requires the initial strlen.
    string.flags |= 1u;
    if (string.cursor == -1) {
        if (!input_length(storage, length)) return InputStep::invalid;
        string.cursor = length;
        while (string.cursor > 0 && storage[string.cursor - 1] == ' ') --string.cursor;
    }
    const auto erase = [&]() noexcept {
        auto index = string.cursor;
        for (; index < last; ++index) {
            if (!input_index_valid(storage, index) || !input_index_valid(storage, index + 1)) {
                return false;
            }
            storage[index] = storage[index + 1];
        }
        if (!input_index_valid(storage, index)) return false;
        storage[index] = ' ';
        return true;
    };
    const auto finish = [&]() noexcept {
        string.cursor = -1;
        input.backup_live = false;
        input.active_identifier = 0;
        input_queue_reset(input.queue, 1);
        return InputStep::finished;
    };
    const auto cancel = [&]() noexcept {
        if (input.backup_live && string.capacity < 0x2714) {
            std::int32_t backup_length;
            if (!input_length(input.backup, backup_length) ||
                static_cast<std::size_t>(backup_length) >= storage.size() ||
                !input_spans_disjoint(storage, input.backup)) {
                return InputStep::invalid;
            }
            std::memcpy(storage.data(), input.backup.data(),
                        static_cast<std::size_t>(backup_length) + 1);
        }
        if (!input_length(storage, length)) return InputStep::invalid;
        input.length = input_fixed(static_cast<std::uint32_t>(length));
        return finish();
    };
    for (;;) {
        if (!input_queue_valid(input.queue)) return InputStep::invalid;
        const auto available = continuation_input_available(input);
        if (!input_queue_valid(input.queue)) return InputStep::invalid;
        if (available == 0) {
            if (input.mode != 0) return InputStep::pending;
            input.no_input_marker = 1024;
            return finish();
        }
        auto byte = continuation_input_pop(input.queue);
        const bool extended = byte == 0;
        if (extended) byte = continuation_input_pop(input.queue);
        // Publish BEFORE mode comparisons: the references can alias resume_eax.
        runtime.resume_eax = input_fixed(byte);
        if (extended) {
            switch (byte) {
            case 0x3b: case 0x3c: case 0x3d: case 0x3e: case 0x3f:
            case 0x40: case 0x41: case 0x42: case 0x43: case 0x44:
            case 0x48: case 0x49: case 0x50: case 0x51: case 0x57: case 0x58:
                return cancel();
            case 0x47:
                string.cursor = 0;
                break;
            case 0x4b:
                string.cursor = fixed_add(string.cursor, -1);
                if (string.cursor < 0) string.cursor = 0;
                break;
            case 0x4d:
                string.cursor = fixed_add(string.cursor, 1);
                if (!input_length(storage, length)) return InputStep::invalid;
                if (string.cursor > length) string.cursor = length;
                break;
            case 0x4f:
                if (!input_length(storage, length)) return InputStep::invalid;
                string.cursor = length;
                break;
            case 0x53:
                if (!erase()) return InputStep::invalid;
                break;
            default:
                break;
            }
        } else {
            switch (byte) {
            case 8:
                if (string.cursor > 0) {
                    --string.cursor;
                    if (!erase()) return InputStep::invalid;
                }
                break;
            case 9: case 13:
                string.line_count = 1;
                if (!input_length(storage, length)) return InputStep::invalid;
                // The source closing trim starts at NUL and never visits byte zero.
                for (auto index = length; index > 0; --index) {
                    if (storage[index] == '\0') continue;
                    if (storage[index] != ' ') break;
                    storage[index] = '\0';
                }
                if (!input_length(storage, length)) return InputStep::invalid;
                input.length = input_fixed(static_cast<std::uint32_t>(length));
                for (std::int32_t index = 0; index < length; ++index) {
                    if (storage[index] == '\n') string.line_count = fixed_add(string.line_count, 1);
                }
                return finish();
            case 27:
                return cancel();
            default:
                if (string.cursor > last) string.cursor = last;
                // 10017d80 reads buffer[-1] at cursor zero, but 10017d93 immediately
                // overwrites that byte. Skip only that discarded read, not any output.
                for (auto index = last; index > string.cursor; --index) {
                    if (!input_index_valid(storage, index) ||
                        !input_index_valid(storage, fixed_add(index, -1))) {
                        return InputStep::invalid;
                    }
                    storage[index] = storage[index - 1];
                }
                if (!input_index_valid(storage, string.cursor)) return InputStep::invalid;
                storage[string.cursor] = std::bit_cast<char>(static_cast<unsigned char>(byte));
                string.cursor = fixed_add(string.cursor, 1);
                if (string.cursor > last) string.cursor = last;
                break;
            }
        }
        if (input.mode >= 2048) return finish();
    }
}
}

std::uint32_t continuation_input_available(ContinuationInput& input) {
    if (!input_queue_valid(input.queue)) {
        throw std::out_of_range("continuation input queue indices must be in [0,15]");
    }
    if (input.queue.availability_override != 0) return 1;
    if (input.queue.read != input.queue.write) return input.queue.words[input.queue.read];
    // 1003cf80 returns zero even when this one-message pump enqueues input.
    if (input.pump_one_platform_message != nullptr) {
        input.pump_one_platform_message(input.queue, input.platform_state);
    }
    return 0;
}

std::uint32_t continuation_input_pop(ContinuationInputQueue& queue) {
    if (!input_queue_valid(queue)) {
        throw std::out_of_range("continuation input queue indices must be in [0,15]");
    }
    if (queue.read == queue.write) return 0;
    const auto byte = queue.words[queue.read] & 0xffu;
    if (byte == 0) {
        // Fresh 1003d00e is SAR ECX,8, not an unsigned shift.
        queue.words[queue.read] = std::bit_cast<std::uint32_t>(
            std::bit_cast<std::int32_t>(queue.words[queue.read]) >> 8);
    } else {
        queue.read = (queue.read + 1) & 15u;
    }
    return byte;
}

ContinuationInputString* continuation_input_lookup(ContinuationInputString* first,
                                                   GameValue identifier) noexcept {
    if (identifier <= 0) return nullptr;
    const auto low = static_cast<std::uint32_t>(identifier) & 0xfffffu;
    for (auto* string = first; string != nullptr; string = string->next) {
        if ((string->tagged_identity & 0xfffffu) == low) return string;
    }
    return nullptr;
}

struct Continuation::Record {
    std::size_t next;
    std::size_t offset;
    std::uintptr_t live;
    GameValue delay;
    std::uint32_t flags;
    std::size_t total;
    ContinuationFunction function;
    std::uintptr_t my;
    std::uintptr_t you;
    ContinuationInput* input;
};

Continuation::Continuation(std::span<std::byte> first, std::span<std::byte> second,
                           ContinuationRuntime& runtime)
    : arenas_{{first, 0, {}, 0}, {second, 0, {}, 0}}, runtime_(runtime) {
    const auto a = reinterpret_cast<std::uintptr_t>(first.data());
    const auto b = reinterpret_cast<std::uintptr_t>(second.data());
    const auto maximum = std::numeric_limits<std::uintptr_t>::max();
    if (first.size() <= source_header_bytes || second.size() <= source_header_bytes ||
        first.size() > std::numeric_limits<std::uint32_t>::max() ||
        second.size() > std::numeric_limits<std::uint32_t>::max() ||
        first.size() > maximum - a || second.size() > maximum - b ||
        (a < b + second.size() && b < a + first.size())) {
        throw std::invalid_argument("continuation requires two disjoint bounded arenas");
    }
    for (auto& arena : arenas_) {
        arena.records = std::make_unique<Record[]>(arena.bytes.size() / source_header_bytes);
    }
    first[0] = second[0] = std::byte{0};
}
Continuation::~Continuation() = default;

std::size_t Continuation::record_overhead() noexcept { return source_header_bytes; }
std::size_t Continuation::pending_bytes() const noexcept { return arenas_[destination_].used; }

bool Continuation::fits(std::size_t payload_bytes) const noexcept {
    const auto& arena = arenas_[destination_];
    const auto available = arena.bytes.size() - arena.used;
    return available > source_header_bytes && payload_bytes < available - source_header_bytes;
}

void Continuation::store(Record& record, std::span<const std::byte> payload) noexcept {
    auto& arena = arenas_[destination_];
    record.offset = arena.used;
    record.next = arena.used + record.total;
    if (!payload.empty()) {
        std::memmove(arena.bytes.data() + arena.used + source_header_bytes, payload.data(), payload.size());
    }
    // Pointer-bearing source slots use full-width sidecars, not fake DWORD addresses.
    // +04 is the consumer's explicit source code ID/live marker. Unused +28/+2c
    // bytes, like the original native producer, are not initialized.
    store_word(arena.bytes, arena.used, static_cast<std::uint32_t>(record.next));
    store_word(arena.bytes, arena.used + 4, record.function.source_function_identity);
    store_word(arena.bytes, arena.used + 8, std::bit_cast<std::uint32_t>(record.delay));
    store_word(arena.bytes, arena.used + 12, record.flags);
    store_word(arena.bytes, arena.used + 16, static_cast<std::uint32_t>(record.total));
    arena.records[arena.count++] = record;
    arena.used = record.next;
    arena.bytes[arena.used] = std::byte{0};
}

ContinuationAdmission Continuation::append(GameValue delay, std::uint32_t producer_flags,
                                          const ContinuationFunction& function,
                                          std::span<const std::byte> payload,
                                          ContinuationInput* input) noexcept {
    if (function.function_identity == 0 || function.resume_identity == 0 ||
        function.source_function_identity == 0 || function.entry == nullptr) {
        return ContinuationAdmission::invalid_function;
    }
    if (!fits(payload.size())) return ContinuationAdmission::capacity_rejected;
    const auto low_flags = static_cast<std::uint32_t>(runtime_.proc_mode >> 10) & 0xfu;
    Record record{0, 0, function.function_identity, delay, producer_flags | low_flags,
                  source_header_bytes + payload.size(), function, runtime_.my, runtime_.you, input};
    store(record, payload);
    runtime_.proc_mode = 0; // 100171e0 consumes proc_mode only inside the successful append.
    return ContinuationAdmission::appended;
}

ContinuationAdmission Continuation::wait(GameValue argument, const ContinuationFunction& function,
                                        std::span<const std::byte> payload) noexcept {
    if (!wait_is_scheduled(runtime_.debug_mode)) return ContinuationAdmission::debug_bypass;
    // 1000d860's signed wrapped absolute value selects numeric versus object input.
    const auto bits = std::bit_cast<std::uint32_t>(argument);
    const auto sign = argument < 0 ? 0xffffffffu : 0u;
    const auto magnitude = std::bit_cast<GameValue>((bits ^ sign) - sign);
    if (magnitude >= 0xfa001) return ContinuationAdmission::typed_input_required;
    return append(wait_delay(argument, runtime_.time_step), 0x100u, function, payload);
}

ContinuationAdmission Continuation::wait_input(ContinuationInputString& string,
                                              ContinuationInput& input,
                                              const ContinuationFunction& function,
                                              std::span<const std::byte> payload) noexcept {
    if (!wait_is_scheduled(runtime_.debug_mode)) return ContinuationAdmission::debug_bypass;
    if ((string.tagged_identity & 0xff000000u) != 0x02000000u) {
        return ContinuationAdmission::not_input_string;
    }
    if (input.mode != 0) return ContinuationAdmission::input_busy;
    input.mode = 1024; // 1000fa00 writes this before validating the source buffer.
    const auto rounded = (static_cast<std::uint32_t>(string.capacity) + 4u) & ~3u;
    if (string.storage.data() == nullptr || input.backup.size() < (rounded == 0 ? 1u : rounded) ||
        !input_spans_disjoint(string.storage, input.backup)) {
        return ContinuationAdmission::invalid_input_storage;
    }
    // 10017a30 passes +10 in ECX to 100387a0; 10078150 copies at most cap-1
    // bytes and a NUL, leaving the rest of the rounded allocation untouched.
    input.backup_live = true;
    std::size_t copied = 0;
    auto count = string.capacity;
    if (string.storage.empty()) return ContinuationAdmission::invalid_input_storage;
    auto byte = string.storage[0];
    while (byte != '\0') {
        count = fixed_add(count, -1);
        if (count < 1) break;
        if (copied >= input.backup.size()) return ContinuationAdmission::invalid_input_storage;
        input.backup[copied] = byte;
        ++copied;
        if (copied >= string.storage.size()) return ContinuationAdmission::invalid_input_storage;
        byte = string.storage[copied];
    }
    if (copied >= input.backup.size()) return ContinuationAdmission::invalid_input_storage;
    input.backup[copied] = '\0';
    input_queue_reset(input.queue, 0);
    return append(static_cast<GameValue>(string.tagged_identity & 0xfffffu),
                  0x300u, function, payload, &input);
}

ContinuationAdmission Continuation::direct(const ContinuationFunction& function) noexcept {
    // 1000fd00 stores the same callback as function and resume identity, with no frame.
    if (function.function_identity != function.resume_identity ||
        function.resume_displacement != 0 || function.function_name_identity != 0) {
        return ContinuationAdmission::invalid_function;
    }
    return append(0, 0x900u, function, {});
}

bool Continuation::carry(Record& record, std::span<const std::byte> payload) noexcept {
    if (!fits(payload.size())) return false;
    // 10017420 carries all source bytes, including the producer's untouched slots.
    auto& destination = arenas_[destination_];
    const auto& source = arenas_[destination_ ^ 1u];
    std::memcpy(destination.bytes.data() + destination.used,
                source.bytes.data() + record.offset, source_header_bytes);
    store(record, payload);
    record.live = 0;
    return true;
}

bool Continuation::dispatch() noexcept {
    if (traversing_) return false;
    traversing_ = true;
    runtime_.dispatch_flags |= 0x10u;
    const unsigned old = destination_;
    destination_ ^= 1u;
    auto& destination = arenas_[destination_];
    destination.used = 0;
    destination.count = 0;
    destination.bytes[0] = std::byte{0};
    auto& source = arenas_[old];
    bool completed = true;
    for (unsigned pass = 0; pass != 3; ++pass) {
        for (std::size_t index = 0; index < source.count; ++index) {
            auto& saved = source.records[index];
            Record record = saved;
            const bool selected = pass == 0 ? (record.flags & 1u) != 0
                                : pass == 1 ? (record.flags & 3u) == 0
                                            : (record.flags & 2u) != 0;
            if (record.live != 0 && selected) {
                auto payload = source.bytes.subspan(saved.offset + source_header_bytes,
                                                    record.total - source_header_bytes);
                if (wait_is_frozen(runtime_.freeze_mode, record.my != 0, record.flags)) {
                    if (!carry(record, payload)) completed = false;
                } else {
                    runtime_.dispatched_count = fixed_add(runtime_.dispatched_count, 1024);
                    bool resume = false;
                    bool valid = true;
                    if ((record.flags & 0x200u) != 0) {
                        auto* string = record.input == nullptr ? nullptr :
                            continuation_input_lookup(record.input->strings, record.delay);
                        const auto step = string == nullptr ? InputStep::invalid :
                            input_editor(*string, *record.input, runtime_);
                        valid = step != InputStep::invalid;
                        resume = step == InputStep::finished;
                    } else {
                        const auto advance = advance_wait(record.delay, runtime_.time_frame);
                        resume = advance.resume;
                        if (!resume) record.delay = advance.delay;
                    }
                    if (!valid) {
                        completed = false; // Leave the old live marker; no fabricated resume/carry.
                    } else if (resume) {
                        runtime_.my = record.my;
                        runtime_.you = record.you;
                        if ((record.flags & 0x800u) == 0) {
                            runtime_.proc_mode = static_cast<GameValue>((record.flags & 0xfu) << 10);
                        }
                        // resume_eax is the caller's live source value. No native register restore.
                        record.function.entry(*this, record.function, payload);
                        record.live = 0;
                    } else {
                        if (!carry(record, payload)) completed = false;
                    }
                }
                // store() updates destination offsets; leave the old record's links intact.
                saved.live = record.live;
                saved.delay = record.delay;
                store_word(source.bytes, saved.offset + 4,
                           saved.live == 0 ? 0u : saved.function.source_function_identity);
                store_word(source.bytes, saved.offset + 8, std::bit_cast<std::uint32_t>(saved.delay));
            }
        }
    }
    runtime_.dispatch_flags &= ~0x10u;
    runtime_.my = runtime_.you = 0;
    traversing_ = false;
    return completed;
}

} // namespace supercan
