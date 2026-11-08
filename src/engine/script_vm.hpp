#pragma once

#include "engine/script_image.hpp"
#include "game/continuation.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace supercan::engine {
class Platform;

// Capstone-decoded execution of the original 32-bit compiled image. Native
// imports are called only through its registered import table; compiled calls
// use original code/data offsets and exact 22.10 cells.
class ScriptVM {
public:
    struct Services {
        EngineCore& core;
        EngineState& state;
        ScriptImage& image;
        ScriptRegistry& registry;
        Continuation& continuations;
        Platform& platform;
        std::function<bool(std::string_view)> level_load;
        std::function<void(std::int32_t, std::int32_t, std::int32_t, std::int32_t)> video_set;
    };
    explicit ScriptVM(Services services);
    ~ScriptVM();
    ScriptVM(const ScriptVM&) = delete;
    ScriptVM& operator=(const ScriptVM&) = delete;

    // 100119f0: execute main synchronously until return or its first wait.
    void start_main();
    std::int32_t invoke(std::uint32_t code_offset);
    bool running() const noexcept { return running_ || pending_ != 0; }
public:
    struct ObjectBinding;
    struct StringBinding;
    struct ImportBinding;
    struct Frame;
private:
public:
    struct Services services_;
private:
    std::unique_ptr<ObjectBinding> objects_;
    std::unique_ptr<StringBinding> strings_;
    std::unique_ptr<ImportBinding> imports_;
    std::unique_ptr<Frame> frame_;
    bool running_{};
    std::size_t pending_{};
    void relocate();
    void run();
    void invoke_import(std::uint32_t target);
    static void resume(Continuation&, const ContinuationFunction&, std::span<std::byte>) noexcept;
};
} // namespace supercan::engine
