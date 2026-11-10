#include "server/chat_commands/cmd_kill.h"

#include "server/world_runtime.h"

#include <string>

namespace hb::server::chat_commands
{

	chat_command_result cmd_kill::execute(chat_command_context& context,
	                                      std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		chat_command_result result;
		// the parser has checked the kinds; the radius is required, so a bare /kill is refused here too
		if (!hb::shared::game::has_argument(args, radius_at))
		{
			result.code = net::chat_command_notice::missing_argument;
			result.args = {std::string(radius_name_key)};
			return result;
		}
		const std::int64_t radius = args[radius_at].number;
		if (radius < min_radius || radius > max_radius)
		{
			result.code = net::chat_command_notice::bad_value;
			result.args = {std::string(radius_name_key), plain_arg(args[radius_at].text)};
			return result;
		}
		const int killed = context.world.kill_creatures_near(context.character_id, static_cast<int>(radius));
		if (killed <= 0)
		{
			result.code = net::chat_command_notice::command_failed;
			result.args = {std::string(fail_none_key)};
			return result;
		}
		result.args = {std::string(ok_key), std::to_string(killed)};
		return result;
	}

} // namespace hb::server::chat_commands
