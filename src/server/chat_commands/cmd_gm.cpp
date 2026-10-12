#include "server/chat_commands/cmd_gm.h"

#include "server/world_runtime.h"

#include "shared/util/ascii.h"

#include <optional>
#include <string>

namespace hb::server::chat_commands
{

	chat_command_result cmd_gm::execute(chat_command_context& context,
	                                    std::span<const hb::shared::game::parsed_argument> args)
	{
		namespace net = hb::shared::net;
		chat_command_result result;
		const std::optional<bool> current = context.world.gm_mode_of(context.character_id);
		if (!current.has_value())
		{
			result.code = net::chat_command_notice::command_failed;
			return result;
		}
		bool wanted = !*current;
		if (!args.empty())
		{
			const std::string& word = args.front().text;
			if (hb::shared::ascii::iequals(word, word_on))
			{
				wanted = true;
			}
			else if (hb::shared::ascii::iequals(word, word_off))
			{
				wanted = false;
			}
			else
			{
				result.code = net::chat_command_notice::bad_value;
				result.args = {std::string(state_name_key), word};
				return result;
			}
		}
		context.world.set_gm_mode(context.character_id, wanted);
		result.args = {std::string(wanted ? reply_on_key : reply_off_key)};
		return result;
	}

} // namespace hb::server::chat_commands
