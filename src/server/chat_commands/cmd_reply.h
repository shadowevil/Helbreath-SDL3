#pragma once

#include "server/chat_commands/chat_command.h"

#include <span>

namespace hb::server::chat_commands
{

	// HB-0634: /r and /reply <message> - whisper the last whisperer.
	class cmd_reply final : public chat_command
	{
	public:
		[[nodiscard]] chat_command_result execute(chat_command_context& context,
		                                          std::span<const hb::shared::game::parsed_argument> args) override;

	private:
		static constexpr std::size_t message_at = 0; // the one text_rest parameter
	};

} // namespace hb::server::chat_commands