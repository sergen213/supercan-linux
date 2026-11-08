#pragma once

#include "engine/engine_image.hpp"
#include "game/numeric.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// 10028650: the engine variable registry. Each 24-byte row at 101e1e58 is
// [name, storage-slot cell, V0, V1, V2, flags]; the native var pool owns the
// three Q10 values, exactly like the static descriptor pool 10225c10.
namespace supercan::engine {

struct EngineVar {
    std::string name;
    std::uint32_t slot_cell{};          // rec+4 (a pointer cell in the original)
    std::array<GameValue, 3> value{};   // rec+8/+0xc/+0x10
    std::uint32_t flags{};              // rec+0x14 (or-ed into descriptor +0x14)
    GameValue& x() noexcept { return value[0]; }
    const GameValue& x() const noexcept { return value[0]; }
};

class VarTable {
public:
    // Reads all rows until the first null name pointer (313 rows) from the image.
    void install(const EngineImage& image);
    std::size_t size() const noexcept { return vars_.size(); }
    std::size_t alias_count() const noexcept { return aliases_; } // 1020bbc0[..] rows before first '_'
    EngineVar& at(std::size_t row) { return vars_.at(row); }
    const EngineVar& at(std::size_t row) const { return vars_.at(row); }
    EngineVar& operator[](std::string_view name);
    const EngineVar& operator[](std::string_view name) const;
    bool contains(std::string_view name) const;
private:
    std::vector<EngineVar> vars_;
    std::unordered_map<std::string, std::size_t> by_name_;
    std::size_t aliases_{};
};
} // namespace supercan::engine
