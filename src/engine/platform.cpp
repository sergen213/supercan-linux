#define GL_GLEXT_PROTOTYPES
#include "engine/platform.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string_view>

namespace supercan::engine {
namespace {

[[noreturn]] void sdl_fail(const char* what) {
    throw std::runtime_error(std::string("platform: ") + what + ": " + SDL_GetError());
}

// ---- Windows-1254 (the original ANSI codepage) ----
// 0x80..0x9f of cp1254; 0 marks bytes the codepage leaves undefined.
constexpr std::array<char32_t, 32> cp1254_high{
    0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0, 0,
    0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0, 0x0178};

char32_t cp1254_to_unicode(std::uint8_t b) {
    if (b < 0x80) return b;
    if (b < 0xa0) return cp1254_high[b - 0x80u];
    switch (b) {  // 0xa0..0xff is ISO-8859-1 except the six Turkish letters.
    case 0xd0: return 0x011E;
    case 0xdd: return 0x0130;
    case 0xde: return 0x015E;
    case 0xf0: return 0x011F;
    case 0xfd: return 0x0131;
    case 0xfe: return 0x015F;
    default: return b;
    }
}

// Returns the cp1254 byte or -1 when the code point has no cp1254 encoding.
int unicode_to_cp1254(char32_t c) {
    if (c < 0x80) return static_cast<int>(c);
    for (int b = 0x80; b < 0x100; ++b)
        if (cp1254_to_unicode(static_cast<std::uint8_t>(b)) == c) return b;
    return -1;
}

std::string ansi_to_utf8(const std::string& ansi) {
    std::string out;
    for (const char ch : ansi) {
        const char32_t c = cp1254_to_unicode(static_cast<std::uint8_t>(ch));
        if (c == 0 && ch != 0) continue;  // undefined cp1254 byte (Win32 would show a box glyph)
        char buf[4];
        out.append(buf, SDL_UCS4ToUTF8(c, buf));
    }
    return out;
}

// ---- keyboard: SDL scancode -> Win32 virtual key + set-1 scan code (US layout) ----
struct KeyInfo {
    SDL_Scancode sdl;
    std::uint8_t vk, scan;
    bool extended;
};

constexpr KeyInfo key_table[] = {
    {SDL_SCANCODE_A, 'A', 0x1e, false}, {SDL_SCANCODE_B, 'B', 0x30, false}, {SDL_SCANCODE_C, 'C', 0x2e, false},
    {SDL_SCANCODE_D, 'D', 0x20, false}, {SDL_SCANCODE_E, 'E', 0x12, false}, {SDL_SCANCODE_F, 'F', 0x21, false},
    {SDL_SCANCODE_G, 'G', 0x22, false}, {SDL_SCANCODE_H, 'H', 0x23, false}, {SDL_SCANCODE_I, 'I', 0x17, false},
    {SDL_SCANCODE_J, 'J', 0x24, false}, {SDL_SCANCODE_K, 'K', 0x25, false}, {SDL_SCANCODE_L, 'L', 0x26, false},
    {SDL_SCANCODE_M, 'M', 0x32, false}, {SDL_SCANCODE_N, 'N', 0x31, false}, {SDL_SCANCODE_O, 'O', 0x18, false},
    {SDL_SCANCODE_P, 'P', 0x19, false}, {SDL_SCANCODE_Q, 'Q', 0x10, false}, {SDL_SCANCODE_R, 'R', 0x13, false},
    {SDL_SCANCODE_S, 'S', 0x1f, false}, {SDL_SCANCODE_T, 'T', 0x14, false}, {SDL_SCANCODE_U, 'U', 0x16, false},
    {SDL_SCANCODE_V, 'V', 0x2f, false}, {SDL_SCANCODE_W, 'W', 0x11, false}, {SDL_SCANCODE_X, 'X', 0x2d, false},
    {SDL_SCANCODE_Y, 'Y', 0x15, false}, {SDL_SCANCODE_Z, 'Z', 0x2c, false},
    {SDL_SCANCODE_1, '1', 0x02, false}, {SDL_SCANCODE_2, '2', 0x03, false}, {SDL_SCANCODE_3, '3', 0x04, false},
    {SDL_SCANCODE_4, '4', 0x05, false}, {SDL_SCANCODE_5, '5', 0x06, false}, {SDL_SCANCODE_6, '6', 0x07, false},
    {SDL_SCANCODE_7, '7', 0x08, false}, {SDL_SCANCODE_8, '8', 0x09, false}, {SDL_SCANCODE_9, '9', 0x0a, false},
    {SDL_SCANCODE_0, '0', 0x0b, false},
    {SDL_SCANCODE_RETURN, 0x0d, 0x1c, false}, {SDL_SCANCODE_ESCAPE, 0x1b, 0x01, false},
    {SDL_SCANCODE_BACKSPACE, 0x08, 0x0e, false}, {SDL_SCANCODE_TAB, 0x09, 0x0f, false},
    {SDL_SCANCODE_SPACE, 0x20, 0x39, false},
    {SDL_SCANCODE_MINUS, 0xbd, 0x0c, false}, {SDL_SCANCODE_EQUALS, 0xbb, 0x0d, false},
    {SDL_SCANCODE_LEFTBRACKET, 0xdb, 0x1a, false}, {SDL_SCANCODE_RIGHTBRACKET, 0xdd, 0x1b, false},
    {SDL_SCANCODE_BACKSLASH, 0xdc, 0x2b, false}, {SDL_SCANCODE_NONUSHASH, 0xdc, 0x2b, false},
    {SDL_SCANCODE_SEMICOLON, 0xba, 0x27, false}, {SDL_SCANCODE_APOSTROPHE, 0xde, 0x28, false},
    {SDL_SCANCODE_GRAVE, 0xc0, 0x29, false}, {SDL_SCANCODE_COMMA, 0xbc, 0x33, false},
    {SDL_SCANCODE_PERIOD, 0xbe, 0x34, false}, {SDL_SCANCODE_SLASH, 0xbf, 0x35, false},
    {SDL_SCANCODE_CAPSLOCK, 0x14, 0x3a, false},
    {SDL_SCANCODE_F1, 0x70, 0x3b, false}, {SDL_SCANCODE_F2, 0x71, 0x3c, false}, {SDL_SCANCODE_F3, 0x72, 0x3d, false},
    {SDL_SCANCODE_F4, 0x73, 0x3e, false}, {SDL_SCANCODE_F5, 0x74, 0x3f, false}, {SDL_SCANCODE_F6, 0x75, 0x40, false},
    {SDL_SCANCODE_F7, 0x76, 0x41, false}, {SDL_SCANCODE_F8, 0x77, 0x42, false}, {SDL_SCANCODE_F9, 0x78, 0x43, false},
    {SDL_SCANCODE_F10, 0x79, 0x44, false}, {SDL_SCANCODE_F11, 0x7a, 0x57, false},
    {SDL_SCANCODE_F12, 0x7b, 0x58, false},
    {SDL_SCANCODE_F13, 0x7c, 0x64, false}, {SDL_SCANCODE_F14, 0x7d, 0x65, false},
    {SDL_SCANCODE_F15, 0x7e, 0x66, false}, {SDL_SCANCODE_F16, 0x7f, 0x67, false},
    {SDL_SCANCODE_F17, 0x80, 0x68, false}, {SDL_SCANCODE_F18, 0x81, 0x69, false},
    {SDL_SCANCODE_F19, 0x82, 0x6a, false}, {SDL_SCANCODE_F20, 0x83, 0x6b, false},
    {SDL_SCANCODE_F21, 0x84, 0x6c, false}, {SDL_SCANCODE_F22, 0x85, 0x6d, false},
    {SDL_SCANCODE_F23, 0x86, 0x6e, false}, {SDL_SCANCODE_F24, 0x87, 0x76, false},
    {SDL_SCANCODE_PRINTSCREEN, 0x2c, 0x37, true}, {SDL_SCANCODE_SCROLLLOCK, 0x91, 0x46, false},
    {SDL_SCANCODE_PAUSE, 0x13, 0x45, false},
    {SDL_SCANCODE_INSERT, 0x2d, 0x52, true}, {SDL_SCANCODE_HOME, 0x24, 0x47, true},
    {SDL_SCANCODE_PAGEUP, 0x21, 0x49, true}, {SDL_SCANCODE_DELETE, 0x2e, 0x53, true},
    {SDL_SCANCODE_END, 0x23, 0x4f, true}, {SDL_SCANCODE_PAGEDOWN, 0x22, 0x51, true},
    {SDL_SCANCODE_RIGHT, 0x27, 0x4d, true}, {SDL_SCANCODE_LEFT, 0x25, 0x4b, true},
    {SDL_SCANCODE_DOWN, 0x28, 0x50, true}, {SDL_SCANCODE_UP, 0x26, 0x48, true},
    {SDL_SCANCODE_NUMLOCKCLEAR, 0x90, 0x45, true},
    {SDL_SCANCODE_KP_DIVIDE, 0x6f, 0x35, true}, {SDL_SCANCODE_KP_MULTIPLY, 0x6a, 0x37, false},
    {SDL_SCANCODE_KP_MINUS, 0x6d, 0x4a, false}, {SDL_SCANCODE_KP_PLUS, 0x6b, 0x4e, false},
    {SDL_SCANCODE_KP_ENTER, 0x0d, 0x1c, true},
    // Keypad digits: NumLock-on virtual keys; numlock_vk() substitutes the navigation keys.
    {SDL_SCANCODE_KP_1, 0x61, 0x4f, false}, {SDL_SCANCODE_KP_2, 0x62, 0x50, false},
    {SDL_SCANCODE_KP_3, 0x63, 0x51, false}, {SDL_SCANCODE_KP_4, 0x64, 0x4b, false},
    {SDL_SCANCODE_KP_5, 0x65, 0x4c, false}, {SDL_SCANCODE_KP_6, 0x66, 0x4d, false},
    {SDL_SCANCODE_KP_7, 0x67, 0x47, false}, {SDL_SCANCODE_KP_8, 0x68, 0x48, false},
    {SDL_SCANCODE_KP_9, 0x69, 0x49, false}, {SDL_SCANCODE_KP_0, 0x60, 0x52, false},
    {SDL_SCANCODE_KP_PERIOD, 0x6e, 0x53, false},
    {SDL_SCANCODE_NONUSBACKSLASH, 0xe2, 0x56, false}, {SDL_SCANCODE_APPLICATION, 0x5d, 0x5d, true},
    // Window messages carry the generic VK_CONTROL/VK_SHIFT/VK_MENU; the side is in scan/extended.
    {SDL_SCANCODE_LCTRL, 0x11, 0x1d, false}, {SDL_SCANCODE_LSHIFT, 0x10, 0x2a, false},
    {SDL_SCANCODE_LALT, 0x12, 0x38, false}, {SDL_SCANCODE_LGUI, 0x5b, 0x5b, true},
    {SDL_SCANCODE_RCTRL, 0x11, 0x1d, true}, {SDL_SCANCODE_RSHIFT, 0x10, 0x36, false},
    {SDL_SCANCODE_RALT, 0x12, 0x38, true}, {SDL_SCANCODE_RGUI, 0x5c, 0x5c, true},
};

const KeyInfo* find_key(SDL_Scancode sc) {
    for (const KeyInfo& k : key_table)
        if (k.sdl == sc) return &k;
    return nullptr;
}

// Win32 keypad with NumLock off: VK_END/DOWN/NEXT/LEFT/CLEAR/RIGHT/HOME/UP/PRIOR/INSERT/DELETE.
std::uint8_t numlock_off_vk(std::uint8_t vk) {
    constexpr std::uint8_t nav[] = {0x2d, 0x23, 0x28, 0x22, 0x25, 0x0c, 0x27, 0x24, 0x26, 0x21};  // NUMPAD0..9
    if (vk >= 0x60 && vk <= 0x69) return nav[vk - 0x60];
    return vk == 0x6e ? 0x2e : vk;
}

// TranslateMessage's WM_CHAR for keys SDL text input does not report (control characters).
int control_char(std::uint8_t vk, bool ctrl) {
    if (ctrl) {
        if (vk >= 'A' && vk <= 'Z') return vk - 0x40;
        switch (vk) {
        case 0xdb: return 0x1b;  // Ctrl+[
        case 0xdc: return 0x1c;  // Ctrl+backslash
        case 0xdd: return 0x1d;  // Ctrl+]
        case 0x0d: return 0x0a;  // Ctrl+Enter
        case 0x08: return 0x7f;  // Ctrl+Backspace
        case 0x1b: return 0x1b;
        default: return -1;
        }
    }
    switch (vk) {
    case 0x1b: case 0x0d: case 0x08: case 0x09: return vk;
    default: return -1;
    }
}

std::int32_t pack_xy(std::int32_t x, std::int32_t y) {
    return static_cast<std::int32_t>((static_cast<std::uint32_t>(y) << 16) | (static_cast<std::uint32_t>(x) & 0xffffu));
}

SDL_DisplayID primary_display() {
    const SDL_DisplayID id = SDL_GetPrimaryDisplay();
    if (!id) sdl_fail("SDL_GetPrimaryDisplay");
    return id;
}

bool gl_has_extension(std::string_view name) {
    GLint n = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &n);
    for (GLint i = 0; i < n; ++i) {
        const auto* ext = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
        if (ext && name == ext) return true;
    }
    return false;
}

} // namespace

struct Platform::State {
    SDL_Window* window{};
    SDL_GLContext gl{};
    SDL_AudioDeviceID audio{};
    bool joystick_subsystem{};
    GLuint paint_fbo{}, paint_texture{};
    float wheel_units{};  // Win32 wheel units (120 per notch) not yet reported by poll_mouse
};

Platform::Platform() : state_(std::make_unique<State>()) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) sdl_fail("SDL_Init(VIDEO|EVENTS)");
}

Platform::~Platform() {
    close_audio();
    destroy_window();
    SDL_Quit();
}

bool Platform::create_window(const std::string& title, std::int32_t client_width, std::int32_t client_height) {
    if (state_->window) return false;
    if (client_width <= 0 || client_height <= 0) {
        // CW_USEDEFAULT: SDL has no default size; use 3/4 of the primary work area, the Win32
        // default-cascade size. The engine resizes the hidden window (1003c400) before showing it.
        SDL_Rect area{};
        if (!SDL_GetDisplayUsableBounds(primary_display(), &area)) return false;
        client_width = area.w * 3 / 4;
        client_height = area.h * 3 / 4;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    state_->window = SDL_CreateWindow(ansi_to_utf8(title).c_str(), client_width, client_height,
                                      SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!state_->window) return false;
    state_->gl = SDL_GL_CreateContext(state_->window);
    if (!state_->gl || !SDL_GL_MakeCurrent(state_->window, state_->gl)) {
        destroy_window();
        return false;
    }
    SDL_StartTextInput(state_->window);
    return true;
}

bool Platform::has_window() const noexcept { return state_->window != nullptr; }

void Platform::destroy_window() {
    if (state_->gl) {
        SDL_GL_MakeCurrent(state_->window, state_->gl);
        if (state_->paint_fbo) glDeleteFramebuffers(1, &state_->paint_fbo);
        if (state_->paint_texture) glDeleteTextures(1, &state_->paint_texture);
        state_->paint_fbo = state_->paint_texture = 0;
        SDL_GL_DestroyContext(state_->gl);
        state_->gl = nullptr;
    }
    if (state_->window) {
        SDL_StopTextInput(state_->window);
        SDL_DestroyWindow(state_->window);
        state_->window = nullptr;
    }
}

void Platform::set_title(const std::string& title) {
    SDL_SetWindowTitle(state_->window, ansi_to_utf8(title).c_str());
}

// 1003c400 as called by 10037d20 (center=1, mode=0). Native frame: SDL cannot draw the
// captionless 3-pixel WS_DLGFRAME border, so the window is borderless and the outer rect equals
// the client rect (AdjustWindowRect adds nothing).
void Platform::set_client_size(std::int32_t width, std::int32_t height) {
    SDL_Window* w = state_->window;
    if (width == 0xfff0 || height == 0xfff0) {  // GetDeviceCaps(HORZRES/VERTRES) of the screen DC
        const auto [sx, sy] = desktop_size();
        width = sx;
        height = sy;
    }
    SDL_SetWindowBordered(w, false);
    SDL_SetWindowSize(w, width, height);             // SetWindowPos(0x16)
    SDL_SetWindowAlwaysOnTop(w, false);              // SetWindowPos(HWND_NOTOPMOST, 0x13)
    SDL_SyncWindow(w);
    const auto wa = work_area();                     // SPI_GETWORKAREA: left, top, right, bottom
    int ow = 0, oh = 0;                              // GetWindowRect extent (outer = client)
    SDL_GetWindowSize(w, &ow, &oh);
    // Centering (1003c508..1003c550): the halved span is NOT offset by the work-area origin;
    // a negative span falls back to the work-area left/top.
    std::int32_t x = wa[2] - wa[0] - ow;
    x = x < 0 ? wa[0] : x / 2;
    std::int32_t y = wa[3] - wa[1] - oh;
    y = y < 0 ? wa[1] : y / 2;
    SDL_SetWindowPosition(w, x, y);                  // SetWindowPos(0x15)
    SDL_SyncWindow(w);
}

void Platform::show(bool visible) {
    if (visible) SDL_ShowWindow(state_->window);
    else SDL_HideWindow(state_->window);
}

void Platform::raise_and_focus() { SDL_RaiseWindow(state_->window); }

void Platform::set_icon_from_ico(std::span<const std::uint8_t> ico) {
    const auto u16 = [&](std::size_t o) {
        if (o + 2 > ico.size()) throw std::runtime_error("platform: truncated .ico");
        return static_cast<std::uint32_t>(ico[o] | ico[o + 1] << 8);
    };
    const auto u32 = [&](std::size_t o) { return u16(o) | u16(o + 2) << 16; };
    if (u16(0) != 0 || u16(2) != 1 || u16(4) == 0) throw std::runtime_error("platform: not an .ico file");
    const std::size_t dib = u32(6 + 12);  // first ICONDIRENTRY dwImageOffset
    const std::uint32_t header = u32(dib), width = u32(dib + 4), height2 = u32(dib + 8);
    const std::uint32_t bpp = u16(dib + 14), used = u32(dib + 32);
    if (header != 40 || bpp != 8 || width == 0 || width > 256 || height2 != width * 2)
        throw std::runtime_error("platform: .ico image is not a square 8bpp DIB");
    const std::uint32_t colors = used ? used : 256u;
    if (colors > 256) throw std::runtime_error("platform: .ico palette too large");
    const std::size_t palette = dib + header, xor_bits = palette + colors * 4u;
    const std::size_t xor_stride = (width + 3u) & ~3u, and_stride = ((width + 31u) / 32u) * 4u;
    const std::size_t and_bits = xor_bits + xor_stride * width;
    if (and_bits + and_stride * width > ico.size()) throw std::runtime_error("platform: truncated .ico image");

    SDL_Surface* surface = SDL_CreateSurface(static_cast<int>(width), static_cast<int>(width), SDL_PIXELFORMAT_ARGB8888);
    if (!surface) sdl_fail("SDL_CreateSurface(icon)");
    for (std::uint32_t row = 0; row < width; ++row) {
        const std::size_t src = width - 1 - row;  // bottom-up XOR and AND planes
        auto* out = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(surface->pixels) +
                                                     std::size_t(surface->pitch) * row);
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint8_t index = ico[xor_bits + src * xor_stride + x];
            const bool transparent = (ico[and_bits + src * and_stride + x / 8] >> (7 - x % 8)) & 1;
            const std::size_t q = palette + std::size_t(std::min<std::uint32_t>(index, colors - 1)) * 4u;
            out[x] = (transparent ? 0u : 0xff000000u) | std::uint32_t(ico[q + 2]) << 16 |
                     std::uint32_t(ico[q + 1]) << 8 | ico[q];
        }
    }
    const bool ok = SDL_SetWindowIcon(state_->window, surface);
    SDL_DestroySurface(surface);
    if (!ok) sdl_fail("SDL_SetWindowIcon");
}

// 100383a0: FillRect with the solid brush (COLORREF 0x00bbggrr), then SetDIBitsToDevice of each
// 8bpp DIB clipped to the client area; composed on the CPU and presented through GL.
void Platform::paint(std::uint32_t background_rgb, std::span<const DibImage> images) {
    int cw = 0, ch = 0;
    SDL_GetWindowSize(state_->window, &cw, &ch);
    if (cw <= 0 || ch <= 0) return;
    const auto rgba = [](std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        return std::uint32_t(r) | std::uint32_t(g) << 8 | std::uint32_t(b) << 16 | 0xff000000u;  // RGBA bytes (LE)
    };
    std::vector<std::uint32_t> frame(std::size_t(cw) * std::size_t(ch),
                                     rgba(static_cast<std::uint8_t>(background_rgb), static_cast<std::uint8_t>(background_rgb >> 8),
                                          static_cast<std::uint8_t>(background_rgb >> 16)));
    for (const DibImage& image : images) {
        const std::size_t stride = (std::size_t(image.width) + 3u) & ~std::size_t(3);
        if (image.pixels.size() < stride * image.height) throw std::runtime_error("platform: DIB bits truncated");
        for (std::uint32_t row = 0; row < image.height; ++row) {
            const std::int64_t y = std::int64_t(image.y) + row;
            if (y < 0 || y >= ch) continue;
            const std::size_t src = image.bottom_up ? image.height - 1 - row : row;
            for (std::uint32_t col = 0; col < image.width; ++col) {
                const std::int64_t x = std::int64_t(image.x) + col;
                if (x < 0 || x >= cw) continue;
                const std::uint32_t q = image.palette[image.pixels[src * stride + col]];  // RGBQUAD B,G,R
                frame[std::size_t(y) * std::size_t(cw) + std::size_t(x)] =
                    rgba(static_cast<std::uint8_t>(q >> 16), static_cast<std::uint8_t>(q >> 8), static_cast<std::uint8_t>(q));
            }
        }
    }

    make_current();
    GLint read_fb = 0, draw_fb = 0, texture = 0, alignment = 0, row_length = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_fb);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw_fb);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row_length);
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);

    if (!state_->paint_texture) glGenTextures(1, &state_->paint_texture);
    glBindTexture(GL_TEXTURE_2D, state_->paint_texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cw, ch, 0, GL_RGBA, GL_UNSIGNED_BYTE, frame.data());
    if (!state_->paint_fbo) glGenFramebuffers(1, &state_->paint_fbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, state_->paint_fbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, state_->paint_texture, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    const auto [pw, ph] = drawable_size();
    // Row 0 of the frame is the top client row: flip vertically onto the GL default framebuffer.
    glBlitFramebuffer(0, 0, cw, ch, 0, ph, pw, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);

    if (scissor) glEnable(GL_SCISSOR_TEST);
    glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, row_length);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(read_fb));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(draw_fb));
    swap();
}

// 10034720: windowed back buffer = client size, or exclusive fullscreen at the exact mode.
bool Platform::set_display_mode(std::int32_t width, std::int32_t height, bool fullscreen) {
    SDL_Window* w = state_->window;
    if (!w) return false;
    if (fullscreen) {
        SDL_DisplayMode mode{};
        if (!SDL_GetClosestFullscreenDisplayMode(primary_display(), width, height, 0.0f, false, &mode) ||
            mode.w != width || mode.h != height)
            return false;
        if (!SDL_SetWindowFullscreenMode(w, &mode) || !SDL_SetWindowFullscreen(w, true)) return false;
    } else {
        if (!SDL_SetWindowFullscreen(w, false) || !SDL_SetWindowSize(w, width, height)) return false;
    }
    return SDL_SyncWindow(w);
}

SDL_Window* Platform::window() const noexcept { return state_->window; }
SDL_GLContextState* Platform::gl_context() const noexcept { return state_->gl; }

void Platform::make_current() {
    if (!SDL_GL_MakeCurrent(state_->window, state_->gl)) sdl_fail("SDL_GL_MakeCurrent");
}

std::pair<std::int32_t, std::int32_t> Platform::drawable_size() const {
    int w = 0, h = 0;
    if (!SDL_GetWindowSizeInPixels(state_->window, &w, &h)) sdl_fail("SDL_GetWindowSizeInPixels");
    return {w, h};
}

void Platform::swap() {
    if (!SDL_GL_SwapWindow(state_->window)) sdl_fail("SDL_GL_SwapWindow");
}

bool Platform::pump(std::vector<WindowMessage>& out) {
    const std::size_t before = out.size();
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: {
            const KeyInfo* key = find_key(e.key.scancode);
            if (!key) break;  // no Win32 set-1 equivalent
            const bool down = e.type == SDL_EVENT_KEY_DOWN;
            const bool ctrl = (e.key.mod & SDL_KMOD_CTRL) != 0;
            const bool is_alt = key->vk == 0x12;
            // The alt bit of mod is not reliable for the alt key's own event: count the key itself.
            const bool alt = (e.key.mod & SDL_KMOD_ALT) != 0 || is_alt;
            std::uint8_t vk = key->vk;
            if (vk >= 0x60 && vk <= 0x6e && vk != 0x6a && vk != 0x6b && vk != 0x6d && vk != 0x6f &&
                !(e.key.mod & SDL_KMOD_NUM))
                vk = numlock_off_vk(vk);
            // WM_SYSKEY*: Alt held without Ctrl (context bit 29), or F10.
            const bool sys = (alt && !ctrl) || vk == 0x79;
            std::uint32_t lparam = 1u | std::uint32_t(key->scan) << 16 | (key->extended ? 1u << 24 : 0u);
            if (alt && !ctrl) lparam |= 1u << 29;
            if (!down || e.key.repeat) lparam |= 1u << 30;
            if (!down) lparam |= 1u << 31;
            out.push_back({down ? (sys ? 0x104u : 0x100u) : (sys ? 0x105u : 0x101u), vk,
                           static_cast<std::int32_t>(lparam)});
            if (down && !sys) {
                if (const int c = control_char(vk, ctrl); c >= 0)
                    out.push_back({0x102u, static_cast<std::uint32_t>(c), static_cast<std::int32_t>(lparam)});
            }
            break;
        }
        case SDL_EVENT_TEXT_INPUT: {
            const SDL_Keymod mod = SDL_GetModState();
            const bool ctrl = (mod & SDL_KMOD_CTRL) != 0, alt = (mod & SDL_KMOD_ALT) != 0;
            // Alt-only text is WM_SYSCHAR on Win32 and Ctrl-only text has no WM_CHAR (control
            // characters are synthesized above); Ctrl+Alt (AltGr) text is ordinary WM_CHAR.
            if (ctrl != alt) break;
            const char* p = e.text.text;
            std::size_t len = std::strlen(p);
            while (len) {
                const Uint32 c = SDL_StepUTF8(&p, &len);
                if (c < 0x20 || c == 0x7f) continue;
                // Characters outside Windows-1254 have no ANSI WM_CHAR byte: dropped.
                if (const int b = unicode_to_cp1254(c); b >= 0) out.push_back({0x102u, static_cast<std::uint32_t>(b), 1});
            }
            break;
        }
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED: out.push_back({0x10u, 0, 0}); break;
        case SDL_EVENT_WINDOW_MINIMIZED: out.push_back({5u, 1, 0}); break;
        case SDL_EVENT_WINDOW_MAXIMIZED:
        case SDL_EVENT_WINDOW_RESTORED: {
            int w = 0, h = 0;
            SDL_GetWindowSize(state_->window, &w, &h);
            out.push_back({5u, e.type == SDL_EVENT_WINDOW_MAXIMIZED ? 2u : 0u, pack_xy(w, h)});
            break;
        }
        case SDL_EVENT_WINDOW_FOCUS_GAINED: out.push_back({0x1cu, 1, 0}); break;
        case SDL_EVENT_WINDOW_FOCUS_LOST: out.push_back({0x1cu, 0, 0}); break;
        case SDL_EVENT_WINDOW_EXPOSED: out.push_back({0xfu, 0, 0}); break;
        case SDL_EVENT_MOUSE_MOTION: {
            const SDL_Keymod mod = SDL_GetModState();
            std::uint32_t mk = 0;  // MK_LBUTTON 1, MK_RBUTTON 2, MK_SHIFT 4, MK_CONTROL 8, MK_MBUTTON 0x10
            if (e.motion.state & SDL_BUTTON_LMASK) mk |= 1;
            if (e.motion.state & SDL_BUTTON_RMASK) mk |= 2;
            if (mod & SDL_KMOD_SHIFT) mk |= 4;
            if (mod & SDL_KMOD_CTRL) mk |= 8;
            if (e.motion.state & SDL_BUTTON_MMASK) mk |= 0x10;
            out.push_back({0x200u, mk, pack_xy(static_cast<std::int32_t>(e.motion.x), static_cast<std::int32_t>(e.motion.y))});
            break;
        }
        case SDL_EVENT_MOUSE_WHEEL: {
            const float y = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y;
            state_->wheel_units += y * 120.0f;  // DirectInput z: WHEEL_DELTA 120 per notch, away = positive
            break;
        }
        default: break;
        }
    }
    return out.size() != before;
}

void Platform::wait_event() {
    if (!SDL_WaitEvent(nullptr)) sdl_fail("SDL_WaitEvent");
}

bool Platform::foreground() const {
    return state_->window && (SDL_GetWindowFlags(state_->window) & SDL_WINDOW_INPUT_FOCUS) != 0;
}

std::pair<std::int32_t, std::int32_t> Platform::window_position() const {
    int x = 0, y = 0, top = 0, left = 0;
    SDL_GetWindowPosition(state_->window, &x, &y);  // client origin in SDL3
    if (SDL_GetWindowBordersSize(state_->window, &top, &left, nullptr, nullptr)) {
        x -= left;
        y -= top;
    }
    return {x, y};
}

// Primary display bounds in desktop coordinates: the DPI-unaware original sees the same
// (scaled) size through GetSystemMetrics/HORZRES; equals the current mode without scaling.
std::pair<std::int32_t, std::int32_t> Platform::desktop_size() const {
    SDL_Rect r{};
    if (!SDL_GetDisplayBounds(primary_display(), &r)) sdl_fail("SDL_GetDisplayBounds");
    return {r.w, r.h};
}

std::array<std::int32_t, 4> Platform::work_area() const {
    SDL_Rect r{};
    if (!SDL_GetDisplayUsableBounds(primary_display(), &r)) sdl_fail("SDL_GetDisplayUsableBounds");
    return {r.x, r.y, r.x + r.w, r.y + r.h};
}

// 100334a0: EnumAdapterModes(D3DFMT_X8R8G8B8) exact width × height.
bool Platform::display_mode_available(std::int32_t width, std::int32_t height) const {
    int count = 0;
    SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(primary_display(), &count);
    if (!modes) sdl_fail("SDL_GetFullscreenDisplayModes");
    bool found = false;
    for (int i = 0; i < count && !found; ++i)
        found = modes[i]->w == width && modes[i]->h == height && SDL_BYTESPERPIXEL(modes[i]->format) == 4 &&
                SDL_BITSPERPIXEL(modes[i]->format) == 24;
    SDL_free(modes);
    return found;
}

MouseState Platform::poll_mouse() {
    MouseState m;
    m.present = SDL_HasMouse();
    float gx = 0, gy = 0, dx = 0, dy = 0;
    const SDL_MouseButtonFlags buttons = SDL_GetGlobalMouseState(&gx, &gy);
    int wx = 0, wy = 0;
    if (state_->window) SDL_GetWindowPosition(state_->window, &wx, &wy);
    m.client_x = static_cast<std::int32_t>(std::floor(gx)) - wx;
    m.client_y = static_cast<std::int32_t>(std::floor(gy)) - wy;
    SDL_GetRelativeMouseState(&dx, &dy);  // accumulated since the previous call
    m.dx = static_cast<std::int32_t>(dx);
    m.dy = static_cast<std::int32_t>(dy);
    m.dz = static_cast<std::int32_t>(state_->wheel_units);
    state_->wheel_units -= static_cast<float>(m.dz);
    if (buttons & SDL_BUTTON_LMASK) m.buttons |= 1;
    if (buttons & SDL_BUTTON_RMASK) m.buttons |= 2;
    if (buttons & SDL_BUTTON_MMASK) m.buttons |= 4;
    return m;
}

void Platform::set_cursor_visible(bool visible) {
    if (visible) SDL_ShowCursor();
    else SDL_HideCursor();
}

// D3DCAPS9 facts of the native fixed-function D3D9-on-GL device (src/render/d3d9_device.cpp).
DeviceCaps Platform::device_caps() const {
    if (!state_->gl) throw std::runtime_error("platform: device_caps without a GL context");
    DeviceCaps caps;
    const auto* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    caps.description = renderer ? renderer : "";
    GLint max_texture = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture);
    caps.max_texture_width = caps.max_texture_height = static_cast<std::uint32_t>(max_texture);
    caps.max_simultaneous_textures = 8;  // 8 texture stages
    // D3DTEXOPCAPS bit = 1 << (D3DTOP - 1): ops 2..16, 18..21, 24..26 (no PREMODULATE, no BUMPENVMAP*).
    for (std::uint32_t op = 2; op <= 26; ++op)
        if (op != 17 && op != 22 && op != 23) caps.texture_op_caps |= 1u << (op - 1);
    caps.texture_caps = 0x4000;              // D3DPTEXTURECAPS_MIPMAP
    caps.texture_filter_caps = 0x03030300;   // MIN/MAG POINT+LINEAR, MIPFPOINT, MIPFLINEAR
    caps.raster_caps = 0x10;                 // D3DPRASTERCAPS_ZTEST (ZENABLE/ZFUNC -> GL depth test)
    // HWTRANSFORMANDLIGHT: fixed-function transform/lighting runs in the device's GPU vertex
    // shader; HWRASTERIZATION: GPU rasterization. No PUREDEVICE.
    caps.dev_caps = 0x10000 | 0x80000;
    caps.stencil_caps = 0;
    caps.max_user_clip_planes = 0;
    caps.max_active_lights = 8;
    caps.max_primitive_count = 0x7fffffffu / 3u;  // primitive_count * 3 is passed as GLsizei
    caps.max_vertex_index = 0xffffff;             // 2^24-1: index range every GL implementation guarantees
    caps.max_point_size = 1.0f;                   // D3D9 1.0 = no point-size control (TRIANGLELIST only)
    caps.vertex_shader_version = caps.pixel_shader_version = 0;  // fixed function only
    // GetAvailableTextureMem: free video memory where the driver reports it, else system RAM
    // (D3D9's figure includes shared system memory); UINT result rounded to the nearest MB.
    std::uint64_t kib = 0;
    if (gl_has_extension("GL_NVX_gpu_memory_info")) {
        GLint v = 0;
        glGetIntegerv(0x9049, &v);  // GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX
        kib = static_cast<std::uint64_t>(std::max(v, 0));
    } else if (gl_has_extension("GL_ATI_meminfo")) {
        GLint v[4]{};
        glGetIntegerv(0x87fc, v);   // TEXTURE_FREE_MEMORY_ATI [0] = total free KiB
        kib = static_cast<std::uint64_t>(std::max(v[0], 0));
    } else {
        kib = static_cast<std::uint64_t>(std::max(SDL_GetSystemRAM(), 0)) * 1024u;
    }
    const std::uint64_t bytes = ((kib * 1024u + 0x80000u) >> 20) << 20;
    caps.texture_memory = std::min<std::uint64_t>(bytes, 0xfff00000u);
    return caps;
}

// 1003b750: DirectSound primary buffer 44100 Hz / 16 bit / stereo on the default device.
bool Platform::open_audio(std::string& name) {
    if (state_->audio) return true;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return false;
    const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 44100};
    state_->audio = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec);
    if (!state_->audio) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return false;
    }
    const char* device = SDL_GetAudioDeviceName(state_->audio);
    name = device ? device : "";
    return true;
}

void Platform::close_audio() {
    if (!state_->audio) return;
    SDL_CloseAudioDevice(state_->audio);
    state_->audio = 0;
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}
void Platform::set_audio_volume(float gain) {
    if (state_->audio && !SDL_SetAudioDeviceGain(state_->audio, gain)) sdl_fail("SDL_SetAudioDeviceGain");
}


std::uint32_t Platform::joystick_count() const {
    if (!state_->joystick_subsystem) {
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) return 0;
        state_->joystick_subsystem = true;
    }
    int count = 0;
    SDL_JoystickID* ids = SDL_GetJoysticks(&count);
    SDL_free(ids);
    return static_cast<std::uint32_t>(std::max(count, 0));
}
JoystickState Platform::read_joystick(std::uint32_t index) {
    JoystickState result;
    if (!state_->joystick_subsystem) {
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) return result;
        state_->joystick_subsystem = true;
    }
    int count = 0;
    SDL_JoystickID* ids = SDL_GetJoysticks(&count);
    if (!ids || index >= static_cast<std::uint32_t>(std::max(count, 0))) {
        SDL_free(ids);
        return result;
    }
    SDL_Joystick* joystick = SDL_OpenJoystick(ids[index]);
    SDL_free(ids);
    if (!joystick) return result;
    result.available = true;
    const char* name = SDL_GetJoystickName(joystick);
    result.name = name ? name : "";
    const auto axes = std::max(SDL_GetNumJoystickAxes(joystick), 0);
    result.axes = static_cast<std::uint32_t>(axes);
    result.buttons = static_cast<std::uint32_t>(std::max(SDL_GetNumJoystickButtons(joystick), 0));
    for (std::uint32_t axis = 0; axis < 6; ++axis) {
        if (axis < result.axes) result.axis_max[axis] = 65535;
        if (axis < result.axes)
            result.position[axis] = static_cast<std::uint32_t>(SDL_GetJoystickAxis(joystick, static_cast<int>(axis)) + 32768);
    }
    SDL_CloseJoystick(joystick);
    return result;
}


void Platform::sleep_ms(std::uint32_t milliseconds) { SDL_Delay(milliseconds); }

} // namespace supercan::engine
