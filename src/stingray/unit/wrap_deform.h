#pragma once
// Wrap deform: how player gear follows other body shapes. Each vertex is tied to the closest point of a cage (a low
// poly body or head) by the three cage points of that triangle and how close it sits to each. A material override
// (female bodies, each face's head) hands the gear's materials a map with one texel per cage point (how far that
// point moves, between a min and a max) and the gear's vertex shader moves the vertex by the blend of its three.
//
// The binding is the vertex channel WRAPDEFORM (component 9, type 8 = four u16): x, y, z = the three texel
// coordinates as half floats ((texel + 0.5) / width), w = the second corner's weight in the high byte and the
// third's in the low byte (the first takes the rest).
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace dtglb::stingray::unit {

enum class WrapCage : std::uint8_t { None = 0, Body = 1, Head = 2, OgrynHead = 3 };

constexpr std::uint32_t kWrapDeformComponent = 9;
constexpr std::uint32_t kWrapDeformType = 8;

// "body", "head", "ogryn_head" (or empty: none); false for anything else
bool wrap_cage_from_name(const std::string& name, WrapCage& out);

// The material inputs the cage's map goes into: "body" or "headgear" (<prefix>_wrap_deform_map / _min / _max).
const char* wrap_input_prefix(WrapCage cage);

// One 8-byte record per vertex (positions in unit space: Z up, metres, where the gear sits on the character).
bool wrap_deform_stream(WrapCage cage, const std::vector<std::array<float, 3>>& positions,
                        std::vector<std::uint8_t>& out, std::string& error);

}
