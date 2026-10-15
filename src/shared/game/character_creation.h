#pragma once

#include "shared/db/database.h"
#include "shared/net/protocol.h"

#include <cstdint>
#include <string>

namespace hb::shared::game
{

	// A new character's verdict, and its id when the verdict is ok.
	struct created_character
	{
		hb::shared::net::character_create_result result = hb::shared::net::character_create_result::server_error;
		std::int64_t character_id = -1;
	};

	// The account and character name rule: account_name_min_size..account_name_size ASCII letters and digits.
	[[nodiscard]] bool is_valid_name(const std::string& name);

	// Validates a creation request and writes the character, its starting position and its starting masteries
	// to `player` as one transaction, reading the starting map and mastery roster from `world` (HB-0568: the
	// login server and the demo share this). The account is already authenticated.
	[[nodiscard]] created_character create_character(hb::shared::db::database& player, hb::shared::db::database& world,
	                                                 std::int64_t account_id,
	                                                 const hb::shared::net::character_create_request& request,
	                                                 std::int64_t created_at);

} // namespace hb::shared::game
