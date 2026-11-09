#include "server/chat_commands/cmd_set_level.h"

#include "server/chat_commands/command_target.h"
#include "server/world_runtime.h"

#include <optional>
#include <string>

namespace hb::server::chat_commands
{

	chat_command_result cmd_set_level::execute(chat_command_context& context,
	                                           std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		chat_command_result result;
		result.code = net::chat_command_notice::command_failed;
		// the parser has checked the count and kinds: an unsigned level, then an optional player_name
		const std::int64_t asked = args[level_at].number;
		if (asked < world_runtime::gm_min_level)
		{
			result.code = net::chat_command_notice::bad_value;
			result.args = {std::string(level_name_key), plain_arg(args[level_at].text)};
			return result;
		}
		const std::optional<command_target> target = resolve_command_target(context, args, player_at);
		const std::optional<world_runtime::gm_level_outcome> outcome =
			target.has_value() ? context.world.gm_set_level(target->character_id, asked) : std::nullopt;
		if (!outcome.has_value())
		{
			result.args = {std::string(fail_player_key),
					plain_arg(target.has_value() ? target->name : args[player_at].text)};
			return result;
		}
		result.target_character_id = target->character_id;
		result.code = net::chat_command_notice::ok;
		const std::string level = std::to_string(outcome->level);
		if (outcome->capped && outcome->stats_reset)
		{
			result.args = {std::string(capped_reset_key), plain_arg(target->name), level,
					plain_arg(args[level_at].text)};
			return result;
		}
		if (outcome->stats_reset)
		{
			result.args = {std::string(reset_key), plain_arg(target->name), level};
			return result;
		}
		if (outcome->capped)
		{
			result.args = {std::string(capped_key), plain_arg(target->name), level, plain_arg(args[level_at].text)};
			return result;
		}
		result.args = {std::string(ok_key), plain_arg(target->name), level};
		return result;
	}

} // namespace hb::server::chat_commands
