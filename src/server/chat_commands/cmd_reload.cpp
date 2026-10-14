#include "server/chat_commands/cmd_reload.h"

#include "server/chat_commands/chat_command_id.h"
#include "server/world_runtime.h"

#include <cstdint>

namespace hb::server::chat_commands
{

	chat_command_result cmd_reload::execute(chat_command_context& context,
	                                        std::span<const hb::shared::game::parsed_argument>)
	{
		chat_command_result result;
		result.deferred = true;
		context.world.request_content_reload_for(context.character_id,
		                                         static_cast<std::uint16_t>(chat_command_id::reload), context.request_id);
		return result;
	}

} // namespace hb::server::chat_commands
