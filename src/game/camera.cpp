#include "camera.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string>
#include <string_view>

namespace supercan {
namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
bool whitespace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}
bool digit(char c) { return c >= '0' && c <= '9'; }
bool exponent(char c) { return c == 'e' || c == 'E' || c == 'd' || c == 'D'; }

class DecimalReader {
public:
    explicit DecimalReader(std::span<const std::uint8_t> bytes)
        : input_(reinterpret_cast<const char*>(bytes.data()), bytes.size()) {}

    std::string_view token() {
        skip_whitespace();
        const auto start = position_;
        require(position_ < input_.size(), "camera paths: incomplete numeric record");
        if (input_[position_] == '+' || input_[position_] == '-') ++position_;
        const auto integer_start = position_;
        while (position_ < input_.size() && digit(input_[position_])) ++position_;
        bool have_digits = position_ != integer_start;
        if (position_ < input_.size() && input_[position_] == '.') {
            ++position_;
            const auto fraction_start = position_;
            while (position_ < input_.size() && digit(input_[position_])) ++position_;
            have_digits = have_digits || position_ != fraction_start;
        }
        require(have_digits, "camera paths: malformed decimal record");
        if (position_ < input_.size() && exponent(input_[position_])) {
            ++position_;
            if (position_ < input_.size() && (input_[position_] == '+' || input_[position_] == '-'))
                ++position_;
            const auto exponent_start = position_;
            while (position_ < input_.size() && digit(input_[position_])) ++position_;
            require(position_ != exponent_start, "camera paths: incomplete decimal exponent");
        }
        return input_.substr(start, position_ - start);
    }

    GameValue read(bool integral = false) {
        auto lexeme = token();
        if (lexeme.front() == '+') lexeme.remove_prefix(1);
        // No input copy on ordinary e/E decimals. Legacy d/D normalization owns only this token.
        std::string normalized;
        if (lexeme.find_first_of("dD") != std::string_view::npos) {
            normalized.assign(lexeme);
            for (auto& c : normalized) if (c == 'd' || c == 'D') c = 'e';
            lexeme = normalized;
        }
        float scanned{};
        const auto parsed = std::from_chars(lexeme.data(), lexeme.data()+lexeme.size(), scanned,
                                            std::chars_format::general);
        require(parsed.ptr == lexeme.data()+lexeme.size(), "camera paths: invalid decimal record");
        if (parsed.ec == std::errc::result_out_of_range && underflows(lexeme))
            scanned = lexeme.front() == '-' ? -0.0f : 0.0f;
        else
            require(parsed.ec == std::errc{}, "camera paths: decimal exceeds binary32 range");
        require(std::isfinite(scanned), "camera paths: nonfinite decimal record");
        if (integral)
            require(std::trunc(scanned) == scanned, "camera paths: fractional count or index");
        // 1000ade0: FADD/FSUB binary64 bias, FSTP32, reload, FMUL1024, 10153b20 conversion.
        constexpr double bias = 0.0005000000237487257;
        const float adjusted = static_cast<float>(static_cast<double>(scanned) +
                                                  (scanned >= 0.0f ? bias : -bias));
        const double scaled = static_cast<double>(adjusted) * 1024.0;
        require(scaled > -2147483649.0 && scaled < 2147483648.0,
                "camera paths: numeric record exceeds signed Q10 range");
        const auto raw = float_to_fixed_truncated(adjusted);
        if (integral) require(raw % 1024 == 0, "camera paths: nonintegral Q10 count or index");
        return raw;
    }

    std::size_t remaining_bytes() const { return input_.size() - position_; }
    void finish() {
        skip_whitespace();
        require(position_ == input_.size(), "camera paths: extraneous data after records");
    }
private:
    // from_chars reports range error when a valid tiny decimal rounds to zero, unlike scanf.
    // Only inspect decimal order on that exceptional path; exponent accumulation is input-bounded.
    static bool underflows(std::string_view lexeme) {
        std::size_t digits = 0, integer_digits = 0, first_nonzero = 0, position = 0;
        bool fractional = false, nonzero = false;
        if (lexeme.front() == '-') ++position;
        for (; position < lexeme.size() && !exponent(lexeme[position]); ++position) {
            const char c = lexeme[position];
            if (c == '.') { fractional = true; continue; }
            if (!fractional) ++integer_digits;
            if (!nonzero && c != '0') { first_nonzero = digits; nonzero = true; }
            ++digits;
        }
        if (!nonzero) return true;
        long double power = 0;
        bool negative = false;
        if (position < lexeme.size()) {
            ++position;
            if (lexeme[position] == '+' || lexeme[position] == '-') {
                negative = lexeme[position] == '-';
                ++position;
            }
            const long double bound = static_cast<long double>(lexeme.size()) + 64;
            for (; position < lexeme.size(); ++position)
                power = std::min(bound, power*10 + (lexeme[position]-'0'));
        }
        if (negative) power = -power;
        const auto order = static_cast<long double>(integer_digits) -
                           static_cast<long double>(first_nonzero) - 1 + power;
        return order < 0; // A range failure below one is underflow, not overflow.
    }
    void skip_whitespace() {
        while (position_ < input_.size() && whitespace(input_[position_])) ++position_;
    }
    std::string_view input_;
    std::size_t position_{};
};

std::size_t read_count(DecimalReader& reader) {
    const auto raw = reader.read(true);
    require(raw >= 0, "camera paths: negative record count");
    return static_cast<std::size_t>(raw / 1024);
}
template<std::size_t Width>
void read_table(DecimalReader& reader, std::vector<std::array<GameValue,Width>>& table,
                std::size_t count) {
    table.resize(count);
    for (auto& row : table)
        for (std::size_t field = 0; field < Width; ++field)
            row[field] = reader.read(Width == 9 && field >= 7);
}
} // namespace

CameraPaths load_camera_paths(std::span<const std::uint8_t> bytes) {
    DecimalReader reader(bytes);
    CameraPaths paths;
    std::array<std::size_t,10> road_counts{}, camera_counts{};
    // 00404409 loader: ten road counts, ten camera counts, then ten transition quadruples.
    for (auto& count : road_counts) count = read_count(reader);
    for (auto& count : camera_counts) count = read_count(reader);
    for (auto& path : paths) {
        for (std::size_t field = 0; field < path.transitions.size(); ++field) {
            const auto raw = reader.read(field % 2 == 0);
            if (field % 2 == 0)
                require(raw >= -1024 && raw <= 9*1024, "camera paths: transition path out of range");
            path.transitions[field] = raw;
        }
    }

    // Prove every count's dimensions and full encoded extent before count-sized allocation.
    const auto available = reader.remaining_bytes();
    std::size_t fields = 0;
    const auto add_fields = [&](std::size_t count, std::size_t width) {
        require(count <= (available-fields)/width, "camera paths: counts exceed encoded extent");
        fields += count*width; // Bounded by available, so neither multiplication nor sum overflows.
    };
    for (std::size_t p = 0; p < paths.size(); ++p) {
        require(road_counts[p] <= paths[p].road.max_size() && road_counts[p] <= paths[p].ai.max_size() &&
                camera_counts[p] <= paths[p].camera.max_size(), "camera paths: table dimensions too large");
        add_fields(road_counts[p], 19);
        add_fields(camera_counts[p], 11);
    }
    auto extent = reader;
    for (std::size_t field = 0; field < fields; ++field) (void)extent.token();
    extent.finish(); // Reject missing records, NUL and extra input even with zero counts.

    for (std::size_t p = 0; p < paths.size(); ++p) {
        auto& path = paths[p];
        read_table(reader, path.road, road_counts[p]);
        read_table(reader, path.camera, camera_counts[p]);
        read_table(reader, path.ai, road_counts[p]);
        for (const auto& row : path.road) {
            require(row[7] >= 0 && static_cast<std::size_t>(row[7]/1024) < path.road.size(),
                    "camera paths: road group cursor out of range");
            require(row[8] >= 0 && static_cast<std::size_t>(row[8]/1024) < path.camera.size(),
                    "camera paths: camera key index out of range");
        }
    }
    return paths;
}
} // namespace supercan
