#include "server/chat_commands/cmd_set_stats.h"

#include "server/chat_commands/command_target.h"
#include "server/world_runtime.h"

#include <cstdint>
#include <optional>
#include <string>

namespace hb::server::chat_commands
{

	chat_command_result cmd_set_stats::execute(chat_command_context& context,
	                                           std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		chat_command_result result;
		result.code = net::chat_command_notice::command_failed;
		// the parser has checked the count and kinds: seven unsigned stats, then an optional player_name
		std::array<std::int64_t, hb::shared::game::primary_stat_count> stats = {};
		for (std::size_t at = 0; at < stats.size(); ++at)
		{
			stats[at] = args[at].number;
		}
		const std::optional<command_target> target = resolve_command_target(context, args, player_at);
		const std::optional<world_runtime::gm_stats_outcome> outcome =
			target.has_value() ? context.world.gm_set_stats(target->character_id, stats) : std::nullopt;
		if (!outcome.has_value())
		{
			result.args = {std::string(fail_player_key),
					plain_arg(target.has_value() ? target->name : args[player_at].text)};
			return result;
		}
		result.target_character_id = target->character_id;
		if (outcome->out_of_range.has_value())
		{
			const std::size_t at = *outcome->out_of_range;
			result.code = net::chat_command_notice::bad_value;
			result.args = {std::string(stat_name_keys[at]), plain_arg(args[at].text)};
			return result;
		}
		if (!outcome->applied)
		{
			result.args = {std::string(fail_budget_key), std::to_string(outcome->spent),
					std::to_string(outcome->earned), std::to_string(outcome->level_needed)};
			return result;
		}
		result.code = net::chat_command_notice::ok;
		result.args = {std::string(ok_key), plain_arg(target->name)};
		return result;
	}

} // namespace hb::server::chat_commands
