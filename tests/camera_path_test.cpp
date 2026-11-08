#include "game/camera.hpp"

#include <array>
#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using Fields = std::vector<std::string>;
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
std::string text(const Fields& fields) {
    std::string result;
    for (const auto& field : fields) result += field + " \t\r\n";
    return result;
}
supercan::CameraPaths load(std::string_view input) {
    return supercan::load_camera_paths({reinterpret_cast<const std::uint8_t*>(input.data()), input.size()});
}
void rejects(std::string_view input, const char* message) {
    try { (void)load(input); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error(message);
}
Fields header() {
    Fields fields(20, "0");
    for (int path = 0; path < 10; ++path)
        fields.insert(fields.end(), {"-1", "0", "-1", "0"});
    return fields;
}
void sequence(Fields& fields, int first, int count) {
    for (int i = 0; i < count; ++i) fields.push_back(std::to_string(first + i));
}
Fields fixture() {
    auto fields = header();
    fields[0] = "2"; fields[1] = "1";
    fields[10] = "3"; fields[11] = "1"; fields[12] = "1";
    fields[21] = "-2.5"; fields[22] = "1"; fields[23] = "3.25";
    fields[24] = "0"; fields[25] = "-7"; fields[27] = "0.125";
    fields.insert(fields.end(), {"1.001", "-1.001", "0.0004765625", "-0.0004765625",
                                 "+1d2", "+2D-1", "-0", "0", "2"});
    sequence(fields, 201, 7); fields.insert(fields.end(), {"1", "1"});
    sequence(fields, 301, 33);
    sequence(fields, 401, 20);
    sequence(fields, 501, 7); fields.insert(fields.end(), {"0", "0"});
    sequence(fields, 601, 11);
    sequence(fields, 701, 10);
    sequence(fields, 801, 11); // A camera-only path is structurally valid.
    return fields;
}
void schema_and_ownership() {
    auto source = text(fixture());
    const auto paths = load(source);
    source.assign(source.size(), 'x');
    check(paths.size() == 10, "path count");
    check(paths[0].road.size() == 2 && paths[0].camera.size() == 3 && paths[0].ai.size() == 2,
          "unequal road/camera counts or AI count");
    check(paths[1].road.size() == 1 && paths[1].camera.size() == 1 && paths[1].ai.size() == 1,
          "second path body order");
    check(paths[2].road.empty() && paths[2].ai.empty() && paths[2].camera.size() == 1,
          "camera-only path rejected");
    for (std::size_t p = 3; p < paths.size(); ++p)
        check(paths[p].road.empty() && paths[p].camera.empty() && paths[p].ai.empty(), "empty path");
    check(paths[0].transitions == std::array<supercan::GameValue,4>{-1024,-2560,1024,3328},
          "transition order/raw truth values");
    check(paths[1].transitions == std::array<supercan::GameValue,4>{0,-7168,-1024,128},
          "transition sentinel/flags");
    constexpr std::array<supercan::GameValue,9> first = {1025,-1025,1,-1,102400,205,0,0,2048};
    check(paths[0].road[0] == first, "signed bias, exponent, plus or negative-zero conversion");
    for (int i = 0; i < 7; ++i)
        check(paths[0].road[1][i] == (201+i)*1024, "road width/preserved unused column");
    check(paths[0].road[1][7] == 1024 && paths[0].road[1][8] == 1024, "raw indices");
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 11; ++col)
            check(paths[0].camera[row][col] == (301+row*11+col)*1024, "camera width/unused columns");
    for (int row = 0; row < 2; ++row)
        for (int col = 0; col < 10; ++col)
            check(paths[0].ai[row][col] == (401+row*10+col)*1024, "AI width/authored fields 3..9");
    for (int col = 0; col < 11; ++col) {
        check(paths[1].camera[0][col] == (601+col)*1024, "next path camera ordering");
        check(paths[2].camera[0][col] == (801+col)*1024, "camera-only ordering");
    }
    for (int col = 0; col < 10; ++col)
        check(paths[1].ai[0][col] == (701+col)*1024, "next path AI ordering");
    const auto empty = load(text(header()));
    for (const auto& path : empty)
        check(path.road.empty() && path.camera.empty() && path.ai.empty(), "all-zero counts");
}
void numeric_boundaries() {
    struct Vector { const char* lexeme; supercan::GameValue expected; };
    constexpr std::array vectors = {
        Vector{"1.0004",1024}, Vector{"-1.0004",-1024},
        Vector{"1.0005",1025}, Vector{"-1.0005",-1025},
        Vector{"0.00047655",0}, Vector{"-0.00047655",0},
        Vector{"0.00047658",1}, Vector{"-0.00047658",-1},
        Vector{".5",512}, Vector{"-.5",-512}, Vector{"+1E-2",10},
        Vector{"+1e2",102400}, Vector{"1D+2",102400}, Vector{"1d-2",10},
        Vector{"-0",0}, Vector{"+0.0",0}, Vector{"2097151.875",2147483520},
        Vector{"1e-50",0}, Vector{"-1D-5000",0}, Vector{"0e5000",0},
        Vector{"-2097152",-2147483647-1}
    };
    for (const auto& vector : vectors) {
        auto fields = fixture(); fields[60] = vector.lexeme;
        check(load(text(fields))[0].road[0][0] == vector.expected, "literal binary32/bias vector");
    }
    // scanf whitespace directives consume zero or more ASCII whitespace characters.
    auto fields = header(); fields[21] = "1"; fields[22] = "-1";
    auto compact = text(fields);
    const auto at = compact.find("1 \t\r\n-1");
    check(at != std::string::npos, "adjacent-number fixture");
    compact.erase(at+1, 4);
    check(load(compact)[0].transitions[1] == 1024, "scanf adjacent signed fields");
}
void invalid_inputs() {
    const auto valid = fixture();
    constexpr std::array invalid_numbers = {"nan", "inf", "-infinity", "1e39", "-1e39",
        "2097152", "-2097152.25", "1e", "1D+", "+", "--1", "1x", "0x1p2", "~1"};
    for (const auto lexeme : invalid_numbers) {
        auto fields = valid; fields[60] = lexeme;
        rejects(text(fields), "invalid scalar accepted");
    }
    rejects("", "empty input accepted");
    rejects(" \t\r\n", "whitespace input accepted");
    auto short_header = header(); short_header.pop_back();
    rejects(text(short_header), "header EOF reused stale data");
    auto short_body = valid; short_body.pop_back();
    rejects(text(short_body), "body EOF reused stale data");
    rejects(text(valid)+"0", "extra numeric field accepted");
    rejects(text(valid)+"garbage", "extra text accepted");
    auto nul = text(valid); nul.insert(nul.size()/2, 1, '\0');
    rejects(nul, "embedded NUL accepted");
    nul = text(valid); nul.push_back('\0');
    rejects(nul, "trailing NUL accepted");
    rejects(text(valid)+"\b", "non-whitespace control accepted");
    for (const auto lexeme : {"-1", "0.5", "0.0001", "2097152", "2097151"}) {
        auto fields = header(); fields[0] = lexeme;
        rejects(text(fields), "negative/fractional/oversized road count accepted");
        fields = header(); fields[10] = lexeme;
        rejects(text(fields), "negative/fractional/oversized camera count accepted");
    }
    for (const auto index : {20u,22u})
        for (const auto lexeme : {"-2", "10", "0.5", "0.0001"}) {
            auto fields = valid; fields[index] = lexeme;
            rejects(text(fields), "invalid transition path accepted");
        }
    for (const auto lexeme : {"-1", "2", "0.5", "0.0001"}) {
        auto fields = valid; fields[67] = lexeme;
        rejects(text(fields), "invalid road-group cursor accepted");
    }
    for (const auto lexeme : {"-1", "3", "0.5", "0.0001"}) {
        auto fields = valid; fields[68] = lexeme;
        rejects(text(fields), "invalid camera-key index accepted");
    }
    auto no_camera = header(); no_camera[0] = "1";
    sequence(no_camera, 1, 7); no_camera.insert(no_camera.end(), {"0", "0"});
    sequence(no_camera, 1, 10);
    rejects(text(no_camera), "road referencing an empty camera table accepted");
}
} // namespace

int main() {
    try {
        schema_and_ownership();
        numeric_boundaries();
        invalid_inputs();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
