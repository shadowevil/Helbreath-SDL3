#pragma once

#include "server/chat_commands/chat_command.h"

#include <span>

namespace hb::server::chat_commands
{

	// HB-0562: /to <player> - the client enters its whisper channel with that player and never sends this; the lines
	// typed there travel as whisper_send_request. Registered so the row links; one that arrives anyway answers ok and
	// changes nothing.
	class cmd_to final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;
	};

} // namespace hb::server::chat_commands
