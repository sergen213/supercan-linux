#include "engine/engine.hpp"
#include "engine/startup.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

using namespace supercan;
using namespace supercan::engine;
namespace {
void check(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}

struct Log {
    std::vector<std::string> errors, status, paths;
    ScriptServices services() {
        return {[this](const char* m, const char* d, const char* e) {
                    errors.push_back(std::string(m ? m : "") + "|" + (d ? d : "") + "|" + (e ? e : ""));
                },
                [this](const std::string& s) { status.push_back(s); },
                [this](const std::string& s) { paths.push_back(s); }, {}};
    }
};

void interpreter() {
    ScriptCells cells;
    Log log;
    std::vector<std::string> registered;
    auto services = log.services();
    services.register_archive = [&](const std::string& name) { registered.push_back(name); };
    check(cells.defines.define("A", "A", 3) == 0, "command-line define");
    check(cells.defines.define("a", "other", 0) == 0 && cells.defines.find("a")->value == "A",
          "command-line define is locked against redefinition");
    interpret_wdl("// comment\nRESOURCE \"x\\\\one.gen\";\n"
                  "ifdef A; ifndef B; RESOURCE \"two\"; ifelse; RESOURCE \"no\"; endif; ifelse; RESOURCE \"no2\"; endif;\n"
                  "/* block ; */ DEFINE B; ifdef b; RESOURCE \"three\"; endif; UNDEF B; ifdef B; RESOURCE \"no3\"; endif;\n"
                  "ifdef Z; unknownword {;} endif;\n"
                  "DEFINE R, RESOURCE; R \"four\";\n",
                  0, cells, services);
    check(log.errors.empty(), "authored WDL raised an error");
    check((registered == std::vector<std::string>{"x\\one.gen", "two", "three", "four"}), "authored RESOURCE order");
    interpret_wdl("NOPE;", 0, cells, services);
    check(cells.error_count == 0 && log.errors.size() == 1 && log.errors[0].starts_with("Keyword unknown|NOPE"),
          "unknown keyword reports through 1001cae0");
    ScriptCells unbalanced;
    Log second;
    interpret_wdl("ifdef X; RESOURCE \"a\";", 0, unbalanced, second.services());
    check(second.errors.size() == 1 && second.errors[0] == "Bad or missing parameter|ifdef|", "unterminated ifdef");
    bool threw = false;
    try { interpret_wdl("{ x; }", 0, unbalanced, second.services()); }
    catch (const std::runtime_error& error) { threw = std::string(error.what()).find("10024e80") != std::string::npos; }
    check(threw, "brace blocks are an explicit unported boundary");
}

void command_line() {
    CommandLineCells out;
    ScriptCells cells;
    parse_command_line("-diag -nx 64 -d FOO=bar -mon 0 \"my game\" -nj", out, cells);
    check(out.diagnostics == 1 && out.nexus_mb == 64 && out.monitor == 0, "options");
    check(out.app_file == "MY GAME", "quoted application file, uppercased");
    check(out.joystick == 0 && out.input_devices == 0x1, "-NJ after the file name is still an option");
    check(cells.defines.find("FOO") && cells.defines.find("FOO")->value == "bar", "-d name=value");
}

constexpr std::array<std::string_view, 16> stems{
    "editor_v0", "doku_tg", "doku_mg", "update_v0", "doku_pfg", "doku_pf1", "doku_pg", "model_v0",
    "ses_v0", "harita_v0", "video_p0", "shader_fs", "shader_f3", "doku_p1", "doku_t2", "doku_m2"};

std::vector<std::string> register_with(StartupResources& resources, const EngineImage& image,
                                       const std::filesystem::path& root, std::string_view command) {
    CommandLineCells options;
    ScriptCells cells;
    Log log;
    parse_command_line(command, options, cells);
    register_embedded_archive(resources, image);
    const int result = load_wdl_resources(resources, root, "SUPERCAN.WDL", cells, log.services());
    check(result >= 0 && log.errors.empty() && cells.error_count == 0, "original supercan.wdl failed");
    std::vector<std::string> names;
    std::size_t previous = 0;
    for (const auto& archive : resources.archives) {
        check(archive.entries > previous, "1022838c grows with every registration");
        previous = archive.entries;
        names.push_back(archive.name);
    }
    check(names.at(0).starts_with("WRS3"), "embedded acknex WRS3 is registered first");
    names.erase(names.begin());
    return names;
}

void registration(const std::filesystem::path& root) {
    const EngineImage image(root / "acknex.dll");
    StartupResources chosen;
    // Launcher arguments are unknown (encrypted AutoPlay project); these defines are
    // authored inputs selecting the branch the asset tests have always used.
    const auto names = register_with(chosen, image, root, "-d defGKT_1 -d defGSQ_3 -d defGTQ_2");
    check(names.size() == stems.size(), "registered archive count");
    for (std::size_t i = 0; i < stems.size(); ++i)
        check(names[i] == "Data\\" + std::string(stems[i]) + ".gen", "archive " + std::to_string(i) + ": " + names[i]);
    const Resources legacy(root, stems);
    for (const char* member : {"menu.wmb", "orman.wmb", "fish.mdl", "g_tunel5_6x.mdl", "MENU_SUPERCAN.MDL",
                               "AGAC_MESE_GOV.MDL", "ZBD_KAFA.MDL"})
        check(chosen.resources.get(member).bytes == legacy.get(member).bytes, std::string("member resolves alike: ") + member);
    check(chosen.resources.get("ackfont.pcx").bytes.size() == 21713, "embedded ackfont.pcx resolves");
    EngineCore loader_core;
    loader_core.work_dir = root;
    FileLoader loader(loader_core, chosen);
    const auto embedded_font = loader.load("ackfont.pcx", 1);
    check(embedded_font.has_value(), "embedded font resolves through FileLoader");
    Bmap decoded_font;
    check(bmap_load(loader_core, decoded_font, "ackfont.pcx", 0, 0, 0, 0, loader) == 0, "embedded font PCX decodes");
    StartupResources plain;
    const auto defaults = register_with(plain, image, root, "");
    const std::vector<std::string> expected{
        "Data\\editor_v0.gen", "Data\\doku_tg.gen", "Data\\doku_mg.gen", "Data\\update_v0.gen", "Data\\doku_pg.gen",
        "Data\\model_v0.gen", "Data\\ses_v0.gen", "Data\\harita_v0.gen", "Data\\video_p0.gen", "Data\\shader_fs.gen",
        "Data\\shader_f1.gen", "Data\\doku_p1.gen", "Data\\doku_t0.gen", "Data\\doku_m0.gen"};
    check(defaults == expected, "empty command line selects the undefined WDL branch");
}

void host_startup(const std::filesystem::path& root) {
    if (std::getenv("DISPLAY") == nullptr && std::getenv("WAYLAND_DISPLAY") == nullptr)
        ::setenv("SDL_VIDEODRIVER", "offscreen", 0);
    HostConfig config;
    config.exe_path = root / "supercan.exe";
    config.current_directory = root;
    Engine engine(config);
    std::string boundary;
    try { check(engine.open("-d defGKT_1 -d defGSQ_3 -d defGTQ_2", 0) == 0x1020bbc0,
                 "engine_open/start_application completed"); }
    catch (const std::runtime_error& error) { boundary = error.what(); }
    check(boundary.empty(), "unexpected startup error: " + boundary);
    // engine_open/start_application state reached before that boundary.
    check(engine.core().edition == 5 && engine.core().runtime_caps() == 0x07f7fbd6u, "Pro edition cells (10019790)");
    check(engine.core().exe_name == "SUPERCAN" && engine.core().app_file == "SUPERCAN.EXE", "application classification");
    check(engine.core().app_flags == 0x102u, "compiled lite-C mode flags (1022af98)");
    check(std::string(engine.core().author.data()) == "Yasin Demirden", "author decode (1002ac50)");
    check(engine.core().checksum == engine.core().checksum_stored && engine.core().checksum != 0,
          "acknex.dll self-checksum matches 101e4298");
    check(engine.script().present && engine.script().declared_size == 0xa27000u, "compiled image decoded (10010890)");
    check(engine.registry().size() == 857, "native script registry function count");
    check(engine.bmaps().default_font && engine.bmaps().default_sprite && engine.bmaps().default_font_bmap,
          "default font/sprite loaded through PCX bmap_load (10011bf0)");
    check(engine.state().vars["MAX_ENTITIES"].x() == 0xfa000, "MAX_ENTITIES = nexus 40 * 0x6400");
    check(engine.state().vars["edition"].x() == 0x1000, "edition var = (5<<10)-0x400");
    check(engine.state().vars["sys_winversion"].x() == 0x1800, "sys_winversion = 6<<10");
    check(engine.state().vars["run_mode"].x() == 0x2400, "run_mode after successful metadata link");
    check(engine.state().vars.size() == 313 && engine.state().vars.alias_count() == 295, "10028650 registry rows");
    check(engine.state().metadata_objects.size() == 820, "all compiled metadata objects initialized");
    const auto* first_bitmap = dynamic_cast<const Bmap*>(engine.state().metadata_objects.front().object);
    check(first_bitmap && first_bitmap->width > 0 && first_bitmap->height > 0 && !first_bitmap->pixels.empty(),
          "first BMAP allocation/parse loads AI_path_tex.tga");
    std::size_t main_index = engine.registry().size();
    for (std::size_t i = 0; i < engine.registry().size(); ++i)
        if (engine.registry().at(i).name == "main") main_index = i;
    check(main_index < engine.registry().size(), "registry contains main");
    std::string main_boundary;
    try { static_cast<void>(engine.frame()); }
    catch (const std::runtime_error& error) { main_boundary = error.what(); }
    check(main_boundary.starts_with("1004cdb0"),
          "first frame executes main and reaches particle update, got: " + (main_boundary.empty() ? "<no error>" : main_boundary));
    check(engine.core().frame_index == 1, "main/startup completed before first particle update");
    engine.close();
}
} // namespace

int main(int argc, char** argv) try {
    interpreter();
    command_line();
    if (argc != 2) { std::puts("engine_startup: interpreter checks only (no Game root)"); return 77; }
    const std::filesystem::path root = argv[1];
    registration(root);
    host_startup(root);
    std::puts("engine_startup: interpreter, registration, metadata and first-frame boundary verified");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "engine_startup: %s\n", error.what());
    return 1;
}
