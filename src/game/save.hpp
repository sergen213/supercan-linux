#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace supercan {
// Original signed Q22.10 values; field names preserve compiled game metadata.
using SaveValue = std::int32_t;
struct GeneralSave {
    SaveValue GA_Ses_Seviye{}, GA_Mzk_Seviye{}, GA_Par_Seviye{}, Oyun_time_play{};
    std::array<SaveValue, 9> menu_karakter_ok{};
    SaveValue Game_Check_Point{};
    std::array<SaveValue, 9> menu_checkload_ok{};
    SaveValue Oyun_Bonus_Gun{};
    SaveValue ach_elmas_top{}, ach_robot_top{}, ach_kombo1_top{}, ach_kombo2_top{};
    SaveValue ach_meyve_top{}, ach_geridns_top{}, ach_time_play{};
    std::array<SaveValue, 48> ach_save_dizi{};
};
struct CheckpointSave {
    SaveValue Game_Check_Point{}, Oyun_Can_Puan{}, Oyun_Can_Enerji{}, Oyun_Can_Mana{};
    SaveValue Oyun_Can_Copluk{}, Oyun_Can_Atik{}, Oyun_Can_Elmas{}, Oyun_Can_Besin{};
    SaveValue Oyun_Can_Donusum{}, Game_Puzzle_Makara{}, Game_Puzzle_Alarm{}, Oyun_Rbt_EnrjCik{};
    std::vector<SaveValue> dinymic_model_data;
    SaveValue ach_yaralnm_orm{}, ach_super_orm{}, ach_kmysl_top{};
};

// Identity is the caller's current profile, not the filename or a recovered identity.
GeneralSave decode_general_save(std::span<const std::uint8_t> bytes, std::string_view current_identity);
CheckpointSave decode_checkpoint_save(std::span<const std::uint8_t> bytes,
                                      std::string_view current_identity, SaveValue current_checkpoint);
std::vector<std::uint8_t> encode_general_save(const GeneralSave& save,
                                             std::string_view current_identity, std::uint32_t& random_seed);
std::vector<std::uint8_t> encode_checkpoint_save(const CheckpointSave& save,
                                                std::string_view current_identity, std::uint32_t& random_seed);
} // namespace supercan
