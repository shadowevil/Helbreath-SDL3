#pragma once

#include "server/chat_commands/chat_command.h"

#include <span>

namespace hb::server::chat_commands
{

	// HB-0477: /reload - applies new data migrations, then reloads the content whose rows moved and pushes the changed
	// cache to every client. The reply waits for that sweep; it comes from the world, not from execute.
	class cmd_reload final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;
	};

} // namespace hb::server::chat_commands
