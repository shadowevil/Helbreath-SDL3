#include "server/chat_commands/cmd_go_to.h"

#include "server/chat_commands/command_target.h"
#include "server/world_runtime.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>

namespace hb::server::chat_commands
{

	chat_command_result cmd_go_to::execute(chat_command_context& context,
	                                       std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		chat_command_result result;
		result.code = net::chat_command_notice::command_failed;
		// the parser has checked the kinds: a map ref, optional x and y, then an optional player_name
		const std::optional<std::int64_t> map_id = context.world.map_by_ref(args[map_at].text);
		if (!map_id.has_value())
		{
			result.args = {std::string(fail_map_key), plain_arg(args[map_at].text)};
			return result;
		}
		const bool has_x = hb::shared::game::has_argument(args, x_at);
		const bool has_y = hb::shared::game::has_argument(args, y_at);
		if (has_x != has_y)
		{
			result.args = {std::string(fail_tile_key)};
			return result;
		}
		const std::optional<command_target> target = resolve_command_target(context, args, player_at);
		if (!target.has_value())
		{
			result.args = {std::string(fail_player_key), plain_arg(args[player_at].text)};
			return result;
		}
		std::optional<std::pair<int, int>> tile;
		if (has_x)
		{
			// Saturate before the cast: a huge value stays out of bounds (the start-point fallback) instead of wrapping
			// onto a valid tile.
			constexpr std::int64_t largest_tile = std::numeric_limits<int>::max();
			tile = std::pair<int, int>{static_cast<int>(std::min(args[x_at].number, largest_tile)),
			                           static_cast<int>(std::min(args[y_at].number, largest_tile))};
		}
		const std::optional<world_runtime::gm_goto_outcome> outcome =
			context.world.gm_goto(target->character_id, *map_id, tile);
		if (!outcome.has_value())
		{
			result.args = {std::string(fail_player_key), plain_arg(target->name)};
			return result;
		}
		const std::string_view label = context.world.map_label(*map_id);
		if (!outcome->placed)
		{
			result.args = {std::string(fail_warp_key), plain_arg(target->name),
			               content_ref(loc_argument_kind::map, label)};
			return result;
		}
		result.target_character_id = target->character_id;
		result.code = net::chat_command_notice::ok;
		result.args = {std::string(outcome->fallback ? fallback_key : ok_key), plain_arg(target->name),
		               content_ref(loc_argument_kind::map, label), std::to_string(outcome->x),
		               std::to_string(outcome->y)};
		return result;
	}

} // namespace hb::server::chat_commands
