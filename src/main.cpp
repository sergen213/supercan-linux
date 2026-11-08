// Native supercan starter: supercan.exe WinMain 00401000.
//   ev = engine_open(lpCmdLine, 0); [icon 105 -> WM_SETICON]; while (engine_frame()); engine_close();
#include "engine/engine.hpp"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>

int main(int argc, char** argv) {
    try {
        // lpCmdLine: the command line after the program name, words joined by spaces.
        std::string command;
        for (int i = 1; i < argc; ++i) {
            if (i > 1) command += ' ';
            command += argv[i];
        }
        // GetModuleFileNameA(NULL): the path the starter was launched as (not
        // symlink-resolved), so a native binary linked into the original Game
        // directory runs against that directory.
        std::filesystem::path module = argc > 0 && std::string(argv[0]).find('/') != std::string::npos
            ? std::filesystem::absolute(argv[0]) : std::filesystem::read_symlink("/proc/self/exe");
        supercan::engine::HostConfig config;
        config.exe_path = module.parent_path() / "supercan.exe";
        config.current_directory = std::filesystem::current_path();
        supercan::engine::Engine engine(config);
        engine.open(command, 0);
        // WinMain's LoadIconA(hInstance, 105) + WM_SETICON small/big: the resource is the
        // same 32x32 8bpp image as 32.ico, which 100374a0 already installed as the class
        // icon; WM_SETICON reaches DefWindowProc with no engine-state effect.
        while (engine.frame() != 0) {}
        return static_cast<int>(engine.close());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "supercan: %s\n", error.what());
        return 1;
    }
}
