#pragma once

#include "numeric.hpp"

#include <cstdint>

namespace supercan {
// Source offsets are original 32-bit VIEW byte offsets, not this native layout.
struct ScreenView {
    GameValue pos_x{}, pos_y{};                    // 14,18
    std::uint32_t flags{};                         // 1c
    GameValue size_x{}, size_y{};                   // 20,24
    FixedVector position{}, angles{};              // 28..30,34..3c
    GameValue offset_x{}, offset_y{}, arc{}, aspect{}; // 40,44,48,4c
    GameValue clip_near{}, clip_far{};              // 8c,90
    std::array<GameValue,4> ortho_bounds{};          // ac,b0,b4,b8
};
// Identity models the original VIEW address. Fields are read only on a miss;
// changing fields or render inputs at the same identity does not invalidate it.
struct ScreenViewInput {
    std::uintptr_t identity{};
    const ScreenView* fields{};
};
struct ScreenRenderInputs {
    std::int32_t extent_x{}, extent_y{};            // 105bb5b4,b8
    std::int32_t video_width{}, video_height{};     // 1022b054,58
    std::int32_t video_aspect_correction{};         // 1022b00c
    std::int32_t video_threshold{};                 // *1020bbc8
    GameValue video_aspect_override{};             // *1020bd70
    std::int32_t ortho_bypass{};                    // 105bb33c
    std::uint8_t projection_flags{};               // 101e130c
};
enum class ScreenMathOperation { sine, cosine, tangent, arctangent };
enum class ScreenMathBoundary { seh, matherr };
// Actual original installed matherr/continuing SEH is external process state.
// A supplied handler may change the stored result/control word or not return.
struct ScreenMathException {
    ScreenMathOperation operation{};
    double argument{}, result{};
    std::uint32_t exception_mask{};
    // At SEH this is a decoded record-field request, not a direct FLDCW:
    // original continuation reconstruction runs afterward, including its PC/RC quirk.
    std::uint16_t saved_control_word{};
    int error{};
    ScreenMathBoundary boundary{};
    std::uint32_t code{}, exception_status{};
    std::uint16_t status_word{};
    bool handled{};
};
// Defaults are an explicit x64 diagnostic profile, not observed game FP state.
struct ScreenNumericRuntime {
    bool crt_sse2{true};                            // 105d467c
    bool conversion_sse2{true};                     // 105d4680
    bool crt_handler_bypass{true};                  // 105d39a8
    // Original MOVLPD preserves this incoming high lane in a discarded MULPD.
    // Returned coordinates are independent; exception status is not.
    std::uint64_t sine_cosine_xmm7_high{};
    void (*exception)(ScreenMathException&,void*){};
    void* exception_context{};
};
// Ambient hardware x87 CW/status and MXCSR are deliberately not reset here.
// No thread synchronization, implicit dirty tracking, or game-controller state.
struct ScreenViewContext {
    FloatVector angles{}, position{};              // 105bb504..50c,4f8..500
    float center_fraction_x{}, center_fraction_y{}; // 105bb4f0,4f4
    float arc{}, aspect{}, clip_near{}, clip_far{};  // 4ec,4e4,5c4,5c8
};
struct ScreenViewport {
    std::int32_t left{}, top{}, right{}, bottom{};  // 105bb468..474
};
struct ScreenProjection {
    float left{}, top{}, right{}, bottom{};         // 488,490,48c,494
    float derived_aspect{}, horizontal_span{}, vertical_span{}; // 4e8,4b8,4bc
    float signed_aspect{}, signed_vertical_arc{};   // 4c0,4c4
    std::array<float,4> ortho_extents{};             // 4c8..4d4; retained if disabled
    float center_x{}, center_y{}, denominator_x{}, denominator_y{}; // 510..51c
    float degrees_per_pixel_x{}, degrees_per_pixel_y{}; // 520,524
};
struct ScreenCache {
    std::uintptr_t cached_view_identity{};           // 105bb360
    std::uintptr_t current_view_identity{};          // 105bb5bc
    ScreenViewContext view{};
    FloatBasis basis{};                             // 1022dc48..68
    ScreenViewport viewport{};
    ScreenProjection projection{};
};
enum class ScreenPrepareResult { invalid_view, unchanged, refreshed };
// Identity zero is a rejected native boundary, not a fabricated original fallback.
// Nonzero cache hit reads neither fields nor any render/numeric input.
ScreenPrepareResult prepare_screen(ScreenCache& cache, ScreenViewInput view,
                                   const ScreenRenderInputs& render,
                                   const ScreenNumericRuntime& numeric) noexcept;
// The raw XYZ input is overwritten only after preparation and all source reads.
// Nonzero relative selects (depth+1,-horizontal,vertical); zero selects world.
// Invalid native VIEW boundary leaves both input vector and cache unchanged.
ScreenPrepareResult unproject_screen(FixedVector& vector, ScreenCache& cache,
                                     ScreenViewInput view, std::int32_t relative,
                                     const ScreenRenderInputs& render,
                                     const ScreenNumericRuntime& numeric) noexcept;
// Native ST0 transport for the recovered CRT entries; same paths as the screen basis/projection.
long double screen_crt_sin(long double value, const ScreenNumericRuntime& runtime); // 10154f50
long double screen_crt_cos(long double value, const ScreenNumericRuntime& runtime); // 10154860
long double screen_crt_tan(long double value, const ScreenNumericRuntime& runtime); // 10155140
// Render path (10064110 view loop) calls these parts directly on the live cache and never
// writes cached_view_identity (105bb360): 10061b80 view context, 1004ae00 basis from the
// current context angles, 10061aa0 viewport, 1005f720 projection.
void screen_prepare_view(ScreenCache& cache, const ScreenView& view, std::uintptr_t identity) noexcept;
void screen_prepare_basis(ScreenCache& cache, const ScreenNumericRuntime& numeric) noexcept;
void screen_prepare_viewport(ScreenCache& cache, const ScreenView& view, const ScreenRenderInputs& render) noexcept;
void screen_prepare_projection(ScreenCache& cache, const ScreenView& view, const ScreenRenderInputs& render,
                               const ScreenNumericRuntime& numeric) noexcept;
} // namespace supercan
