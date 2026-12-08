#pragma once
// Darktide's surface materials: the values of a material's surface_material context (impacts, footsteps and decals
// look them up). These are the ones the game's materials use; "#1234abcd" names one by its IdString32.
#include "stingray/murmur_hash.h"

#include <algorithm>
#include <array>
#include <string>

namespace dtglb::stingray::material {

inline constexpr std::array<const char*, 32> kSurfaceMaterials{{
    "default", "bone", "brick", "cloth", "concrete", "cryptic_shield", "dead_body", "dirt", "dirt_gravel", "dirt_mud",
    "dirt_sand", "dirt_soil", "dirt_trash", "glass_breakable", "glass_unbreakable", "ice_solid", "metal_catwalk",
    "metal_sheet", "metal_solid", "nurgle_flesh", "plastic", "psychic_shield", "rock", "snow", "snow_frosty",
    "vegetation", "void_shell", "water_deep", "water_puddle", "wood_plywood", "wood_solid", "#c3b7fce5"}};

inline bool known_surface_material(const std::string& name) {
    if (name.size() == 9 && name[0] == '#' && name.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos) return true;
    return std::any_of(kSurfaceMaterials.begin(), kSurfaceMaterials.end(), [&](const char* v) { return name == v; });
}

}  // namespace dtglb::stingray::material
