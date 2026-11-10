#include "server/chat_commands/cmd_rocks.h"

#include "server/world_runtime.h"

#include <cstdint>
#include <optional>
#include <string>

namespace hb::server::chat_commands
{

	chat_command_result cmd_rocks::execute(chat_command_context& context,
	                                       std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		chat_command_result result;
		const std::optional<std::int64_t> map_id = hb::shared::game::has_argument(args, map_at)
		                                               ? context.world.map_by_ref(args[map_at].text)
		                                               : context.world.map_of_character(context.character_id);
		if (!map_id.has_value() && hb::shared::game::has_argument(args, map_at))
		{
			result.code = net::chat_command_notice::bad_value;
			result.args = {std::string(map_name_key), plain_arg(args[map_at].text)};
			return result;
		}
		if (!map_id.has_value())
		{
			result.code = net::chat_command_notice::command_failed; // the caller left the world mid-command
			return result;
		}
		const std::string label(context.world.map_label(*map_id));
		if (!context.world.report_rocks(*map_id))
		{
			result.code = net::chat_command_notice::command_failed;
			result.args = {std::string(reply_fail_none_key), content_ref(loc_argument_kind::map, label)};
			return result;
		}
		result.args = {std::string(reply_ok_key), content_ref(loc_argument_kind::map, label)};
		return result;
	}

} // namespace hb::server::chat_commands
