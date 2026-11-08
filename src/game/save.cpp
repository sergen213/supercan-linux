#include "save.hpp"
#include "numeric.hpp"

#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace supercan {
namespace {
constexpr std::size_t token_limit = 50;
constexpr std::size_t dynamic_limit = 200;
constexpr SaveValue general_marker = 37129 * 1024;
constexpr SaveValue checkpoint_marker = 64871 * 1024;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
void identity_domain(std::string_view identity) {
    require(!identity.empty(), "save identity is empty");
    require(identity.size() <= token_limit, "save identity exceeds original 50-byte read limit");
    for (const unsigned char c : identity)
        require(c >= 36 && c <= 125, "save identity is outside reversible byte domain 36..125");
}
std::span<const std::uint8_t> read_token(std::span<const std::uint8_t> bytes, std::size_t& cursor) {
    // Unlike the original stale scratch buffer, incomplete/oversized records never become state.
    while (cursor < bytes.size() && bytes[cursor] > 0 && bytes[cursor] < 32) ++cursor;
    const auto start = cursor;
    while (cursor < bytes.size() && bytes[cursor] != 126 && bytes[cursor] != 0) ++cursor;
    require(cursor < bytes.size(), "truncated save record: missing terminator");
    require(cursor - start <= token_limit, "save record exceeds original 50-byte read limit");
    const auto result = bytes.subspan(start, cursor - start);
    ++cursor; // readto consumes '~' or NUL; leading controls are skipped, not spaces.
    for (const auto c : result)
        require(c >= 36 && c <= 125, "save record is outside supported byte domain 36..125");
    return result;
}
int name_offset(int key, std::size_t i) {
    return key + 13 * static_cast<int>(i + 1) + 15 + (421 * key) % 248;
}
int number_offset(int key, int sum, unsigned n, std::size_t i) {
    return key + 7 * static_cast<int>(i + 1) + 32 + 13 * sum + (101 * key) % 57 +
           (255 * sum) % 371 + static_cast<int>((6 * n) % 197);
}
std::uint8_t encode_byte(int value) {
    while (value > 125) value -= 90;
    return static_cast<std::uint8_t>(value);
}
char decode_byte(int value) {
    while (value < 36) value += 90;
    require(value <= 125, "decoded save byte is outside supported domain 36..125");
    return static_cast<char>(value);
}
int read_header(std::span<const std::uint8_t> bytes, std::size_t& cursor, unsigned padding,
                std::string_view identity, int& sum) {
    identity_domain(identity);
    for (unsigned i = 0; i < padding; ++i) read_token(bytes, cursor);
    const auto key_token = read_token(bytes, cursor);
    require(!key_token.empty(), "save key record is empty");
    const int key = key_token.front(); // Original reads only first byte, not exact key-record length.
    const auto name = read_token(bytes, cursor);
    require(!name.empty(), "save encoded identity is empty");
    bool matches = name.size() == identity.size();
    sum = 0;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const auto c = decode_byte(name[i] - name_offset(key, i));
        sum += static_cast<unsigned char>(c);
        matches = matches && i < identity.size() && c == identity[i];
    }
    require(matches, "save identity mismatch: current profile must match exactly (case-sensitive)");
    return key;
}
// Prefix is normalized to e/E, including the original CRT's d/D exponent forms.
// Only used beyond double range: tiny valid prefixes still become zero.
bool decimal_underflow(std::string_view prefix) {
    std::size_t position = 0;
    int integer_digits = 0, leading_zeroes = 0;
    bool dot = false, significant = false;
    while (position < prefix.size() && prefix[position] != 'e' && prefix[position] != 'E') {
        const char c = prefix[position++];
        if (c == '.') { dot = true; continue; }
        if (!dot) ++integer_digits;
        if (!significant && c == '0') ++leading_zeroes;
        else significant = true;
    }
    if (!significant) return true;
    int exponent = 0, sign = 1;
    if (position < prefix.size()) {
        ++position;
        if (position < prefix.size() && (prefix[position] == '+' || prefix[position] == '-'))
            sign = prefix[position++] == '-' ? -1 : 1;
        for (; position < prefix.size(); ++position)
            exponent = exponent < 10000 ? exponent * 10 + (prefix[position] - '0') : 10000;
    }
    return integer_digits - leading_zeroes - 1 + sign * exponent < -308;
}
SaveValue parse_number(std::string_view text) {
    std::size_t start = 0;
    while (start < text.size() && (text[start] == ' ' || text[start] == '\t')) ++start;
    bool negative = false;
    if (start < text.size() && (text[start] == '+' || text[start] == '-'))
        negative = text[start++] == '-';
    auto digit = start;
    if (digit < text.size() && text[digit] == '.') ++digit;
    if (digit == text.size() || text[digit] < '0' || text[digit] > '9') return 0;
    auto numeric = text.substr(start);
    char normalized[token_limit];
    // Original CRT scanner10161dc5..10161de3 treats d/D exactly like e/E.
    // Copy only records needing that spelling; normal decoded records remain borrowed.
    if (numeric.find_first_of("dD") != std::string_view::npos) {
        for (std::size_t i = 0; i < numeric.size(); ++i)
            normalized[i] = numeric[i] == 'd' || numeric[i] == 'D' ? 'e' : numeric[i];
        numeric = {normalized, numeric.size()};
    }
    double value = 0;
    const auto result = std::from_chars(numeric.data(), numeric.data() + numeric.size(), value,
                                        std::chars_format::general);
    if (result.ec == std::errc::result_out_of_range) {
        require(decimal_underflow({numeric.data(), static_cast<std::size_t>(result.ptr - numeric.data())}),
                "save numeric conversion exceeds Q22.10 range; original overflow is hardware-dependent");
        return 0;
    }
    require(result.ec == std::errc{}, "unsupported save numeric prefix");
    if (negative) value = -value;
    require(value >= -static_cast<double>(std::numeric_limits<float>::max()) &&
            value <= static_cast<double>(std::numeric_limits<float>::max()),
            "save numeric conversion exceeds Q22.10 range; original overflow is hardware-dependent");
    const float quantized = static_cast<float>(value);
    const double raw = std::trunc(static_cast<double>(quantized) * 1024.0);
    require(std::isfinite(raw) && raw >= std::numeric_limits<SaveValue>::min() &&
            raw <= std::numeric_limits<SaveValue>::max(),
            "save numeric conversion exceeds Q22.10 range; original overflow is hardware-dependent");
    return static_cast<SaveValue>(raw);
}
SaveValue read_number(std::span<const std::uint8_t> bytes, std::size_t& cursor, int key, int sum, unsigned n) {
    const auto token = read_token(bytes, cursor);
    char plain[token_limit];
    for (std::size_t i = 0; i < token.size(); ++i)
        plain[i] = decode_byte(token[i] - number_offset(key, sum, n, i));
    return parse_number({plain, token.size()}); // Original empty token retains "0".
}
std::string_view format_number(SaveValue raw, char (&buffer)[20]) {
    if (raw % 1024 == 0) {
        const auto result = std::to_chars(buffer, buffer + sizeof(buffer), raw / 1024);
        return {buffer, static_cast<std::size_t>(result.ptr - buffer)};
    }
    const float quantized = static_cast<float>(static_cast<double>(raw) / 1024.0);
    require(static_cast<double>(quantized) * 1024.0 <= std::numeric_limits<SaveValue>::max(),
            "save numeric writer exceeds safe Q22.10 range after float32 quantization");
    // A binary32 significand times1000 fits exactly in binary64. Legacy CRT rounds magnitude ties up.
    const auto milli = static_cast<std::uint64_t>(std::floor(std::abs(static_cast<double>(quantized)) * 1000.0 + 0.5));
    char* end = buffer;
    if (raw < 0) *end++ = '-';
    end = std::to_chars(end, buffer + sizeof(buffer), milli / 1000).ptr;
    *end++ = '.';
    *end++ = static_cast<char>('0' + milli / 100 % 10);
    *end++ = static_cast<char>('0' + milli / 10 % 10);
    *end++ = static_cast<char>('0' + milli % 10);
    return {buffer, static_cast<std::size_t>(end - buffer)};
}
void write_number(std::vector<std::uint8_t>& out, SaveValue raw, int key, int sum, unsigned n) {
    char buffer[20];
    const auto text = format_number(raw, buffer);
    for (std::size_t i = 0; i < text.size(); ++i)
        out.push_back(encode_byte(static_cast<unsigned char>(text[i]) + number_offset(key, sum, n, i)));
    out.push_back(126);
}
int random_raw(std::uint32_t& seed, int bound) {
    return legacy_random(seed, bound * 1024);
}
int random_character(std::uint32_t& seed) {
    return random_raw(seed, 900) / (10 * 1024) + 36;
}
int write_header(std::vector<std::uint8_t>& out, unsigned padding, std::string_view identity,
                 std::uint32_t& seed, int& sum) {
    for (unsigned i = 0; i < padding; ++i) {
        const int length = random_raw(seed, 2000) / (100 * 1024) + 4;
        for (int j = 0; j < length; ++j) out.push_back(static_cast<std::uint8_t>(random_character(seed)));
        out.push_back(126);
    }
    const int key = random_character(seed);
    out.push_back(static_cast<std::uint8_t>(key)); out.push_back(126);
    sum = 0;
    for (std::size_t i = 0; i < identity.size(); ++i) {
        const auto c = static_cast<unsigned char>(identity[i]);
        sum += c;
        out.push_back(encode_byte(c + name_offset(key, i)));
    }
    out.push_back(126);
    return key;
}
template<class State, class F> void general_fields(State& state, F field) {
    field(state.GA_Ses_Seviye); field(state.GA_Mzk_Seviye); field(state.GA_Par_Seviye); field(state.Oyun_time_play);
    for (auto& value : state.menu_karakter_ok) field(value);
    field(state.Game_Check_Point);
    for (auto& value : state.menu_checkload_ok) field(value);
    field(state.Oyun_Bonus_Gun); field(state.ach_elmas_top); field(state.ach_robot_top);
    field(state.ach_kombo1_top); field(state.ach_kombo2_top); field(state.ach_meyve_top);
    field(state.ach_geridns_top); field(state.ach_time_play);
    for (auto& value : state.ach_save_dizi) field(value);
}
constexpr std::array checkpoint_fields = {
    &CheckpointSave::Game_Check_Point, &CheckpointSave::Oyun_Can_Puan, &CheckpointSave::Oyun_Can_Enerji,
    &CheckpointSave::Oyun_Can_Mana, &CheckpointSave::Oyun_Can_Copluk, &CheckpointSave::Oyun_Can_Atik,
    &CheckpointSave::Oyun_Can_Elmas, &CheckpointSave::Oyun_Can_Besin, &CheckpointSave::Oyun_Can_Donusum,
    &CheckpointSave::Game_Puzzle_Makara, &CheckpointSave::Game_Puzzle_Alarm
};
} // namespace

GeneralSave decode_general_save(std::span<const std::uint8_t> bytes, std::string_view current_identity) {
    std::size_t cursor = 0;
    int sum = 0;
    const int key = read_header(bytes, cursor, 2, current_identity, sum);
    require(read_number(bytes, cursor, key, sum, 1) == general_marker, "general save marker mismatch (expected37129)");
    GeneralSave state;
    unsigned n = 2;
    general_fields(state, [&](SaveValue& value) { value = read_number(bytes, cursor, key, sum, n++); });
    return state;
}
CheckpointSave decode_checkpoint_save(std::span<const std::uint8_t> bytes, std::string_view current_identity,
                                      SaveValue current_checkpoint) {
    std::size_t cursor = 0;
    int sum = 0;
    const int key = read_header(bytes, cursor, 3, current_identity, sum);
    require(read_number(bytes, cursor, key, sum, 1) == checkpoint_marker, "checkpoint save marker mismatch (expected64871)");
    const auto checkpoint = read_number(bytes, cursor, key, sum, 2);
    require(checkpoint == current_checkpoint, "save checkpoint mismatch: current raw Q22.10 checkpoint must match exactly");
    CheckpointSave state;
    state.Game_Check_Point = checkpoint;
    unsigned n = 3;
    for (std::size_t i = 1; i < checkpoint_fields.size(); ++i)
        state.*checkpoint_fields[i] = read_number(bytes, cursor, key, sum, n++);
    const auto count = read_number(bytes, cursor, key, sum, n++);
    require(count >= 0 && count % 1024 == 0 && count / 1024 <= static_cast<SaveValue>(dynamic_limit),
            "save dynamic count must be integral, nonnegative and within original 200-slot capacity");
    state.Oyun_Rbt_EnrjCik = read_number(bytes, cursor, key, sum, n++);
    state.dinymic_model_data.resize(static_cast<std::size_t>(count / 1024));
    for (auto& value : state.dinymic_model_data) value = read_number(bytes, cursor, key, sum, n++);
    state.ach_yaralnm_orm = read_number(bytes, cursor, key, sum, n++);
    state.ach_super_orm = read_number(bytes, cursor, key, sum, n++);
    state.ach_kmysl_top = read_number(bytes, cursor, key, sum, n);
    return state;
}
std::vector<std::uint8_t> encode_general_save(const GeneralSave& save, std::string_view current_identity,
                                             std::uint32_t& random_seed) {
    identity_domain(current_identity);
    std::vector<std::uint8_t> out;
    out.reserve(2 * 24 + 2 + current_identity.size() + 1 + 80 * 13);
    int sum = 0;
    const int key = write_header(out, 2, current_identity, random_seed, sum);
    write_number(out, general_marker, key, sum, 1);
    unsigned n = 2;
    general_fields(save, [&](SaveValue value) { write_number(out, value, key, sum, n++); });
    return out;
}
std::vector<std::uint8_t> encode_checkpoint_save(const CheckpointSave& save, std::string_view current_identity,
                                                std::uint32_t& random_seed) {
    identity_domain(current_identity);
    require(save.dinymic_model_data.size() <= dynamic_limit, "save dynamic count exceeds original 200-slot capacity");
    std::vector<std::uint8_t> out;
    out.reserve(3 * 24 + 2 + current_identity.size() + 1 + (17 + save.dinymic_model_data.size()) * 13);
    int sum = 0;
    const int key = write_header(out, 3, current_identity, random_seed, sum);
    write_number(out, checkpoint_marker, key, sum, 1);
    unsigned n = 2;
    for (const auto field : checkpoint_fields) write_number(out, save.*field, key, sum, n++);
    write_number(out, static_cast<SaveValue>(save.dinymic_model_data.size() * 1024), key, sum, n++);
    write_number(out, save.Oyun_Rbt_EnrjCik, key, sum, n++);
    for (const auto value : save.dinymic_model_data) write_number(out, value, key, sum, n++);
    write_number(out, save.ach_yaralnm_orm, key, sum, n++);
    write_number(out, save.ach_super_orm, key, sum, n++);
    write_number(out, save.ach_kmysl_top, key, sum, n);
    return out;
}
} // namespace supercan
