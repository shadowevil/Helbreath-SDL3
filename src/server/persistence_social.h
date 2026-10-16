#pragma once

#include "persistence_unit.h"

#include <cstdint>
#include <string_view>

namespace hb::server
{

	// HB-0563: hb_player's friend and ignore lists, one row per (character_id, other_character_id), and the two
	// per-character visibility columns on characters.
	inline constexpr std::string_view character_friends_table = "character_friends";
	inline constexpr std::string_view character_ignores_table = "character_ignores";
	inline constexpr std::string_view level_visibility_column = "level_visibility";
	inline constexpr std::string_view map_visibility_column = "map_visibility";

	// One list row added: keyed by the pair, so a replayed insert finds it landed. added_at has no default.
	[[nodiscard]] write_op social_row_insert(std::string_view table, std::int64_t character_id,
	                                         std::int64_t other_character_id, std::int64_t added_at);

	// One list row removed by its key.
	[[nodiscard]] write_op social_row_remove(std::string_view table, std::int64_t character_id,
	                                         std::int64_t other_character_id);

} // namespace hb::server
