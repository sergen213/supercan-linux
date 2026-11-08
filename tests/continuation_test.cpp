#include "game/continuation.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <span>
#include <stdexcept>
#include <poll.h>
#include <unistd.h>

namespace {
using namespace supercan;

constexpr std::size_t payload_capacity = 320;
constexpr std::uintptr_t native_identity = sizeof(std::uintptr_t) > 4
    ? static_cast<std::uintptr_t>(UINT64_C(0x1234567800000000)) : 0x12340000u;
constexpr std::uintptr_t saved_my = native_identity + 0x51;
constexpr std::uintptr_t saved_you = native_identity + 0x72;

struct Snapshot {
    std::array<std::byte, payload_capacity> bytes{};
    std::size_t size = 0;
    std::span<const std::byte> view() const noexcept { return {bytes.data(), size}; }
};

struct Observation {
    ContinuationFunction function{};
    Snapshot payload;
    GameValue proc_mode = 0;
    GameValue resume_eax = 0;
    GameValue count = 0;
    std::uint32_t flags = 0;
    std::uintptr_t my = 0;
    std::uintptr_t you = 0;
};

struct Probe {
    std::array<Observation, 16> observations{};
    std::size_t calls = 0;
    bool split_once = false;
    bool split_done = false;
    bool mutate_context = false;
    ContinuationFunction child{};
    Snapshot child_payload;
};

Snapshot snapshot(Probe& probe, std::size_t size, unsigned seed = 1) {
    assert(size >= sizeof(Probe*) && size <= payload_capacity);
    Snapshot result;
    result.size = size;
    Probe* pointer = &probe;
    std::memcpy(result.bytes.data(), &pointer, sizeof(pointer));
    for (std::size_t i = sizeof(pointer); i < size; ++i)
        result.bytes[i] = static_cast<std::byte>((i * 37 + seed) & 255);
    return result;
}

void resumed(Continuation& continuation, const ContinuationFunction& function,
             std::span<std::byte> payload) noexcept {
    Probe* probe = nullptr;
    assert(payload.size() >= sizeof(probe));
    std::memcpy(&probe, payload.data(), sizeof(probe));
    assert(probe && probe->calls < probe->observations.size());
    auto& runtime = continuation.runtime();
    auto& observed = probe->observations[probe->calls++];
    observed.function = function;
    observed.payload.size = payload.size();
    std::memcpy(observed.payload.bytes.data(), payload.data(), payload.size());
    observed.proc_mode = runtime.proc_mode;
    observed.resume_eax = runtime.resume_eax;
    observed.count = runtime.dispatched_count;
    observed.flags = runtime.dispatch_flags;
    observed.my = runtime.my;
    observed.you = runtime.you;
    assert((runtime.dispatch_flags & 0x10u) != 0);
    if (probe->split_once && !probe->split_done) {
        probe->split_done = true;
        payload.back() ^= std::byte{0x5a};
        runtime.my = saved_my + 1;
        runtime.you = saved_you + 1;
        runtime.proc_mode = 0;
        assert(continuation.wait(1024, function, payload) == ContinuationAdmission::appended);
        assert(continuation.wait(1024, probe->child, probe->child_payload.view()) ==
               ContinuationAdmission::appended);
    }
    if (probe->mutate_context) {
        runtime.my = native_identity + 0xabc;
        runtime.you = native_identity + 0xdef;
        runtime.proc_mode = 7 * 1024;
    }
}

ContinuationFunction function(unsigned id) {
    return {native_identity + id, native_identity + 0x1000 + id,
            native_identity + 0x2000 + id, native_identity + 0x3000 + id, resumed,
            0x500000u + id};
}

void same_function(const ContinuationFunction& actual, const ContinuationFunction& expected) {
    assert(actual.function_identity == expected.function_identity);
    assert(actual.resume_identity == expected.resume_identity);
    assert(actual.resume_displacement == expected.resume_displacement);
    assert(actual.function_name_identity == expected.function_name_identity);
    assert(actual.entry == expected.entry);
    assert(actual.source_function_identity == expected.source_function_identity);
}

void same_payload(const Snapshot& actual, const Snapshot& expected) {
    assert(actual.size == expected.size);
    assert(std::memcmp(actual.bytes.data(), expected.bytes.data(), expected.size) == 0);
}

struct Consumer {
    std::array<std::byte, 4096> first{};
    std::array<std::byte, 4096> second{};
    ContinuationRuntime runtime{1024, 1024, 0, 0, 0, 0x12345, 0, 0x80, saved_my, saved_you};
    Continuation continuation{first, second, runtime};
};

void completed(Consumer& consumer) {
    assert(consumer.runtime.my == 0 && consumer.runtime.you == 0);
    assert((consumer.runtime.dispatch_flags & 0x10u) == 0);
    assert((consumer.runtime.dispatch_flags & 0x80u) != 0);
}

void child_yields(Continuation& continuation, const ContinuationFunction& child,
                  const Snapshot& payload, int& parent_local) {
    assert(parent_local == 41);
    assert(continuation.wait(1024, child, payload.view()) == ContinuationAdmission::appended);
    // The authored native child explicitly returns; only its own snapshot is pending.
}

void nested_split_and_exact_snapshots() {
    Consumer consumer;
    Probe probe;
    const auto child = function(1);
    auto child_payload = snapshot(probe, sizeof(Probe*) + 19, 91);
    const auto saved_payload = child_payload;
    int parent_local = 41;
    child_yields(consumer.continuation, child, child_payload, parent_local);
    ++parent_local;
    assert(parent_local == 42 && probe.calls == 0);
    assert(consumer.continuation.pending_bytes() == Continuation::record_overhead() + child_payload.size);
    child_payload.bytes.fill(std::byte{0}); // The producer's local storage is not borrowed.
    assert(consumer.continuation.dispatch());
    assert(parent_local == 42 && probe.calls == 1);
    same_function(probe.observations[0].function, child);
    same_payload(probe.observations[0].payload, saved_payload);
    assert(probe.observations[0].my == saved_my && probe.observations[0].you == saved_you);
    assert(probe.observations[0].resume_eax == 0x12345);
    assert(consumer.continuation.pending_bytes() == 0);
    completed(consumer);
    assert(consumer.continuation.dispatch() && probe.calls == 1); // Retired, not replayed.

    for (const std::size_t size : {sizeof(Probe*), sizeof(Probe*) + 1, std::size_t{319}}) {
        Consumer packed;
        Probe local;
        const auto payload = snapshot(local, size, 23);
        assert(packed.continuation.wait(0, function(2), payload.view()) == ContinuationAdmission::appended);
        assert(packed.continuation.pending_bytes() == Continuation::record_overhead() + size);
        assert(packed.continuation.dispatch());
        assert(local.calls == 1);
        same_payload(local.observations[0].payload, payload);
    }
    if constexpr (sizeof(std::uintptr_t) > 4) {
        assert(saved_my > UINT32_MAX && saved_you > UINT32_MAX);
        assert(child.function_identity > UINT32_MAX && child.resume_identity > UINT32_MAX);
        assert(child.resume_displacement > UINT32_MAX && child.function_name_identity > UINT32_MAX);
    }
}

void priorities_and_context_restoration() {
    Consumer consumer;
    Probe probe;
    probe.mutate_context = true;
    const auto payload = snapshot(probe, sizeof(Probe*) + 3);
    // Deliberately put pass2 and ordinary records before pass0 records in the arena.
    const std::array<unsigned, 6> ids{1, 2, 3, 4, 5, 6};
    const std::array<GameValue, 6> modes{2048, 0, 3072, 1024, 0, 2048};
    for (std::size_t i = 0; i < ids.size(); ++i) {
        consumer.runtime.my = saved_my + ids[i];
        consumer.runtime.you = saved_you + ids[i];
        consumer.runtime.proc_mode = modes[i] + 511; // Convert raw Q10 before masking flags.
        assert(consumer.continuation.wait(1024, function(ids[i]), payload.view()) ==
               ContinuationAdmission::appended);
        assert(consumer.runtime.proc_mode == 0);
    }
    consumer.runtime.proc_mode = 15 * 1024;
    assert(consumer.continuation.dispatch());
    const std::array<unsigned, 6> order{3, 4, 2, 5, 1, 6};
    const std::array<GameValue, 6> restored{3072, 1024, 0, 0, 2048, 2048};
    assert(probe.calls == order.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        same_function(probe.observations[i].function, function(order[i]));
        assert(probe.observations[i].proc_mode == restored[i]);
        assert(probe.observations[i].my == saved_my + order[i]);
        assert(probe.observations[i].you == saved_you + order[i]);
        assert(probe.observations[i].count == static_cast<GameValue>((i + 1) * 1024));
        same_payload(probe.observations[i].payload, payload);
    }
    assert(consumer.runtime.proc_mode == 7 * 1024); // No post-callback proc restoration.
    completed(consumer);

    Consumer carry;
    Probe carried;
    const auto saved = snapshot(carried, sizeof(Probe*) + 5);
    carry.runtime.proc_mode = 3 * 1024;
    assert(carry.continuation.wait(2048, function(7), saved.view()) == ContinuationAdmission::appended);
    assert(carry.continuation.dispatch() && carried.calls == 0);
    assert(carry.runtime.dispatched_count == 1024); // Bothbits carried once, then retired from pass2.
    assert(carry.continuation.pending_bytes() == Continuation::record_overhead() + saved.size);
    assert(carry.continuation.dispatch() && carried.calls == 1);
    assert(carried.observations[0].proc_mode == 3072);
    same_payload(carried.observations[0].payload, saved);
}

void freeze_boundaries() {
    for (const GameValue freeze : {1023, 1024, 2047, 2048}) {
        for (const bool entity : {false, true}) {
            for (const bool bypass : {false, true}) {
                Consumer consumer;
                Probe probe;
                const auto payload = snapshot(probe, sizeof(Probe*) + 7);
                consumer.runtime.my = entity ? saved_my : 0;
                consumer.runtime.you = saved_you;
                consumer.runtime.proc_mode = bypass ? 8 * 1024 : 0;
                assert(consumer.continuation.wait(1024, function(8), payload.view()) ==
                       ContinuationAdmission::appended);
                consumer.runtime.freeze_mode = freeze;
                consumer.runtime.my = 0; // Gate uses saved my, not current callback context.
                const bool frozen = !bypass && (freeze > 2047 || (entity && freeze > 1023));
                assert(consumer.continuation.dispatch());
                assert(probe.calls == (frozen ? 0u : 1u));
                assert(consumer.runtime.dispatched_count == (frozen ? 0 : 1024));
                completed(consumer);
                if (frozen) {
                    assert(consumer.continuation.pending_bytes() == Continuation::record_overhead() + payload.size);
                    consumer.runtime.freeze_mode = 0;
                    assert(consumer.continuation.dispatch() && probe.calls == 1);
                }
                assert(probe.observations[0].my == (entity ? saved_my : 0));
                assert(probe.observations[0].you == saved_you);
                assert(probe.observations[0].proc_mode == (bypass ? 8192 : 0));
                same_payload(probe.observations[0].payload, payload);
            }
        }
    }
}

void debug_admission_boundaries() {
    for (const GameValue debug : {std::numeric_limits<GameValue>::min(), -1, 0, 1, 1024,
                                 std::numeric_limits<GameValue>::max()}) {
        Consumer consumer;
        Probe probe;
        const auto payload = snapshot(probe, sizeof(Probe*) + 9);
        const auto before = consumer.first;
        consumer.runtime.proc_mode = 3 * 1024 + 9;
        consumer.runtime.debug_mode = debug;
        const auto admission = consumer.continuation.wait(0, function(9), payload.view());
        if (debug >= 1) {
            assert(admission == ContinuationAdmission::debug_bypass);
            assert(consumer.runtime.proc_mode == 3 * 1024 + 9);
            assert(consumer.continuation.pending_bytes() == 0 && consumer.first == before);
            consumer.runtime.debug_mode = 0;
            assert(consumer.continuation.wait(0, function(9), payload.view()) == ContinuationAdmission::appended);
        } else {
            assert(admission == ContinuationAdmission::appended);
        }
        assert(consumer.runtime.proc_mode == 0);
        consumer.runtime.debug_mode = 1024; // Admission bypass is not a traversal gate.
        assert(consumer.continuation.dispatch() && probe.calls == 1);
        assert(probe.observations[0].proc_mode == 3072);
    }
}

void reyield_and_child_append_are_next_phase() {
    Consumer consumer;
    Probe probe;
    probe.split_once = true;
    probe.child = function(11);
    probe.child_payload = snapshot(probe, sizeof(Probe*) + 31, 11);
    const auto parent = function(10);
    const auto payload = snapshot(probe, sizeof(Probe*) + 13, 77);
    assert(consumer.continuation.wait(1024, parent, payload.view()) == ContinuationAdmission::appended);
    assert(consumer.continuation.dispatch());
    assert(probe.calls == 1 && consumer.runtime.dispatched_count == 1024);
    same_payload(probe.observations[0].payload, payload);
    assert(consumer.continuation.pending_bytes() == 2 * Continuation::record_overhead() +
           payload.size + probe.child_payload.size);
    consumer.runtime.resume_eax = -123456;
    assert(consumer.continuation.dispatch());
    assert(probe.calls == 3 && consumer.runtime.dispatched_count == 3072);
    same_function(probe.observations[1].function, parent);
    same_function(probe.observations[2].function, probe.child);
    auto changed = payload;
    changed.bytes[changed.size - 1] ^= std::byte{0x5a};
    same_payload(probe.observations[1].payload, changed);
    same_payload(probe.observations[2].payload, probe.child_payload);
    for (const auto i : {1u, 2u}) {
        assert(probe.observations[i].my == saved_my + 1);
        assert(probe.observations[i].you == saved_you + 1);
        assert(probe.observations[i].resume_eax == -123456);
    }
    assert(consumer.continuation.pending_bytes() == 0);
    assert(consumer.continuation.dispatch() && probe.calls == 3);
    completed(consumer);
}

void wait_after_phases(GameValue argument, GameValue step, GameValue frame, unsigned carries) {
    Consumer consumer;
    Probe probe;
    const auto payload = snapshot(probe, sizeof(Probe*) + 17, 43);
    consumer.runtime.time_step = step;
    consumer.runtime.time_frame = frame;
    assert(consumer.continuation.wait(argument, function(12), payload.view()) ==
           ContinuationAdmission::appended);
    for (unsigned phase = 0; phase < carries; ++phase) {
        assert(consumer.continuation.dispatch() && probe.calls == 0);
        assert(consumer.continuation.pending_bytes() == Continuation::record_overhead() + payload.size);
        assert(consumer.runtime.dispatched_count == static_cast<GameValue>((phase + 1) * 1024));
    }
    assert(consumer.continuation.dispatch() && probe.calls == 1);
    assert(consumer.runtime.dispatched_count == static_cast<GameValue>((carries + 1) * 1024));
    same_payload(probe.observations[0].payload, payload);
    assert(consumer.continuation.pending_bytes() == 0);
    completed(consumer);
}

void numeric_wait_inequalities_clamps_and_wrap() {
    wait_after_phases(0, 1024, 1024, 0);
    wait_after_phases(1023, 1024, 1, 0);
    wait_after_phases(1024, 1024, 1, 0);
    wait_after_phases(1025, 1024, 0, 0); // Positive subframe delay > -0 still resumes.
    wait_after_phases(2048, 1024, 512, 1); // Countdown to zero carries before resuming.
    wait_after_phases(3072, 1024, 512, 2);
    wait_after_phases(1024000, 1024, 1024, 999); // Largest source-classified nonnegative numeric.
    wait_after_phases(-1024, 1024, 1024, 15);
    wait_after_phases(-1024, 1024, 4096, 4); // Consumer elapsed frame, not producer step.
    wait_after_phases(-33, 16, 512, 1); // Delay -512 equals threshold: strict comparison.
    wait_after_phases(-32, 1, 512, 0); // Delay -511 is strictly above threshold.
    wait_after_phases(-64, 0, 4096, 1); // Threshold caps at1024, then positive carry clamps to0.
    wait_after_phases(-63, 0, 4096, 0);
    wait_after_phases(-1, 1024, 1024, 0); // Negative-wait upward clamp.
    wait_after_phases(-1, 2000000, 1024, 0); // Upward clamp does not then apply upper clamp.
    wait_after_phases(-1000000, 2000000, 1024, 929); // Upper clamp can produce positive delay.
    wait_after_phases(std::numeric_limits<GameValue>::min(), 1024, 1024, 0);
    wait_after_phases(-1024000, 1024, 1047551, 1); // Upper-clamped negative delay crosses0.
    wait_after_phases(-1024000, std::numeric_limits<GameValue>::min() + 0xfffff,
                      std::numeric_limits<GameValue>::min(), 1); // Both delay and frame are INT_MIN.

    Consumer paused;
    Probe probe;
    const auto payload = snapshot(probe, sizeof(Probe*) + 1);
    paused.runtime.time_frame = 0;
    assert(paused.continuation.wait(0, function(13), payload.view()) == ContinuationAdmission::appended);
    assert(paused.continuation.dispatch() && probe.calls == 0);
    assert(paused.continuation.dispatch() && probe.calls == 0);
    paused.runtime.time_frame = -10;
    assert(paused.continuation.dispatch() && probe.calls == 0); // Delay becomes -10, not resumed.
    paused.runtime.time_frame = 10;
    assert(paused.continuation.dispatch() && probe.calls == 0); // Equality carries to0.
    assert(paused.continuation.dispatch() && probe.calls == 1);

    Consumer wrapped_count;
    Probe wrapped_probe;
    const auto wrapped_payload = snapshot(wrapped_probe, sizeof(Probe*) + 1);
    wrapped_count.runtime.dispatched_count = std::numeric_limits<GameValue>::max();
    assert(wrapped_count.continuation.wait(0, function(13), wrapped_payload.view()) ==
           ContinuationAdmission::appended);
    assert(wrapped_count.continuation.dispatch() && wrapped_probe.calls == 1);
    assert(wrapped_probe.observations[0].count == std::numeric_limits<GameValue>::min() + 1023);
}

void numeric_source_classification_rejects_tagged_domain() {
    for (const GameValue argument : {1024001, -1024001, 0xfffff, -134217728, -134217727,
                                     std::numeric_limits<GameValue>::max()}) {
        Consumer consumer;
        Probe probe;
        const auto payload = snapshot(probe, sizeof(Probe*) + 5);
        consumer.runtime.proc_mode = 3 * 1024;
        const auto before = consumer.first;
        assert(consumer.continuation.wait(argument, function(13), payload.view()) ==
               ContinuationAdmission::typed_input_required);
        assert(consumer.runtime.proc_mode == 3 * 1024 && consumer.continuation.pending_bytes() == 0);
        assert(consumer.first == before);
        consumer.runtime.debug_mode = 1;
        assert(consumer.continuation.wait(argument, function(13), payload.view()) ==
               ContinuationAdmission::debug_bypass); // Source debug gate precedes classification.
        assert(consumer.runtime.proc_mode == 3 * 1024 && consumer.first == before);
    }
}

void strict_capacity_rejection_is_atomic() {
    std::array<std::byte, 4096> first{};
    std::array<std::byte, 4096> second{};
    ContinuationRuntime runtime{1024, 1024, 0, 0, 0, 9, 0, 0x80, saved_my, saved_you};
    Probe probe;
    const auto payload = snapshot(probe, sizeof(Probe*) + 21);
    const auto total = Continuation::record_overhead() + payload.size;
    Continuation continuation{std::span(first).first(2 * total), second, runtime};
    assert(continuation.wait(1024, function(14), payload.view()) == ContinuationAdmission::appended);
    std::uint32_t live_identity = 0;
    std::memcpy(&live_identity, first.data() + 4, sizeof(live_identity));
    assert(live_identity == function(14).source_function_identity);
    if constexpr (sizeof(std::uintptr_t) > 4)
        assert(function(14).function_identity > UINT32_MAX);
    const auto unchanged = first;
    runtime.proc_mode = 3 * 1024;
    assert(continuation.wait(1024, function(15), payload.view()) == ContinuationAdmission::capacity_rejected);
    assert(runtime.proc_mode == 3 * 1024 && continuation.pending_bytes() == total);
    assert(first == unchanged); // Neither old payload nor write/terminator bytes changed.
    std::memcpy(&live_identity, first.data() + 4, sizeof(live_identity));
    assert(live_identity == function(14).source_function_identity);
    auto shorter = payload;
    --shorter.size;
    assert(continuation.wait(1024, function(15), shorter.view()) == ContinuationAdmission::appended);
    assert(runtime.proc_mode == 0 && continuation.pending_bytes() == 2 * total - 1);
    assert(continuation.dispatch() && probe.calls == 2);
    std::memcpy(&live_identity, first.data() + 4, sizeof(live_identity));
    assert(live_identity == 0); // Successful resume retires the source code ID, not a sidecar index.
    std::memcpy(&live_identity, first.data() + total + 4, sizeof(live_identity));
    assert(live_identity == 0);
    same_function(probe.observations[0].function, function(15)); // Rejected append did not consume proc.
    same_payload(probe.observations[0].payload, shorter);
    same_function(probe.observations[1].function, function(14));
    same_payload(probe.observations[1].payload, payload);

    first.fill(std::byte{0});
    second.fill(std::byte{0});
    Continuation exact{std::span(first).first(total), second, runtime};
    const auto empty = first;
    runtime.proc_mode = 1024;
    assert(exact.wait(0, function(14), payload.view()) == ContinuationAdmission::capacity_rejected);
    assert(exact.pending_bytes() == 0 && runtime.proc_mode == 1024 && first == empty);
}

void failed_carry_is_reported_without_retry() {
    for (const bool frozen : {false, true}) {
        std::array<std::byte, 4096> first{};
        std::array<std::byte, 4096> second{};
        ContinuationRuntime runtime{1024, 1024, 0, 0, 3072, 7, 0, 0x80, saved_my, saved_you};
        Probe probe;
        const auto payload = snapshot(probe, sizeof(Probe*) + 23);
        const auto total = Continuation::record_overhead() + payload.size;
        Continuation continuation{std::span(first).first(total + 1), std::span(second).first(total), runtime};
        assert(continuation.wait(4096, function(16), payload.view()) == ContinuationAdmission::appended);
        const auto source = first;
        runtime.freeze_mode = frozen ? 2048 : 0;
        assert(!continuation.dispatch());
        assert(probe.calls == 0 && continuation.pending_bytes() == 0);
        assert(runtime.dispatched_count == (frozen ? 0 : 2048));
        // Failed carry leaves bothbits live, so the advancing record is visited in pass2 as well.
        if (frozen) assert(first == source); // Includes the unretired live marker and exact payload.
        assert(runtime.my == 0 && runtime.you == 0 && (runtime.dispatch_flags & 0x10u) == 0);
        runtime.freeze_mode = 0;
        assert(continuation.dispatch() && probe.calls == 0); // No fabricated retry queue.
        assert(continuation.pending_bytes() == 0);
    }
}

void direct_resumed(Continuation& continuation, const ContinuationFunction& descriptor,
                    std::span<std::byte> payload) noexcept {
    assert(payload.empty());
    auto& runtime = continuation.runtime();
    auto* probe = reinterpret_cast<Probe*>(runtime.you);
    assert(probe && probe->calls == 0);
    auto& observed = probe->observations[probe->calls++];
    observed.function = descriptor;
    observed.proc_mode = runtime.proc_mode;
    observed.resume_eax = runtime.resume_eax;
    observed.count = runtime.dispatched_count;
    observed.flags = runtime.dispatch_flags;
    observed.my = runtime.my;
    observed.you = runtime.you;
    assert((runtime.dispatch_flags & 0x10u) != 0);
    runtime.proc_mode = 9 * 1024;
    runtime.my = saved_my + 1;
    runtime.you = saved_you + 1;
}

void direct_has_empty_payload_and_keeps_live_proc() {
    Consumer consumer;
    Probe probe;
    const ContinuationFunction descriptor{native_identity + 17, native_identity + 17,
                                          0, 0, direct_resumed, 17};
    consumer.runtime.you = reinterpret_cast<std::uintptr_t>(&probe);
    consumer.runtime.debug_mode = 1;
    consumer.runtime.proc_mode = 3 * 1024;
    assert(consumer.continuation.direct(descriptor) == ContinuationAdmission::appended);
    assert(consumer.continuation.pending_bytes() == Continuation::record_overhead());
    assert(consumer.runtime.proc_mode == 0); // Creator still consumes proc despite debug bypass.
    consumer.runtime.proc_mode = 5 * 1024;
    assert(consumer.continuation.dispatch() && probe.calls == 1);
    same_function(probe.observations[0].function, descriptor);
    assert(probe.observations[0].payload.size == 0);
    assert(probe.observations[0].proc_mode == 5 * 1024); // Direct bridge does not restore saved lowbits.
    assert(probe.observations[0].resume_eax == 0x12345);
    assert(probe.observations[0].my == saved_my);
    assert(probe.observations[0].you == reinterpret_cast<std::uintptr_t>(&probe));
    assert(probe.observations[0].count == 1024); // Bothbits executes only its first pass.
    assert(consumer.runtime.proc_mode == 9 * 1024);
    assert(consumer.continuation.pending_bytes() == 0);
    completed(consumer);
    assert(consumer.continuation.dispatch() && probe.calls == 1);
}

void source_header_accounting_and_untouched_tail() {
    assert(Continuation::record_overhead() == 48);
    std::array<std::byte, 192> first;
    std::array<std::byte, 192> second;
    first.fill(std::byte{0xa5});
    second.fill(std::byte{0x3c});
    ContinuationRuntime runtime{1024, 1024, 0, 0, 0, 7, 0, 0x80, saved_my, saved_you};
    Continuation continuation(first, second, runtime);
    Probe probe;
    const auto payload = snapshot(probe, sizeof(Probe*) + 17);
    const auto descriptor = function(18);
    assert(continuation.wait(2048, descriptor, payload.view()) == ContinuationAdmission::appended);
    assert(continuation.pending_bytes() == 48 + payload.size);
    assert(std::memcmp(first.data() + 48, payload.bytes.data(), payload.size) == 0);
    for (std::size_t offset = 40; offset < 48; ++offset)
        assert(first[offset] == std::byte{0xa5}); // Producer leaves original +28/+2c untouched.
    std::uint32_t live_identity = 0;
    std::memcpy(&live_identity, first.data() + 4, sizeof(live_identity));
    assert(live_identity == descriptor.source_function_identity);
    assert(continuation.dispatch() && probe.calls == 0);
    std::memcpy(&live_identity, first.data() + 4, sizeof(live_identity));
    assert(live_identity == 0); // Successful carry retires only the old record.
    std::memcpy(&live_identity, second.data() + 4, sizeof(live_identity));
    assert(live_identity == descriptor.source_function_identity);
    assert(continuation.pending_bytes() == 48 + payload.size);
    assert(std::memcmp(second.data() + 48, payload.bytes.data(), payload.size) == 0);
    for (std::size_t offset = 40; offset < 48; ++offset)
        assert(second[offset] == std::byte{0xa5}); // Full header carry, not destination fill.
    assert(continuation.dispatch() && probe.calls == 1);
    std::memcpy(&live_identity, second.data() + 4, sizeof(live_identity));
    assert(live_identity == 0);
    same_function(probe.observations[0].function, descriptor);
    same_payload(probe.observations[0].payload, payload);
    assert(probe.observations[0].my == saved_my && probe.observations[0].you == saved_you);
}

// Authored native input consumers exercise the recovered editor, not a supplied
// completion callback. Source evidence: 10017a30/10017b00 and fresh 1000d880.
struct InputConsumer : Consumer {
    std::array<char, 16> storage{};
    std::array<char, 16> backup{};
    GameValue mode = 0;
    GameValue length = 0x23456;
    GameValue no_input_marker = 0x34567;
    GameValue active_identifier = 0x45678;
    ContinuationInputString string{0x02045678u, nullptr, storage, 8, 0x40, 71, -1};
    enum class ModeAlias { none, active, eax };
    ContinuationInput input;
    Probe probe;
    Snapshot payload;

    explicit InputConsumer(ModeAlias alias = ModeAlias::none)
        : input{{}, &string,
                alias == ModeAlias::active ? active_identifier :
                    alias == ModeAlias::eax ? runtime.resume_eax : mode,
                length, no_input_marker, active_identifier, backup, false, nullptr, nullptr},
          payload(snapshot(probe, sizeof(Probe*) + 13, 79)) {
        storage.fill('#');
        std::memcpy(storage.data(), "abcd   ", 8);
        backup.fill('!');
        if (alias != ModeAlias::none) input.mode = 0;
    }

    void start() {
        assert(continuation.wait_input(string, input, function(20), payload.view()) ==
               ContinuationAdmission::appended);
        assert(input.mode == 1024 && input.backup_live);
    }
};

void queue_input(ContinuationInputQueue& queue, std::initializer_list<std::uint32_t> words,
                 std::uint32_t first = 0) {
    assert(words.size() < 16 && first < 16);
    queue.words.fill(0);
    queue.read = first;
    queue.write = first;
    queue.availability_override = 0;
    for (const auto word : words) {
        queue.words[queue.write] = word;
        queue.write = (queue.write + 1) & 15;
    }
}

void cleared_queue(const ContinuationInputQueue& queue, std::uint32_t override_value) {
    assert(queue.read == 0 && queue.write == 0);
    assert(queue.availability_override == override_value);
    for (const auto word : queue.words) assert(word == 0);
    for (const auto byte : queue.key_state) assert(byte == std::byte{0});
    for (const auto byte : queue.key_edges) assert(byte == std::byte{0});
}

void pending_input(InputConsumer& consumer, std::initializer_list<std::uint32_t> words) {
    queue_input(consumer.input.queue, words);
    assert(consumer.continuation.dispatch() && consumer.probe.calls == 0);
    assert(consumer.continuation.pending_bytes() == 48 + consumer.payload.size);
    assert(consumer.input.backup_live && consumer.input.mode == 1024);
}

void finished_input(InputConsumer& consumer, GameValue published) {
    assert(consumer.probe.calls == 1 && consumer.string.cursor == -1);
    assert(!consumer.input.backup_live && consumer.active_identifier == 0);
    assert(consumer.continuation.pending_bytes() == 0);
    assert(consumer.probe.observations[0].resume_eax == published);
    same_function(consumer.probe.observations[0].function, function(20));
    same_payload(consumer.probe.observations[0].payload, consumer.payload);
    cleared_queue(consumer.input.queue, 1);
    completed(consumer);
}

void input_admission_and_setup_order() {
    for (const GameValue debug : {1, 1024, std::numeric_limits<GameValue>::max()}) {
        InputConsumer consumer;
        consumer.runtime.debug_mode = debug;
        consumer.runtime.proc_mode = -1;
        consumer.string.tagged_identity = 0x03045678u;
        consumer.string.storage = {};
        consumer.mode = 2048;
        queue_input(consumer.input.queue, {0x4700});
        const auto queue = consumer.input.queue;
        const auto backup = consumer.backup;
        assert(consumer.continuation.wait_input(consumer.string, consumer.input, function(20),
                                                consumer.payload.view()) ==
               ContinuationAdmission::debug_bypass);
        assert(consumer.mode == 2048 && !consumer.input.backup_live);
        assert(consumer.runtime.proc_mode == -1 && consumer.backup == backup);
        assert(consumer.input.queue.words == queue.words && consumer.input.queue.write == queue.write);
        assert(consumer.continuation.pending_bytes() == 0);
    }
    for (const std::uint32_t tag : {0x00045678u, 0x01045678u, 0x03045678u, 0x82045678u}) {
        InputConsumer consumer;
        consumer.string.tagged_identity = tag;
        assert(consumer.continuation.wait_input(consumer.string, consumer.input, function(20),
                                                consumer.payload.view()) ==
               ContinuationAdmission::not_input_string);
        assert(consumer.mode == 0 && !consumer.input.backup_live);
    }
    for (const GameValue mode : {-1, 1, 1024, 2048}) {
        InputConsumer consumer;
        consumer.mode = mode;
        consumer.runtime.proc_mode = -1;
        queue_input(consumer.input.queue, {0xfd});
        const auto storage = consumer.storage;
        const auto backup = consumer.backup;
        assert(consumer.continuation.wait_input(consumer.string, consumer.input, function(20),
                                                consumer.payload.view()) ==
               ContinuationAdmission::input_busy);
        assert(consumer.mode == mode && !consumer.input.backup_live);
        assert(consumer.runtime.proc_mode == -1 && consumer.storage == storage && consumer.backup == backup);
        assert(consumer.input.queue.words[0] == 0xfd && consumer.input.queue.write == 1);
    }
    for (unsigned invalid = 0; invalid != 4; ++invalid) {
        InputConsumer consumer;
        consumer.runtime.proc_mode = -1;
        queue_input(consumer.input.queue, {0xe0});
        switch (invalid) {
        case 0: consumer.string.storage = {}; break;
        case 1:
            consumer.string.storage = std::span(consumer.storage).first(1); // Non-NUL: bounded copy reads past span.
            break;
        case 2: consumer.input.backup = std::span(consumer.backup).first(11); break;
        case 3: consumer.input.backup = consumer.storage; break;
        }
        const auto storage = consumer.storage;
        const auto backup = consumer.backup;
        assert(consumer.continuation.wait_input(consumer.string, consumer.input, function(20),
                                                consumer.payload.view()) ==
               ContinuationAdmission::invalid_input_storage);
        assert(consumer.mode == 1024 && consumer.input.backup_live == (invalid == 1));
        assert(consumer.runtime.proc_mode == -1 && consumer.storage == storage);
        if (invalid == 1) {
            assert(consumer.backup[0] == 'a'); // Source bounded-copy writes before its next unsafe read.
            for (std::size_t i = 1; i < consumer.backup.size(); ++i) assert(consumer.backup[i] == backup[i]);
        } else {
            assert(consumer.backup == backup);
        }
        assert(consumer.input.queue.words[0] == 0xe0 && consumer.input.queue.write == 1);
        assert(consumer.continuation.pending_bytes() == 0);
    }

    InputConsumer consumer;
    consumer.runtime.proc_mode = -1; // Fresh machine 1000d884: SAR EAX,10, not division.
    consumer.input.queue.words.fill(0xabc);
    consumer.input.queue.read = 5;
    consumer.input.queue.write = 9;
    consumer.input.queue.availability_override = 1;
    consumer.input.queue.key_state.fill(std::byte{0xff});
    consumer.input.queue.key_edges.fill(std::byte{0xff});
    consumer.start();
    assert(consumer.runtime.proc_mode == 0);
    std::uint32_t flags = 0;
    std::uint32_t identifier = 0;
    std::memcpy(&flags, consumer.first.data() + 12, sizeof(flags));
    std::memcpy(&identifier, consumer.first.data() + 8, sizeof(identifier));
    assert(flags == 0x30f && identifier == 0x45678);
    cleared_queue(consumer.input.queue, 0);
    assert(std::memcmp(consumer.backup.data(), "abcd   ", 8) == 0);
    for (std::size_t i = 8; i < consumer.backup.size(); ++i) assert(consumer.backup[i] == '!');
    assert(consumer.string.flags == 0x40 && consumer.string.cursor == -1);
    queue_input(consumer.input.queue, {13});
    assert(consumer.continuation.dispatch());
    finished_input(consumer, 13 * 1024);
    assert(consumer.probe.observations[0].proc_mode == 15 * 1024);
    assert(consumer.mode == 1024); // Independent mode is not reset by cleanup.

    InputConsumer rejected;
    const auto total = 48 + rejected.payload.size;
    Continuation exact(std::span(rejected.first).first(total), rejected.second, rejected.runtime);
    rejected.runtime.proc_mode = -1;
    queue_input(rejected.input.queue, {0x4700});
    rejected.input.queue.key_state.fill(std::byte{0x55});
    rejected.input.queue.key_edges.fill(std::byte{0xaa});
    const auto arena = rejected.first;
    assert(exact.wait_input(rejected.string, rejected.input, function(20), rejected.payload.view()) ==
           ContinuationAdmission::capacity_rejected);
    assert(rejected.mode == 1024 && rejected.input.backup_live && rejected.runtime.proc_mode == -1);
    assert(std::memcmp(rejected.backup.data(), "abcd   ", 8) == 0);
    cleared_queue(rejected.input.queue, 0);
    assert(rejected.first == arena && exact.pending_bytes() == 0);

    // A physical NUL beyond logical capacity is valid; backup copies only cap-1
    // bytes, writes NUL, and does not pad the rounded (cap+4)&~3 allocation.
    InputConsumer bounded;
    bounded.string.capacity = 5; // Rounded backup requirement is eight bytes.
    bounded.input.backup = std::span(bounded.backup).first(8);
    std::memcpy(bounded.storage.data(), "abcdefghi", 10);
    bounded.start();
    assert(std::memcmp(bounded.backup.data(), "abcd", 5) == 0);
    for (std::size_t i = 5; i < bounded.backup.size(); ++i) assert(bounded.backup[i] == '!');
    assert(bounded.string.cursor == -1 && bounded.storage[9] == 0);
}

void packed_input_ring_and_linked_identifiers() {
    InputConsumer consumer;
    auto& queue = consumer.input.queue;
    assert(continuation_input_available(consumer.input) == 0);
    assert(continuation_input_pop(queue) == 0 && queue.read == 0);
    queue_input(queue, {0x80004b00u, 0xe0, 0xfd});
    assert(continuation_input_available(consumer.input) == 0x80004b00u);
    assert(continuation_input_pop(queue) == 0 && queue.read == 0);
    assert(queue.words[0] == 0xff80004bu); // In-place signed SAR, no read advance.
    assert(continuation_input_pop(queue) == 0x4b && queue.read == 1);
    assert(continuation_input_pop(queue) == 0xe0 && queue.read == 2);
    assert(continuation_input_pop(queue) == 0xfd && queue.read == 3);
    assert(continuation_input_pop(queue) == 0 && queue.read == 3);
    queue_input(queue, {0x4700, 0xfd}, 15);
    assert(continuation_input_pop(queue) == 0 && queue.read == 15 && queue.words[15] == 0x47);
    assert(continuation_input_pop(queue) == 0x47 && queue.read == 0);
    assert(continuation_input_pop(queue) == 0xfd && queue.read == 1);
    queue_input(queue, {0, 13});
    assert(continuation_input_available(consumer.input) == 0); // Literal head, not bool(nonempty).
    assert(queue.read == 0 && queue.write == 2);
    queue.availability_override = 9;
    assert(continuation_input_available(consumer.input) == 1);
    queue_input(queue, {});
    queue.availability_override = 1;
    assert(continuation_input_available(consumer.input) == 1);
    assert(continuation_input_pop(queue) == 0 && queue.read == queue.write);

    ContinuationInputString third{0x020abcdeu, nullptr, {}, 0, 0, 0, -1};
    ContinuationInputString second{0x030abcdeu, &third, {}, 0, 0, 0, -1};
    ContinuationInputString first{0x02012345u, &second, {}, 0, 0, 0, -1};
    assert(continuation_input_lookup(&first, 0xabcde) == &second);
    assert(continuation_input_lookup(&first, 0x7ffabcde) == &second);
    assert(continuation_input_lookup(&first, 0x020abcde) == &second); // Ignore high tag.
    assert(continuation_input_lookup(&first, 0x12345) == &first);
    assert(continuation_input_lookup(&first, 0) == nullptr);
    assert(continuation_input_lookup(&first, -1) == nullptr);
    assert(continuation_input_lookup(&first, std::numeric_limits<GameValue>::min()) == nullptr);
    assert(continuation_input_lookup(&first, 0x99999) == nullptr);
    assert(continuation_input_lookup(nullptr, 0xabcde) == nullptr);
}

void editor_navigation_and_capacity_bytes() {
    InputConsumer consumer;
    consumer.start();
    pending_input(consumer, {});
    assert(consumer.string.cursor == 4 && consumer.string.flags == 0x41);
    assert(consumer.length == 0x23456 && consumer.no_input_marker == 0x34567);
    pending_input(consumer, {0x4700}); // Home.
    assert(consumer.string.cursor == 0);
    pending_input(consumer, {0x4b00}); // Left clamps at zero.
    assert(consumer.string.cursor == 0);
    pending_input(consumer, {0x4d00});
    assert(consumer.string.cursor == 1);
    pending_input(consumer, {0x4f00}); // End uses physical strlen, including spaces.
    assert(consumer.string.cursor == 7);
    pending_input(consumer, {0x4d00});
    assert(consumer.string.cursor == 7);
    pending_input(consumer, {0x4b00});
    assert(consumer.string.cursor == 6);
    consumer.string.cursor = 1;
    pending_input(consumer, {0x5300}); // Delete shifts exactly through cap-2, not strlen.
    assert(std::memcmp(consumer.storage.data(), "acd    ", 8) == 0);
    assert(consumer.string.cursor == 1);
    consumer.string.cursor = 2;
    pending_input(consumer, {8});
    assert(std::memcmp(consumer.storage.data(), "ad     ", 8) == 0);
    assert(consumer.string.cursor == 1);
    consumer.string.cursor = 0;
    const auto before_backspace = consumer.storage;
    pending_input(consumer, {8});
    assert(consumer.string.cursor == 0 && consumer.storage == before_backspace);
    pending_input(consumer, {0xe0, 0xfd}); // Unsigned bytes, not an extended 0xe0 prefix or UTF-8.
    const std::array<char, 8> inserted{static_cast<char>(0xe0), static_cast<char>(0xfd),
                                     'a', 'd', ' ', ' ', ' ', 0};
    assert(std::memcmp(consumer.storage.data(), inserted.data(), inserted.size()) == 0);
    assert(consumer.string.cursor == 2 && consumer.runtime.resume_eax == 0xfd * 1024);
    // Machine 10017d80 reads buffer[-1] at cursor zero then 10017d93
    // overwrites that byte. Native shift omits only this discarded unsafe read.
    for (std::size_t i = 8; i < consumer.storage.size(); ++i) assert(consumer.storage[i] == '#');
    consumer.string.cursor = 10; // Legal physical cursor beyond source insertion capacity.
    pending_input(consumer, {'X'});
    assert(consumer.string.cursor == 6 && consumer.storage[6] == 'X' && consumer.storage[7] == 0);
    queue_input(consumer.input.queue, {13});
    assert(consumer.continuation.dispatch());
    finished_input(consumer, 13 * 1024);

    InputConsumer padding;
    padding.string.capacity = 5;
    std::memcpy(padding.storage.data(), "abcdefghi", 10); // strlen9 > logicalcap-1.
    padding.start();
    pending_input(padding, {});
    assert(padding.string.cursor == 9);
    pending_input(padding, {0x4f00});
    assert(padding.string.cursor == 9);
    padding.string.cursor = 8;
    pending_input(padding, {0x5300});
    assert(padding.storage[8] == ' ' && padding.storage[9] == 0); // No generic rtrim/repair.
    padding.string.cursor = 0;
    pending_input(padding, {'X'});
    assert(std::memcmp(padding.storage.data(), "Xabcefgh ", 10) == 0);
    assert(padding.string.cursor == 1);

    InputConsumer short_text;
    std::memcpy(short_text.storage.data(), "a\0BCDEF\0", 8);
    short_text.start();
    pending_input(short_text, {'x'});
    const std::array<char, 8> shifted{'a', 'x', 0, 'B', 'C', 'D', 'E', 0};
    assert(std::memcmp(short_text.storage.data(), shifted.data(), shifted.size()) == 0);
    assert(short_text.string.cursor == 2); // Padding after early NUL participates in source shifts.

    InputConsumer minimum;
    minimum.string.capacity = 2;
    minimum.storage[0] = 0;
    minimum.storage[1] = 0;
    minimum.start();
    pending_input(minimum, {'X', 'Y'});
    assert(minimum.storage[0] == 'Y' && minimum.storage[1] == 0 && minimum.string.cursor == 0);
    pending_input(minimum, {0x4500}); // Unlisted extended byte: publish without editing.
    assert(minimum.storage[0] == 'Y' && minimum.runtime.resume_eax == 0x45 * 1024);
}

void editor_enter_tab_and_cancel_outputs() {
    for (const std::uint32_t key : {9u, 13u}) {
        for (const bool all_spaces : {false, true}) {
            InputConsumer consumer;
            std::memcpy(consumer.storage.data(), all_spaces ? "       " : " a\nb   ", 8);
            consumer.start();
            queue_input(consumer.input.queue, {key, 'z'});
            consumer.input.queue.key_state.fill(std::byte{0x3f});
            consumer.input.queue.key_edges.fill(std::byte{0x7f});
            assert(consumer.continuation.dispatch());
            finished_input(consumer, static_cast<GameValue>(key * 1024));
            if (all_spaces) {
                assert(consumer.storage[0] == ' ' && consumer.storage[1] == 0);
                assert(consumer.length == 1024 && consumer.string.line_count == 1);
            } else {
                assert(std::memcmp(consumer.storage.data(), " a\nb", 5) == 0);
                assert(consumer.length == 4096 && consumer.string.line_count == 2);
            }
            assert(consumer.no_input_marker == 0x34567 && consumer.mode == 1024);
            assert(consumer.string.flags == 0x41);
        }
    }
    const std::array<std::uint32_t, 17> cancel_keys{
        0x1b, 0x3b00, 0x3c00, 0x3d00, 0x3e00, 0x3f00, 0x4000, 0x4100, 0x4200,
        0x4300, 0x4400, 0x4800, 0x4900, 0x5000, 0x5100, 0x5700, 0x5800};
    for (const auto key : cancel_keys) {
        InputConsumer consumer;
        consumer.start();
        pending_input(consumer, {0x4700, 'X'});
        assert(consumer.storage[0] == 'X');
        queue_input(consumer.input.queue, {key});
        assert(consumer.continuation.dispatch());
        const auto byte = key == 0x1b ? key : key >> 8;
        finished_input(consumer, static_cast<GameValue>(byte * 1024));
        assert(std::memcmp(consumer.storage.data(), "abcd   ", 8) == 0);
        assert(consumer.length == 7 * 1024 && consumer.string.line_count == 71);
        assert(consumer.no_input_marker == 0x34567 && consumer.mode == 1024);
    }
    for (const std::int32_t capacity : {10003, 10004}) {
        InputConsumer consumer;
        std::array<char, 10008> storage;
        std::array<char, 10008> backup;
        storage.fill('#');
        backup.fill('!');
        std::memcpy(storage.data(), "original", 9);
        consumer.string.storage = storage;
        consumer.string.capacity = capacity;
        consumer.input.backup = backup;
        consumer.start();
        std::memcpy(storage.data(), "changed", 8);
        queue_input(consumer.input.queue, {0x1b});
        assert(consumer.continuation.dispatch());
        finished_input(consumer, 0x1b * 1024);
        assert(std::strcmp(storage.data(), capacity == 10003 ? "original" : "changed") == 0);
        assert(consumer.length == (capacity == 10003 ? 8 : 7) * 1024);
        for (std::size_t i = 9; i < backup.size(); ++i) assert(backup[i] == '!');
    }
}

void editor_one_input_no_input_and_alias_order() {
    for (const std::uint32_t key : {static_cast<std::uint32_t>('X'), 0x4700u}) {
        for (const GameValue mode : {2048, 2049, std::numeric_limits<GameValue>::max()}) {
            InputConsumer consumer;
            consumer.start();
            consumer.mode = mode;
            queue_input(consumer.input.queue, {key, 'Y'});
            assert(consumer.continuation.dispatch());
            const auto byte = key == 0x4700 ? 0x47 : 'X';
            finished_input(consumer, byte * 1024);
            assert(consumer.mode == mode && consumer.length == 0x23456);
            assert(consumer.no_input_marker == 0x34567 && consumer.string.line_count == 71);
            assert(consumer.storage[0] == 'a');
            if (key == 'X') assert(consumer.storage[4] == 'X' && consumer.storage[5] != 'Y');
        }
    }
    for (const GameValue mode : {-1, 1, 1024, 2047, 2048}) {
        InputConsumer consumer;
        consumer.start();
        consumer.mode = mode;
        queue_input(consumer.input.queue, {});
        assert(consumer.continuation.dispatch() && consumer.probe.calls == 0);
        assert(consumer.input.backup_live && consumer.mode == mode && consumer.string.cursor == 4);
        assert(consumer.length == 0x23456 && consumer.no_input_marker == 0x34567);
        consumer.mode = 0;
        assert(consumer.continuation.dispatch());
        finished_input(consumer, 0x12345); // No fabricated byte publication.
        assert(consumer.no_input_marker == 1024 && consumer.length == 0x23456 && consumer.mode == 0);
    }
    InputConsumer zero_head;
    zero_head.start();
    queue_input(zero_head.input.queue, {0, 13});
    assert(zero_head.continuation.dispatch() && zero_head.probe.calls == 0);
    assert(zero_head.input.queue.read == 0 && zero_head.input.queue.write == 2);
    assert(zero_head.runtime.resume_eax == 0x12345 && zero_head.input.backup_live);

    InputConsumer alias_active(InputConsumer::ModeAlias::active);
    alias_active.start();
    queue_input(alias_active.input.queue, {13});
    assert(alias_active.continuation.dispatch());
    finished_input(alias_active, 13 * 1024);
    assert(alias_active.input.mode == 0); // Cleanup writes active identifier, aliased mode.

    InputConsumer alias_eax(InputConsumer::ModeAlias::eax);
    alias_eax.start();
    queue_input(alias_eax.input.queue, {'X', 'Y'});
    assert(alias_eax.continuation.dispatch());
    finished_input(alias_eax, 'X' * 1024);
    assert(alias_eax.input.mode == 'X' * 1024 && alias_eax.storage[4] == 'X');
    assert(alias_eax.length == 0x23456 && alias_eax.no_input_marker == 0x34567);
    // Publication happens before mode>=2048: alias starts at1024 yet one byte completes.
}

void input_current_registry_freeze_and_bad_state() {
    InputConsumer lookup;
    lookup.start();
    std::array<char, 16> replacement_storage{};
    std::memcpy(replacement_storage.data(), "new    ", 8);
    ContinuationInputString replacement{0x03045678u, &lookup.string, replacement_storage,
                                        8, 0x80, 9, -1};
    lookup.input.strings = &replacement; // Current ordered registry, not producer pointer.
    lookup.mode = 2048;
    queue_input(lookup.input.queue, {'X'});
    assert(lookup.continuation.dispatch() && lookup.probe.calls == 1);
    assert(replacement_storage[3] == 'X' && replacement.cursor == -1 && replacement.flags == 0x81);
    assert(std::memcmp(lookup.storage.data(), "abcd   ", 8) == 0 && lookup.string.cursor == -1);
    assert(lookup.probe.observations[0].resume_eax == 'X' * 1024);

    for (const bool entity : {false, true}) {
        InputConsumer frozen;
        frozen.runtime.my = entity ? saved_my : 0;
        frozen.start();
        queue_input(frozen.input.queue, {13});
        frozen.runtime.freeze_mode = entity ? 1024 : 2048;
        const auto storage = frozen.storage;
        const auto queue = frozen.input.queue;
        const auto source = frozen.first;
        assert(frozen.continuation.dispatch() && frozen.probe.calls == 0);
        assert(frozen.runtime.dispatched_count == 0 && frozen.string.cursor == -1);
        assert(frozen.string.flags == 0x40 && frozen.storage == storage && frozen.input.backup_live);
        assert(frozen.input.queue.words == queue.words && frozen.input.queue.read == queue.read);
        assert(frozen.continuation.pending_bytes() == 48 + frozen.payload.size);
        assert(std::memcmp(frozen.second.data() + 8, source.data() + 8,
                           40 + frozen.payload.size) == 0); // Exact live carry except next-link.
        std::uint32_t live = 0;
        std::memcpy(&live, frozen.first.data() + 4, sizeof(live));
        assert(live == 0);
        std::memcpy(&live, frozen.second.data() + 4, sizeof(live));
        assert(live == function(20).source_function_identity);
        frozen.runtime.freeze_mode = 0;
        assert(frozen.continuation.dispatch());
        finished_input(frozen, 13 * 1024);
        assert(frozen.probe.observations[0].my == (entity ? saved_my : 0));
    }
    for (unsigned invalid = 0; invalid != 8; ++invalid) {
        InputConsumer consumer;
        consumer.start();
        queue_input(consumer.input.queue, {13});
        switch (invalid) {
        case 0: consumer.input.strings = nullptr; break;
        case 1: consumer.string.tagged_identity ^= 1; break;
        case 2: consumer.string.storage = std::span(consumer.storage).first(3); break;
        case 3: consumer.storage.fill('x'); break;
        case 4:
            consumer.string.cursor = -2;
            queue_input(consumer.input.queue, {0x5300}); // Delete would read/write negative indices.
            break;
        case 5: consumer.input.queue.read = 16; break;
        case 6: consumer.input.queue.write = 16; break;
        case 7:
            consumer.string.cursor = 16;
            queue_input(consumer.input.queue, {0x5300}); // Delete's final space write is out of span.
            break;
        }
        const auto arena = consumer.first;
        const auto storage = consumer.storage;
        const auto queue = consumer.input.queue;
        assert(!consumer.continuation.dispatch() && consumer.probe.calls == 0);
        assert(consumer.first == arena && consumer.storage == storage && consumer.input.backup_live);
        if (invalid == 4 || invalid == 7) {
            assert(consumer.input.queue.read == 1 && consumer.input.queue.words[0] == 0x53);
            assert(consumer.runtime.resume_eax == 0x53 * 1024); // Actual input publication precedes unsafe edit.
        } else {
            assert(consumer.input.queue.words == queue.words &&
                   consumer.input.queue.read == queue.read && consumer.input.queue.write == queue.write);
            assert(consumer.runtime.resume_eax == 0x12345);
        }
        assert(consumer.continuation.pending_bytes() == 0); // No invented retry queue.
        assert(consumer.continuation.dispatch() && consumer.probe.calls == 0);
    }
    InputConsumer zero_identifier;
    zero_identifier.string.tagged_identity = 0x02000000u;
    zero_identifier.start();
    queue_input(zero_identifier.input.queue, {13});
    const auto live_source = zero_identifier.first;
    assert(!zero_identifier.continuation.dispatch() && zero_identifier.probe.calls == 0);
    assert(zero_identifier.first == live_source && zero_identifier.input.backup_live);
    assert(zero_identifier.input.queue.read == 0 && zero_identifier.input.queue.write == 1);
}

void input_resume_context_and_reyield_are_next_phase() {
    InputConsumer consumer;
    consumer.runtime.proc_mode = -1;
    consumer.probe.split_once = true;
    consumer.probe.child = function(21);
    consumer.probe.child_payload = snapshot(consumer.probe, sizeof(Probe*) + 3, 3);
    consumer.start();
    consumer.runtime.my = native_identity + 0x111;
    consumer.runtime.you = native_identity + 0x222;
    consumer.runtime.proc_mode = 5 * 1024;
    queue_input(consumer.input.queue, {13});
    assert(consumer.continuation.dispatch() && consumer.probe.calls == 1);
    const auto& first = consumer.probe.observations[0];
    assert(first.my == saved_my && first.you == saved_you);
    assert(first.proc_mode == 15 * 1024 && first.resume_eax == 13 * 1024 && first.count == 1024);
    same_payload(first.payload, consumer.payload);
    assert(consumer.continuation.pending_bytes() == 96 + consumer.payload.size +
                                                  consumer.probe.child_payload.size);
    assert(!consumer.input.backup_live && consumer.active_identifier == 0);
    assert(consumer.continuation.dispatch() && consumer.probe.calls == 3);
    assert(consumer.probe.observations[1].my == saved_my + 1);
    assert(consumer.probe.observations[1].you == saved_you + 1);
    assert(consumer.probe.observations[1].proc_mode == 0);
    auto changed = consumer.payload;
    changed.bytes[changed.size - 1] ^= std::byte{0x5a};
    same_payload(consumer.probe.observations[1].payload, changed);
    same_payload(consumer.probe.observations[2].payload, consumer.probe.child_payload);
    assert(consumer.continuation.pending_bytes() == 0);
}

struct NativeInputPipe {
    int descriptors[2]{-1, -1};
    unsigned probes = 0;
    unsigned delivered = 0;
    ContinuationRuntime* runtime = nullptr;
    std::uintptr_t expected_my = 0;
    std::uintptr_t expected_you = 0;

    NativeInputPipe() { assert(::pipe(descriptors) == 0); }
    ~NativeInputPipe() {
        assert(::close(descriptors[0]) == 0);
        assert(::close(descriptors[1]) == 0);
    }
    void send(std::uint32_t word) {
        assert(::write(descriptors[1], &word, sizeof(word)) == static_cast<ssize_t>(sizeof(word)));
    }
};

void pump_native_input_pipe(ContinuationInputQueue& queue, void* state) noexcept {
    auto& pipe = *static_cast<NativeInputPipe*>(state);
    ++pipe.probes;
    if (pipe.runtime) {
        // Editor runs in the traversal's live context; saved context is restored
        // only on completion, immediately before the concrete native resume entry.
        assert(pipe.runtime->my == pipe.expected_my && pipe.runtime->you == pipe.expected_you);
    }
    pollfd message{pipe.descriptors[0], POLLIN, 0};
    const int ready = ::poll(&message, 1, 0);
    assert(ready >= 0);
    if (ready == 0 || (message.revents & POLLIN) == 0) return;
    std::uint32_t word = 0;
    assert(::read(pipe.descriptors[0], &word, sizeof(word)) == static_cast<ssize_t>(sizeof(word)));
    assert(queue.read < 16 && queue.write < 16);
    const auto next = (queue.write + 1) & 15;
    assert(next != queue.read);
    queue.words[queue.write] = word;
    queue.write = next;
    ++pipe.delivered;
}

void native_platform_message_visibility_and_failed_carry() {
    InputConsumer ring;
    NativeInputPipe ring_pipe;
    ring.input.pump_one_platform_message = pump_native_input_pipe;
    ring.input.platform_state = &ring_pipe;
    assert(continuation_input_available(ring.input) == 0 && ring_pipe.probes == 1);
    ring_pipe.send(0x4700);
    ring_pipe.send(0xfd);
    assert(continuation_input_available(ring.input) == 0);
    assert(ring_pipe.probes == 2 && ring_pipe.delivered == 1 && ring.input.queue.write == 1);
    assert(continuation_input_available(ring.input) == 0x4700 && ring_pipe.probes == 2);
    assert(continuation_input_pop(ring.input.queue) == 0);
    assert(continuation_input_pop(ring.input.queue) == 0x47);
    assert(continuation_input_available(ring.input) == 0 && ring_pipe.delivered == 2);
    assert(continuation_input_available(ring.input) == 0xfd);
    assert(continuation_input_pop(ring.input.queue) == 0xfd);
    assert(continuation_input_available(ring.input) == 0 && ring_pipe.probes == 4);
    for (const bool bad_read : {false, true}) {
        auto queue = ring.input.queue;
        if (bad_read) queue.read = 16;
        else queue.write = 16;
        const auto unchanged = queue;
        bool pop_rejected = false;
        try { (void)continuation_input_pop(queue); }
        catch (const std::out_of_range&) { pop_rejected = true; }
        assert(pop_rejected);
        assert(queue.words == unchanged.words && queue.read == unchanged.read &&
               queue.write == unchanged.write &&
               queue.availability_override == unchanged.availability_override);
        assert(queue.key_state == unchanged.key_state && queue.key_edges == unchanged.key_edges);
        ring.input.queue = queue;
        bool available_rejected = false;
        try { (void)continuation_input_available(ring.input); }
        catch (const std::out_of_range&) { available_rejected = true; }
        assert(available_rejected && ring_pipe.probes == 4);
        assert(ring.input.queue.words == unchanged.words && ring.input.queue.read == unchanged.read &&
               ring.input.queue.write == unchanged.write &&
               ring.input.queue.availability_override == unchanged.availability_override);
        assert(ring.input.queue.key_state == unchanged.key_state &&
               ring.input.queue.key_edges == unchanged.key_edges);
        ring.input.queue = {};
    }

    InputConsumer consumer;
    NativeInputPipe pipe;
    consumer.input.pump_one_platform_message = pump_native_input_pipe;
    consumer.input.platform_state = &pipe;
    pipe.send('X');
    pipe.send(13); // Actual pending OS messages survive source activation's queue clear.
    consumer.start();
    consumer.runtime.my = native_identity + 0x991;
    consumer.runtime.you = native_identity + 0x992;
    pipe.runtime = &consumer.runtime;
    pipe.expected_my = consumer.runtime.my;
    pipe.expected_you = consumer.runtime.you;
    const auto before = consumer.storage;
    assert(consumer.continuation.dispatch() && consumer.probe.calls == 0);
    assert(consumer.storage == before && consumer.string.cursor == 4);
    assert(pipe.probes == 1 && pipe.delivered == 1 && consumer.input.queue.words[0] == 'X');
    assert(consumer.continuation.pending_bytes() == 48 + consumer.payload.size);
    // dispatch clears my/you at exit; change live traversal context before probing again.
    consumer.runtime.my = pipe.expected_my;
    consumer.runtime.you = pipe.expected_you;
    assert(consumer.continuation.dispatch() && consumer.probe.calls == 0);
    assert(consumer.storage[4] == 'X' && pipe.probes == 2 && pipe.delivered == 2);
    assert(consumer.input.queue.read == 1 && consumer.input.queue.words[1] == 13);
    assert(consumer.continuation.dispatch());
    finished_input(consumer, 13 * 1024);
    assert(consumer.probe.observations[0].my == saved_my && consumer.probe.observations[0].you == saved_you);
    assert(pipe.probes == 2 && pipe.delivered == 2); // Completion does not poll another message.

    // Source lowproc3 is eligible in pass0 and pass2 if the first carry failed.
    // The second pass can consume the message pumped by the first, then resume;
    // dispatch still reports that earlier carry failure, without inventing retries.
    InputConsumer failed;
    NativeInputPipe failed_pipe;
    failed.input.pump_one_platform_message = pump_native_input_pipe;
    failed.input.platform_state = &failed_pipe;
    failed_pipe.send(13);
    const auto total = 48 + failed.payload.size;
    Continuation unequal(std::span(failed.first).first(total + 1),
                         std::span(failed.second).first(total), failed.runtime);
    failed.runtime.proc_mode = 3 * 1024;
    assert(unequal.wait_input(failed.string, failed.input, function(20), failed.payload.view()) ==
           ContinuationAdmission::appended);
    assert(!unequal.dispatch() && failed.probe.calls == 1);
    assert(failed.probe.observations[0].count == 2048);
    assert(failed.probe.observations[0].proc_mode == 3 * 1024);
    assert(failed.probe.observations[0].resume_eax == 13 * 1024);
    same_payload(failed.probe.observations[0].payload, failed.payload);
    assert(failed_pipe.probes == 1 && failed_pipe.delivered == 1);
    std::uint32_t live = 1;
    std::memcpy(&live, failed.first.data() + 4, sizeof(live));
    assert(live == 0 && unequal.pending_bytes() == 0 && !failed.input.backup_live);
    cleared_queue(failed.input.queue, 1);
    assert(unequal.dispatch() && failed.probe.calls == 1);
}

void input_storage_is_validated_at_source_accesses() {
    InputConsumer single;
    single.string.capacity = 1;
    single.storage[0] = 0;
    single.string.storage = std::span(single.storage).first(1);
    single.input.backup = std::span(single.backup).first(4);
    single.start(); // Source backup allocation is (1+4)&~3, not an editor capacity policy.
    assert(single.backup[0] == 0 && single.backup[1] == '!');
    queue_input(single.input.queue, {13});
    assert(single.continuation.dispatch());
    finished_input(single, 13 * 1024);
    assert(single.length == 0 && single.string.line_count == 1);

    InputConsumer unsafe_insertion;
    unsafe_insertion.string.capacity = 1;
    unsafe_insertion.storage[0] = 0;
    unsafe_insertion.string.storage = std::span(unsafe_insertion.storage).first(1);
    unsafe_insertion.input.backup = std::span(unsafe_insertion.backup).first(4);
    unsafe_insertion.start();
    queue_input(unsafe_insertion.input.queue, {'X'});
    const auto insertion_source = unsafe_insertion.first;
    assert(!unsafe_insertion.continuation.dispatch() && unsafe_insertion.probe.calls == 0);
    assert(unsafe_insertion.first == insertion_source && unsafe_insertion.input.backup_live);
    assert(unsafe_insertion.storage[0] == 0 && unsafe_insertion.runtime.resume_eax == 'X' * 1024);
    assert(unsafe_insertion.string.cursor == -1); // Actual source clamp to cap-2 precedes invalid write.

    for (const std::int32_t cursor : {-1, 99}) {
        InputConsumer home;
        home.storage[0] = 0;
        home.string.storage = std::span(home.storage).first(1);
        home.string.cursor = cursor;
        home.start(); // Logical cap8 and physical one-byte empty buffer are independent.
        queue_input(home.input.queue, {0x4700, 13});
        assert(home.continuation.dispatch());
        finished_input(home, 13 * 1024);
        assert(home.length == 0 && home.string.line_count == 1 && home.storage[0] == 0);
    }
    for (const bool right_wrap : {false, true}) {
        InputConsumer arrow;
        arrow.storage[0] = 0;
        arrow.string.storage = std::span(arrow.storage).first(1);
        arrow.string.cursor = right_wrap ? std::numeric_limits<std::int32_t>::max() : -7;
        arrow.start();
        pending_input(arrow, {right_wrap ? 0x4d00u : 0x4b00u});
        assert(arrow.string.cursor == (right_wrap ? std::numeric_limits<std::int32_t>::min() : 0));
        queue_input(arrow.input.queue, {0x4700, 13});
        assert(arrow.continuation.dispatch());
        finished_input(arrow, 13 * 1024);
        assert(arrow.length == 0);
    }
    InputConsumer ignored_cursor;
    ignored_cursor.string.cursor = 99;
    ignored_cursor.start();
    queue_input(ignored_cursor.input.queue, {13}); // Enter never indexes the old cursor.
    assert(ignored_cursor.continuation.dispatch());
    finished_input(ignored_cursor, 13 * 1024);
    assert(ignored_cursor.length == 4 * 1024);

    InputConsumer unterminated;
    unterminated.storage.fill('x');
    unterminated.start(); // Bounded backup copy needs no physical terminator beyond its copy bound.
    assert(std::memcmp(unterminated.backup.data(), "xxxxxxx", 8) == 0);
    queue_input(unterminated.input.queue, {13});
    const auto source = unterminated.first;
    assert(!unterminated.continuation.dispatch() && unterminated.probe.calls == 0);
    assert(unterminated.first == source && unterminated.input.backup_live);
    assert(unterminated.input.queue.read == 0 && unterminated.runtime.resume_eax == 0x12345);

    for (const bool cancel : {false, true}) {
        InputConsumer replaced;
        std::memcpy(replaced.storage.data(), "abcdef", 7);
        replaced.start();
        std::array<char, 4> smaller{};
        ContinuationInputString current{replaced.string.tagged_identity, nullptr, smaller,
                                        4, 0x80, 17, -1};
        replaced.input.strings = &current;
        queue_input(replaced.input.queue, {cancel ? 0x1bu : 13u});
        const auto live_source = replaced.first;
        if (cancel) {
            // Restoration actually accesses seven bytes, unlike Enter which frees
            // the live backup without reading/copying it into the current registry object.
            assert(!replaced.continuation.dispatch() && replaced.probe.calls == 0);
            assert(replaced.first == live_source && replaced.input.backup_live);
            assert(smaller[0] == 0 && replaced.length == 0x23456);
            assert(replaced.runtime.resume_eax == 0x1b * 1024);
        } else {
            assert(replaced.continuation.dispatch() && replaced.probe.calls == 1);
            assert(replaced.probe.observations[0].resume_eax == 13 * 1024);
            assert(replaced.length == 0 && current.line_count == 1 && current.cursor == -1);
            assert(!replaced.input.backup_live && replaced.active_identifier == 0);
            assert(replaced.string.cursor == -1 && smaller[0] == 0);
            assert(replaced.continuation.pending_bytes() == 0);
            cleared_queue(replaced.input.queue, 1);
        }
    }
}
} // namespace

int main() {
    nested_split_and_exact_snapshots();
    priorities_and_context_restoration();
    freeze_boundaries();
    debug_admission_boundaries();
    reyield_and_child_append_are_next_phase();
    numeric_wait_inequalities_clamps_and_wrap();
    numeric_source_classification_rejects_tagged_domain();
    strict_capacity_rejection_is_atomic();
    failed_carry_is_reported_without_retry();
    direct_has_empty_payload_and_keeps_live_proc();
    source_header_accounting_and_untouched_tail();
    input_admission_and_setup_order();
    packed_input_ring_and_linked_identifiers();
    editor_navigation_and_capacity_bytes();
    editor_enter_tab_and_cancel_outputs();
    editor_one_input_no_input_and_alias_order();
    input_current_registry_freeze_and_bad_state();
    input_resume_context_and_reyield_are_next_phase();
    native_platform_message_visibility_and_failed_carry();
    input_storage_is_validated_at_source_accesses();
}
