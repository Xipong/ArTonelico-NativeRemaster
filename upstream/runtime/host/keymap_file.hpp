#pragma once

#include "at1_player_settings.hpp"

namespace keymap_file {
namespace fs = std::filesystem;
using at1_player_settings::require;
using at1_player_settings::replace_settings_file;
inline void validate_path(const fs::path &path) { at1_player_settings::no_reparse(path); }
}  // namespace keymap_file

#include "input/key_snapshot.hpp"
