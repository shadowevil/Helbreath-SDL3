#include "server/chat_commands/cmd_god.h"

#include "server/world_runtime.h"

#include <cstddef>
#include <optional>
#include <string>

namespace hb::server::chat_commands
{

	chat_command_result cmd_god::execute(chat_command_context& context,
	                                     std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		constexpr std::size_t state_at = 0; // the one parameter
		chat_command_result result;
		const std::optional<bool> current = context.world.gm_god_of(context.character_id);
		if (!current.has_value())
		{
			result.code = net::chat_command_notice::command_failed;
			return result;
		}
		// the parameter is a boolean, set by --on/--off or its --<name> flag (HB-0734); omitted toggles
		const bool wanted = hb::shared::game::has_argument(args, state_at) ? args[state_at].number != 0 : !*current;
		const std::optional<bool> in_force = context.world.set_gm_god(context.character_id, wanted);
		if (!in_force.has_value())
		{
			result.code = net::chat_command_notice::command_failed; // the caller left the world mid-command
			return result;
		}
		// The reply states the god mode in force, which a Debug bot's own god bit may hold on after /god --off.
		result.args = {std::string(*in_force ? reply_on_key : reply_off_key)};
		return result;
	}

} // namespace hb::server::chat_commands
