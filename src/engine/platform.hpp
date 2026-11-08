#pragma once

#include "engine/engine_core.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

struct SDL_Window;
struct SDL_GLContextState;

// Native replacement of the Win32/DirectX/OS services acknex.dll uses (window
// class/creation, message pump, GDI start-window paint, DirectInput keyboard/
// mouse, DirectSound device open, display-mode queries) on SDL3 + OpenGL.
// Every service reports the observable result the engine consumes; engine cell
// effects stay in the engine (the ported window procedure consumes the
// WindowMessage stream produced by pump()).
namespace supercan::engine {

// 8bpp bottom-up DIB from a WDF image record (+0x1c BITMAPINFO, +0x20 bits).
struct DibImage {
    std::int32_t x{}, y{};                      // image +8/+0xc
    std::uint32_t width{}, height{};            // BITMAPINFOHEADER biWidth/|biHeight|
    bool bottom_up{true};                       // biHeight > 0
    std::array<std::uint32_t, 256> palette{};   // RGBQUAD words (B,G,R,0 little endian)
    std::span<const std::uint8_t> pixels;       // stride = (width + 3) & ~3
};

struct MouseState {
    bool present{};                             // GetSystemMetrics(SM_MOUSEPRESENT)
    std::int32_t client_x{}, client_y{};        // GetCursorPos -> ScreenToClient
    std::int32_t dx{}, dy{}, dz{};              // DirectInput relative axes since last poll
    std::uint32_t buttons{};                    // bit0 left, bit1 right, bit2 middle
};

// Facts a D3D9 device enumeration would report, synthesized from the GL
// context and the native D3D9 emulation (src/render/d3d9_device.*).
struct DeviceCaps {
    std::string description;                    // adapter description (10019cd0 desc)
    std::uint32_t max_texture_width{}, max_texture_height{};
    std::uint32_t max_simultaneous_textures{};
    std::uint32_t texture_op_caps{}, texture_caps{}, texture_filter_caps{};
    std::uint32_t raster_caps{}, dev_caps{}, stencil_caps{};
    std::uint32_t max_user_clip_planes{}, max_active_lights{};
    std::uint32_t max_primitive_count{}, max_vertex_index{};
    float max_point_size{};
    std::uint32_t vertex_shader_version{}, pixel_shader_version{}; // D3DVS_VERSION/D3DPS_VERSION words
    std::uint64_t texture_memory{};             // GetAvailableTextureMem bytes
};
struct JoystickState {
    bool available{};
    std::string name;
    std::uint32_t axes{}, buttons{}, caps{};
    std::array<std::uint32_t, 6> axis_min{}, axis_max{}; // X,Y,Z,R,U,V in native 0..65535 units
    std::array<std::uint32_t, 6> position{};             // X,Y,Z,R,U,V in the same units
};

class Platform {
public:
    Platform();                                 // SDL_Init(VIDEO | EVENTS)
    ~Platform();
    Platform(const Platform&) = delete;
    Platform& operator=(const Platform&) = delete;

    // ---- window (100374a0 RegisterClassEx/CreateWindowEx, 10037d20, 1003c400) ----
    // Creates the hidden main window with an OpenGL 3.3 core context current on
    // it. Width/height <= 0 select the CW_USEDEFAULT size. Returns false on failure.
    bool create_window(const std::string& title, std::int32_t client_width, std::int32_t client_height);
    bool has_window() const noexcept;
    void destroy_window();                      // DestroyWindow
    void set_title(const std::string& title);   // SetWindowTextA
    // 1003c400(hwnd,w,h,center=1,mode=0) as called by 10037d20: client size (0xfff0 = screen size),
    // frameless (native frame thickness 0), not topmost, centered as ((wa.w-w)/2,(wa.h-h)/2) without
    // the work-area origin (negative span -> work-area left/top). Does not show the window.
    void set_client_size(std::int32_t width, std::int32_t height);
    void show(bool visible);                    // ShowWindow
    void raise_and_focus();                     // SetForegroundWindow + SetFocus
    void set_icon_from_ico(std::span<const std::uint8_t> ico_file); // WM_SETICON (32.ico bytes)
    // 100383a0 WM_PAINT: FillRect(background COLORREF 0x00bbggrr) then SetDIBitsToDevice per image.
    void paint(std::uint32_t background_rgb, std::span<const DibImage> images);
    // 10034720 device window mode: windowed client size or exclusive fullscreen.
    bool set_display_mode(std::int32_t width, std::int32_t height, bool fullscreen);

    // ---- OpenGL presentation consumed by src/render (D3d9Device) ----
    SDL_Window* window() const noexcept;
    SDL_GLContextState* gl_context() const noexcept;
    void make_current();
    std::pair<std::int32_t, std::int32_t> drawable_size() const;   // pixels
    void swap();

    // ---- message pump (GetMessage/PeekMessage + TranslateMessage) ----
    // Drains pending native events and appends their Win32 equivalents in order:
    // WM_KEYDOWN/WM_SYSKEYDOWN 0x100/0x104 (wParam VK, lParam repeat|scan<<16|ext<<24),
    // WM_KEYUP/WM_SYSKEYUP 0x101/0x105, WM_CHAR 0x102 (ANSI byte), WM_CLOSE 0x10,
    // WM_SIZE 5 (wParam 0 restored/1 minimized/2 maximized), WM_ACTIVATEAPP 0x1c,
    // WM_MOUSEMOVE 0x200, WM_PAINT 0xf. Returns true when any message was produced.
    bool pump(std::vector<WindowMessage>& out);
    // Blocks until at least one native event is available (GetMessage wait).
    void wait_event();

    // ---- window/desktop/mouse queries (1002d8c0, 1002ce90, 10037410, 1006a9a0) ----
    bool foreground() const;                    // GetForegroundWindow() == hWnd
    std::pair<std::int32_t, std::int32_t> window_position() const; // GetWindowInfo rcWindow
    std::pair<std::int32_t, std::int32_t> desktop_size() const;    // GetSystemMetrics(0/1), HORZRES/VERTRES
    std::array<std::int32_t, 4> work_area() const;                  // SPI_GETWORKAREA
    bool display_mode_available(std::int32_t width, std::int32_t height) const; // 100334a0
    MouseState poll_mouse();
    void set_cursor_visible(bool visible);      // SetCursor(0) / IDC_ARROW

    // ---- devices ----
    // DeviceCaps from the current GL context (10019cd0 enumeration replacement).
    DeviceCaps device_caps() const;
    // 1003b750 DirectSound open: true when the native output device opened;
    // name receives the device description ("\n%s opened").
    bool open_audio(std::string& name);
    void close_audio();
    void set_audio_volume(float gain);
    std::uint32_t joystick_count() const;       // joyGetNumDevs-equivalent connected gamepads
    JoystickState read_joystick(std::uint32_t index); // joyGetDevCaps + joyGetPos, including failure result

    void sleep_ms(std::uint32_t milliseconds);  // Sleep
private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace supercan::engine
