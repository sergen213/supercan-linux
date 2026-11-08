#include "resource.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <map>
#include <utility>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace supercan {
namespace {
namespace fs = std::filesystem;
constexpr std::size_t limit = 512u * 1024u * 1024u;
[[noreturn]] void fail(const std::string& message) { throw std::runtime_error(message); }
[[noreturn]] void system_fail(const std::string& message) { fail(message + ": " + std::strerror(errno)); }
void require(bool condition, const char* reason) { if (!condition) fail(reason); }
std::uint32_t big32(std::span<const std::uint8_t> bytes, std::size_t offset) {
    require(offset <= bytes.size() && bytes.size() - offset >= 4, "truncated WRS integer");
    return (std::uint32_t(bytes[offset]) << 24) | (std::uint32_t(bytes[offset + 1]) << 16) |
           (std::uint32_t(bytes[offset + 2]) << 8) | bytes[offset + 3];
}
void member_name(std::string_view name) {
    require(!name.empty() && name.size() < 32 && name != "." && name != "..", "invalid WRS member name");
    for (const unsigned char c : name)
        require(c > 32 && c < 127 && std::string_view("/\\:\"<>|?*").find(static_cast<char>(c)) == std::string_view::npos,
                "unsafe WRS member name");
    require(name.back() != '.' && name.back() != ' ', "nonportable WRS member name");
}
ArchiveMember record(std::span<const std::uint8_t> bytes, std::uint8_t key, std::size_t offset) {
    require(bytes.size() == 40, "truncated WRS directory record");
    const auto end = std::find(bytes.begin(), bytes.begin() + 32, 0);
    require(end != bytes.begin() && end != bytes.begin() + 32, "missing WRS name terminator");
    require(std::all_of(end, bytes.begin() + 32, [](std::uint8_t c) { return c == 0; }), "nonzero WRS name padding");
    ArchiveMember result;
    result.name.reserve(static_cast<std::size_t>(end - bytes.begin()));
    for (auto it = bytes.begin(); it != end; ++it) result.name.push_back(static_cast<char>(*it ^ key));
    member_name(result.name);
    result.packed_size = big32(bytes, 32); result.decoded_size = big32(bytes, 36); result.offset = offset;
    require(result.packed_size > 0 && result.packed_size <= limit && result.decoded_size <= limit, "invalid WRS member size");
    return result;
}
unsigned char folded(unsigned char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}
struct NameLess {
    using is_transparent = void;
    bool operator()(std::string_view a, std::string_view b) const {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
            [](unsigned char left, unsigned char right) { return folded(left) < folded(right); });
    }
};
struct Fd {
    int value;
    explicit Fd(int fd) : value(fd) {}
    ~Fd() { if (value >= 0) ::close(value); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&& other) noexcept : value(std::exchange(other.value, -1)) {}
    Fd& operator=(Fd&& other) noexcept {
        if (this != &other) { if (value >= 0) ::close(value); value = std::exchange(other.value, -1); }
        return *this;
    }
};
fs::path absolute_path(const fs::path& path) {
    const auto full = fs::absolute(path);
    for (const auto& part : full) if (part == "..") fail("parent traversal is not accepted: " + path.string());
    require(full.native().find('\0') == std::string::npos, "NUL in asset path");
    return full.lexically_normal();
}
Fd open_relative(int root, const fs::path& path, int flags = O_RDONLY) {
    Fd directory(::fcntl(root, F_DUPFD_CLOEXEC, 0));
    if (directory.value < 0) system_fail("duplicate asset directory handle");
    bool opened = false;
    for (auto part = path.begin(); part != path.end(); ++part) {
        if (*part == "/" || *part == "." || part->empty()) continue;
        require(*part != "..", "parent traversal is not accepted");
        auto next = part; ++next;
        const int fd = ::openat(directory.value, part->c_str(), O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK |
            (next == path.end() ? flags : O_RDONLY | O_DIRECTORY));
        if (fd < 0) system_fail("open " + path.string());
        directory = Fd(fd); opened = true;
    }
    require(opened || (flags & O_DIRECTORY) != 0, "expected an asset file path");
    return directory;
}
Fd open_path(const fs::path& path, int flags = O_RDONLY) {
    Fd root(::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (root.value < 0) system_fail("open filesystem root");
    return open_relative(root.value, absolute_path(path).relative_path(), flags);
}
struct stat status(int fd) {
    struct stat result{};
    if (::fstat(fd, &result) != 0) system_fail("read asset metadata");
    return result;
}
bool same(const struct stat& a, const struct stat& b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_mode == b.st_mode && a.st_size == b.st_size &&
        a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec &&
        a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
}
std::size_t bounded_file(const struct stat& metadata, const std::string& origin) {
    if (!S_ISREG(metadata.st_mode) || metadata.st_size < 0 || static_cast<std::uint64_t>(metadata.st_size) > limit)
        fail("asset must be a regular file of at most 512 MiB: " + origin);
    return static_cast<std::size_t>(metadata.st_size);
}
void unchanged(int fd, const struct stat& metadata, const std::string& origin) {
    if (!same(metadata, status(fd))) fail("asset changed: " + origin);
}
std::vector<std::uint8_t> read_bytes(int fd, const struct stat& metadata, std::size_t offset,
                                     std::size_t count, const std::string& origin) {
    const auto size = bounded_file(metadata, origin);
    if (offset > size || count > size - offset) fail("asset read exceeds file: " + origin);
    unchanged(fd, metadata, origin);
    std::vector<std::uint8_t> bytes(count);
    std::size_t filled = 0;
    while (filled < count) {
        const auto n = ::pread(fd, bytes.data() + filled, count - filled, static_cast<off_t>(offset + filled));
        if (n < 0) { if (errno == EINTR) continue; system_fail("read " + origin); }
        if (n == 0) fail("asset truncated while reading: " + origin);
        filled += static_cast<std::size_t>(n);
    }
    unchanged(fd, metadata, origin);
    return bytes;
}
} // namespace

std::vector<std::uint8_t> decode_member(std::span<const std::uint8_t> packed, std::size_t decoded_size) {
    require(packed.size() <= limit && decoded_size <= limit, "LZSS size exceeds 512 MiB limit");
    std::array<std::uint8_t,4096> ring;
    std::fill_n(ring.begin(), 4078, std::uint8_t(' '));
    std::size_t cursor = 4078, pos = 0;
    std::vector<std::uint8_t> output; output.reserve(decoded_size);
    const auto append = [&](std::uint8_t value) {
        output.push_back(value); ring[cursor] = value; cursor = (cursor + 1) & 4095;
    };
    while (pos < packed.size()) {
        const auto flags = packed[pos++];
        for (unsigned bit = 0; bit < 8 && pos < packed.size(); ++bit) {
            if ((flags & (1u << bit)) != 0) {
                require(output.size() < decoded_size, "LZSS literal output overflow");
                append(packed[pos++]);
            } else {
                require(packed.size() - pos >= 2, "truncated LZSS pair");
                const auto low = packed[pos++], high = packed[pos++];
                const std::size_t source = low | ((high & 0xf0u) << 4);
                const std::size_t count = (high & 15u) + 3;
                require(count <= decoded_size - output.size(), "LZSS copy output overflow");
                for (std::size_t i = 0; i < count; ++i) {
                    const auto index = (source + i) & 4095;
                    require(index < 4078 || output.size() > index - 4078, "LZSS references unwritten engine dictionary tail");
                    append(ring[index]);
                }
            }
        }
    }
    require(output.size() == decoded_size, "LZSS output length mismatch");
    return output;
}

std::vector<ArchiveMember> inspect_archive(std::span<const std::uint8_t> bytes) {
    require(bytes.size() >= 8 && bytes.size() <= limit, "WRS archive size outside bounds");
    std::vector<ArchiveMember> members;
    if (std::memcmp(bytes.data(), "WRS4", 4) == 0) {
        const std::size_t directory = big32(bytes, 4);
        require(directory >= 8 && directory <= bytes.size() - 8, "WRS4 directory offset outside archive");
        const auto packed = big32(bytes, directory), decoded = big32(bytes, directory + 4);
        require(packed > 0 && packed == bytes.size() - directory - 8, "WRS4 directory extent does not end at EOF");
        require(decoded > 0 && decoded <= limit && decoded % 40 == 0, "invalid WRS4 directory size");
        const auto records = decode_member(bytes.subspan(directory + 8, packed), decoded);
        members.reserve(records.size() / 40);
        std::size_t offset = 8;
        for (std::size_t pos = 0; pos < records.size(); pos += 40) {
            auto member = record(std::span(records).subspan(pos, 40), 0xaa, offset);
            require(member.packed_size <= directory - offset, "WRS4 member overlaps directory");
            offset += member.packed_size; members.push_back(std::move(member));
        }
        require(offset == directory, "unaccounted WRS4 payload data or padding");
    } else if (std::memcmp(bytes.data(), "WRS3", 4) == 0) {
        std::size_t offset = 4;
        while (offset < bytes.size()) {
            require(bytes.size() - offset >= 40, "truncated WRS3 directory record");
            auto member = record(bytes.subspan(offset, 40), 0xb5, offset + 40);
            require(member.packed_size <= bytes.size() - member.offset, "WRS3 member exceeds archive");
            offset = member.offset + member.packed_size; members.push_back(std::move(member));
        }
    } else fail("not a WRS3/WRS4 resource archive");
    return members;
}

std::vector<std::uint8_t> read_asset_file(const fs::path& path) {
    const auto full = absolute_path(path);
    auto file = open_path(full);
    const auto metadata = status(file.value);
    auto bytes = read_bytes(file.value, metadata, 0, bounded_file(metadata, full.string()), full.string());
    auto current = open_path(full);
    if (!same(metadata, status(current.value))) fail("asset replaced while reading: " + full.string());
    return bytes;
}

struct Resources::State {
    struct Package {
        Fd file;                         // -1 for an in-memory archive
        struct stat metadata;
        std::string origin;
        std::vector<ArchiveMember> members;
        std::vector<std::uint8_t> memory;
    };
    std::vector<Package> packages;
    std::size_t entries{};
    struct Location { std::size_t package, member; };
    // Views remain valid: member vectors keep their buffers when packages grow.
    std::map<std::string_view, Location, NameLess> index;
    std::size_t add(Package package) {
        packages.push_back(std::move(package));
        const std::size_t number = packages.size() - 1;
        const auto& members = packages.back().members;
        for (std::size_t member = 0; member < members.size(); ++member)
            index.emplace(members[member].name, Location{number, member});
        entries += members.size();
        return entries;
    }
};
namespace {
std::vector<ArchiveMember> indexed(std::span<const std::uint8_t> bytes, const std::string& origin) {
    try { return inspect_archive(bytes); }
    catch (const std::runtime_error& error) { fail(origin + ": " + error.what()); }
}
} // namespace
Resources::Resources() : state_(std::make_unique<State>()) {}
Resources::Resources(const fs::path& root, std::span<const std::string_view> ordered_archive_stems)
    : state_(std::make_unique<State>()) {
    const auto full = absolute_path(root);
    auto directory = open_path(full / "Data", O_RDONLY | O_DIRECTORY);
    for (const auto stem : ordered_archive_stems) {
        member_name(stem);
        const std::string name = std::string(stem) + ".gen";
        const auto origin = (full / "Data" / name).string();
        auto file = open_relative(directory.value, name);
        const auto metadata = status(file.value);
        const auto bytes = read_bytes(file.value, metadata, 0, bounded_file(metadata, origin), origin);
        auto members = indexed(bytes, origin);
        auto current = open_relative(directory.value, name);
        if (!same(metadata, status(current.value))) fail("archive replaced while indexing: " + origin);
        state_->add({std::move(file), metadata, origin, std::move(members), {}});
    }
}
std::size_t Resources::add_file(const fs::path& path) {
    const auto full = absolute_path(path);
    auto file = open_path(full);
    const auto metadata = status(file.value);
    const auto bytes = read_bytes(file.value, metadata, 0, bounded_file(metadata, full.string()), full.string());
    auto members = indexed(bytes, full.string());
    auto current = open_path(full);
    if (!same(metadata, status(current.value))) fail("archive replaced while indexing: " + full.string());
    return state_->add({std::move(file), metadata, full.string(), std::move(members), {}});
}
std::size_t Resources::add_memory(std::string origin, std::vector<std::uint8_t> bytes) {
    auto members = indexed(bytes, origin);
    return state_->add({Fd(-1), {}, std::move(origin), std::move(members), std::move(bytes)});
}
std::size_t Resources::entry_count() const { return state_->entries; }
bool Resources::contains(std::string_view full_name) const { return state_->index.contains(full_name); }
Resources::~Resources() = default;
ResourceData Resources::get(std::string_view full_name) const {
    const auto found = state_->index.find(full_name);
    if (found == state_->index.end()) fail("resource not found in registered archives: " + std::string(full_name));
    const auto& package = state_->packages[found->second.package];
    const auto& member = package.members[found->second.member];
    const auto origin = package.origin + ':' + member.name;
    try {
        if (package.file.value < 0)
            return {origin, decode_member(std::span(package.memory).subspan(member.offset, member.packed_size), member.decoded_size)};
        const auto packed = read_bytes(package.file.value, package.metadata, member.offset, member.packed_size, origin);
        return {origin, decode_member(packed, member.decoded_size)};
    } catch (const std::runtime_error& error) { fail(origin + ": " + error.what()); }
}
} // namespace supercan
