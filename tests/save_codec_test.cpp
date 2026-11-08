#include "game/save.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {
using supercan::SaveValue;
using Bytes = std::vector<std::uint8_t>;
Bytes bytes(std::string_view text) { return {text.begin(), text.end()}; }
std::string text(const Bytes& data) { return {data.begin(), data.end()}; }
template<class F> void rejects(F call) {
    try { call(); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("invalid synthetic save accepted");
}
// Independent printable-domain equation; defaults use synthetic identity '$' and key36.
std::string token(std::string_view plain, unsigned n, unsigned key = 36, unsigned sum = 36) {
    std::string result;
    for (unsigned i = 0; i < plain.size(); ++i) {
        const unsigned offset = key + 7 * (i + 1) + 32 + 13 * sum + (101 * key) % 57 +
                                (255 * sum) % 371 + (6 * n) % 197;
        result.push_back(static_cast<char>(36 + (static_cast<unsigned char>(plain[i]) + offset - 36) % 90));
    }
    return result + '~';
}
Bytes general(std::string_view first = "0") {
    std::string result = "$~$~$~&~oz{)7~"; // Independently fixed identity and marker ciphertext.
    result += token(first, 2);
    for (unsigned n = 3; n <= 80; ++n) result += token("0", n);
    return bytes(result);
}
Bytes checkpoint(std::string_view count, unsigned slots) {
    std::string result = "$~$~$~$~&~rw(./~";
    for (unsigned n = 2; n <= 12; ++n) result += token(std::to_string(n), n);
    result += token(count, 13);
    for (unsigned n = 14; n <= 17 + slots; ++n) result += token(std::to_string(n), n);
    return bytes(result);
}
std::string_view record(const Bytes& data, unsigned index) {
    const auto view = std::string_view(reinterpret_cast<const char*>(data.data()), data.size());
    std::size_t start = 0;
    for (unsigned i = 0; i < index; ++i) start = view.find('~', start) + 1;
    return view.substr(start, view.find('~', start) - start);
}
}

int main() {
    auto known = general();
    constexpr auto general_zero = R"vec(V5lX~Ctng3qcR?%,D1~2~n2M[rQ&04DTZ~&12:H~)~/~5~;~A~G~M~S~Y~_~e~k~q~w~}~)~/~5~;~A~G~M~S~Y~_~e~k~q~w~}~)~x~$~*~0~6~<~B~H~N~T~Z~`~f~l~r~x~$~*~0~6~<~B~H~N~T~Z~`~f~l~r~x~$~*~y~%~+~1~7~=~C~I~O~U~[~a~g~m~s~)vec";
    constexpr auto checkpoint_zero = R"vec(V5lX~Ctng3qcR?%,D1~|L.$$FS~W~d(CQhGv&*:JP~5:EKL~5~;~A~G~M~S~Y~_~e~k~q~w~}~)~/~5~)vec";
    std::uint32_t fixed_seed = 1;
    assert(text(supercan::encode_general_save({}, "Test$Profile", fixed_seed)) == general_zero);
    assert(fixed_seed == 2503793637u); // Independent CRT state after20 draws.
    fixed_seed = 1;
    assert(text(supercan::encode_checkpoint_save({}, "Test$Profile", fixed_seed)) == checkpoint_zero);
    assert(fixed_seed == 1226606285u); // Independent CRT state after28 draws.
    assert(supercan::decode_general_save(bytes(general_zero), "Test$Profile").ach_save_dizi.back() == 0);
    assert(supercan::decode_checkpoint_save(bytes(checkpoint_zero), "Test$Profile", 0).ach_kmysl_top == 0);
    rejects([&] { supercan::decode_general_save(bytes(general_zero), "test$Profile"); });
    rejects([&] { supercan::decode_checkpoint_save(bytes(checkpoint_zero), "test$Profile", 0); });
    assert(token("37129", 1) == "oz{)7~");
    assert(token(".5", 2) == "p$~");
    assert(token("12junk", 2) == "s{`rrv~");
    assert(token("20.526", 2) == "ty$26A~");
    assert(supercan::decode_general_save(known, "$").GA_Ses_Seviye == 0);
    for (const auto& [cipher, expected] : std::vector<std::pair<std::string_view, SaveValue>>{
             {"p$~", 512}, {"s{`rrv~", 12288}, {"ty$26A~", 21018},
             {"rw&37~", 64}, {"oy$-:>~", -64}, {"VPd~", 0},
             {"sT}6=D~", 0}, {"rg'-~", 0}, {"sT(~", 102400},
             {"sS(~", 102400}, {"s3(~", 102400}, {"~", 0}}) {
        auto numeric = known;
        const auto start = std::string_view("$~$~$~&~oz{)7~").size();
        numeric.erase(numeric.begin() + static_cast<std::ptrdiff_t>(start), numeric.begin() + static_cast<std::ptrdiff_t>(start + 2));
        numeric.insert(numeric.begin() + static_cast<std::ptrdiff_t>(start), cipher.begin(), cipher.end());
        assert(supercan::decode_general_save(numeric, "$").GA_Ses_Seviye == expected);
    }
    assert(supercan::decode_general_save(general("1d2"), "$").GA_Ses_Seviye == 102400);
    assert(supercan::decode_general_save(general("1D2suffix"), "$").GA_Ses_Seviye == 102400);
    assert(supercan::decode_general_save(general("125d-3"), "$").GA_Ses_Seviye == 128);
    assert(supercan::decode_general_save(general("-125D-3"), "$").GA_Ses_Seviye == -128);
    assert(supercan::decode_general_save(general("1d-999"), "$").GA_Ses_Seviye == 0);
    assert(supercan::decode_general_save(general("-1D-999"), "$").GA_Ses_Seviye == 0);
    assert(supercan::decode_general_save(general("1d+"), "$").GA_Ses_Seviye == 1024);
    rejects([&] { supercan::decode_general_save(general("1D999"), "$"); });
    rejects([&] { supercan::decode_general_save(general("2097152"), "$"); });
    rejects([&] { supercan::decode_general_save(general("1e999"), "$"); });
    rejects([&] { supercan::decode_general_save(known, "%"); });
    rejects([&] { supercan::decode_general_save(known, ""); });
    auto wrong_marker = known; wrong_marker[8] = 'n';
    rejects([&] { supercan::decode_general_save(wrong_marker, "$"); });
    for (std::size_t size = 0; size < known.size(); ++size)
        rejects([&] { supercan::decode_general_save(std::span(known).first(size), "$"); });
    auto oversized = bytes(std::string(51, '$') + '~' + text(known));
    rejects([&] { supercan::decode_general_save(oversized, "$"); });
    auto trailing = known; trailing.insert(trailing.end(), {'x', '~'});
    assert(supercan::decode_general_save(trailing, "$").GA_Ses_Seviye == 0); // Original ignores trailing records.
    auto longer_key = known; longer_key.insert(longer_key.begin() + 5, 'x');
    assert(supercan::decode_general_save(longer_key, "$").GA_Ses_Seviye == 0);
    auto empty_name = known; empty_name.erase(empty_name.begin() + 6);
    rejects([&] { supercan::decode_general_save(empty_name, "$"); });
    auto controls = known; controls.insert(controls.begin(), {1, 13, 10});
    controls.back() = 0;
    assert(supercan::decode_general_save(controls, "$").GA_Ses_Seviye == 0);
    auto unsupported = known; unsupported[0] = '#';
    rejects([&] { supercan::decode_general_save(unsupported, "$"); });

    std::string ordered = "$~$~$~&~oz{)7~";
    for (unsigned n = 2; n <= 80; ++n) ordered += token(std::to_string(n), n);
    const auto state = supercan::decode_general_save(bytes(ordered), "$");
    assert(state.GA_Ses_Seviye == 2 * 1024 && state.GA_Mzk_Seviye == 3 * 1024);
    assert(state.GA_Par_Seviye == 4 * 1024 && state.Oyun_time_play == 5 * 1024);
    for (unsigned i = 0; i < 9; ++i) {
        assert(state.menu_karakter_ok[i] == static_cast<SaveValue>((6 + i) * 1024));
        assert(state.menu_checkload_ok[i] == static_cast<SaveValue>((16 + i) * 1024));
    }
    assert(state.Game_Check_Point == 15 * 1024 && state.Oyun_Bonus_Gun == 25 * 1024);
    assert(state.ach_elmas_top == 26 * 1024 && state.ach_robot_top == 27 * 1024);
    assert(state.ach_kombo1_top == 28 * 1024 && state.ach_kombo2_top == 29 * 1024);
    assert(state.ach_meyve_top == 30 * 1024 && state.ach_geridns_top == 31 * 1024 && state.ach_time_play == 32 * 1024);
    for (unsigned i = 0; i < 48; ++i) assert(state.ach_save_dizi[i] == static_cast<SaveValue>((33 + i) * 1024));
    std::string expected_general = "V5lX~Ctng3qcR?%,D1~2~n2M[rQ&04DTZ~&12:H~";
    for (unsigned n = 2; n <= 80; ++n) expected_general += token(std::to_string(n), n, 50, 1173);
    fixed_seed = 1;
    assert(text(supercan::encode_general_save(state, "Test$Profile", fixed_seed)) == expected_general);
    assert(fixed_seed == 2503793637u);

    for (const unsigned count : {0u, 1u, 200u}) {
        auto input = checkpoint(std::to_string(count), count);
        const auto save = supercan::decode_checkpoint_save(input, "$", 2 * 1024);
        assert(save.Game_Check_Point == 2 * 1024 && save.Oyun_Can_Puan == 3 * 1024);
        assert(save.Oyun_Can_Enerji == 4 * 1024 && save.Oyun_Can_Mana == 5 * 1024);
        assert(save.Oyun_Can_Copluk == 6 * 1024 && save.Oyun_Can_Atik == 7 * 1024);
        assert(save.Oyun_Can_Elmas == 8 * 1024 && save.Oyun_Can_Besin == 9 * 1024);
        assert(save.Oyun_Can_Donusum == 10 * 1024 && save.Game_Puzzle_Makara == 11 * 1024);
        assert(save.Game_Puzzle_Alarm == 12 * 1024 && save.Oyun_Rbt_EnrjCik == 14 * 1024);
        assert(save.dinymic_model_data.size() == count);
        for (unsigned i = 0; i < count; ++i) assert(save.dinymic_model_data[i] == static_cast<SaveValue>((15 + i) * 1024));
        assert(save.ach_yaralnm_orm == static_cast<SaveValue>((15 + count) * 1024));
        assert(save.ach_super_orm == static_cast<SaveValue>((16 + count) * 1024));
        assert(save.ach_kmysl_top == static_cast<SaveValue>((17 + count) * 1024));
        std::string expected_checkpoint = "V5lX~Ctng3qcR?%,D1~|L.$$FS~W~d(CQhGv&*:JP~5:EKL~";
        for (unsigned n = 2; n <= 12; ++n) expected_checkpoint += token(std::to_string(n), n, 87, 1173);
        expected_checkpoint += token(std::to_string(count), 13, 87, 1173);
        for (unsigned n = 14; n <= 17 + count; ++n) expected_checkpoint += token(std::to_string(n), n, 87, 1173);
        fixed_seed = 1;
        assert(text(supercan::encode_checkpoint_save(save, "Test$Profile", fixed_seed)) == expected_checkpoint);
        assert(fixed_seed == 1226606285u);
        rejects([&] { supercan::decode_checkpoint_save(input, "$", 2 * 1024 + 1); });
        input.pop_back();
        rejects([&] { supercan::decode_checkpoint_save(input, "$", 2 * 1024); });
    }
    for (const auto count : {"-1", "0.5", "201"})
        rejects([&] { supercan::decode_checkpoint_save(checkpoint(count, 0), "$", 2 * 1024); });
    supercan::CheckpointSave too_many;
    too_many.dinymic_model_data.resize(201);
    std::uint32_t seed = 1;
    rejects([&] { supercan::encode_checkpoint_save(too_many, "$", seed); });

    supercan::GeneralSave fractional;
    for (const auto& [raw, plain, parsed] : std::vector<std::tuple<SaveValue, std::string_view, SaveValue>>{
             {64, "0.063", 64}, {-64, "-0.063", -64}, {1023, "0.999", 1022},
             {21019, "20.526", 21018}, {-21019, "-20.526", -21018},
             {16777217, "16384.000", 16777216}, {1024, "1", 1024},
             {std::numeric_limits<SaveValue>::min(), "-2097152", std::numeric_limits<SaveValue>::min()},
             {std::numeric_limits<SaveValue>::min() + 1, "-2097152.000", std::numeric_limits<SaveValue>::min()}}) {
        fractional.GA_Ses_Seviye = raw; seed = 1;
        const auto output = supercan::encode_general_save(fractional, "$", seed);
        // Key is taken from the emitted header; reference equation remains independent.
        const unsigned key = static_cast<unsigned char>(record(output, 2)[0]);
        const auto expected = token(plain, 2, key, 36);
        assert(record(output, 5) == std::string_view(expected).substr(0, expected.size() - 1));
        assert(supercan::decode_general_save(output, "$").GA_Ses_Seviye == parsed);
    }
    fractional.GA_Ses_Seviye = std::numeric_limits<SaveValue>::max();
    rejects([&] { supercan::encode_general_save(fractional, "$", seed); });
    rejects([&] { supercan::encode_general_save({}, "bad identity", seed); });
    rejects([&] { supercan::encode_general_save({}, std::string(51, '$'), seed); });
    return 0;
}
