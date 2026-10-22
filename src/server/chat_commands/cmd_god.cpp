#include "server/chat_commands/cmd_god.h"

#include "server/world_runtime.h"

#include <optional>
#include <string>

namespace hb::server::chat_commands
{

	chat_command_result cmd_god::execute(chat_command_context& context,
	                                     std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		chat_command_result result;
		const std::optional<bool> current = context.world.gm_god_of(context.character_id);
		if (!current.has_value())
		{
			result.code = net::chat_command_notice::command_failed;
			return result;
		}
		// the parameter is a boolean (the shared parser took on/off, yes/no, true/false, 1/0); omitted toggles
		const bool wanted = args.empty() ? !*current : args.front().number != 0;
		const std::optional<bool> in_force = context.world.set_gm_god(context.character_id, wanted);
		if (!in_force.has_value())
		{
			result.code = net::chat_command_notice::command_failed; // the caller left the world mid-command
			return result;
		}
		// The reply states the god mode in force, which a Debug bot's own god bit may hold on after /god off.
		result.args = {std::string(*in_force ? reply_on_key : reply_off_key)};
		return result;
	}

} // namespace hb::server::chat_commands
