#include "server/chat_commands/cmd_to.h"

namespace hb::server::chat_commands
{

	chat_command_result cmd_to::execute(chat_command_context& /*context*/,
	                                    std::span<const hb::shared::game::parsed_argument> /*args*/)
	{
		// the channel is client state: nothing to do on the server
		return chat_command_result{};
	}

} // namespace hb::server::chat_commands
