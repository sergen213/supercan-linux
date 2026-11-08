#include "engine/engine_vars.hpp"

#include "engine/script_text.hpp"

#include <stdexcept>

namespace supercan::engine {
void VarTable::install(const EngineImage& image) {
    vars_.clear();
    by_name_.clear();
    aliases_ = 0;
    for (std::uint32_t record = 0x101e1e58u;; record += 0x18) {
        const std::uint32_t name = image.u32(record);
        if (name == 0) break;
        EngineVar var;
        var.name = image.string(name);
        var.slot_cell = image.u32(record + 4);
        for (int i = 0; i < 3; ++i) var.value[static_cast<std::size_t>(i)] = static_cast<GameValue>(image.u32(record + 8 + 4u * static_cast<unsigned>(i)));
        var.flags = image.u32(record + 0x14);
        if (aliases_ == vars_.size() && !var.name.empty() && var.name[0] != '_') ++aliases_;
        std::string key = var.name;
        for (char& c : key) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        by_name_.emplace(std::move(key), vars_.size());
        vars_.push_back(std::move(var));
    }
    if (vars_.empty()) throw std::runtime_error("10028650: no engine variable rows at 101e1e58");
}

namespace {
std::string folded(std::string_view name) {
    std::string key(name);
    for (char& c : key) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return key;
}
} // namespace
EngineVar& VarTable::operator[](std::string_view name) {
    const auto found = by_name_.find(folded(name));
    if (found == by_name_.end()) throw std::runtime_error("engine variable not in the 10028650 registry: " + std::string(name));
    return vars_[found->second];
}
const EngineVar& VarTable::operator[](std::string_view name) const {
    const auto found = by_name_.find(folded(name));
    if (found == by_name_.end()) throw std::runtime_error("engine variable not in the 10028650 registry: " + std::string(name));
    return vars_[found->second];
}
bool VarTable::contains(std::string_view name) const { return by_name_.contains(folded(name)); }
} // namespace supercan::engine
