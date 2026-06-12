#pragma once

#include <cstddef>

namespace hb::client::body
{

// The restructured player layer paks (body/underwear/hair, male and female): one
// sprite per action, frames direction-major. Frame counts per direction VARY by
// action (4 / 8 / 16) - always derive at runtime:
//   frames_per_direction = sprite.get_frame_count() / direction_count
//   frame_index = direction * frames_per_direction + step
//
// Action order confirmed by the user (2026-06-11). Sprite groups do NOT match the
// original's network command ids - the original mapped command + combat mode onto
// these groups. The general attack's peace variant bows at the target.
enum action : std::size_t
{
	stand_peace = 0,
	stand_combat = 1,
	walk_peace = 2,
	walk_combat = 3,
	run = 4,          // shared between peace and combat
	attack_peace = 5, // general attack, peace mode: bows at the target
	attack_combat = 6,
	bow_attack = 7,   // archery, combat only
	spell_charge = 8, // casting wind-up (16 frames per direction)
	pickup = 9,       // pick up from the ground (4 frames per direction)
	hit = 10,         // being hit (4 frames per direction)
	dying = 11,       // throws arms up and falls
};

inline constexpr std::size_t direction_count = 8;

[[nodiscard]] constexpr std::size_t frame_index(std::size_t direction, std::size_t step,
                                                std::size_t frames_per_direction)
{
	return direction * frames_per_direction + step;
}

} // namespace hb::client::body
