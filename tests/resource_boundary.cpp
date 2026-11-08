#include "resource.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using Bytes = std::vector<std::uint8_t>;
void require(bool value, std::string_view reason) {
    if (!value) throw std::runtime_error(std::string(reason));
}
template<class F> void rejects(F&& operation, std::string_view reason) {
    try { operation(); } catch (const std::runtime_error&) { return; }
    throw std::runtime_error("accepted invalid input: " + std::string(reason));
}
void big32(Bytes& bytes, std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) bytes.at(offset + i) = static_cast<std::uint8_t>(value >> ((3 - i) * 8));
}
Bytes literals(const Bytes& bytes) {
    Bytes packed;
    for (std::size_t i = 0; i < bytes.size(); i += 8) {
        const auto count = std::min<std::size_t>(8, bytes.size() - i);
        packed.push_back(static_cast<std::uint8_t>((1u << count) - 1));
        packed.insert(packed.end(), bytes.begin() + i, bytes.begin() + i + count);
    }
    return packed;
}
Bytes row(std::string_view name, std::uint8_t key, const Bytes& packed, std::uint32_t decoded) {
    require(!name.empty() && name.size() < 32, "fixture name length");
    Bytes bytes(40);
    for (std::size_t i = 0; i < name.size(); ++i) bytes[i] = static_cast<std::uint8_t>(name[i]) ^ key;
    big32(bytes, 32, static_cast<std::uint32_t>(packed.size())); big32(bytes, 36, decoded);
    return bytes;
}
Bytes wrs3(std::string_view name, const Bytes& data) {
    const auto packed = literals(data);
    Bytes bytes{'W','R','S','3'};
    const auto record = row(name, 0xb5, packed, static_cast<std::uint32_t>(data.size()));
    bytes.insert(bytes.end(), record.begin(), record.end()); bytes.insert(bytes.end(), packed.begin(), packed.end());
    return bytes;
}
Bytes wrs4(std::string_view name, const Bytes& data) {
    const auto packed = literals(data);
    const auto directory = literals(row(name, 0xaa, packed, static_cast<std::uint32_t>(data.size())));
    Bytes bytes{'W','R','S','4',0,0,0,0}; bytes.insert(bytes.end(), packed.begin(), packed.end());
    const auto offset = bytes.size(); big32(bytes, 4, static_cast<std::uint32_t>(offset));
    bytes.resize(offset + 8); big32(bytes, offset, static_cast<std::uint32_t>(directory.size())); big32(bytes, offset + 4, 40);
    bytes.insert(bytes.end(), directory.begin(), directory.end()); return bytes;
}
void compression() {
    require(supercan::decode_member(Bytes{0,0,0}, 3) == Bytes(3, ' '), "initial dictionary must be spaces, not zero");
    require(supercan::decode_member(Bytes{1,'x',0xee,0xf0}, 4) == Bytes(4, 'x'), "overlapping copy from written ring tail");
    Bytes wrap{0xff,1,2,3,4,5,6,7,8,0xff,9,10,11,12,13,14,15,16,3,17,18,0xfe,0xf0};
    Bytes expected; for (unsigned i = 1; i <= 18; ++i) expected.push_back(static_cast<std::uint8_t>(i));
    expected.insert(expected.end(), {17,18,17});
    require(supercan::decode_member(wrap, 21) == expected, "copy must wrap around dictionary");
    rejects([] { supercan::decode_member(Bytes{0,0xee,0xf0}, 3); }, "unwritten engine tail");
    rejects([] { supercan::decode_member(Bytes{0,0}, 3); }, "truncated pair");
    rejects([] { supercan::decode_member(Bytes{1}, 1); }, "missing literal");
    rejects([] { supercan::decode_member(Bytes{1,'a'}, 2); }, "short output");
    rejects([] { supercan::decode_member(Bytes{0,0,0}, 2); }, "copy overrun");
    rejects([] { supercan::decode_member(Bytes{3,'a','b'}, 1); }, "literal overrun");
    rejects([] { supercan::decode_member(Bytes{}, 512u * 1024u * 1024u + 1u); }, "decoded size bound");
    require(supercan::decode_member(Bytes{}, 0).empty(), "empty stream");
}
void tables() {
    for (const auto& bytes : {wrs3("MiXeD.MDL", Bytes{'a','b'}), wrs4("MiXeD.MDL", Bytes{'a','b'})}) {
        const auto members = supercan::inspect_archive(bytes);
        require(members.size() == 1 && members[0].name == "MiXeD.MDL" && members[0].decoded_size == 2 && members[0].packed_size == 3,
                "exact original archive metadata");
        const auto& member = members[0];
        require(supercan::decode_member(std::span(bytes).subspan(member.offset, member.packed_size), member.decoded_size) == Bytes({'a','b'}), "member extent");
    }
    rejects([] { supercan::inspect_archive(Bytes{'W','R','S'}); }, "short magic");
    rejects([] { supercan::inspect_archive(Bytes{'W','R','S','2',0,0,0,0}); }, "unsupported format");
    auto three = wrs3("test.mdl", Bytes{'x'});
    auto bad = three; bad.resize(43); rejects([&] { supercan::inspect_archive(bad); }, "truncated row");
    bad = three; bad.pop_back(); rejects([&] { supercan::inspect_archive(bad); }, "payload overrun");
    bad = three; bad[4 + 9] = 1; rejects([&] { supercan::inspect_archive(bad); }, "nonzero name padding");
    bad = three; std::fill(bad.begin() + 4, bad.begin() + 36, 'a'); rejects([&] { supercan::inspect_archive(bad); }, "unterminated name");
    bad = three; big32(bad, 36, 0); rejects([&] { supercan::inspect_archive(bad); }, "zero packed payload");
    bad = three; big32(bad, 40, 0xffffffff); rejects([&] { supercan::inspect_archive(bad); }, "unbounded decoded payload");
    rejects([] { supercan::inspect_archive(wrs3("../x", Bytes{'x'})); }, "unsafe table name");
    auto four = wrs4("test.mdl", Bytes{'x'});
    bad = four; big32(bad, 4, 7); rejects([&] { supercan::inspect_archive(bad); }, "bad table offset");
    bad = four; bad.pop_back(); rejects([&] { supercan::inspect_archive(bad); }, "truncated table");
    bad = four; bad.push_back(0); rejects([&] { supercan::inspect_archive(bad); }, "trailing archive bytes");
    const std::size_t directory = 10;
    bad = four; big32(bad, directory + 4, 41); rejects([&] { supercan::inspect_archive(bad); }, "partial table row");
    bad = four; big32(bad, directory + 4, 80); rejects([&] { supercan::inspect_archive(bad); }, "decoded table mismatch");
    bad = four; big32(bad, directory + 4, 0xffffffff); rejects([&] { supercan::inspect_archive(bad); }, "directory allocation bound");
    bad = four; bad.resize(directory + 11); big32(bad, directory, 3);
    bad[directory + 8] = 0; bad[directory + 9] = 0xee; bad[directory + 10] = 0xf0;
    rejects([&] { supercan::inspect_archive(bad); }, "directory references unwritten tail");
    bad = four; big32(bad, directory + 8 + 37, 3); rejects([&] { supercan::inspect_archive(bad); }, "payload overlaps table");
    bad = four; big32(bad, directory + 8 + 37, 1); rejects([&] { supercan::inspect_archive(bad); }, "unaccounted payload padding");
}
struct Fixture {
    std::filesystem::path root = std::filesystem::temp_directory_path() /
        ("supercan-resources-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Fixture() { std::filesystem::create_directories(root / "Data"); }
    ~Fixture() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    void put(std::string_view name, const Bytes& bytes) {
        std::ofstream stream(root / std::string(name), std::ios::binary);
        stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        stream.close(); require(bool(stream), "fixture write");
    }
};
void lookup() {
    Fixture fixture;
    fixture.put("Data/first.gen", wrs4("Original.MDL", Bytes{'1'}));
    fixture.put("Data/second.gen", wrs3("ORIGINAL.mdl", Bytes{'2'}));
    const std::array<std::string_view,2> stems{"first", "second"};
    supercan::Resources resources(fixture.root, stems);
    const auto first = resources.get("oRiGiNaL.mDl");
    require(first.bytes == Bytes{'1'} && first.origin.ends_with("/Data/first.gen:Original.MDL"), "first archive and canonical original identity");
    require(resources.get("Original.MDL").origin == first.origin, "lookup case cannot alter origin");
    rejects([&] { resources.get("Original"); }, "no extension repair");
    rejects([&] { resources.get("Original.MDL.extra"); }, "no prefix lookup");
    fixture.put("Original.MDL", Bytes{'z'});
    fixture.put("Loose.MDL", Bytes{'z'});
    rejects([&] { resources.get("Loose.MDL"); }, "no loose-root fallback");
    require(resources.get("Original.MDL").bytes == Bytes{'1'}, "loose file cannot override ordered package");
    rejects([&] { resources.get("missing.mdl"); }, "missing member");
    rejects([&] { resources.get("../Original.MDL"); }, "keys do not become paths");
    const std::array<std::string_view,1> missing{"missing"};
    rejects([&] { supercan::Resources absent(fixture.root, missing); }, "missing archive");
    rejects([&] { supercan::Resources absent(fixture.root / "Data", stems); }, "Data directory is not a root alias");
    std::filesystem::create_directory_symlink(fixture.root, fixture.root / "root-link");
    rejects([&] { supercan::Resources absent(fixture.root / "root-link", stems); }, "nofollow ancestor");
    const std::array<std::string_view,1> unsafe{"../first"};
    rejects([&] { supercan::Resources absent(fixture.root, unsafe); }, "unsafe archive stem");
    std::filesystem::create_symlink("first.gen", fixture.root / "Data/link.gen");
    const std::array<std::string_view,1> link{"link"};
    rejects([&] { supercan::Resources absent(fixture.root, link); }, "nofollow archive");
    require(supercan::read_asset_file(fixture.root / "Data/first.gen") == wrs4("Original.MDL", Bytes{'1'}), "bounded explicit binary read");
    rejects([&] { supercan::read_asset_file(fixture.root / "Data/link.gen"); }, "nofollow explicit read");
    std::filesystem::rename(fixture.root / "Data/first.gen", fixture.root / "Data/old.gen");
    fixture.put("Data/first.gen", wrs4("Original.MDL", Bytes{'9'}));
    try { require(resources.get("original.mdl").bytes == Bytes{'1'}, "retained descriptor cannot read substituted path"); }
    catch (const std::runtime_error& error) {
        require(std::string_view(error.what()).find("changed") != std::string_view::npos, "only explicit source-change rejection allowed");
    }
    supercan::Resources replaced(fixture.root, stems);
    fixture.put("Data/first.gen", wrs4("Original.MDL", Bytes{'8'}));
    rejects([&] { replaced.get("original.mdl"); }, "same-inode archive mutation");
    auto duplicates = wrs3("FIRST.mdl", Bytes{'a'});
    const auto later = wrs3("first.MDL", Bytes{'b'});
    duplicates.insert(duplicates.end(), later.begin() + 4, later.end());
    fixture.put("Data/duplicate.gen", duplicates);
    const std::array<std::string_view,1> duplicate_stem{"duplicate"};
    require(supercan::Resources(fixture.root, duplicate_stem).get("first.mdl").bytes == Bytes{'a'}, "first matching row wins");
}
} // namespace
int main() {
    try { compression(); tables(); lookup(); std::cout << "resource boundaries passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
