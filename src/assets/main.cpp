#include "resource.hpp"
#include "../game/save.hpp"

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <fcntl.h>
#include <linux/fs.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
namespace fs = std::filesystem;
namespace {
constexpr std::string_view main_hash = "aa91bd3b6d5ef81d82e4748c14e18a260e6090998b1ad3698dbd7a34ebb0c3b4";
constexpr std::string_view inno_signature = "Inno Setup Setup Data (5.5.7)";
constexpr std::string_view setup_hash = "68261336f62416224acf9de74d34a9f6593e35d69155094f4c337b12a4c0c6a5";

[[noreturn]] void fail(const std::string& message) { throw std::runtime_error(message); }
[[noreturn]] void system_fail(const std::string& operation) {
    fail(operation + ": " + std::strerror(errno));
}
struct Fd {
    int value = -1;
    explicit Fd(int fd) : value(fd) {}
    ~Fd() { if (value >= 0) ::close(value); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&& other) noexcept : value(other.value) { other.value = -1; }
    Fd& operator=(Fd&& other) noexcept {
        if (this != &other) {
            if (value >= 0) ::close(value);
            value = other.value;
            other.value = -1;
        }
        return *this;
    }
};
std::string lower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}
void portable_path(std::string_view name) {
    if (name.empty() || name.front() == '/' || name.back() == '/') fail("unsafe relative path: " + std::string(name));
    std::size_t begin = 0;
    while (begin < name.size()) {
        const auto end = name.find('/', begin);
        const auto part = name.substr(begin, end == name.npos ? name.size() - begin : end - begin);
        if (part.empty() || part == "." || part == ".." || part.back() == '.' || part.back() == ' ')
            fail("unsafe path component: " + std::string(name));
        for (const unsigned char c : part)
            if (c < 32 || c > 126 || std::string_view("\\:*?\"<>|").find(static_cast<char>(c)) != std::string_view::npos)
                fail("nonportable path: " + std::string(name));
        const std::string base = lower(std::string(part.substr(0, part.find('.'))));
        if (base == "con" || base == "prn" || base == "aux" || base == "nul" ||
            (base.size() == 4 && (base.starts_with("com") || base.starts_with("lpt")) && base[3] >= '1' && base[3] <= '9'))
            fail("reserved path component: " + std::string(name));
        if (end == name.npos) break;
        begin = end + 1;
    }
}
fs::path safe_absolute(const fs::path& path) {
    const fs::path full = fs::absolute(path);
    for (const auto& part : full) if (part == "..") fail("parent traversal is not accepted: " + path.string());
    return full.lexically_normal();
}
Fd open_relative(int root, const fs::path& path, int flags = O_RDONLY, mode_t mode = 0) {
    Fd directory(::fcntl(root, F_DUPFD_CLOEXEC, 0));
    if (directory.value < 0) system_fail("duplicate directory handle");
    bool opened = false;
    for (auto part = path.begin(); part != path.end(); ++part) {
        if (*part == "/" || *part == "." || part->empty()) continue;
        if (*part == "..") fail("parent traversal is not accepted");
        auto next_part = part;
        ++next_part;
        const int next = ::openat(directory.value, part->c_str(),
            O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | (next_part == path.end() ? flags : O_RDONLY | O_DIRECTORY), mode);
        if (next < 0) system_fail("open " + path.string());
        directory = Fd(next);
        opened = true;
    }
    if (!opened && (flags & O_DIRECTORY) == 0) fail("expected a file path");
    return directory;
}
Fd open_path(const fs::path& path, int flags = O_RDONLY, mode_t mode = 0) {
    Fd root(::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (root.value < 0) system_fail("open filesystem root");
    return open_relative(root.value, safe_absolute(path).relative_path(), flags, mode);
}
struct stat status(int fd) {
    struct stat result{};
    if (::fstat(fd, &result) != 0) system_fail("read file metadata");
    return result;
}
bool same(const struct stat& a, const struct stat& b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_mode == b.st_mode &&
        a.st_size == b.st_size && a.st_mtim.tv_sec == b.st_mtim.tv_sec &&
        a.st_mtim.tv_nsec == b.st_mtim.tv_nsec && a.st_ctim.tv_sec == b.st_ctim.tv_sec &&
        a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
}
std::string hex(std::span<const unsigned char> bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result(bytes.size() * 2, '0');
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        result[i * 2] = digits[bytes[i] >> 4];
        result[i * 2 + 1] = digits[bytes[i] & 15];
    }
    return result;
}
void write_all(int fd, const char* data, std::size_t size) {
    while (size != 0) {
        const ssize_t written = ::write(fd, data, size);
        if (written < 0) { if (errno == EINTR) continue; system_fail("write file"); }
        if (written == 0) fail("zero-byte write");
        data += written;
        size -= static_cast<std::size_t>(written);
    }
}
struct Identity {
    std::string sha256;
    struct stat metadata{};
    std::array<unsigned char, 16> header{};
    std::size_t header_size = 0;
    bool inno = false;
};
Identity hash_file(int root, const std::string& name, int output = -1) {
    Fd file = open_relative(root, name);
    Identity result;
    result.metadata = status(file.value);
    if (!S_ISREG(result.metadata.st_mode)) fail("not a regular file: " + name);
    auto context = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!context || EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr) != 1) fail("SHA256 initialization failed");
    std::array<char, 128 * 1024> buffer;
    std::string carry;
    std::uint64_t total = 0;
    for (;;) {
        const ssize_t count = ::read(file.value, buffer.data(), buffer.size());
        if (count < 0) { if (errno == EINTR) continue; system_fail("read " + name); }
        if (count == 0) break;
        const std::size_t size = static_cast<std::size_t>(count);
        if (total == 0) {
            result.header_size = std::min(size, result.header.size());
            std::memcpy(result.header.data(), buffer.data(), result.header_size);
        }
        if (!result.inno && result.header_size >= 2 && result.header[0] == 'M' && result.header[1] == 'Z') {
            const std::string_view block(buffer.data(), size);
            if (block.find(inno_signature) != block.npos) result.inno = true;
            if (!carry.empty()) {
                carry.append(buffer.data(), std::min(size, inno_signature.size()));
                if (carry.find(inno_signature) != carry.npos) result.inno = true;
            }
            carry.assign(buffer.data() + size - std::min(size, inno_signature.size() - 1), std::min(size, inno_signature.size() - 1));
        }
        if (EVP_DigestUpdate(context.get(), buffer.data(), size) != 1) fail("SHA256 update failed");
        if (output >= 0) write_all(output, buffer.data(), size);
        total += size;
    }
    if (!same(result.metadata, status(file.value)) || total != static_cast<std::uint64_t>(result.metadata.st_size))
        fail("file changed while reading: " + name);
    Fd current = open_relative(root, name);
    if (!same(result.metadata, status(current.value))) fail("file replaced while reading: " + name);
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int length = 0;
    if (EVP_DigestFinal_ex(context.get(), digest.data(), &length) != 1 || length != 32) fail("SHA256 finalization failed");
    result.sha256 = hex(std::span(digest.data(), length));
    return result;
}
using Manifest = std::map<std::string, std::string>;
using Inventory = std::map<std::string, Identity>;
void collision(std::set<std::string>& names, const std::string& name) {
    portable_path(name);
    if (!names.insert(lower(name)).second) fail("duplicate/case-colliding path: " + name);
}
fs::path descriptor_path(int fd) {
    return fs::path("/proc/self/fd") / std::to_string(fd);
}
std::set<std::string> file_names(int root_fd) {
    const fs::path root = descriptor_path(root_fd);
    const auto before = status(root_fd);
    std::set<std::string> files, folded;
    for (const auto& item : fs::recursive_directory_iterator(root)) {
        const auto kind = item.symlink_status();
        const std::string relative = item.path().lexically_relative(root).generic_string();
        collision(folded, relative);
        if (fs::is_symlink(kind)) fail("symlink rejected: " + relative);
        if (fs::is_regular_file(kind)) files.insert(relative);
        else if (!fs::is_directory(kind)) fail("special file rejected: " + relative);
        Fd checked = open_relative(root_fd, relative, O_RDONLY | (fs::is_directory(kind) ? O_DIRECTORY : 0));
        if ((S_ISDIR(status(checked.value).st_mode)) != fs::is_directory(kind)) fail("entry changed during enumeration: " + relative);
    }
    if (!same(before, status(root_fd))) fail("directory changed during enumeration");
    return files;
}
void unchanged(int root_fd, const Inventory& inventory) {
    std::set<std::string> expected;
    for (const auto& [name, identity] : inventory) {
        expected.insert(name);
        Fd current = open_relative(root_fd, name);
        if (!same(identity.metadata, status(current.value))) fail("source changed: " + name);
    }
    if (file_names(root_fd) != expected) fail("source file list changed");
}
Inventory inventory(int root_fd) {
    const auto files = file_names(root_fd);
    Inventory result;
    for (const auto& name : files) result.emplace(name, hash_file(root_fd, name));
    unchanged(root_fd, result);
    return result;
}
Inventory inventory(const fs::path& root) {
    Fd directory = open_path(root, O_RDONLY | O_DIRECTORY);
    return inventory(directory.value);
}
Manifest read_manifest(const fs::path& path) {
    Fd file = open_path(path);
    const auto before = status(file.value);
    if (!S_ISREG(before.st_mode) || before.st_size <= 0 || before.st_size > 16 * 1024 * 1024)
        fail("manifest must be a nonempty regular file of at most 16 MiB");
    std::string text(static_cast<std::size_t>(before.st_size), '\0');
    std::size_t filled = 0;
    while (filled < text.size()) {
        const auto count = ::read(file.value, text.data() + filled, text.size() - filled);
        if (count < 0) { if (errno == EINTR) continue; system_fail("read manifest"); }
        if (count == 0) fail("manifest truncated while reading");
        filled += static_cast<std::size_t>(count);
    }
    if (!same(before, status(file.value))) fail("manifest changed while reading");
    Fd current = open_path(path);
    if (!same(before, status(current.value))) fail("manifest replaced while reading");
    if (text.back() != '\n') fail("manifest must end with a newline");
    Manifest result;
    std::set<std::string> folded;
    std::size_t start = 0;
    while (start < text.size()) {
        const auto end = text.find('\n', start);
        const std::string_view line(text.data() + start, end - start);
        if (line.size() < 67 || line.substr(64, 2) != "  ") fail("invalid sha256sum manifest line");
        for (const char c : line.substr(0, 64)) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            fail("manifest digest must be 64 lowercase hexadecimal characters");
        const std::string name(line.substr(66));
        collision(folded, name);
        result.emplace(name, line.substr(0, 64));
        start = end + 1;
    }
    std::map<std::string, std::string> components;
    for (const auto& [name, digest] : result) {
        (void)digest;
        std::string prefix;
        for (const auto& part : fs::path(name)) {
            if (!prefix.empty()) prefix += '/';
            prefix += part.string();
            const std::string key = lower(prefix);
            auto [entry, inserted] = components.emplace(key, prefix);
            if (!inserted && entry->second != prefix) fail("manifest directory case collision: " + name);
            if (prefix != name && result.contains(prefix)) fail("manifest file/directory collision: " + name);
        }
    }
    return result;
}
void verify(const Inventory& actual, const Manifest& expected) {
    if (actual.size() != expected.size()) fail("manifest coverage differs from source file count");
    for (const auto& [name, identity] : actual) {
        const auto found = expected.find(name);
        if (found == expected.end()) fail("manifest omits source file: " + name);
        if (found->second != identity.sha256) fail("SHA256 mismatch: " + name);
    }
}
bool within(const fs::path& child, const fs::path& parent) {
    auto c = child.begin();
    for (auto p = parent.begin(); p != parent.end(); ++p, ++c)
        if (c == child.end() || *c != *p) return false;
    return true;
}
void disjoint(const fs::path& source, const fs::path& destination) {
    if (within(source, destination) || within(destination, source)) fail("source/destination paths overlap");
}
void write_manifest(const fs::path& root, const fs::path& output) {
    disjoint(root, output);
    const Inventory actual = inventory(root);
    Fd file = open_path(output, O_WRONLY | O_CREAT | O_EXCL, 0600);
    try {
        for (const auto& [name, identity] : actual) {
            const std::string line = identity.sha256 + "  " + name + '\n';
            write_all(file.value, line.data(), line.size());
        }
        if (::fsync(file.value) != 0) system_fail("sync manifest");
    } catch (...) {
        fs::remove(output);
        throw;
    }
    std::cout << "inventoried " << actual.size() << " files\n";
}
Fd game_root(int source_fd) {
    Fd result(-1);
    std::size_t matches = 0;
    for (const auto& relative : {fs::path(), fs::path("Game"), fs::path("SuperCan/Game"), fs::path("app/Game"), fs::path("app/SuperCan/Game")}) {
        std::error_code error;
        const auto kind = fs::symlink_status(descriptor_path(source_fd) / relative / "supercan.exe", error);
        if (!error && fs::exists(kind)) {
            result = open_relative(source_fd, relative, O_RDONLY | O_DIRECTORY);
            ++matches;
        }
    }
    if (matches != 1) fail("expected exactly one Game directory containing supercan.exe");
    return result;
}
bool asset(const std::string& name) {
    const auto extension = lower(fs::path(name).extension().string());
    if (extension == ".exe" || extension == ".dll" || extension == ".com" || extension == ".msi") return false;
    return name.starts_with("Data/") || name.starts_with("Video/") || name.starts_with("User/") ||
        (name.find('/') == name.npos && (extension == ".wdl" || extension == ".wdf"));
}
void recognized(const Manifest& expected) {
    const auto executable = expected.find("supercan.exe");
    if (executable == expected.end() || executable->second != main_hash)
        fail("reference manifest does not identify the recognized original supercan.exe");
    constexpr std::string_view packages[] = {
        "update_v0", "harita_v0", "doku_pfg", "doku_pf1", "doku_pf0", "shader_fs", "doku_pg", "model_v0",
        "editor_v0", "ses_v0", "doku_m0", "doku_m1", "doku_m2", "doku_mg", "doku_p1", "doku_p0",
        "shader_f3", "shader_f2", "shader_f1", "doku_t2", "doku_t1", "doku_t0", "doku_tg", "video_p0"
    };
    for (const auto package : packages) {
        const std::string path = "Data/" + std::string(package) + ".gen";
        if (!expected.contains(path)) fail("reference manifest omits required original asset: " + path);
    }
    for (const char* path : {"supercan.wdl", "test_grafik.wdl", "acknex.wdf", "Video/Sobee_Studios.wmv"})
        if (!expected.contains(path)) fail("reference manifest omits required original asset: " + std::string(path));
}
struct Stage {
    Fd parent;
    Fd directory{-1};
    std::string name;
    explicit Stage(int parent_fd) : parent(::fcntl(parent_fd, F_DUPFD_CLOEXEC, 0)) {
        if (parent.value < 0) system_fail("retain staging parent");
        const auto parent_metadata = status(parent.value);
        if (parent_metadata.st_uid != ::geteuid() || (parent_metadata.st_mode & 0022) != 0)
            fail("destination parent must be owned by the importer and not group/other writable");
        for (int tries = 0; tries < 16; ++tries) {
            std::array<unsigned char, 12> random;
            if (RAND_bytes(random.data(), static_cast<int>(random.size())) != 1) fail("staging entropy failure");
            name = ".supercan-assets-" + hex(random);
            if (::mkdirat(parent.value, name.c_str(), 0700) == 0) {
                try {
                    directory = open_relative(parent.value, name, O_RDONLY | O_DIRECTORY);
                    const auto metadata = status(directory.value);
                    if (metadata.st_uid != ::geteuid() || (metadata.st_mode & 0777) != 0700) fail("unsafe staging directory");
                } catch (...) {
                    if (::unlinkat(parent.value, name.c_str(), AT_REMOVEDIR) != 0)
                        std::cerr << "supercan-assets: failed to remove staging directory after creation error\n";
                    throw;
                }
                return;
            }
            if (errno != EEXIST) system_fail("create private staging");
        }
        fail("unable to create unique staging directory");
    }
    ~Stage() {
        try {
            for (const auto& item : fs::directory_iterator(descriptor_path(directory.value)))
                fs::remove_all(item.path());
            const auto own = status(directory.value);
            for (const auto& item : fs::directory_iterator(descriptor_path(parent.value))) {
                struct stat entry{};
                const std::string candidate = item.path().filename().string();
                if (::fstatat(parent.value, candidate.c_str(), &entry, AT_SYMLINK_NOFOLLOW) == 0 &&
                    entry.st_dev == own.st_dev && entry.st_ino == own.st_ino) {
                    if (::unlinkat(parent.value, candidate.c_str(), AT_REMOVEDIR) != 0) system_fail("remove private staging");
                    return;
                }
            }
            std::cerr << "supercan-assets: staging inode relocated outside its retained parent; contents cleaned\n";
        } catch (const std::exception& error) {
            std::cerr << "supercan-assets: staging cleanup failed: " << error.what() << '\n';
        }
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;
};
Fd make_directory(int root_fd, const std::string& name) {
    if (::mkdirat(root_fd, name.c_str(), 0700) != 0) system_fail("create private " + name);
    return open_relative(root_fd, name, O_RDONLY | O_DIRECTORY);
}
void extract(int setup_fd, int output_fd, const std::string& extractor) {
    // Keep duplicates above fixed child handles so dup2 actions cannot clobber a source.
    Fd setup(::fcntl(setup_fd, F_DUPFD_CLOEXEC, 10));
    Fd output(::fcntl(output_fd, F_DUPFD_CLOEXEC, 10));
    if (setup.value < 0 || output.value < 0) system_fail("retain extractor handles");
    posix_spawn_file_actions_t actions;
    int error = ::posix_spawn_file_actions_init(&actions);
    if (error != 0) fail("initialize extractor file actions: " + std::string(std::strerror(error)));
    struct ActionCleanup {
        posix_spawn_file_actions_t* actions;
        ~ActionCleanup() { ::posix_spawn_file_actions_destroy(actions); }
    } cleanup{&actions};
    error = ::posix_spawn_file_actions_adddup2(&actions, output.value, 3);
    if (error == 0) error = ::posix_spawn_file_actions_adddup2(&actions, setup.value, 4);
    if (error != 0) fail("configure extractor handles: " + std::string(std::strerror(error)));
    std::vector<std::string> args = {extractor, "--extract", "--collisions", "rename-all", "--output-dir", "/proc/self/fd/3", "--", "/proc/self/fd/4"};
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    pid_t pid = 0;
    error = ::posix_spawnp(&pid, extractor.c_str(), &actions, nullptr, argv.data(), environ);
    if (error != 0) fail("launch innoextract: " + std::string(std::strerror(error)));
    int result = 0;
    while (::waitpid(pid, &result, 0) < 0) { if (errno != EINTR) system_fail("wait for innoextract"); }
    if (!WIFEXITED(result) || WEXITSTATUS(result) != 0) fail("innoextract failed; no destination activated");
    (void)file_names(output_fd);
}
void import_assets(const fs::path& source, const fs::path& destination, const fs::path& reference, const std::string& extractor) {
    disjoint(source, destination);
    if (fs::exists(fs::symlink_status(destination))) fail("destination already exists; import never overwrites");
    Fd parent = open_path(destination.parent_path(), O_RDONLY | O_DIRECTORY);
    const auto parent_before = status(parent.value);
    const Manifest expected = read_manifest(reference);
    recognized(expected);
    Fd source_handle = open_path(source, O_RDONLY | (fs::is_directory(fs::symlink_status(source)) ? O_DIRECTORY : 0));
    const auto source_before = status(source_handle.value);
    Stage stage(parent.value);
    Fd game_fd(-1);
    if (S_ISDIR(source_before.st_mode)) game_fd = game_root(source_handle.value);
    else if (S_ISREG(source_before.st_mode)) {
        Fd source_parent = open_path(source.parent_path(), O_RDONLY | O_DIRECTORY);
        {
            Fd output = open_relative(stage.directory.value, "setup.exe", O_WRONLY | O_CREAT | O_EXCL, 0600);
            const Identity copied = hash_file(source_parent.value, source.filename().string(), output.value);
            if (!same(source_before, copied.metadata)) fail("setup replaced before snapshot");
            if (::fsync(output.value) != 0) system_fail("sync setup snapshot");
        }
        Fd snapshot = open_relative(stage.directory.value, "setup.exe");
        const Identity setup = hash_file(stage.directory.value, "setup.exe");
        if (setup.sha256 != setup_hash || setup.header_size < 2 || setup.header[0] != 'M' || setup.header[1] != 'Z' || !setup.inno)
            fail("source is not the recognized original Inno Setup executable");
        Fd extraction = make_directory(stage.directory.value, "source");
        extract(snapshot.value, extraction.value, extractor);
        game_fd = game_root(extraction.value);
    } else fail("source must be a directory or setup regular file");
    const Inventory actual = inventory(game_fd.value);
    verify(actual, expected);
    Fd payload_fd = make_directory(stage.directory.value, "assets");
    const fs::path payload = descriptor_path(payload_fd.value);
    Manifest asset_manifest;
    for (const auto& [name, identity] : actual) {
        if (!asset(name)) continue;
        if (identity.header_size >= 2 && identity.header[0] == 'M' && identity.header[1] == 'Z')
            fail("Windows executable disguised as asset: " + name);
        fs::create_directories((payload / name).parent_path());
        Fd output = open_relative(payload_fd.value, name, O_WRONLY | O_CREAT | O_EXCL, 0600);
        const Identity copied = hash_file(game_fd.value, name, output.value);
        if (!same(identity.metadata, copied.metadata) || copied.sha256 != expected.at(name)) fail("asset changed while copying: " + name);
        if (::fsync(output.value) != 0) system_fail("sync imported asset");
        asset_manifest.emplace(name, identity.sha256);
    }
    verify(inventory(payload_fd.value), asset_manifest);
    unchanged(game_fd.value, actual);
    Fd current_parent = open_path(destination.parent_path(), O_RDONLY | O_DIRECTORY);
    const auto parent_now = status(current_parent.value);
    if (parent_before.st_dev != parent_now.st_dev || parent_before.st_ino != parent_now.st_ino) fail("destination parent replaced");
    if (::syscall(SYS_renameat2, stage.directory.value, "assets", parent.value, destination.filename().c_str(), RENAME_NOREPLACE) != 0)
        system_fail("atomically activate destination without overwrite");
    std::cout << "imported " << asset_manifest.size() << " original asset files; Windows binaries excluded\n";
}
void pread_exact(int fd, std::uint64_t offset, std::span<unsigned char> bytes) {
    while (!bytes.empty()) {
        const auto count = ::pread(fd, bytes.data(), bytes.size(), static_cast<off_t>(offset));
        if (count < 0) { if (errno == EINTR) continue; system_fail("read archive framing"); }
        if (count == 0) fail("truncated archive framing");
        offset += static_cast<std::uint64_t>(count);
        bytes = bytes.subspan(static_cast<std::size_t>(count));
    }
}
std::string category(int root, const std::string& name, const Identity& identity) {
    const auto& h = identity.header;
    if (identity.header_size < 4) return "unknown entry-count=unknown";
    if (h[0] == 'W' && h[1] == 'D' && h[2] == 'F' && h[3] == 0)
        return "WDF-NUL magic=WDF\\0 entry-count=unknown (startup-window definition; records not decoded)";
    if (std::memcmp(h.data(), "WRS3", 4) == 0 || std::memcmp(h.data(), "WRS4", 4) == 0) {
        Fd file = open_relative(root, name);
        if (!same(identity.metadata, status(file.value))) fail("asset changed before inspect: " + name);
        if (identity.metadata.st_size < 0 || identity.metadata.st_size > 512 * 1024 * 1024)
            fail("archive exceeds 512 MiB limit: " + name);
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(identity.metadata.st_size));
        pread_exact(file.value, 0, bytes);
        std::vector<supercan::ArchiveMember> members;
        try { members = supercan::inspect_archive(bytes); }
        catch (const std::runtime_error& error) { fail(name + ": " + error.what()); }
        const std::string result = h[3] == '4'
            ? "WRS4 declared-entry-count=" + std::to_string(members.size()) + " (bounded directory metadata; payloads not decoded)"
            : "WRS3 entry-count=" + std::to_string(members.size()) + " (bounded directory metadata; payloads not decoded)";
        if (!same(identity.metadata, status(file.value))) fail("asset changed during inspect: " + name);
        Fd current = open_relative(root, name);
        if (!same(identity.metadata, status(current.value))) fail("asset replaced during inspect: " + name);
        return result;
    }
    if (h[0] == 'M' && h[1] == 'Z') return identity.inno ? "Inno-Setup embedded-signature=5.5.7 entry-count=unknown" : "Windows-MZ entry-count=unknown";
    return "unknown entry-count=unknown";
}
void inspect(const fs::path& source) {
    Fd source_fd = open_path(source, O_RDONLY | (fs::is_directory(fs::symlink_status(source)) ? O_DIRECTORY : 0));
    if (S_ISDIR(status(source_fd.value).st_mode)) {
        Fd game_fd = game_root(source_fd.value);
        const Inventory actual = inventory(game_fd.value);
        const auto main = actual.find("supercan.exe");
        std::cout << "source-kind=game-directory root=" << source << " files=" << actual.size()
                  << " recognized-main=" << (main != actual.end() && main->second.sha256 == main_hash ? "yes" : "no") << '\n';
        for (const auto& [name, identity] : actual)
            std::cout << name << " bytes=" << identity.metadata.st_size << " sha256=" << identity.sha256 << " category=" << category(game_fd.value, name, identity) << '\n';
        unchanged(game_fd.value, actual);
    } else {
        Fd parent = open_path(source.parent_path(), O_RDONLY | O_DIRECTORY);
        const Identity identity = hash_file(parent.value, source.filename().string());
        std::cout << "source-kind=" << (identity.inno ? "setup-executable" : "asset-or-binary-file")
                  << " bytes=" << identity.metadata.st_size << " sha256=" << identity.sha256
                  << " category=" << category(parent.value, source.filename().string(), identity) << '\n';
    }
}
supercan::SaveValue checkpoint_index(std::string_view text) {
    std::int64_t index{};
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), index);
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
        fail("CHECKPOINT must be a base-10 integral index");
    constexpr auto minimum = std::numeric_limits<supercan::SaveValue>::min() / 1024;
    constexpr auto maximum = std::numeric_limits<supercan::SaveValue>::max() / 1024;
    if (index < minimum || index > maximum)
        fail("CHECKPOINT is outside signed Q22.10 integral bounds [-2097152, 2097151]");
    return static_cast<supercan::SaveValue>(index * 1024);
}
void save_field(std::string_view name, supercan::SaveValue value, bool& first) {
    if (!first) std::cout << ',';
    first = false;
    std::cout << '"' << name << "\":" << value;
}
void save_array(std::string_view name, std::span<const supercan::SaveValue> values, bool& first) {
    if (!first) std::cout << ',';
    first = false;
    std::cout << '"' << name << "\":[";
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i != 0) std::cout << ',';
        std::cout << values[i];
    }
    std::cout << ']';
}
void print_save(const supercan::GeneralSave& save) {
    std::cout << "{\"format\":\"general\",\"value_format\":\"signed Q22.10 raw\","
                 "\"state_count\":79,\"numeric_count_including_marker\":80,\"fields\":{";
    bool first = true;
    save_field("GA_Ses_Seviye", save.GA_Ses_Seviye, first);
    save_field("GA_Mzk_Seviye", save.GA_Mzk_Seviye, first);
    save_field("GA_Par_Seviye", save.GA_Par_Seviye, first);
    save_field("Oyun_time_play", save.Oyun_time_play, first);
    save_array("menu_karakter_ok", save.menu_karakter_ok, first);
    save_field("Game_Check_Point", save.Game_Check_Point, first);
    save_array("menu_checkload_ok", save.menu_checkload_ok, first);
    save_field("Oyun_Bonus_Gun", save.Oyun_Bonus_Gun, first);
    save_field("ach_elmas_top", save.ach_elmas_top, first);
    save_field("ach_robot_top", save.ach_robot_top, first);
    save_field("ach_kombo1_top", save.ach_kombo1_top, first);
    save_field("ach_kombo2_top", save.ach_kombo2_top, first);
    save_field("ach_meyve_top", save.ach_meyve_top, first);
    save_field("ach_geridns_top", save.ach_geridns_top, first);
    save_field("ach_time_play", save.ach_time_play, first);
    save_array("ach_save_dizi", save.ach_save_dizi, first);
    std::cout << "}}\n";
}
void print_save(const supercan::CheckpointSave& save) {
    const auto count = save.dinymic_model_data.size();
    std::cout << "{\"format\":\"checkpoint\",\"value_format\":\"signed Q22.10 raw\","
                 "\"dynamic_count\":" << count << ",\"state_count\":" << 16 + count
              << ",\"numeric_count_including_marker\":" << 17 + count << ",\"fields\":{";
    bool first = true;
    save_field("Game_Check_Point", save.Game_Check_Point, first);
    save_field("Oyun_Can_Puan", save.Oyun_Can_Puan, first);
    save_field("Oyun_Can_Enerji", save.Oyun_Can_Enerji, first);
    save_field("Oyun_Can_Mana", save.Oyun_Can_Mana, first);
    save_field("Oyun_Can_Copluk", save.Oyun_Can_Copluk, first);
    save_field("Oyun_Can_Atik", save.Oyun_Can_Atik, first);
    save_field("Oyun_Can_Elmas", save.Oyun_Can_Elmas, first);
    save_field("Oyun_Can_Besin", save.Oyun_Can_Besin, first);
    save_field("Oyun_Can_Donusum", save.Oyun_Can_Donusum, first);
    save_field("Game_Puzzle_Makara", save.Game_Puzzle_Makara, first);
    save_field("Game_Puzzle_Alarm", save.Game_Puzzle_Alarm, first);
    save_field("dinymic_model_max", static_cast<supercan::SaveValue>(count * 1024), first);
    save_field("Oyun_Rbt_EnrjCik", save.Oyun_Rbt_EnrjCik, first);
    save_array("dinymic_model_data", save.dinymic_model_data, first);
    save_field("ach_yaralnm_orm", save.ach_yaralnm_orm, first);
    save_field("ach_super_orm", save.ach_super_orm, first);
    save_field("ach_kmysl_top", save.ach_kmysl_top, first);
    std::cout << "}}\n";
}
void inspect_save(const fs::path& source, std::string_view format, std::string_view profile,
                  supercan::SaveValue checkpoint = 0) {
    Fd parent = open_path(source.parent_path(), O_RDONLY | O_DIRECTORY);
    Fd file = open_relative(parent.value, source.filename());
    const auto before = status(file.value);
    // 217 maximum checkpoint numbers plus five header tokens, each bounded to 50 bytes.
    constexpr off_t save_limit = 16 * 1024;
    if (!S_ISREG(before.st_mode) || before.st_size <= 0 || before.st_size > save_limit)
        fail("save must be a nonempty regular file of at most 16 KiB");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(before.st_size));
    try { pread_exact(file.value, 0, bytes); }
    catch (const std::runtime_error& error) { fail("read save file: " + std::string(error.what())); }
    if (!same(before, status(file.value))) fail("save changed while reading");
    Fd current = open_relative(parent.value, source.filename());
    if (!same(before, status(current.value))) fail("save replaced while reading");
    if (format == "general")
        print_save(supercan::decode_general_save(bytes, profile));
    else
        print_save(supercan::decode_checkpoint_save(bytes, profile, checkpoint));
}
void usage() {
    std::cerr << "Usage:\n  supercan-assets inventory ROOT OUTPUT_MANIFEST\n  supercan-assets verify ROOT MANIFEST\n"
              << "  supercan-assets inspect SOURCE\n  supercan-assets import SOURCE DESTINATION REFERENCE_MANIFEST [--extractor PATH]\n"
              << "  supercan-assets inspect-save general FILE EXPECTED_PROFILE\n"
              << "  supercan-assets inspect-save checkpoint FILE EXPECTED_PROFILE CHECKPOINT\n"
              << "EXPECTED_PROFILE is exact and case-sensitive; CHECKPOINT is an integral index scaled to signed Q22.10.\n"
              << "Reference manifests are local known-build inputs, not authenticated update metadata.\n";
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc < 2) { usage(); return 2; }
        const std::string_view command(argv[1]);
        if (command == "inventory" && argc == 4) write_manifest(safe_absolute(argv[2]), safe_absolute(argv[3]));
        else if (command == "verify" && argc == 4) {
            const Manifest expected = read_manifest(safe_absolute(argv[3]));
            verify(inventory(safe_absolute(argv[2])), expected);
            std::cout << "verified " << expected.size() << " files (SHA256 and exact coverage)\n";
        } else if (command == "inspect" && argc == 3) inspect(safe_absolute(argv[2]));
        else if (command == "inspect-save") {
            if (argc < 3) fail("inspect-save requires format: general or checkpoint");
            const std::string_view format(argv[2]);
            if (format == "general") {
                if (argc != 5) fail("inspect-save general requires FILE EXPECTED_PROFILE");
                inspect_save(safe_absolute(argv[3]), format, argv[4]);
            } else if (format == "checkpoint") {
                if (argc != 6) fail("inspect-save checkpoint requires FILE EXPECTED_PROFILE CHECKPOINT");
                inspect_save(safe_absolute(argv[3]), format, argv[4], checkpoint_index(argv[5]));
            } else fail("inspect-save format must be general or checkpoint");
        }
        else if (command == "import" && (argc == 5 || (argc == 7 && std::string_view(argv[5]) == "--extractor")))
            import_assets(safe_absolute(argv[2]), safe_absolute(argv[3]), safe_absolute(argv[4]), argc == 7 ? argv[6] : "innoextract");
        else { usage(); return 2; }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "supercan-assets: " << error.what() << '\n';
        return 1;
    }
}
