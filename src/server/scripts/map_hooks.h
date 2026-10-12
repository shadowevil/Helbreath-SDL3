#pragma once

#include "server/scripts/hook_context.h"
#include "server/scripts/hook_enums.h"
#include "server/scripts/hook_id.h"

#include <cstdint>

// THE MAP HOOKS (HB-0395, named by HB-0405; hook_catalogue.md sect. 6). Fired into the world table, then the map's
// own; login and logout ride on them with their reason.

namespace hb::server::scripts
{

	struct hook_map_after_player_enter
	{
		static constexpr hook_id id = hook_id::map_after_player_enter;
		static constexpr hook_family family = hook_family::map;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::int64_t map_id = 0;
		const map_change_reason reason = map_change_reason::login;
	};

	struct hook_map_after_player_leave
	{
		static constexpr hook_id id = hook_id::map_after_player_leave;
		static constexpr hook_family family = hook_family::map;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::int64_t map_id = 0;
		const map_change_reason reason = map_change_reason::logout;
	};

} // namespace hb::server::scripts
