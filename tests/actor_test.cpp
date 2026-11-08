#include "game/actor.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <array>
#include <cassert>
#include <cfenv>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace {

void raw_cells_and_noninherited_fields() {
    std::array<std::uint32_t, 100> source;
    std::array<std::uint32_t, 100> destination;
    for (std::size_t i = 0; i < source.size(); ++i) {
        source[i] = 0x12340000u + static_cast<std::uint32_t>(i);
        destination[i] = 0xabcd0000u + static_cast<std::uint32_t>(i);
    }
    source[48] = 0x7f800001u; // Signaling-NaN bits must not enter floating arithmetic.
    source[49] = 0x80000000u; // Float negative zero / signed raw DWORD.
    source[52] = 0x3f800000u; // Float-one bits, not FIXED 1024.
    source[67] = 0xffffffffu;
    source[93] = 0xdeadbeefu; // Opaque cell at the last inherited index.
    const auto original_source = source;
    const auto original_destination = destination;

    supercan::model_skill_copy(source, destination);

    // The inherited set is contiguous even though its store order is not.
    for (std::size_t i = 0; i < destination.size(); ++i) {
        assert(destination[i] == (i >= 48 && i <= 93
            ? original_source[i] : original_destination[i]));
    }
    assert(source == original_source); // Source-first ABI, not reversed arguments.
}

void overlapping_views() {
    constexpr std::uint32_t base = 0xa5000000u;
    std::array<std::uint32_t, 101> cells;
    for (std::size_t i = 0; i < cells.size(); ++i)
        cells[i] = base + static_cast<std::uint32_t>(i);

    auto destination = std::span<std::uint32_t, 100>(cells.data() + 1, 100);
    supercan::model_skill_copy(std::span<const std::uint32_t, 100>(cells.data(), 100),
                              destination);

    // One-cell right overlap: ascending runs feed their first value forward;
    // descending runs retain distinct values until the next run's boundary.
    assert(destination[48] == base + 48 && destination[50] == base + 48);
    assert(destination[51] == base + 51 && destination[52] == base + 52);
    assert(destination[53] == base + 52 && destination[58] == base + 58);
    assert(destination[59] == base + 58 && destination[60] == base + 60);
    assert(destination[61] == base + 61 && destination[65] == base + 61);
    assert(destination[66] == base + 66 && destination[67] == base + 67);
    for (std::size_t i = 68; i <= 93; ++i)
        assert(destination[i] == base + 67);
    for (std::size_t i = 0; i < cells.size(); ++i)
        if (i < 49 || i > 94) assert(cells[i] == base + i);

    for (std::size_t i = 0; i < cells.size(); ++i)
        cells[i] = base + static_cast<std::uint32_t>(i);
    destination = std::span<std::uint32_t, 100>(cells.data(), 100);
    supercan::model_skill_copy(std::span<const std::uint32_t, 100>(cells.data() + 1, 100),
                              destination);

    // Left overlap instead propagates each descending run's highest source.
    assert(destination[48] == base + 49 && destination[49] == base + 50);
    for (std::size_t i = 50; i <= 52; ++i) assert(destination[i] == base + 53);
    for (std::size_t i = 53; i <= 58; ++i) assert(destination[i] == base + 59);
    for (std::size_t i = 59; i <= 61; ++i) assert(destination[i] == base + 62);
    assert(destination[62] == base + 63 && destination[64] == base + 65);
    for (std::size_t i = 65; i <= 67; ++i) assert(destination[i] == base + 68);
    for (std::size_t i = 68; i <= 93; ++i) assert(destination[i] == base + i + 1);
    for (std::size_t i = 0; i < cells.size(); ++i)
        if (i < 48 || i > 93) assert(cells[i] == base + i);
}

struct IsolatedFP {
    std::fenv_t saved{};
    IsolatedFP() { assert(std::feholdexcept(&saved) == 0); }
    ~IsolatedFP() { assert(std::fesetenv(&saved) == 0); }
    void set(std::uint16_t control) {
        // FTZ/DAZ and a different SIMD rounding mode must not govern x87 transport.
        constexpr std::uint32_t simd_control = 0xffc0;
        asm volatile("fnclex; fldcw %0; ldmxcsr %1"
                     : : "m"(control), "m"(simd_control) : "memory");
    }
};

std::uint16_t x87_status() {
    std::uint16_t result;
    asm volatile("fnstsw %0" : "=m"(result) : : "memory");
    return result;
}

void check_controls(std::uint16_t expected) {
    std::uint16_t control;
    std::uint32_t simd;
    asm volatile("fnstcw %0; stmxcsr %1" : "=m"(control), "=m"(simd) : : "memory");
    assert(control == expected && simd == 0xffc0);
}

void float_fill_empty_and_missing_source() {
    IsolatedFP fp;
    constexpr std::uint16_t control = 0x0b7f;
    fp.set(control);
    std::array<std::uint32_t, 3> cells{0x12345678u, 0xabcdef01u, 0x87654321u};
    const auto before = cells;
    const std::array<std::uint32_t, 1> signaling{0x7f800001u};
    const auto clean_status = x87_status();
    assert(supercan::actor_float_fill({cells.data() + 1, 0}, signaling) == cells.data() + 1);
    assert(x87_status() == clean_status && cells == before);

    // Seed a sticky exception independently: even an empty call must not clear it.
    std::uint32_t discarded;
    asm volatile("flds %1; fstps %0"
                 : "=m"(discarded) : "m"(signaling[0]) : "st", "memory");
    const auto sticky_status = x87_status();
    assert((sticky_status & 1u) != 0);
    assert(supercan::actor_float_fill({}, {}) == nullptr);
    assert(supercan::actor_float_fill({cells.data() + 1, 0}, {}) == cells.data() + 1);
    assert(x87_status() == sticky_status && cells == before);
    bool rejected = false;
    try {
        supercan::actor_float_fill(cells, {});
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    assert(rejected && cells == before && x87_status() == sticky_status);
    const std::array<std::uint32_t, 1> finite{0x3f800001u};
    assert(supercan::actor_float_fill({cells.data() + 1, 1}, finite) == cells.data() + 2);
    assert(cells[0] == before[0] && cells[1] == finite[0] && cells[2] == before[2]);
    assert((x87_status() & 0x3fu) == (sticky_status & 0x3fu));
    check_controls(control);
}

void float_fill_numeric_transport() {
    IsolatedFP fp;
    struct Transport { std::uint32_t source, stored; unsigned flags; };
    // Authored binary32 expectations; no original runtime/provider comparison.
    constexpr std::array cases{
        Transport{0x00000000u, 0x00000000u, 0},
        Transport{0x80000000u, 0x80000000u, 0},
        Transport{0x7f800000u, 0x7f800000u, 0},
        Transport{0xff800000u, 0xff800000u, 0},
        Transport{0x3f800001u, 0x3f800001u, 0},
        Transport{0xc0123456u, 0xc0123456u, 0},
        Transport{0x7f7fffffu, 0x7f7fffffu, 0},
        Transport{0x00800000u, 0x00800000u, 0},
        Transport{0x7fc12345u, 0x7fc12345u, 0},
        Transport{0x7fa12345u, 0x7fe12345u, 1},
        Transport{0xff800001u, 0xffc00001u, 1},
        Transport{0x00000001u, 0x00000001u, 2},
        Transport{0x807fffffu, 0x807fffffu, 2}
    };
    for (unsigned rounding = 0; rounding < 4; ++rounding) {
        const auto control = static_cast<std::uint16_t>(
            0x007fu | (rounding << 10) | ((rounding & 1u) ? 0x0300u : 0u));
        for (const auto& sample : cases) {
            fp.set(control);
            const auto initial_status = x87_status();
            const std::array<std::uint32_t, 2> source{sample.source, 0x7f800001u};
            std::array<std::uint32_t, 5> cells{
                0xdeadbeefu, 0x12345678u, 0x87654321u, 0xabcdef01u, 0xbaadf00du};
            assert(supercan::actor_float_fill({cells.data() + 1, 3}, source) == cells.data() + 4);
            assert(cells[0] == 0xdeadbeefu && cells[4] == 0xbaadf00du);
            for (std::size_t i = 1; i <= 3; ++i) assert(cells[i] == sample.stored);
            assert(source[0] == sample.source && source[1] == 0x7f800001u);
            const auto status = x87_status();
            assert((status & 0x3fu) == sample.flags);
            assert((status & 0x3800u) == (initial_status & 0x3800u)); // Balanced x87 stack.
            check_controls(control);
        }
    }
}

void float_fill_live_alias() {
    IsolatedFP fp;
    for (const std::size_t source_index : {1u, 2u, 4u}) {
        fp.set(0x027f);
        std::array<std::uint32_t, 6> cells{
            0xdeadbeefu, 0x3f800000u, 0x40000000u, 0x40400000u, 0x40800000u, 0xbaadf00du};
        cells[source_index] = 0x7fa12345u;
        assert(supercan::actor_float_fill({cells.data() + 1, 4},
                                         {cells.data() + source_index, 1}) == cells.data() + 5);
        // The aliased source itself is quieted when reached; later loads see that store.
        assert(cells[0] == 0xdeadbeefu && cells[5] == 0xbaadf00du);
        for (std::size_t i = 1; i <= 4; ++i) assert(cells[i] == 0x7fe12345u);
        assert((x87_status() & 0x3fu) == 1u);
        check_controls(0x027f);
    }
}

void sprite_bounds_numeric_graph() {
    IsolatedFP fp;
    struct Bounds {
        std::uint32_t count, width, height, negative_width, positive_width,
                      negative_height, positive_height;
        unsigned flags;
    };
    // Authored binary32 results of the signed SAR / x87 graph, not DLL captures.
    constexpr std::array cases{
        Bounds{2, 3, 5, 0xbf000000u, 0x3f000000u, 0xc0000000u, 0x40000000u, 0},
        Bounds{2, 0xfffffffdu, 0xfffffffbu,
               0x3f800000u, 0xbf800000u, 0x40400000u, 0xc0400000u, 0},
        Bounds{1, 1, 1, 0x80000000u, 0, 0x80000000u, 0, 0},
        Bounds{0xfffffffeu, 3, 5,
               0x3f000000u, 0xbf000000u, 0xc0000000u, 0x40000000u, 0},
        Bounds{0xfffffffeu, 0, 0, 0, 0x80000000u, 0x80000000u, 0, 0},
        Bounds{0, 2, 0xfffffffdu,
               0xff800000u, 0x7f800000u, 0x40000000u, 0xc0000000u, 4},
        Bounds{0, 0, 0, 0xffc00000u, 0xffc00000u, 0x80000000u, 0, 1},
        // 16777217 must spill to 16777216 before either width division.
        Bounds{16777217, 2, 3,
               0xb3800000u, 0x33800000u, 0xbf800000u, 0x3f800000u, 32},
        Bounds{0x80000000u, 0x80000000u, 0x80000000u,
               0xbf000000u, 0x3f000000u, 0x4e800000u, 0xce800000u, 0}
    };
    for (const auto& sample : cases) {
        fp.set(0x037f);
        std::array<std::uint32_t, 31> resource;
        for (std::size_t i = 0; i < resource.size(); ++i)
            resource[i] = 0xa5000000u + static_cast<std::uint32_t>(i);
        resource[19] = sample.count;
        const std::array<std::uint32_t, 5> descriptor{
            0xdeadbeefu, 0x7f800001u, 0x12345678u, sample.width, sample.height};
        const auto original_descriptor = descriptor;
        auto expected = resource;
        expected[24] = expected[23] = sample.negative_width;
        expected[27] = expected[26] = sample.positive_width;
        expected[25] = sample.negative_height;
        expected[28] = sample.positive_height;
        const auto before_status = x87_status();
        supercan::sprite_resource_bounds(resource, descriptor);
        const auto status = x87_status();
        assert(resource == expected && descriptor == original_descriptor);
        assert((status & 0x7fu) == sample.flags);
        assert((status & 0x3800u) == (before_status & 0x3800u));
        check_controls(0x037f);
    }
}

void sprite_bounds_ambient_fp() {
    IsolatedFP fp;
    struct Rounding {
        std::uint16_t control;
        std::uint32_t negative_third, positive_third, negative_small, positive_small;
    };
    constexpr std::array cases{
        Rounding{0x007f, 0xbeaaaaabu, 0x3eaaaaabu, 0xb3800000u, 0x33800000u},
        Rounding{0x027f, 0xbeaaaaabu, 0x3eaaaaabu, 0xb3800000u, 0x33800000u},
        Rounding{0x037f, 0xbeaaaaabu, 0x3eaaaaabu, 0xb3800000u, 0x33800000u},
        Rounding{0x077f, 0xbeaaaaabu, 0x3eaaaaaau, 0xb3800000u, 0x33800000u},
        Rounding{0x0b7f, 0xbeaaaaaau, 0x3eaaaaabu, 0xb37ffffeu, 0x337fffffu},
        Rounding{0x0f7f, 0xbeaaaaaau, 0x3eaaaaaau, 0xb3800000u, 0x33800000u}
    };
    for (const auto& sample : cases) {
        for (const bool large_count : {false, true}) {
            fp.set(sample.control);
            // Independently seed sticky denormal status and a nonzero x87 TOP.
            const std::uint32_t denormal = 1;
            std::uint32_t discarded;
            asm volatile("flds %1; fstps %0; fld1"
                         : "=m"(discarded) : "m"(denormal) : "st", "memory");
            const auto before_status = x87_status();
            assert((before_status & 0x3fu) == 2u);
            std::array<std::uint32_t, 31> resource{};
            resource[19] = large_count ? 16777217u : 3u;
            const std::array<std::uint32_t, 5> descriptor{0, 0, 0, 2, 2};
            supercan::sprite_resource_bounds(resource, descriptor);
            const auto status = x87_status();
            long double retained;
            asm volatile("fstpt %0" : "=m"(retained) : : "st", "memory");
            assert(retained == 1.0L);
            const auto negative = large_count ? sample.negative_small : sample.negative_third;
            const auto positive = large_count ? sample.positive_small : sample.positive_third;
            assert(resource[24] == negative && resource[23] == negative);
            assert(resource[27] == positive && resource[26] == positive);
            assert(resource[25] == 0xbf800000u && resource[28] == 0x3f800000u);
            assert((status & 0x7fu) == 34u); // Sticky denormal plus actual inexact.
            assert((status & 0x3800u) == (before_status & 0x3800u));
            check_controls(sample.control);
        }
    }
}

void sprite_bounds_live_descriptor_alias() {
    IsolatedFP fp;
    for (const std::size_t descriptor_index : {20u, 21u}) {
        fp.set(0x037f);
        std::array<std::uint32_t, 31> resource;
        for (std::size_t i = 0; i < resource.size(); ++i)
            resource[i] = 0xa5000000u + static_cast<std::uint32_t>(i);
        resource[19] = 2;
        resource[descriptor_index + 3] = 4;
        resource[descriptor_index + 4] = 6;
        auto expected = resource;
        expected[24] = expected[23] = 0xbf800000u;
        // Width now reads the just-stored -1.0 DWORD as a signed integer.
        expected[27] = expected[26] = 0xcd810000u;
        if (descriptor_index == 20) {
            // Height aliases R24, so even its first read sees the width store.
            expected[25] = 0x4e010000u;
            expected[28] = 0xce010000u;
        } else {
            // Height aliases R25: its second read sees the newly stored -3.0.
            expected[25] = 0xc0400000u;
            expected[28] = 0xcdff0000u;
        }
        const auto before_status = x87_status();
        supercan::sprite_resource_bounds(resource,
            std::span<const std::uint32_t, 5>(resource.data() + descriptor_index, 5));
        assert(resource == expected); // Includes every untouched DWORD.
        assert((x87_status() & 0x7fu) == 0);
        assert((x87_status() & 0x3800u) == (before_status & 0x3800u));
        check_controls(0x037f);
    }
}

} // namespace

int main() {
    raw_cells_and_noninherited_fields();
    overlapping_views();
    float_fill_empty_and_missing_source();
    float_fill_numeric_transport();
    float_fill_live_alias();
    sprite_bounds_numeric_graph();
    sprite_bounds_ambient_fp();
    sprite_bounds_live_descriptor_alias();
}
