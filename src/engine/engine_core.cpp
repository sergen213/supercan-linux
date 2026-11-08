#include "engine/engine_core.hpp"

#include <cstdarg>
#include <stdexcept>
#include <string>

namespace supercan::engine {
namespace {
std::string vformat(const char* format, std::va_list arguments) {
    std::va_list copy;
    va_copy(copy, arguments);
    const int length = std::vsnprintf(nullptr, 0, format, copy);
    va_end(copy);
    if (length < 0) throw std::runtime_error("engine status formatting failed");
    std::string text(static_cast<std::size_t>(length) + 1, '\0');
    std::vsnprintf(text.data(), text.size(), format, arguments);
    text.pop_back();
    return text;
}
} // namespace

void EngineCore::log_printf(const char* format, ...) {
    if (!log) return;
    std::va_list arguments;
    va_start(arguments, format);
    const int written = std::vfprintf(log, format, arguments);
    va_end(arguments);
    if (written < 0 || std::fflush(log) != 0) throw std::runtime_error("10019520: log write failed");
}

void EngineCore::status(const char* format, ...) {
    std::va_list arguments;
    va_start(arguments, format);
    status_text = vformat(format, arguments); // vsprintf into 1022a660
    va_end(arguments);
    // 1003d030: SendMessage 0x1516 unless af94&0x4000 or (afe0 && log); the start
    // window forwards it to its text control (none in the shipped WDF).
    if ((window_flags & 0x4000u) == 0 && !(options.no_video_window != 0 && log != nullptr) && status_observer)
        status_observer(status_text);
    log_printf("%s", status_text.c_str());
}

bool EngineCore::script_error(const char* category, const char* a2, const char* a3, const char* a4, const char* a5) {
    if (window_flags & 8u) return false;                  // 1001cae0: running engine suppresses
    if (error_once == 0) { error_once = 1; return false; } // one-shot swallow
    if (error_line >= 0) {
        if (error_line == last_error_line) return false;
        last_error_line = error_line;
    }
    ++script.error_count;                                 // 1001cb8d
    if (startup_print != 0 && options.error_limit > 0 &&
        static_cast<std::int64_t>(script.error_count) >=
            static_cast<std::int64_t>(error_window) + options.error_limit)
        throw std::runtime_error("1001cae0: error-limit key wait (1003cf80) is not ported");
    const auto text = [](const char* value) { return value ? value : ""; };
    const std::string message = "\n" + script_file + " (" + text(a5) + "): " + (category ? category : "Warning") +
                                " " + text(a2) + " " + text(a3) + " " + text(a4) + " \n";
    if (startup_print != 0) status("%s", message.c_str());
    else throw std::runtime_error("1001cae0: runtime MessageBeep error path is not ported: " + message);
    return true;
}

ScriptServices core_script_services(EngineCore& core) {
    ScriptServices services;
    services.error = [&core](const char* message, const char* detail, const char* extra) {
        core.script_error(message, detail, nullptr, extra);
    };
    services.status = [&core](const std::string& text) { core.status("%s", text.c_str()); };
    return services;
}
} // namespace supercan::engine
