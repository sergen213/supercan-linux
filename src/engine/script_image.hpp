#pragma once

#include "engine/engine_image.hpp"
#include "engine/engine_state.hpp"
#include "engine/file_loader.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

// Compiled application (10010890) and the native replacement of
// load_link_application 100117a0: the compiled x86 image is decoded as data,
// its function records become a native registry. Unported functions resolve to
// entries that throw on invocation; link itself does not throw for them.
namespace supercan::engine {

struct ScriptFunction {
    std::string name;
    std::uint32_t code_offset{};  // decoded image offset of the entry point
    std::uint32_t slot_offset{};  // image + header[5] + record slot
};

class ScriptRegistry {
public:
    void enumerate(const std::vector<std::uint8_t>& image);
    const ScriptFunction* find(std::string_view name) const;
    const ScriptFunction& at(std::size_t index) const { return functions_.at(index); }
    std::size_t size() const noexcept { return functions_.size(); }
    // 10010f90: functions whose name contains "_startup", in image order.
    std::vector<std::size_t> startups() const;
    // Register the native port of one image function. Invocation without a native
    // implementation throws naming the decoded offset (main = 005bb0bd).
    void bind_native(std::uint32_t code_offset, std::function<std::int32_t()> entry);
    std::int32_t invoke(std::size_t index) const;
private:
    std::vector<ScriptFunction> functions_;
    std::unordered_map<std::uint32_t, std::function<std::int32_t()>> native_;
};

struct ScriptImport {
    std::string name, packed_name;
    std::uint32_t slot_offset{}, engine_target{};
};

struct ScriptImage {
    std::vector<std::uint8_t> bytes;   // decoded image (VirtualAlloc replacement)
    std::uint32_t declared_size{};
    bool present{};                    // 1020c6b0/1020c7dc != 0
    std::uint32_t main_offset{};       // 10210878
    std::vector<ScriptImport> imports;
    bool relocated{};
};

// 10010890 on the starter file: 1 linked, 0 not a matching compiled application.
int load_compiled_application(EngineCore& core, const ExeImage& exe, ScriptImage& out);
// 100117a0 compiled path. Builds the registry and all typed metadata objects;
// unported script bodies remain deferred errors on invocation, never link errors.
void load_link_application(EngineCore& core, EngineState& state, ScriptImage& image, ScriptRegistry& registry,
                          FileLoader& loader, const EngineImage& engine_image);
// 100119f0 first-frame start of main and every _startup function.
int start_main(EngineCore& core, ScriptImage& image, ScriptRegistry& registry);
// 100024a0 event-name lookup (including on_<key> and on_joy*), or 0.
std::uint32_t event_cell_for_name(EngineState& state, const EngineImage& image, std::string_view name);
} // namespace supercan::engine
