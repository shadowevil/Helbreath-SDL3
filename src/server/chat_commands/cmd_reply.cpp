#include "server/chat_commands/cmd_reply.h"

#include "server/world_runtime.h"

namespace hb::server::chat_commands
{

	chat_command_result cmd_reply::execute(chat_command_context& context,
	                                       std::span<const hb::shared::game::parsed_argument> args)
	{
		// the parser has checked the count and kind: one required text_rest
		return context.world.reply_whisper(context.character_id, args[message_at].text);
	}

} // namespace hb::server::chat_commands