#pragma once

#include "server/scripts/hook_context.h"
#include "server/scripts/hook_enums.h"
#include "server/scripts/hook_id.h"

#include <cstdint>

// THE MAP HOOKS (HB-0395, hook_catalogue.md sect. 6, every SHOULD). Fired into the global table, then the map's
// own; login and logout ride on them with their reason.

namespace hb::server::scripts
{

	struct map_player_entered
	{
		static constexpr hook_id id = hook_id::map_player_entered;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::int64_t map_id = 0;
		const map_change reason = map_change::login;
	};

	struct map_player_left
	{
		static constexpr hook_id id = hook_id::map_player_left;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::int64_t map_id = 0;
		const map_change reason = map_change::logout;
	};

} // namespace hb::server::scripts
