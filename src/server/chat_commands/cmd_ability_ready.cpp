#include "server/chat_commands/cmd_ability_ready.h"

#include "server/chat_commands/command_target.h"
#include "server/world_runtime.h"

#include <optional>
#include <string>

namespace hb::server::chat_commands
{

	chat_command_result cmd_ability_ready::execute(chat_command_context& context,
	                                               std::span<const hb::shared::game::parsed_argument> args)
	{
		chat_command_result result;
		result.code = hb::shared::net::chat_command_notice::command_failed;
		// the parser has checked the count and kinds: one optional player_name
		const std::optional<command_target> target = resolve_command_target(context, args, player_at);
		const std::optional<bool> readied =
			target.has_value() ? context.world.gm_ready_special_ability(target->character_id) : std::nullopt;
		if (!readied.has_value())
		{
			result.args = {std::string(fail_player_key),
					plain_arg(target.has_value() ? target->name : args[player_at].text)};
			return result;
		}
		result.target_character_id = target->character_id;
		if (!*readied)
		{
			result.args = {std::string(none_key)};
			return result;
		}
		result.code = hb::shared::net::chat_command_notice::ok;
		result.args = {std::string(done_key)};
		return result;
	}

} // namespace hb::server::chat_commands
